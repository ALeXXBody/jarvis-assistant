#!/usr/bin/env bash
#
# USB flash tool for the JARVIS panel — the cable half of the OTA story.
#
# Why this exists: OTA replaces the application partition and nothing else. The
# bootloader, the partition table and the boot selector (otadata) are written by
# a cable, and every image this panel has been given since 0.1.17 died before the
# first statement of app_main — including a 1.17 MB probe with no display, no
# audio and no renderer (see OPTIMIZATION_LEDGER P15). So the fix lives in the
# layer only a cable reaches, and this script is how it gets done from a machine
# with the panel plugged in, without a browser.
#
#   ./tools/usb-flash.sh inspect            read what is actually in flash
#   ./tools/usb-flash.sh reanchor           write bootloader + partitions +
#                                           otadata + app, keep NVS intact
#   ./tools/usb-flash.sh inspect-flash      both, in that order
#
# Env:
#   PORT          serial device (default: first /dev/ttyACM* or /dev/ttyUSB*)
#   ESPTOOL       esptool binary (default: venv at /tmp/opencode/otavenv, else PATH)
#   ASSETS        directory holding bootloader.bin, partitions.bin,
#                 ota_data_initial.bin, firmware.bin (default: /tmp/opencode/flash-assets,
#                 which is the v0.1.18 release download)
#
# `reanchor` writes exactly the four parts the browser installer's "UPDATE"
# button writes, at the same offsets, and never touches the NVS region at
# 0xa000 — Wi-Fi credentials and the brain URL survive.
#
set -euo pipefail

REPO="$(cd "$(dirname "$0")/.." && pwd)"
PORT="${PORT:-$(ls /dev/ttyACM* /dev/ttyUSB* 2>/dev/null | head -1)}"
ESPTOOL="${ESPTOOL:-/tmp/opencode/otavenv/bin/esptool}"
[ -x "$ESPTOOL" ] || ESPTOOL="$(command -v esptool || true)"
ASSETS="${ASSETS:-/tmp/opencode/flash-assets}"
CHIP=esp32-p4

die() { echo "usb-flash: $*" >&2; exit 1; }

need_port() {
    [ -n "$PORT" ] || die "no serial device found. Plug the panel in and set PORT=/dev/ttyACM0"
    [ -e "$PORT" ] || die "PORT=$PORT does not exist"
    [ -x "$ESPTOOL" ] || die "esptool not found (set ESPTOOL=...)"
    echo ">> port=$PORT esptool=$ESPTOOL"
}

# ---------------------------------------------------------------- inspect ----
# The same five regions flash/inspect.html reads, decoded by the same offsets
# that tools/test_inspect_core.mjs proves against the released binaries.
inspect() {
    need_port
    local out="$ASSETS/inspect"
    mkdir -p "$out"
    # addr size name
    local reads=(
        "0x2020 0x60 bootloader_desc"
        "0x9000 0xc00 partition_table"
        "0x10000 0x1020 otadata"
        "0x20000 0x120 ota_0_head"
        "0x3f0000 0x120 ota_1_head"
    )
    for r in "${reads[@]}"; do
        set -- $r
        echo ">> read $3 @ $1 ($2 bytes)"
        "$ESPTOOL" --chip "$CHIP" --port "$PORT" read_flash "$1" "$2" "$out/$3.bin" >/dev/null
    done
    python3 - "$out" <<'PY'
import struct, sys, pathlib
out = pathlib.Path(sys.argv[1])

def rd(name): return (out / name).read_bytes()
def cstr(b, o, n): return b[o:o+n].split(b"\0")[0].decode("utf-8", "replace")
def u32(b, o): return struct.unpack_from("<I", b, o)[0]
def u16(b, o): return struct.unpack_from("<H", b, o)[0]

bl = rd("bootloader_desc.bin")
# esp_bootloader_desc_t (esp_bootloader_desc.h): magic_byte@0 reserved[2]@1
# secure_version@3 version(u32)@4 idf_ver[32]@8 date_time[24]@40 reserved2[16]@64
print(f"bootloader descriptor @0x2020: magic={bl[0]} (80 = bootloader desc) "
      f"version={u32(bl, 4)} secure={bl[3]} idf={cstr(bl, 8, 32)!r} built={cstr(bl, 40, 24)!r}")

pt = rd("partition_table.bin")
print("partition table @0x9000:")
SUB = {0x00: "ota", 0x01: "phy", 0x02: "nvs", 0x03: "core", 0x10: "ota_0", 0x11: "ota_1", 0x82: "spiffs"}
for i in range(0, len(pt) - 31, 32):
    e = pt[i:i+32]
    magic = u16(e, 0)
    if magic == 0xEBEB:
        print("  (MD5 terminator entry)")
        break
    if magic != 0x50AA:
        print(f"  entry@{0x9000+i:#07x}: magic {magic:#06x} NOT a partition entry")
        break
    label = cstr(e, 12, 16)
    kind = "app" if e[2] == 0 else "data"
    print(f"  {label:9} {kind}/{SUB.get(e[3], hex(e[3])):6} @{u32(e,4):#08x} +{u32(e,8):#08x}")

ot = rd("otadata.bin")
STATE = {0: "NEW", 1: "PENDING_VERIFY", 2: "VALID", 3: "INVALID", 4: "ABORTED",
         0xFFFFFFFF: "UNDEFINED"}
for copy in range(2):
    e = ot[copy*0x1000:copy*0x1000+32]
    if len(e) < 32:
        continue
    seq, state = u32(e, 0), u32(e, 24)
    label = cstr(e, 4, 20)
    if not label.isprintable():
        label = ""
    import zlib
    crc = zlib.crc32(e[:4]) & 0xFFFFFFFF
    print(f"otadata copy@{0x10000+copy*0x1000:#07x}: seq={seq} label={label!r} "
          f"state={STATE.get(state, hex(state))} crc={'ok' if crc == u32(e,28) else 'BAD'} "
          f"blank={e[0:4] == b'\xff'*4}")

for name in ("ota_0_head", "ota_1_head"):
    b = rd(f"{name}.bin")
    if len(b) < 8 or b[:1] == b"\xff":
        print(f"{name}: blank (no image header written here)")
        continue
    magic, segs, mode, szfreq, entry = struct.unpack("<BBBBI", b[:8])
    d = b[32:32+256]
    desc_ok = u32(d, 0) == 0xABCD5432
    print(f"{name}: image magic={magic:#x} segments={segs} entry={entry:#09x} "
          f"chip={u16(b,12):#06x} size/freq={szfreq>>4:x}/{szfreq&0xf:x} | "
          + (f"app desc version={cstr(d,16,32)!r} project={cstr(d,48,32)!r} idf={cstr(d,112,32)!r} "
             f"built={cstr(d,96,16)} {cstr(d,80,16)} mmu={1<<d[180]}" if desc_ok
             else "no app descriptor (blank or not an image)"))
PY
}

# --------------------------------------------------------------- reanchor ----
reanchor() {
    need_port
    for f in bootloader.bin partitions.bin ota_data_initial.bin firmware.bin; do
        [ -f "$ASSETS/$f" ] || die "missing $ASSETS/$f (gh release download v0.1.18 --repo ALeXXBody/jarvis-assistant --pattern '*.bin' --clobber)"
    done
    echo ">> re-anchoring bootloader, partition table and boot selector"
    echo "   NVS @0xa000 is NOT written: Wi-Fi credentials and the brain URL stay."
    "$ESPTOOL" --chip "$CHIP" --port "$PORT" --before default_reset --after hard_reset \
        write_flash --skip --no-stub \
        0x2000  "$ASSETS/bootloader.bin" \
        0x9000  "$ASSETS/partitions.bin" \
        0x10000 "$ASSETS/ota_data_initial.bin" \
        0x20000 "$ASSETS/firmware.bin"
}

case "${1:-}" in
    inspect)        inspect ;;
    reanchor)       reanchor ;;
    inspect-flash)  inspect; echo; reanchor ;;
    *) sed -n '2,30p' "$0" | sed 's/^# \{0,1\}//' ;;
esac
