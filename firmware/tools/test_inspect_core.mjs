#!/usr/bin/env node
/* PC-side test for flash/inspect-core.js — the offsets and struct layouts the
 * read-only inspector (flash/inspect.html) depends on.
 *
 * Why this exists: an inspector that reads the wrong offset reports a healthy
 * panel as corrupt (or the reverse), and that is exactly the class of mistake
 * this project has already paid for twice (the first 0.1.25 read the app
 * descriptor at +0x20 instead of +32; the first draft of inspect-core.js used a
 * partition magic of 0xAA50 and an invented otadata state of 0xfffffffe, which
 * would have made every table parse empty and every PENDING_VERIFY note
 * unreachable). Every layout claim here is pinned to IDF 5.5.5's own headers or
 * to the exact bytes the Pages mirror serves.
 *
 * Run:  node firmware/tools/test_inspect_core.mjs
 */

import path from "node:path";
import { fileURLToPath } from "node:url";
import {
  LAYOUT, APP_DESC_OFF, APP_DESC_SIZE, APP_DESC_MAGIC, PART_MAGIC, BL_DESC_MAGIC,
  OTADATA_STATES, hex, crc32,
  parseBootloaderDesc, parsePartitions, parseOtadata,
  parseImageHeader, parseAppDesc, activeOtadata, bootSlotForActive, buildVerdict,
} from "../../flash/inspect-core.js";

const PAGES = "https://alexxbody.github.io/jarvis-assistant/";
const cb = Math.random().toString(36).slice(2);

let failures = 0;
const check = (name, ok, detail = "") => {
  console.log(`  ${ok ? "PASS" : "FAIL"}  ${name}${detail ? `  ${detail}` : ""}`);
  if (!ok) failures++;
};

async function fetchPages(name) {
  const r = await fetch(`${PAGES}${name}?cb=${cb}`, { redirect: "follow" });
  if (!r.ok) throw new Error(`${name}: HTTP ${r.status}`);
  return new Uint8Array(await r.arrayBuffer());
}

/* ------------------------------------------------- synthetic panel-state data */

/* esp_ota_select_entry_t: u32 ota_seq | u8 seq_label[20] | u32 ota_state | u32 crc */
function otadataEntry({ seq, state = 0xffffffff, label = "", badCrc = false }) {
  const e = new Uint8Array(32).fill(0xff);
  const view = new DataView(e.buffer);
  view.setUint32(0, seq, true);
  new TextEncoder().encode(label).forEach((b, i) => { if (i < 20) e[4 + i] = b; });
  view.setUint32(24, state, true);
  view.setUint32(28, badCrc ? (crc32(e.slice(0, 4)) ^ 0xa5a5a5a5) >>> 0 : crc32(e.slice(0, 4)), true);
  return e;
}

/* esp_app_desc_t, 256 bytes, magic 0xABCD5432 (esp_app_desc.h) */
function appDescBytes({ version = "0.0.0", project = "firmware", idf = "5.5.5", mmuLog2 = 16 }) {
  const d = new Uint8Array(APP_DESC_SIZE);
  const view = new DataView(d.buffer);
  view.setUint32(0, APP_DESC_MAGIC, true);
  new TextEncoder().encode(version).forEach((b, i) => { if (i < 32) d[16 + i] = b; });
  new TextEncoder().encode(project).forEach((b, i) => { if (i < 32) d[48 + i] = b; });
  new TextEncoder().encode("00:00:00").forEach((b, i) => { d[80 + i] = b; });
  new TextEncoder().encode("Jan 01 2026").forEach((b, i) => { d[96 + i] = b; });
  new TextEncoder().encode(idf).forEach((b, i) => { if (i < 32) d[112 + i] = b; });
  d[180] = mmuLog2;
  return d;
}

/* esp_partition_info_t entry: magic@0 type@2 subtype@3 offset@4 size@8 label@12 flags@28 */
function partitionEntry({ label, type, subtype, offset, size, flags = 0 }) {
  const e = new Uint8Array(32);
  e[0] = PART_MAGIC & 0xff;
  e[1] = PART_MAGIC >> 8;
  e[2] = type;
  e[3] = subtype;
  for (const [at, value] of [[4, offset], [8, size], [28, flags]]) {
    e[at] = value & 0xff;
    e[at + 1] = (value >> 8) & 0xff;
    e[at + 2] = (value >> 16) & 0xff;
    e[at + 3] = (value >> 24) & 0xff;
  }
  new TextEncoder().encode(label).forEach((b, i) => { if (i < 16) e[12 + i] = b; });
  return e;
}

function slot(label, imageOk, desc) {
  const base = LAYOUT.slots.find((s) => s.label === label)?.base ?? 0x20000;
  return {
    label,
    base,
    image: imageOk
      ? { ok: true, magic: 0xe9, segmentCount: 8, flashMode: 2, flashSize: 4, flashFreq: 0xf,
          entry: 0x4ff00000, chipId: 18, wpPin: 0xee, hashAppended: 1 }
      : { ok: false, magic: 0xff, segmentCount: 0, entry: 0, chipId: 0, wpPin: 0, hashAppended: 0 },
    desc: desc ? parseAppDesc(desc)
               : { ok: false, magic: 0, version: "", project: "", idf: "", date: "", time: "", mmuPage: 0 },
  };
}

function state({ bootloader, partitions, otadata, slots }) {
  return { bootloader: { desc: bootloader }, partitions: { entries: partitions }, otadata, slots };
}

const bootloaderDescBytes = (idf, built) => {
  const d = new Uint8Array(80);
  d[0] = BL_DESC_MAGIC;
  new TextEncoder().encode(idf).forEach((b, i) => { d[8 + i] = b; });
  new TextEncoder().encode(built).forEach((b, i) => { d[40 + i] = b; });
  return d;
};

async function main() {
  console.log("");
  console.log("=".repeat(78));
  console.log("A. Layout constants against IDF 5.5.5's own structures");
  console.log("=".repeat(78));
  check("app descriptor sits at image header (24) + segment header (8) = 32", APP_DESC_OFF === 32);
  check("app descriptor is 256 bytes (IDF's static assert on esp_app_desc_t)", APP_DESC_SIZE === 256);
  check("app descriptor magic is 0xABCD5432", APP_DESC_MAGIC === 0xabcd5432);
  check("otadata copies are one erase-size apart (4096)", LAYOUT.otadata[1] - LAYOUT.otadata[0] === 4096);
  check("bootloader descriptor is bootloader.bin(0x2000) + 0x20", LAYOUT.bootloaderDesc === 0x2020);
  // ESP_PARTITION_MAGIC is 0x50AA; little-endian that is the byte pair "aa 50".
  check("partition magic is 0x50AA as esp_flash_partitions.h defines it", PART_MAGIC === 0x50aa);
  // esp_ota_img_states_t, verbatim.
  check("otadata state names match esp_ota_img_states_t",
        OTADATA_STATES[0] === "NEW" && OTADATA_STATES[1] === "PENDING_VERIFY" &&
        OTADATA_STATES[2] === "VALID" && OTADATA_STATES[3] === "INVALID" &&
        OTADATA_STATES[4] === "ABORTED" && OTADATA_STATES[0xffffffff] === "UNDEFINED");
  // The header on disk puts entry_addr at +4 (esptool's common header is
  // "<BBBBI"); trusting IDF's bitfield struct yields 0x00ee4ff2 for this image.
  check("image header entry is read at +4",
        parseImageHeader(new Uint8Array([0xe9, 8, 2, 0x4f, 0xf6, 0x1b, 0xf2, 0x4f, 0xee])).entry === 0x4ff21bf6);
  check("image header flash size is the high nibble, frequency the low nibble",
        (() => {
          const h = parseImageHeader(new Uint8Array([0xe9, 8, 2, 0x4f]));
          return h.flashSize === 4 && h.flashFreq === 0x0f;
        })());
  // One synthetic header with every field set to a distinct value, so a single
  // off-by-one anywhere in parseImageHeader shows up here.
  check("every image-header field offset matches esptool's \"<BBBBI\" + \"<BBBBHBHHBBBBB\"",
        (() => {
          const h = new Uint8Array([
            0xe9, 8, 2, 0x4f, // magic, segments, spi mode, size|freq
            0xf6, 0x1b, 0xf2, 0x4f, // entry @4
            0xee, // wp_pin @8
            0x12, 0x34, 0x56, // spi_pin_drv @9..11
            0x12, 0x00, // chip_id (u16) @12 = ESP32-P4
            0x03, // min_chip_rev @14
            0x02, 0x01, // min_chip_rev_full (u16) @15 = 0x0102 = 2.58
            0xff, 0xff, // max_chip_rev_full (u16) @17 = 0xffff = 655.35
            0x00, 0x00, 0x00, 0x00, // reserved @19..22
            0x01, // hash_appended @23
          ]);
          const p = parseImageHeader(h);
          return p.entry === 0x4ff21bf6 && p.wpPin === 0xee &&
                 p.chipId === 0x12 && p.minChipRev === 3 &&
                 p.minChipRevFull === 2.58 && p.maxChipRevFull === 655.35 &&
                 p.hashAppended === 1 && p.flashSize === 4 && p.flashFreq === 0x0f;
        })());
  check("partition entry: offset at +4, size at +8, label at +12, ota subtypes decoded",
        (() => {
          const p = parsePartitions(partitionEntry({
            label: "ota_0", type: 0, subtype: 0x10, offset: 0x20000, size: 0x3d0000,
          }))[0];
          return p && p.offset === 0x20000 && p.size === 0x3d0000 &&
                 p.label === "ota_0" && p.type === "app" && p.subtype === "ota_0";
        })());
  check("partition table parsing stops at the 0xEBEB MD5 terminator entry",
        (() => {
          const bytes = new Uint8Array(64);
          partitionEntry({ label: "nvs", type: 1, subtype: 2, offset: 0xa000, size: 0x6000 })
            .forEach((b, i) => bytes[i] = b);
          bytes[32] = 0xeb; bytes[33] = 0xeb;
          const parts = parsePartitions(bytes);
          return parts.length === 1 && parts[0].label === "nvs";
        })());

  console.log("");
  console.log("=".repeat(78));
  console.log("B. Parsers against the bytes the Pages mirror actually serves");
  console.log("=".repeat(78));

  const version = (await (await fetch(`${PAGES}fw-version.txt?cb=${cb}`)).text()).trim();
  console.log(`  Pages fw-version.txt -> ${version}`);

  const bl = await fetchPages("bootloader.bin");
  const blDesc = parseBootloaderDesc(bl.slice(0x20, 0x20 + 80));
  console.log(`  bootloader desc: ok=${blDesc.ok} idf=${blDesc.idf} built=${blDesc.built} version=${blDesc.version}`);
  check("bootloader descriptor parses with magic 80", blDesc.ok);
  check("bootloader descriptor names an IDF version", /^5\./.test(blDesc.idf), `(${blDesc.idf})`);

  const parts = parsePartitions((await fetchPages("partitions.bin")).slice(0, 3072));
  console.log(`  partitions: ${parts.map((p) => `${p.label}(${p.type}/${p.subtype})@${hex(p.offset, 6)}+${hex(p.size, 6)}`).join(" ")}`);
  check("partition table has the expected labels",
        ["nvs", "otadata", "phy_init", "ota_0", "ota_1", "assets"].every((l) => parts.some((p) => p.label === l)));
  check("the MD5 terminator entry is not parsed as a partition", parts.length === 6, `(${parts.length} entries)`);
  const subtypeOf = (label) => parts.find((p) => p.label === label)?.subtype;
  check("subtype names decode as IDF's enums (nvs / ota_0 / ota_1)",
        subtypeOf("nvs") === "nvs" && subtypeOf("ota_0") === "ota_0" && subtypeOf("ota_1") === "ota_1",
        `(nvs=${subtypeOf("nvs")} ota_0=${subtypeOf("ota_0")} ota_1=${subtypeOf("ota_1")})`);
  for (const slot of LAYOUT.slots) {
    const p = parts.find((x) => x.label === slot.label);
    check(`${slot.label} in the flashed table matches the offset this page reads`,
          p && p.offset === slot.base, p ? `(${hex(p.offset, 6)})` : "(missing)");
  }
  const otaPart = parts.find((p) => p.label === "otadata");
  check("otadata partition covers both copies this page reads",
        otaPart && otaPart.offset === LAYOUT.otadata[0] &&
        otaPart.offset + otaPart.size > LAYOUT.otadata[1]);
  const assets = parts.find((p) => p.label === "assets");
  check("assets partition starts where partitions.csv puts it (0x7c0000)",
        assets && assets.offset === 0x7c0000, assets ? `(${hex(assets.offset, 6)})` : "(missing)");

  const otaInitial = await fetchPages("ota_data_initial.bin");
  const copies = LAYOUT.otadata.map((addr, i) =>
    parseOtadata(otaInitial.slice(i * 4096, i * 4096 + 32), addr));
  for (const c of copies) {
    console.log(`  ota_data_initial copy@${hex(c.addr, 6)}: seq=${c.seq} state=${c.stateName} ` +
                `crc=${c.crcOk ? "ok" : "BAD"} blank=${c.empty}`);
  }
  check("a fresh otadata blob parses as two blank, CRC-valid UNDEFINED copies",
        copies.every((c) => c.crcOk && c.empty && c.state === 0xffffffff && c.stateName === "UNDEFINED"));
  check("a blank otadata is not selectable (bootloader_common_ota_select_invalid: seq == UINT32_MAX)",
        activeOtadata(copies) === null);

  const fw = await fetchPages("firmware.bin");
  const fwImage = parseImageHeader(fw.slice(0, 32));
  const fwDesc = parseAppDesc(fw.slice(APP_DESC_OFF, APP_DESC_OFF + APP_DESC_SIZE));
  console.log(`  firmware.bin: image ok=${fwImage.ok} segments=${fwImage.segmentCount} ` +
              `entry=${hex(fwImage.entry, 8)} chip=${fwImage.chipId}`);
  console.log(`  app desc: ok=${fwDesc.ok} version=${fwDesc.version} project=${fwDesc.project} ` +
              `idf=${fwDesc.idf} built=${fwDesc.date} ${fwDesc.time} mmu=${fwDesc.mmuPage / 1024} KB ` +
              `efuse=${fwDesc.minEfuse}-${fwDesc.maxEfuse}`);
  check("firmware.bin starts with an image header (0xe9)", fwImage.ok);
  check("image header entry is a real code address, not the 0xEE wp pin byte",
        fwImage.entry > 0x40000000 && fwImage.entry !== 0xee, `(${hex(fwImage.entry, 8)})`);
  check("image header chip id is ESP32-P4 (0x0012)", fwImage.chipId === 0x12, `(${hex(fwImage.chipId, 4)})`);
  check("image header revision window is the permissive 0.0 – 655.35",
        fwImage.minChipRevFull === 0 && fwImage.maxChipRevFull === 655.35,
        `(${fwImage.minChipRevFull} – ${fwImage.maxChipRevFull})`);
  check("image header declares 16 MB flash at 80 MHz",
        fwImage.flashSize === 4 && fwImage.flashFreq === 0x0f,
        `(size nibble ${fwImage.flashSize}, freq nibble ${fwImage.flashFreq})`);
  check("image header wp pin is 0xEE (disabled), as the bootloader writes it", fwImage.wpPin === 0xee);
  check("image header declares an appended SHA-256", fwImage.hashAppended === 1);
  check("app descriptor at +32 parses", fwDesc.ok);
  check("app descriptor version == the version Pages advertises",
        fwDesc.version === version.replace(/^v/, ""), `(${fwDesc.version} vs ${version})`);
  check("app descriptor project is 'firmware'", fwDesc.project === "firmware");
  check("app descriptor MMU page is 64 KB", fwDesc.mmuPage === 65536, `(${fwDesc.mmuPage} bytes)`);
  check("app descriptor carries a non-empty ELF sha256", /^[0-9a-f]{64}$/.test(fwDesc.elfSha256));

  const factory = await fetchPages("firmware.factory.bin");
  const factoryDesc = parseAppDesc(factory.slice(0x20000 + APP_DESC_OFF,
                                                 0x20000 + APP_DESC_OFF + APP_DESC_SIZE));
  check("the same descriptor is found at ota_0 (0x20000+32) inside the factory image",
        factoryDesc.ok && factoryDesc.version === fwDesc.version, `(${factoryDesc.version})`);
  const factoryBl = parseBootloaderDesc(factory.slice(0x2020, 0x2020 + 80));
  check("the factory image's bootloader descriptor matches bootloader.bin",
        factoryBl.ok && factoryBl.built === blDesc.built);

  console.log("");
  console.log("=".repeat(78));
  console.log("C. Verdict logic against panel states a real panel can be in");
  console.log("=".repeat(78));

  const goodPartitions = [
    { label: "nvs", type: "data", subtype: "nvs", offset: 0xa000, size: 0x6000 },
    { label: "otadata", type: "data", subtype: "ota", offset: 0x10000, size: 0x2000 },
    { label: "ota_0", type: "app", subtype: "ota_0", offset: 0x20000, size: 0x3d0000 },
    { label: "ota_1", type: "app", subtype: "ota_1", offset: 0x3f0000, size: 0x3d0000 },
  ];
  const blOk = parseBootloaderDesc(bootloaderDescBytes("5.5.5", "Dec 31 2026 20:19:51"));

  // 1. Fresh cable flash: blank otadata, only ota_0 written.
  const fresh = state({
    bootloader: blOk,
    partitions: goodPartitions,
    otadata: [
      parseOtadata(otadataEntry({ seq: 0xffffffff }), LAYOUT.otadata[0]),
      parseOtadata(otadataEntry({ seq: 0xffffffff }), LAYOUT.otadata[1]),
    ],
    slots: [slot("ota_0", true, appDescBytes({ version: "0.1.25" })), slot("ota_1", false, null)],
  });
  const freshNotes = buildVerdict(fresh);
  console.log("  fresh flash verdict:");
  freshNotes.forEach((n) => console.log(`    [${n.level}] ${n.text}`));
  check("fresh flash: no bad notes", !freshNotes.some((n) => n.level === "bad"));
  check("fresh flash: empty idle slot is reported as empty, not as corruption",
        freshNotes.some((n) => /no image header/.test(n.text)) &&
        !freshNotes.some((n) => /not a firmware app/.test(n.text)));
  check("fresh flash: blank selector is explained as a fresh flash",
        freshNotes.some((n) => /Both otadata copies are blank/.test(n.text)));

  // 2. The state this panel is actually stuck in: OTA wrote ota_1, reboot put
  //    the panel back on ota_0 -> both slots hold the same version.
  const rolledBack = state({
    bootloader: blOk,
    partitions: goodPartitions,
    otadata: [
      parseOtadata(otadataEntry({ seq: 1, state: 2, label: "0.1.17" }), LAYOUT.otadata[0]),
      parseOtadata(otadataEntry({ seq: 1, state: 2, label: "0.1.17" }), LAYOUT.otadata[1]),
    ],
    slots: [slot("ota_0", true, appDescBytes({ version: "0.1.17" })),
            slot("ota_1", true, appDescBytes({ version: "0.1.17" }))],
  });
  const rolledNotes = buildVerdict(rolledBack);
  console.log("  rolled-back verdict:");
  rolledNotes.forEach((n) => console.log(`    [${n.level}] ${n.text}`));
  check("same version in both slots is called out",
        rolledNotes.some((n) => /Both slots hold the same version/.test(n.text)));
  check("seq 1 selects ota_0 (bootloader_utility.c: slot = (seq - 1) % app_count)",
        bootSlotForActive(rolledBack.otadata, LAYOUT.slots)?.label === "ota_0");

  // 3. OTA written but never confirmed: ota_1 holds the new image, copy0 is
  //    PENDING_VERIFY at the higher seq. This is a healthy-but-unconfirmed update.
  const pending = state({
    bootloader: blOk,
    partitions: goodPartitions,
    otadata: [
      parseOtadata(otadataEntry({ seq: 2, state: 1, label: "0.1.25" }), LAYOUT.otadata[0]),
      parseOtadata(otadataEntry({ seq: 1, state: 2, label: "0.1.17" }), LAYOUT.otadata[1]),
    ],
    slots: [slot("ota_0", true, appDescBytes({ version: "0.1.17" })),
            slot("ota_1", true, appDescBytes({ version: "0.1.25" }))],
  });
  const pendingNotes = buildVerdict(pending);
  console.log("  pending-verify verdict:");
  pendingNotes.forEach((n) => console.log(`    [${n.level}] ${n.text}`));
  const active = activeOtadata(pending.otadata);
  check("PENDING_VERIFY is selectable and the higher seq wins",
        active && active.seq === 2 && active.state === 1,
        active ? `(seq ${active.seq} state ${active.stateName})` : "(none)");
  check("the selector maps to the slot the new image actually sits in",
        bootSlotForActive(pending.otadata, LAYOUT.slots)?.label === "ota_1");
  check("PENDING_VERIFY is explained as an unconfirmed update that rolls back",
        pendingNotes.some((n) => /PENDING_VERIFY/.test(n.text) && /never confirmed/.test(n.text) &&
                                 /esp_ota_mark_app_valid_cancel_rollback/.test(n.text)));
  check("idle slot holding the new version is reported as a write that landed",
        pendingNotes.some((n) => /Slots differ/.test(n.text)));

  // 4. The rollback already happened: the PENDING_VERIFY copy was turned ABORTED.
  const aborted = state({
    bootloader: blOk,
    partitions: goodPartitions,
    otadata: [
      parseOtadata(otadataEntry({ seq: 2, state: 4, label: "0.1.25" }), LAYOUT.otadata[0]),
      parseOtadata(otadataEntry({ seq: 1, state: 2, label: "0.1.17" }), LAYOUT.otadata[1]),
    ],
    slots: [slot("ota_0", true, appDescBytes({ version: "0.1.17" })),
            slot("ota_1", true, appDescBytes({ version: "0.1.25" }))],
  });
  const abortedNotes = buildVerdict(aborted);
  console.log("  aborted (rolled back) verdict:");
  abortedNotes.forEach((n) => console.log(`    [${n.level}] ${n.text}`));
  check("an ABORTED copy is reported as bad",
        abortedNotes.some((n) => n.level === "bad" && /ABORTED/.test(n.text)));
  check("selection skips the ABORTED copy and boots the old slot",
        activeOtadata(aborted.otadata)?.seq === 1 &&
        bootSlotForActive(aborted.otadata, LAYOUT.slots)?.label === "ota_0");

  // 5. Stale bootloader: the failure mode OTA structurally cannot repair.
  const staleBl = parseBootloaderDesc(bootloaderDescBytes("5.4.2", "Jan 01 2025 00:00:00"));
  const stale = state({
    bootloader: staleBl,
    partitions: goodPartitions,
    otadata: [
      parseOtadata(otadataEntry({ seq: 1, state: 2, label: "0.1.25" }), LAYOUT.otadata[0]),
      parseOtadata(otadataEntry({ seq: 1, state: 2, label: "0.1.25" }), LAYOUT.otadata[1]),
    ],
    slots: [slot("ota_0", true, appDescBytes({ version: "0.1.25" })), slot("ota_1", false, null)],
  });
  const staleNotes = buildVerdict(stale);
  console.log("  stale-bootloader verdict:");
  staleNotes.forEach((n) => console.log(`    [${n.level}] ${n.text}`));
  check("bootloader/app IDF mismatch is flagged with the re-anchor advice",
        staleNotes.some((n) => /UPDATE/.test(n.text) && /cannot fix it/.test(n.text)));

  // 6. Corrupt selector: both copies fail CRC.
  const corrupt = state({
    bootloader: blOk,
    partitions: goodPartitions,
    otadata: [
      parseOtadata(otadataEntry({ seq: 3, state: 2, badCrc: true }), LAYOUT.otadata[0]),
      parseOtadata(otadataEntry({ seq: 3, state: 2, badCrc: true }), LAYOUT.otadata[1]),
    ],
    slots: [slot("ota_0", true, appDescBytes({ version: "0.1.25" })), slot("ota_1", false, null)],
  });
  const corruptNotes = buildVerdict(corrupt);
  console.log("  corrupt-selector verdict:");
  corruptNotes.forEach((n) => console.log(`    [${n.level}] ${n.text}`));
  check("both copies with a bad CRC is reported as bad",
        corruptNotes.some((n) => n.level === "bad" && /boot selector is corrupt/.test(n.text)));
  check("nothing is selected when both CRCs fail", activeOtadata(corrupt.otadata) === null);

  // 7. Slot layout drift: the flashed table disagrees with this page's offsets.
  const drifted = state({
    bootloader: blOk,
    partitions: [
      { label: "nvs", type: "data", subtype: "nvs", offset: 0xa000, size: 0x6000 },
      { label: "otadata", type: "data", subtype: "ota", offset: 0x10000, size: 0x2000 },
      { label: "ota_0", type: "app", subtype: "ota_0", offset: 0x100000, size: 0x3d0000 },
      { label: "ota_1", type: "app", subtype: "ota_1", offset: 0x4d0000, size: 0x3d0000 },
    ],
    otadata: [
      parseOtadata(otadataEntry({ seq: 1, state: 2, label: "0.1.25" }), LAYOUT.otadata[0]),
      parseOtadata(otadataEntry({ seq: 1, state: 2, label: "0.1.25" }), LAYOUT.otadata[1]),
    ],
    slots: [slot("ota_0", true, appDescBytes({ version: "0.1.25" })), slot("ota_1", false, null)],
  });
  const driftedNotes = buildVerdict(drifted);
  check("a partition layout that differs from firmware/partitions.csv is called out",
        driftedNotes.some((n) => n.level === "bad" && /differs from firmware\/partitions.csv/.test(n.text)));

  console.log("");
  console.log("=".repeat(78));
  console.log(failures === 0 ? "ALL PASSED" : `${failures} FAILED`);
  console.log("=".repeat(78));
  process.exit(failures === 0 ? 0 : 1);
}

main().catch((err) => {
  console.error(`harness error: ${err?.message ?? err}`);
  process.exit(2);
});
