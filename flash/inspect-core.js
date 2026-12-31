/* JARVIS panel flash layout + parsers, shared by inspect.html (browser) and
 * tools/test_inspect_core.mjs (PC-side test against the released .bin files).
 *
 * Keeping this out of the page is deliberate: the offsets and struct layouts
 * are the whole correctness of a read-only inspector, so they must be testable
 * against bytes we already know, without a panel or a browser.
 *
 * Layout declared by firmware/partitions.csv (16 MB, table at 0x9000):
 *   0x2000   bootloader.bin        esp_bootloader_desc_t at +0x20
 *   0x9000   partitions.bin        32 entries x 32 bytes
 *   0x10000  otadata copy 0        esp_ota_select_entry_t (32 bytes)
 *   0x11000  otadata copy 1
 *   0x20000  ota_0 image header    app descriptor at +32
 *   0x3F0000 ota_1 image header    app descriptor at +32
 *
 * esp_ota_select_entry_t (esp_flash_partitions.h):
 *   u32 ota_seq | u8 seq_label[20] | u32 ota_state | u32 crc
 *   crc = CRC32 over the 4 ota_seq bytes only (bootloader_common_loader.c:
 *   bootloader_common_ota_select_crc)
 *   ota_state is esp_ota_img_states_t: 0 NEW, 1 PENDING_VERIFY, 2 VALID,
 *   3 INVALID, 4 ABORTED, 0xFFFFFFFF UNDEFINED. (Not 0xfffffffe — an earlier
 *   draft of this file invented that value, which would have made the
 *   PENDING_VERIFY note impossible to ever fire.)
 *
 * esp_bootloader_desc_t (esp_bootloader_desc.h), magic byte 80:
 *   u8 magic | u8 reserved[2] | u8 secure_version | u32 version
 *   | char idf_ver[32] | char date_time[24] | u8 reserved2[16]
 *
 * esp_image_header_t (24 bytes on disk; esptool reads it as "<BBBBI" then
 * "<BBBBHBHHBBBBB", and IDF's struct matches it byte for byte — esp_chip_id_t
 * is 2 bytes and the two 4-bit fields share byte 3):
 *   u8 magic@0 | u8 segment_count@1 | u8 spi_mode@2 | u8 spi_size:4|spi_speed:4@3
 *   | u32 entry_addr@4 | u8 wp_pin@8 | u8 spi_pin_drv[3]@9 | u16 chip_id@12
 *   | u8 min_chip_rev@14 | u16 min_chip_rev_full@15 | u16 max_chip_rev_full@17
 *   | u8 reserved[4]@19 | u8 hash_appended@23
 * (byte 3 for every image this project ships is 0x4f = size nibble 4 (16 MB)
 * in the HIGH nibble, frequency nibble 0xf (80 MHz) in the LOW one;
 * chip_id 0x0012 is ESP32-P4)
 *
 * esp_partition_info_t (esp_flash_partitions.h) — magic 0x50AA, 32 bytes:
 *   u16 magic@0 | u8 type@2 | u8 subtype@3 | u32 pos.offset@4 | u32 pos.size@8
 *   | u8 label[16]@12 | u32 flags@28
 * The table ends at the entry with magic 0xEBEB (ESP_PARTITION_MAGIC_MD5).
 *
 * esp_app_desc_t (esp_app_format/include/esp_app_desc.h), magic word
 * 0xABCD5432, 256 bytes. Field offsets are taken from IDF 5.5.5's own struct
 * (and match esptool's APP_DESC_STRUCT_FMT "<II8s32s32s16s16s32s32sHHB3s72s"),
 * NOT from the older documentation, which omits reserv1's second word and is 4
 * bytes short from app_elf_sha256 onward:
 *   u32 magic@0 | u32 secure_version@4 | u8 reserv1[8]@8 | char version[32]@16
 *   | char project_name[32]@48 | char time[16]@80 | char date[16]@96
 *   | char idf_ver[32]@112 | u8 app_elf_sha256[32]@144 | u16 min_efuse@176
 *   | u16 max_efuse@178 | u8 mmu_page_size@180 | u8 reserv3[3]@181
 *   | u32 reserv2[18]@184
 *   It sits sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t)
 *   = 24 + 8 = 32 bytes into the partition (esp_ota_ops.c:
 *   esp_ota_get_partition_description) — the same reader the firmware uses.
 */

export const LAYOUT = {
  bootloaderDesc: 0x2020,
  partitionTable: 0x9000,
  otadata: [0x10000, 0x11000],
  slots: [
    { label: "ota_0", base: 0x20000 },
    { label: "ota_1", base: 0x3f0000 },
  ],
};

export const APP_DESC_OFF = 32;
export const APP_DESC_SIZE = 256;
export const APP_DESC_MAGIC = 0xabcd5432;
export const BL_DESC_MAGIC = 80;
export const IMG_MAGIC = 0xe9;
// ESP_PARTITION_MAGIC is 0x50AA, which on little-endian flash reads as the
// byte pair "aa 50". Comparing against 0xaa50 instead makes the very first
// entry look invalid and the whole table parse as empty.
export const PART_MAGIC = 0x50aa;
export const PART_MAGIC_MD5 = 0xebeb;
export const OTADATA_STATES = {
  0x00000000: "NEW",
  0x00000001: "PENDING_VERIFY",
  0x00000002: "VALID",
  0x00000003: "INVALID",
  0x00000004: "ABORTED",
  0xffffffff: "UNDEFINED",
};
export const PART_TYPES = { 0: "app", 1: "data", 2: "bootloader", 3: "partition_table" };
// esp_flash_partitions.h / esp_partition.h subtype names.
export const APP_SUBTYPES = { 0: "factory", 0x20: "test" };
export const DATA_SUBTYPES = {
  0: "ota", 1: "phy", 2: "nvs", 3: "coredump", 4: "nvs_keys", 5: "efuse_em",
  6: "undefined", 0x80: "esphttpd", 0x81: "fat", 0x82: "spiffs", 0x83: "littlefs",
};

export const subtypeName = (type, subtype) => {
  if (type === 0) {
    if (subtype >= 0x10 && subtype < 0x20) return `ota_${subtype - 0x10}`;
    return APP_SUBTYPES[subtype] ?? `sub ${subtype}`;
  }
  return DATA_SUBTYPES[subtype] ?? `sub ${subtype}`;
};

export const u32 = (b, o) => (b[o] | b[o + 1] << 8 | b[o + 2] << 16 | b[o + 3] << 24) >>> 0;
export const u16 = (b, o) => b[o] | b[o + 1] << 8;
export const hex = (n, w = 4) => "0x" + n.toString(16).padStart(w, "0");
export const cstr = (b, o, n) => {
  let end = o;
  while (end < o + n && b[end] !== 0) end++;
  return new TextDecoder("utf-8", { fatal: false }).decode(b.slice(o, end));
};

export const crc32 = (() => {
  const table = new Uint32Array(256);
  for (let i = 0; i < 256; i++) {
    let c = i;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    table[i] = c >>> 0;
  }
  return (bytes, crc = 0xffffffff) => {
    for (const byte of bytes) crc = table[(crc ^ byte) & 0xff] ^ (crc >>> 8);
    return (crc ^ 0xffffffff) >>> 0;
  };
})();

export const hexdump = (bytes, base) => {
  const lines = [];
  for (let off = 0; off < bytes.length; off += 16) {
    const slice = bytes.slice(off, off + 16);
    const hexPart = [...slice].map((b) => b.toString(16).padStart(2, "0")).join(" ");
    const text = [...slice].map((b) => (b >= 32 && b < 127 ? String.fromCharCode(b) : ".")).join("");
    lines.push(`${hex(base + off, 6)}  ${hexPart.padEnd(47)}  |${text}|`);
  }
  return lines.join("\n");
};

export function parseBootloaderDesc(bytes) {
  const magic = bytes[0];
  return {
    ok: magic === BL_DESC_MAGIC,
    magic,
    secureVersion: bytes[3],
    version: u32(bytes, 4),
    idf: cstr(bytes, 8, 32),
    built: cstr(bytes, 40, 24),
  };
}

export function parsePartitions(bytes) {
  const parts = [];
  for (let i = 0; i < 32; i++) {
    const o = i * 32;
    const magic = u16(bytes, o);
    // A real table ends with an entry whose magic is 0xEBEB (the MD5 sum of the
    // entries before it); anything else that is not 0x50AA means the table ends.
    if (magic === PART_MAGIC_MD5) break;
    if (magic !== PART_MAGIC) break;
    const type = bytes[o + 2];
    const subtype = bytes[o + 3];
    // esp_partition_info_t: pos.offset is at +4 and pos.size at +8 (verified
    // against the released partitions.bin: …aa50 01 02 | 00a00000 | 00600000 |
    // "nvs"…). Reading them at +6/+10 shifts every entry by two bytes and
    // silently yields nonsense offsets.
    const offset = u32(bytes, o + 4);
    const size = u32(bytes, o + 8);
    parts.push({
      label: cstr(bytes, o + 12, 16),
      type: PART_TYPES[type] ?? `type ${type}`,
      subtype: subtypeName(type, subtype),
      offset,
      size,
      end: offset + size,
      flags: u32(bytes, o + 28),
    });
  }
  return parts;
}

export function parseOtadata(bytes, addr) {
  const seq = u32(bytes, 0);
  const state = u32(bytes, 24);
  const storedCrc = u32(bytes, 28);
  const calcCrc = crc32(bytes.slice(0, 4));
  return {
    addr,
    seq,
    label: cstr(bytes, 4, 20),
    state,
    stateName: OTADATA_STATES[state] ?? `0x${state.toString(16)}`,
    crcOk: storedCrc === calcCrc,
    storedCrc,
    calcCrc,
    empty: bytes.slice(0, 32).every((b) => b === 0xff),
  };
}

/* Image header, 24 bytes on disk. esptool reads it as common "<BBBBI" then
 * extended "<BBBBHBHHBBBBB"; IDF's esp_image_header_t declares the same
 * layout (esp_chip_id_t is 2 bytes, and the bitfields make byte 3 one byte,
 * not two) — so chip_id is a u16 at +12 and the appended-hash flag is the LAST
 * byte at +23. Reading entry at +6 or the flag at +22 shifts everything by one
 * and makes a good image look corrupt. */
export function parseImageHeader(bytes) {
  const spiSizeFreq = bytes[3];
  return {
    magic: bytes[0],
    ok: bytes[0] === IMG_MAGIC,
    segmentCount: bytes[1],
    flashMode: bytes[2],
    // Byte 3 packs chip size in the HIGH nibble and frequency in the LOW one:
    // every image this project ships reads 0x4f = size 4 (16 MB) / freq 0xf
    // (80 MHz), which is what esptool prints as "16MB / 80m".
    flashSize: spiSizeFreq >> 4,
    flashFreq: spiSizeFreq & 0x0f,
    entry: u32(bytes, 4),
    wpPin: bytes[8],
    // bytes 9-11 hold three pairs of SPI pin drive strengths (clk|q, d|cs, hd|wp)
    pinDrv: [bytes[9], bytes[10], bytes[11]],
    chipId: u16(bytes, 12),
    minChipRev: bytes[14],
    minChipRevFull: u16(bytes, 15) / 100,
    maxChipRevFull: u16(bytes, 17) / 100,
    hashAppended: bytes[23],
  };
}

export function parseAppDesc(bytes) {
  const magic = u32(bytes, 0);
  return {
    ok: magic === APP_DESC_MAGIC,
    magic,
    secureVersion: u32(bytes, 4),
    version: cstr(bytes, 16, 32),
    project: cstr(bytes, 48, 32),
    time: cstr(bytes, 80, 16),
    date: cstr(bytes, 96, 16),
    idf: cstr(bytes, 112, 32),
    elfSha256: [...bytes.slice(144, 176)].map((b) => b.toString(16).padStart(2, "0")).join(""),
    minEfuse: u16(bytes, 176) / 100,
    maxEfuse: u16(bytes, 178) / 100,
    mmuPage: 1 << bytes[180],
  };
}

/* IDF's own selection rule, copied from bootloader_common_loader.c:
 *   invalid = ota_seq == 0xFFFFFFFF || state == INVALID(3) || state == ABORTED(4)
 *   valid   = !invalid && stored crc == CRC32(ota_seq bytes)
 *   active  = the valid copy with the higher ota_seq (select_otadata, max=true)
 * Note that NEW(0) and PENDING_VERIFY(1) ARE selectable: a PENDING_VERIFY copy
 * is what the bootloader boots once before it turns it into ABORTED on the
 * following boot (bootloader_utility.c), which is the rollback this panel keeps
 * landing in. */
export const otadataIsValid = (c) =>
  c.crcOk && c.seq !== 0xffffffff && c.state !== 3 && c.state !== 4;

export function activeOtadata(otadata) {
  const valid = otadata.filter(otadataIsValid);
  if (valid.length) return valid.reduce((a, b) => (b.seq > a.seq ? b : a));
  return null;
}

/* bootloader_utility.c: ota_slot = (ota_seq - 1) % app_count, where the app
 * slots are the app partitions in table order. This is how the selector maps to
 * a slot, so the inspector can say which slot the bootloader will actually boot. */
export function bootSlotForActive(otadata, slots) {
  const active = activeOtadata(otadata);
  if (!active || !slots.length) return null;
  if (active.seq === 0) return slots[0];
  return slots[(active.seq - 1) % slots.length] ?? null;
}

export function buildVerdict(state) {
  const notes = [];
  const { bootloader, partitions, otadata, slots } = state;

  if (!bootloader.desc.ok) {
    notes.push({
      level: "bad",
      text: `No bootloader descriptor at ${hex(LAYOUT.bootloaderDesc)} (magic is ` +
            `${bootloader.desc.magic}, expected 80). The bootloader in flash is not ` +
            `one this project built, or the region is damaged.`,
    });
  } else {
    notes.push({
      level: "ok",
      text: `Bootloader in flash: IDF ${bootloader.desc.idf}, built ` +
            `${bootloader.desc.built}. OTA can never replace this part of the boot ` +
            `chain — only a browser/cable flash can.`,
    });
  }

  if (partitions.entries.length === 0) {
    notes.push({ level: "bad", text: `Partition table at ${hex(LAYOUT.partitionTable)} is not valid.` });
  } else {
    const apps = partitions.entries.filter((p) => p.type === "app");
    notes.push({
      level: "ok",
      text: `Partition table: ${partitions.entries.length} entries, ` +
            `${apps.length} app slot(s) (${apps.map((p) => p.label).join(", ")}).`,
    });
    for (const slot of slots) {
      const part = partitions.entries.find((p) => p.label === slot.label);
      if (!part) {
        notes.push({ level: "bad", text: `${slot.label} is missing from the partition table.` });
        continue;
      }
      if (part.offset !== slot.base) {
        notes.push({
          level: "bad",
          text: `${slot.label} is at ${hex(part.offset)} in flash but this page read ` +
                `${hex(slot.base)} — the flashed layout differs from firmware/partitions.csv.`,
        });
      }
    }
  }

  const [copy0, copy1] = otadata;
  if (!copy0.crcOk && !copy1.crcOk) {
    notes.push({ level: "bad", text: "Both otadata copies have a bad CRC — the boot selector is corrupt." });
  } else {
    notes.push({
      level: "ok",
      text: `otadata: copy0 seq=${copy0.seq} state=${copy0.stateName}, ` +
            `copy1 seq=${copy1.seq} state=${copy1.stateName}.`,
    });
  }

  const active = activeOtadata(otadata);
  if (active) {
    const slot = bootSlotForActive(otadata, slots);
    notes.push({
      level: active.state === 1 ? "warn" : "ok",
      text: `Boot selector: copy at ${hex(active.addr, 6)} wins with ota_seq ${active.seq} ` +
            `state ${active.stateName}, so the bootloader boots ${slot ? slot.label : "an OTA slot"}` +
            (slot && slot.desc.ok ? ` ("${slot.desc.version}").` : ".") +
            (active.state === 1
              ? " PENDING_VERIFY means an update was written and NOT yet confirmed: the " +
                "bootloader boots that image once, marks it ABORTED on the next boot, and " +
                "rolls back unless the app calls esp_ota_mark_app_valid_cancel_rollback()."
              : ""),
    });
  } else if (copy0.empty && copy1.empty) {
    notes.push({
      level: "ok",
      text: "Both otadata copies are blank (all 0xFF): nothing has been selected, so the " +
            "bootloader falls back to the factory/first app slot. This is what a fresh flash looks like.",
    });
  }

  // A PENDING_VERIFY copy is the fingerprint of an update that was written and
  // never confirmed — exactly the state this panel keeps landing in.
  const pending = otadata.find((c) => c.crcOk && c.state === 1);
  if (pending) {
    notes.push({
      level: "warn",
      text: `otadata copy at ${hex(pending.addr, 6)} is at ota_seq ${pending.seq} ` +
            `PENDING_VERIFY: an update was written and never confirmed. IDF's bootloader ` +
            `boots a PENDING_VERIFY image once and rolls back on the following reboot ` +
            `unless the app calls esp_ota_mark_app_valid_cancel_rollback().`,
    });
  }
  const aborted = otadata.find((c) => c.crcOk && c.state === 4);
  if (aborted) {
    notes.push({
      level: "bad",
      text: `otadata copy at ${hex(aborted.addr, 6)} is ABORTED at ota_seq ${aborted.seq}: ` +
            `a PENDING_VERIFY image already failed to confirm itself once, so the bootloader ` +
            `refuses to boot that slot again.`,
    });
  }

  for (const slot of slots) {
    if (!slot.image.ok) {
      notes.push({
        level: "warn",
        text: `${slot.label} has no image header at ${hex(slot.base)} ` +
              `(magic ${hex(slot.image.magic, 2)}, expected 0xe9): the slot is empty.`,
      });
      continue;
    }
    if (!slot.desc.ok) {
      notes.push({
        level: "bad",
        text: `${slot.label} has an image but no app descriptor at ${hex(slot.base + APP_DESC_OFF)} ` +
              `(magic ${hex(slot.desc.magic, 8)}): the slot holds something that is not a ` +
              `firmware app, so the bootloader would reject it and fall back to the other slot.`,
      });
      continue;
    }
    notes.push({
      level: "ok",
      text: `${slot.label} holds "${slot.desc.version}" (project ${slot.desc.project}, ` +
            `IDF ${slot.desc.idf}, built ${slot.desc.date} ${slot.desc.time}, ` +
            `MMU ${slot.desc.mmuPage / 1024} KB).`,
    });
  }

  const filled = slots.filter((s) => s.desc.ok);
  if (filled.length === 2) {
    const [a, b] = filled;
    if (a.desc.version === b.desc.version) {
      notes.push({
        level: "warn",
        text: `Both slots hold the same version (${a.desc.version}). After an OTA that wrote ` +
              `the idle slot, this means the panel rolled back to the old slot — the written ` +
              `image was overwritten, or the OTA never wrote it.`,
      });
    } else {
      notes.push({
        level: "ok",
        text: `Slots differ (${a.label}=${a.desc.version}, ${b.label}=${b.desc.version}), so the ` +
              `written image is still sitting in the idle slot.`,
      });
    }
  }

  if (bootloader.desc.ok && filled.length) {
    const appIdfs = [...new Set(filled.map((s) => s.desc.idf))];
    if (appIdfs.some((idf) => idf !== bootloader.desc.idf)) {
      notes.push({
        level: "warn",
        text: `Bootloader was built with IDF ${bootloader.desc.idf} but the app(s) with ` +
              `${appIdfs.join(", ")}. A bootloader older than the app is exactly what a stale ` +
              `flash leaves behind, and OTA cannot fix it: run the "UPDATE" button on ` +
              `index.html once to re-anchor bootloader + partitions + otadata.`,
      });
    }
  }

  return notes;
}
