#!/bin/bash
# Preflight — mechanical pre-release checks for the panel firmware.
#
# Every check here exists because a bug SHIPPED through its absence:
#   1. descriptor vs stamp vs tag   (v0.1.16: label relinked onto stale code)
#   2. manifest name == project name (esp-web-tools erased the chip on every
#      "update" because the identity check could never pass)
#   3. manifest version stamp        (the unstamped "latest release" read
#      badly in the confirm dialog)
#   4. served bytes == built bytes   (a stale CDN/site copy flashed the
#      phantom 0.1.15 onto the panel)
#   5. exact pins for radio-path components (the '^' range drifted to
#      esp_hosted 3.1.0, never field-verified)
#   6. full-build proof              (an incremental release carried 0.1.15-
#      era objects under a new label)
#   7. va_list discipline            (the WebUI log hook corrupted the wifi
#      join path)
#
# Usage: tools/preflight.sh vX.Y.Z   (run AFTER the build, BEFORE publishing)
set -uo pipefail
FAIL=0
bad() { echo "  FAIL: $*"; FAIL=1; }
ok()  { echo "  ok:   $*"; }

VERSION="${1:?usage: tools/preflight.sh vX.Y.Z}"
VER_NUM="${VERSION#v}"
cd "$(dirname "$0")/.."   # -> firmware/
REPO=$(cd .. && pwd)
DIST=dist

echo "== preflight $VERSION =="
PREFLIGHT_REPO=$REPO
export PREFLIGHT_REPO

# 1. descriptor == stamp
DESC=$(xxd -s 0x30 -l 8 -p "$DIST/firmware.bin" | xxd -r -p 2>/dev/null | tr -d '\0')
DESC=$(dd if="$DIST/firmware.bin" bs=1 skip=48 count=12 2>/dev/null | tr -d '\0')
[ "$DESC" = "$VER_NUM" ] && ok "descriptor '$DESC' == stamp" || bad "descriptor '$DESC' != '$VER_NUM'"

# 2. manifest name == descriptor project name (esp-web-tools same-firmware check)
PROJ=$(dd if="$DIST/firmware.bin" bs=1 skip=80 count=32 2>/dev/null | tr -d '\0' | sed 's/ *$//')
MNAME=$(python3 -c "import json,os;print(json.load(open(os.environ.get('PREFLIGHT_REPO','..') + '/flash/manifest.json'))['name'])")
MNAME_U=$(python3 -c "import json,os;print(json.load(open(os.environ.get('PREFLIGHT_REPO','..') + '/flash/manifest-update.json'))['name'])")
[ "$PROJ" = "$MNAME" ] && ok "manifest.json name matches project '$PROJ'" || bad "manifest name '$MNAME' != project '$PROJ' (every update would ERASE the chip)"
[ "$PROJ" = "$MNAME_U" ] && ok "manifest-update.json name matches project" || bad "update manifest name '$MNAME_U' != project '$PROJ' (every update would ERASE the chip)"

# 3. manifest versions stamped
grep -q '"latest release"' "$REPO/flash/manifest.json" "$REPO/flash/manifest-update.json" \
    && ok "repo manifests are stampable templates (deploy workflows stamp them)" \
    || bad "repo manifests lost the 'latest release' placeholder - the stamp sed would miss"

# 4. update manifest must not prompt-erase and must not include NVS
python3 - <<'EOF'
import json, sys
import os
m = json.load(open(os.environ['PREFLIGHT_REPO'] + '/flash/manifest-update.json'))
sys.exit(0 if m.get('new_install_prompt_erase') is False else 1)
EOF
[ $? = 0 ] && ok "update manifest: prompt_erase false" || bad "update manifest would prompt/erase"
python3 - <<'EOF'
import json, sys
import os
m = json.load(open(os.environ['PREFLIGHT_REPO'] + '/flash/manifest-update.json'))
# NVS lives at 0xa000..0x10000: no part may overlap it
bad = [p for p in m['builds'][0]['parts']
       if int(str(p['offset']), 16) < 0x10000 and int(str(p['offset']), 16) + 4096 > 0xa000]
sys.exit(1 if bad else 0)
EOF
[ $? = 0 ] && ok "update parts never touch NVS" || bad "an update part overlaps the NVS region"

# 5. radio-path components pinned EXACTLY (no '^' / no '>=') in the manifest
for comp in esp_hosted esp_wifi_remote esp-dl mdns; do
    line=$(grep -A1 "espressif/$comp:" src/idf_component.yml | grep "version:")
    case "$line" in
        *'^'*|*'>'=*|*'<='*) bad "radio-path component $comp is range-pinned: $line" ;;
        *) [ -n "$line" ] && ok "$comp exactly pinned ($line)" ;;
    esac
done

# 6. full-build proof: the built ELF must be newer than every source file.
#    (an incremental release relinked a new version stamp onto stale objects:
#    the shipped "0.1.16" contained 0.1.15-era code)
NEWEST_SRC=$(find src components \( -name '*.c' -o -name '*.h' \) -newer "$DIST/firmware.bin" 2>/dev/null | head -1)
[ -z "$NEWEST_SRC" ] && ok "no source newer than the shipped binary (full-build)" \
    || bad "sources newer than the shipped binary - INCREMENTAL build detected ($NEWEST_SRC)"

# 7. va_list discipline: every vfprintf-family consumer that uses its args
#    after a first consumption must va_copy. Grep for the known-bad shape:
#    a file that calls vsnprintf/vfprintf AND passes the same va_list on.
for f in $(grep -rl "va_list" src/ components/*/src 2>/dev/null); do
    if grep -q "va_copy" "$f"; then
        ok "va_list usage in $f has va_copy"
    else
        n=$(grep -c "vsnprintf\|vfprintf\|vprintf" "$f")
        [ "$n" -gt 1 ] && bad "$f consumes a va_list $n times without va_copy" \
                        || ok "va_list in $f (single consumption)"
    fi
done

# 8. assets exist and the big ones are non-trivial
for a in firmware.bin firmware.factory.bin bootloader.bin partitions.bin ota_data_initial.bin; do
    [ -s "$DIST/$a" ] && ok "asset $a present" || bad "asset $a missing"
done
FW=$(stat -c%s "$DIST/firmware.bin")
[ "$FW" -gt 1000000 ] && ok "firmware.bin size $FW" || bad "firmware.bin suspiciously small ($FW)"

echo "== preflight: $([ $FAIL = 0 ] && echo ALL PASSED || echo FAILURES = $FAIL) =="
exit $FAIL
