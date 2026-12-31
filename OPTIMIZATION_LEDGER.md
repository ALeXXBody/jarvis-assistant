# Optimization ledger — making the conversation feel human

Working record of the fluency program. Every change lands here: the plan,
sub-plans, current status, and the measured numbers. Where a decision is
"locked", it was taken with evidence and should not be relitigated without a
new measurement saying otherwise.

## Goal

A turn that *feels* like talking to a person: the assistant starts answering
almost immediately, acknowledges you while it works, lets you cut it off, and
never leaves you staring at THINKING for a minute.

## Current baseline (measured)

| phase | number | source |
|---|---|---|
| end-of-speech → first audio (warm everything, ack off) | 14.8 s | live probe, Oct 14 |
| end-of-speech → first audio (Piper warmed, ack at 2.0 s, delay fixed) | **2.9 s** | live probe, Oct 14 |
| STT finalize (whisper `small.en`, brain CPU) | 1.1–2.9 s | TURN TIMING journal |
| LLM time-to-first-token (warm) | 5.9 s | TURN TIMING turn 15 |
| LLM time-to-first-token (after >30 min idle) | **115.7 s** | TURN TIMING turn 14 — FIXED by keeping the model resident |
| Piper first audio after reply text starts | 0.04–0.13 s | TURN TIMING/turn 15 |
| panel mouth-open → panel hears "speaking" | ~0 s | bridge→ws |
| panel µC RMS gate: typical silence-hang before EOS | 1.0–3.7 s | panel logs (`capture stop (silence, …)`) |

## Decisions locked

1. **LLM stays `gpt-oss:20b`, resident forever** — `OLLAMA_KEEP_ALIVE=-1`
   (16 GB in a 1 TB box). Cold first turns after a *reboot* only; bridge
   warm-up will cover that too.
2. **Spoken ack at 2.0 s stays**, with dynamic cancellation: as the pipeline
   gets faster, fast turns will never hear it (the ack self-cancels when real
   audio wins the race).
3. **esp_hosted stays on the 3.x line** (2.x killed the radio — documented
   in PANEL_AUDIT). "Newer" does not mean "2.x".
4. **OTA protocol: no version file**, descriptor-vs-descriptor (v0.1.13).
5. **Build discipline**: both envs rebuilt green before any release; no
   blind "should-work" pushes.
6. **Version discipline (the user's rule, restated after it was broken): a
   version number is consumed only when that build LANDS on the panel.** A
   failed flash is a **re-release under the same number**, never a new number.
   The panel is on 0.1.17 and nothing after it has landed, so the current
   release is **0.1.18** — rebuilt from HEAD — and 0.1.19–0.1.23/0.1.25 were
   deleted as phantom numbers that only ever recorded failed attempts.

## Sub-plans

### P1 — brain streaming (no panel changes needed) — *status: in progress*

| # | item | why | status |
|---|---|---|---|
| A | Ollama keep-alive `-1`, measure warm TTFT | kills the 116 s cold start | **done** (cold 24 s, warm 5.2 s) |
| B | warm the LLM during bridge startup | covers the one cold turn after a brain reboot | **done** (`LLM warmed (7.4s)` in the journal at start) |
| C | faster first clause: first chunk starts small (~24 chars), steady-state chunks 60+ | shaves 0.3–1 s off "first words" | **done** (`voice.first_chunk_chars: 24`) |
| D | STT: finalise faster — vad_filter + use the last partial as the final transcript when no better final arrives in time | 1–2 s saved per turn; fixes "No transcript detected" tails | open |
| E | measure the full warm chain through the real bridge (my `ws_e2e_test.py` harness) and put today's numbers in this table before/after every change | no blind tuning | **done** |

### P1.5 — tool discipline on the voice channel (the "hello costs 2 minutes" killer)

Full CLI toolset stays enabled **by explicit user decision**. What changed is
the agent's *prompt*: `hermes.instructions` now carries a tool-discipline
clause — tools only when the request genuinely needs house/system state or an
action; greetings, small talk, mental arithmetic and general knowledge answer
directly. Measured on the same test utterance ("What is 17 × 4?"):

| | before | after |
|---|---|---|
| tools run | `execute_code` + `terminal` | 0 |
| LLM TTFT | 25.8 s | 6.6 s |
| end-of-speech → first audio | 28.8 s | **8.0 s** |
| STT finalize | 2.9 s | 1.35 s |

(The 116–133 s spikes from Oct 14 were the same class: tool runs + model
eviction; both are handled — eviction by keep-alive, tool grabbing by the
discipline clause.)

### P2 — panel audio front-end (ESP-SR build, needs one USB flash)

The biggest *human-feel* win: real VAD endpointing (~300–500 ms silence =
end of speech, instead of the 1–4 s RMS-hang), AEC, and **voice barge-in**
(cut the assistant off mid-sentence — currently only possible by tapping).

The SR build is compiled (both envs green, `srmodels.bin` packed) but not
yet flashed to the panel; its partition table differs from the panel's, so
the first hop must be the browser installer's *fresh install* path
(speeds-up OTA later; OTA-ing into a SR table is already safe-by-fallback
but won't enable the AFE).

| # | item | status |
|---|---|---|
| F | flash SR build (fresh install, v0.1.x-sr) on the panel | waiting on the user's flash session |
| H2 | gate tightening (no-speech abort at 3 s instead of 20 s of streamed silence; post-speech hang 900 -> 700 ms) | **committed** — builds green both envs, ships with the next flashing session |
| H3 | keyboard taps dropped — the single global 350 ms debounce ate every keystroke during fast typing ("press 0 two-three times") | **committed** — keyboard re-taps at 90 ms (JARVIS_KBD_KEY_MS), toggle zones stay at 350 ms, 60 ms contact-bounce floor at the touch layer; builds green both envs |
| G | tune `JARVIS_AFE_VAD_SILENCE_MS` / barge-in arm times from live logs | blocked on F |
| H | lower the RMS-silence gate/timeout for the *legacy* build too (safe change) | open |

### P3 — library / tool version audit (registry-checked Oct 15 — user-specified requirement)

Policy reminder: user asked that the panel always run the *latest* component
drivers and tools. The full dependency stack was therefore checked against
the ESP Component Registry and the tooling upstream. Result: **everything
shipped is already the newest released version** — with two upgrade trains
not yet available and one piece of direct evidence that here "newer" does
not mean "better".

| component | shipped (locked) | registry latest | verdict |
|---|---|---|---|
| esp_hosted | 3.0.9 | **3.0.9** | newest (2.x is the radio killer — see P-panel history) |
| esp_wifi_remote | 1.6.5 | **1.6.5** | newest; pinned pair with hosted 3.0.9 |
| wifi_remote_over_eppp | 0.3.3 | **0.3.3** | newest |
| eppp_link | 1.1.6 | **1.1.6** | newest |
| esp_serial_slave_link | 1.1.2 | **1.1.2** | newest |
| esp_websocket_client | 1.8.0 | **1.8.0** | newest |
| es8311 | 1.0.0~1 | **1.0.0** | newest |
| esp_codec_dev | 1.6.2 | 2.0.0-**beta5** | **hold** — 2.0 is pre-release; move when 2.0 stable lands |
| esp-sr (SR env) | 2.6.0 | **2.6.0** | newest |
| ESP-IDF / pioarduino | 5.5.5 (pioarduino develop, newest release 55.03.312-1 is also 5.5.5-based) | IDF 5.6.x exists upstream-only | **hold** — pioarduino's release train has not shipped 5.6; recheck per release |
| PlatformIO core | 6.2.0 | same | current |
| esptool | 5.5.0 (via toolchain) | same | current |
| JD9365 LCD driver | **vendored** (community BSP for this exact board) | registry "newer" version | **proves newer ≠ better**: the registry build boots this panel black (documented in PANEL_AUDIT); the vendored one works |
| GSL3680 touch driver | hand-written (no public driver exists) | none | keep |

Standing rule going forward: on every release train (each `pio run` round or
before a release), a 60-second registry diff is enough to see if any of the
"newest" verdicts above went stale; upgrades land immediately when the
registry moves, gated by the build + one verified flash as usual.

### P5 — brain swap: OpenCode (user decision: OpenCode-only, bridge moved to the NAS)

**Status: DONE and verified (2026-12-30).** Hermes, llmproxy and the old
brain box services are decommissioned; the panel's brain is now a dedicated
`opencode serve` on the NAS driven by `bridge/server.py` (v4).

| # | item | status |
|---|---|---|
| A | OpenCodeBrain client (session create/reuse, agent bind, prompt + poll-stream, abort on barge-in) | **done** — e2e: STT 2.9 s, TTFT 1.4–1.8 s, first audio 4.3–4.9 s after end-of-speech |
| B | voice agent (`~/.config/opencode/agent/voice.md`, spoken style + tool discipline) | **done** — but MUST live in the config tree the serve loads (HOME decides); a bind to an unknown agent silently wedges the session (204 ≠ success) |
| C | bridge + opencode-voice systemd units on the NAS, shared env file | **done** |
| D | old brain decommission (services stopped/disabled, /opt/jarvis + .hermes archived + removed) | **done** (archive kept on that box) |
| E | pin the voice agent to a local model (ollama/qwen3-fast) | open — the frontmatter pin kills turns under serve; needs provider-resolution debugging; reintroduce the LLM warm ping with it |

### P6 — Device Experience (DX) + Open Line — the "stop cherry-picking" track

The user's directive: the device itself — graphics, layout, feel — is the
product; touch reliability and hands-free are part of it, not side notes.

| # | item | status |
|---|---|---|
| A | touch: vendor-parity contact parsing (flags nibble skipped, axis nibble masked — flagged slot-0 entries were surfacing garbage/stale contacts) | **done** v0.1.15 |
| B | touch: 12 ms poll (was 25) | **done** v0.1.15 |
| C | keyboard: full-gap hit margins (no dead zones between keys), 120 ms press flash, live caret in the focused field | **done** v0.1.15 |
| D | voice screens: live partial transcript INSIDE the reactor, large and bright, while listening; big read-along reply while speaking (the words were a tiny dim bottom line — the main "toy" offender) | **done** v0.1.15 |
| E | **Open Line** — no wake word, no touch: idle speech (250 ms VAD latch, no playback running) opens a turn; barge-in stays instant; after a noise-only turn the latch pauses 30 s; toggle in the setup header + console `openline [on/off]`, persisted in NVS | **done** v0.1.15 (SR build) |
| F | tooling: retired the obsolete esp_hosted builder patch (pioarduino handles the forced-include natively now); pinned esp-dl **3.3.14** as the esp-sr 2.6.0 pairing (3.3.18 dropped the cmake file, 3.3.12 mismatches the prebuilt libs) | **done** v0.1.15 |
| G | deeper visual identity (typography scale, color system, depth/layout grid) | open — next DX pass; hardware-verify C/D/E first |
| H | wake-word | **rejected by user** — Open Line replaces it |

Release: v0.1.15 — default assets (OTA) + `-sr` suffixed assets (fresh USB
install for the Open Line build: bootloader/partitions/firmware/srmodels).

### P7 — on-device OTA: first real on-hardware run, first real bug (Dec 30)

**Release discipline (user-directed): the number follows the hardware
lineage. Phantom releases were deleted; the single accumulated hop
0.1.13 -> 0.1.14 carries EVERYTHING (OTA fix, gate, touch, screens, WebUI)
plus the `-sr` fresh-install assets. The on-device WebUI was folded into
the same v0.1.14 before any flash — no version is ever published that
nothing has decided to run.**

Every prior release reached the panel by USB; v0.1.13's reworked OTA ran on
hardware for the first time and failed with `ESP_ERR_HTTPS_OTA_IN_PROGRESS`
~60 ms after begin. Root cause (read from the IDF source, not guessed): the
error is a **"call perform() again"** continuation code — the CDN (GitHub
Pages) closes the stream mid-file and esp_https_ota resumes it with a Range
request. The first implementation called `esp_https_ota_perform()` once and
treated the resume signal as fatal.

| # | item | status |
|---|---|---|
| A | perform-loop to completion (canonical IDF pattern) + 120 s wall guard | **done** v0.1.16 |
| B | ota task stack 10 -> 20 KB (TLS + streaming; the ui_scan lesson) | **done** v0.1.16 |
| C | server side verified first: Pages serves the exact release bytes (md5 match) | done |

### P8 — 0.1.14's Wi-Fi-join corruption (the WebUI log hook)

The WebUI's log-capture hook re-used a consumed va_list — UB on every log
line, corrupting whichever task was logging; the Wi-Fi join path died first
(no IP, EHOSTUNREACH everywhere). Explains the full 0.1.14 sign set: join
fine on the pre-WebUI build, dead after. Fixed with va_copy discipline;
released v0.1.15 (the next number on the hardware lineage: the panel runs
0.1.14). The fix cannot OTA to the panel (its Wi-Fi is what the bug kills)
— one browser flash crosses this hop, then OTA forever.
Build hygiene: the SR env ignores version.txt changes on an incremental
build (PROJECT_VER caching) - fullclean the SR build dir for release
stamps; the first v0.1.15 -sr artifact carried a git-describe descriptor
and was caught and replaced before anyone touched it.

### P9 — v0.1.15's second crash + the silent 3.1.0 drift (Dec 31)

The first v0.1.15 (built before the httpd-stack fix reached the panel)
crashed on every WebUI open — stack bounds still 4080 (httpd task).
AND the boot log exposed a silent drift: `host=3.1.0` — the `^3.0.9`
range let the resolver move esp_hosted past the field-verified 3.0.9.

| # | item | status |
|---|---|---|
| A | httpd task stack 4 KB -> 16 KB (field-confirmed panic; RA/MEPC identical across two boards' logs) | **done** v0.1.16 |
| B | esp_hosted pinned EXACTLY 3.0.9 (registry rule updated: pins go exact for radio-path components) | **done** v0.1.16 |
| C | the crash fires at got-ip when a browser tab polls /api/state — any httpd request risked it | **done** (same fix) |

Release: v0.1.16 (OTA from the running broken 0.1.15; no cable; NVS
preserved by the OTA path).

### P10 — THE CROSSING LANDED (Dec 31, 01:0x)

The panel crossed to 0.1.16 via the browser erase-flash + one 30-second
settings re-entry (as forecast). Verified FROM THE NAS, not promised:

- WebUI: 36 consecutive requests over 60 s (page + /api/state + /log.txt)
  all HTTP 200 — the old reboot trigger, now silent.
- /api/state: fw 0.1.16, state idle, "OpenCode voice server connected.",
  wifi IoT @ -53 dBm, battery 89%, open_line true.
- OTA self-check from the panel: fetches, reads the descriptor, compares
  0.1.16 == 0.1.16, "up to date" — the updater is verified end-to-end at
  last.
- Zero panics in the on-device log ring since boot.

The erase-per-USB-flash behavior (esp-web-tools Improv check) remains the
one open structural item: implementing Improv Serial makes future USB
crossings settings-preserving. Panels on >= 0.1.16 never need USB again
(OTA self-update works).

### P4 — panel UX polish (after P2)

Interrupt-detection misfires (the "speaking → idle 187 ms" flips), status
line accuracy ("thinking" showing during the ack while audio already plays),
audio DMA streaming (continuous I2S feed instead of burst chunks) — all
parked until the AFE is on-device so we tune against the real thing.

### P11 — AURORA CANVAS UI: design4 approved, firmware shipped (Dec 31, v0.1.18)

The dashboard-style skins (design2/design3 glass sets) were rejected: the panel
is a voice assistant, not a HA dashboard. design4's five MINIMAL concepts
(tools/design4/) fixed the language; the user picked M2 AURORA CANVAS and gave
the firmware go-ahead.

Shipped in v0.1.18 (full build, preflight ALL PASSED, Pages mirror verified
serving v0.1.18 + byte-identical firmware.bin):

- jarvis_ui.c rewritten: night gradient + starfield, three aurora ribbons AS
  THE VU METER (mic level drives amplitude/thickness/brightness, syllable
  ripple while listening; warm amber listening / violet thinking / green
  speaking / red error), colossal 170 px clock (genfont subset: digits+colon),
  tracked date, one glass pill (mic dot + a single spoken line). No bars, no
  tiles.
- Setup sheet restyled to the same language (glass sheet, hairline dividers,
  stadium buttons) with a new TIME ZONE field; SNTP starts on IP; tz applied
  via setenv+tzset.
- Verification without the panel (it is powered off): tools/ui_sim compiles
  the SHIPPING jarvis_ui.c on the PC against stubs and dumps frames —
  pixel-accurate, caught the rounded-rect bracket bug and the ribbon weight
  before anything reached hardware. Frames published at
  https://192.168.50.200/design/firmware.html.
- Release incident caught and fixed: gh created the v0.1.18 tag on the OLD
  main HEAD (local commits were not pushed yet) — pushed main, moved the tag
  to ecceed1, fixed the release target_commitish, redeployed Pages from main.
  Next release: push BEFORE gh release create.

Pending: panel is offline (last seen 0.1.15 boot at .212). On power-up the
OTA self-check should hop it to 0.1.18; verify the aurora render on glass.
v0.1.17 (the unauthorized LVGL experiment) is superseded — latest is 0.1.18;
deleting the 0.1.17 release is a user decision.

### P12 — SETTINGS REBUILD: approved design4 sub-pages (Dec 31, → v0.1.19)

The user rejected the settings screen shipped in v0.1.18: a flat single sheet
(scan list + fields + keyboard) that "looks nothing like" the approved design4
sub-page mockups (tools/design4/s1_overview … s4_system). Rebuilt to match.

New settings system in jarvis_ui.c (sub-page architecture):

- Overview page: five chip rows (Network / Voice / Sound / Display / System)
  with live values + status footer; each row opens its sub-page.
- NETWORK: Wi-Fi / Signal / Server / IP rows + green status card (latency);
  Wi-Fi row opens the picker (scan list, selection highlight, password field,
  CONNECT, RESCAN, full keyboard); Server row opens the brain-URL editor.
- VOICE: wake-word pill (opens editor), mic-sensitivity slider wired to a new
  runtime RMS gate (jarvis_audio apply_mic_sensitivity), live mic waveform
  line, auto-answer toggle = the real Open Line setting.
- SOUND: volume + mic-sensitivity sliders. DISPLAY: backlight slider (new
  bsp_display_backlight_pct, LEDC duty) + Time zone row → editor.
- SYSTEM: firmware / uptime / free-memory rows, CHECK FOR UPDATE, RESTART,
  two-step armed FACTORY RESET.
- New settings keys: brightness (NVS "brightness", default 80),
  mic_sensitivity (NVS "mic_sens", default 65); jarvis_wifi_ip4/rssi getters.
- Geometry lesson: one layout table feeds draw + hit-test; rounded_rect corner
  math rewritten (true convex arcs, no bracket artifacts); chips scaled to
  44 px, rows 112 px, sheet 168–950 to match the mockup proportions.
- ui_sim harness extended with idf stubs (esp_timer/heap_caps/system,
  nvs_flash_erase) and drives every page through REAL settings_tap calls, so
  the hit rects are verified too; 9 settings frames + 8 main frames rendered
  and compared against s1–s4 before any release. Preview page refreshed
  (old rejected settings_net/typed/tz frames removed from /var/www).

Pending: full build + preflight + v0.1.19 release (push main BEFORE gh
release create); panel still offline — verify on glass when it returns.

### P13 — THE OTA CRASH LOOP: what actually differs from the last good build (Dec 31, probes 0.1.20/21/22)

Symptom: the panel (192.168.50.212) **installs** every new image — /log.txt shows
`updating 0.1.17 -> 0.1.21 ... Writing to <ota_1> partition at offset 0x3f0000` —
then dies ~4-6 s into the new boot, before Wi-Fi has an IP. The bootloader sees a
PENDING_VERIFY image that never confirms, aborts it on the next reset and falls
back to the other slot, so the panel returns as 0.1.17 every ~40 s. Nothing
published since 0.1.18 has ever landed.

Evidence:
- Rollback semantics verified in IDF `bootloader_utility.c`: a new image boots
  once in PENDING_VERIFY and the next reset aborts it. So every published image
  DID boot, and none reached `jarvis_ota_mark_valid()`.
- 0.1.18/0.1.19 (aurora UI) and 0.1.20/0.1.21 (reverted UI + diagnostics) die at
  the same moment: ~5-8 s unreachable, back as 0.1.17 with uptime 6-9 s.
- `sdkconfig` and `platformio.ini` are byte-identical between 86655a6 (v0.1.16)
  and HEAD; `esptool image-info` shows the same entry point, segment layout and
  flash mode/freq/size. Not a build-format or dependency regression.

Two findings that changed the plan:

1. **v0.1.17 is a phantom.** It was the unauthorized LVGL experiment: released,
   flashed onto the panel, then reverted, and its release + tag deleted. Its tree
   was never committed. The panel's "last known good" is a build we cannot
   reproduce — the reproducible anchor is **86655a6 (v0.1.16)**.
2. **The revert chain did not restore the proven UI.** `git revert f801d84` +
   `git revert ecceed1` land `jarvis_ui.c` on the **e148d98** state (voice bars +
   cards), not the 86655a6 state (reactor rings):
   `git diff 86655a6..5a288d5 -- firmware/src/jarvis_ui.c` = 286 lines. So
   0.1.20/0.1.21 were *not* the proven tree plus diagnostics — they still carried
   UI changes, and the crash stage was never isolated.

Diagnostic ladder (one variable per step):
- **0.1.20** — 0.1.16-era tree + `jarvis_diag`, risky bring-up (log hook at the
  top of `app_main`, Wi-Fi/WebUI before the BSP). Crashed.
- **0.1.21** — same build with a remotely flippable `safeboot` NVS switch; boots
  in the known-good order. Installed (per /log.txt) and still crashed.
- **0.1.22** — **86655a6 exactly** + observability only: NVS breadcrumb committed
  before every bring-up stage, `esp_reset_reason()`, boot counter, and the
  auto-skip rule. Bring-up order, `mark_valid` timing and every other line
  untouched.

Auto-skip rule (`jarvis_diag.c`): a boot that never reached DONE, or that ended
in PANIC/INT_WDT/TASK_WDT, makes the NEXT boot skip the stage it died in. The
crash names itself and the panel still comes up reachable, so a diagnostic build
cannot brick the panel. Skips persist until cleared with
`/api/cmd {"action":"skips","value":false}`.

Also caught: the 86655a6-era `release.sh` predates the preflight gate, so the
first 0.1.22 build went out ungated. The probe branch now carries the current
gated `release.sh` + `preflight.sh` and was rebuilt from a clean tree.

Lesson (mechanical): a "baseline" is only a baseline if the diff against the
anchor commit is empty — verify with `git diff <anchor>..<baseline> -- firmware/src`,
never by reading revert commit messages.

Update (same day): **0.1.22 was installed and still died** (`updating 0.1.17 ->
0.1.22`, `Writing to <ota_1> @0x3f0000`, then the same ~5-8 s of silence and a
return as 0.1.17). So the proven tree plus breadcrumbs reproduces the failure —
but the observer was the broken part: rollback returned the panel to 0.1.17,
which has no black-box, so the trail 0.1.22 wrote to NVS was never read.
**0.1.23** fixes the observer: `jarvis_ota_mark_valid()` moves to the top of
`app_main` so the panel stays on the probe image across the crash and the next
boot can read the dead boot's trail, skip the fatal stage and come up reachable;
if the fatal stage is one that cannot be skipped, `jarvis_diag_init()` puts the
previous image back in the boot slot and reboots into it.

**0.1.23 also rolled back to 0.1.17.** Since its `mark_valid` is the second
statement of `app_main`, the only reading left is that **the new boot dies
before `app_main` runs** — in the bootloader / early startup, which OTA never
replaces.

Control experiment (v0.1.24, branch `control-0124`): `firmware/src` byte-identical
to `86655a6` (`git diff --stat 86655a6..HEAD -- firmware/src` empty), only the
version stamp changed. **It was installed and died exactly like every other
build.** So the crash is not in the application code at all.

Artifact comparison (this is what localises it):
- `partitions.bin` v0.1.16 vs v0.1.24: **identical** — nvs@0xa000, otadata@0x10000,
  phy_init@0x12000, ota_0@0x20000, ota_1@0x3f0000, assets@0x7c0000.
- `bootloader.bin` differs by **37-39 bytes out of 24992** across every release
  (build stamp + trailing validation hash) — functionally the same code.
- `firmware.bin` v0.1.16 vs control: same IDF **5.5.5**, same entry `0x4ff21bf6`,
  same 8 segments, same DIO/80m/16MB. Only segment 4 is 8 bytes longer — the app
  version string (`0.1.16-…-g86655a6` → `0.1.24`). The images are the same build.

Conclusion: an image that is the same build as one the panel has already run
boots fine from `ota_0` (where the browser flashed it) and dies before
`app_main` when entered from `ota_1` (where OTA put it). The thing that changed
underneath is **not OTA-writable**: the bootloader / partition-table / otadata
state on flash. And that state was last written by the **browser flash of
v0.1.17 — the phantom LVGL build whose `sdkconfig` was never committed**. Its
bootloader therefore has unknown settings (PSRAM/flash config are the ones that
run before `app_main`), while its app matched them. Every app we have OTA'd
since is built from *our* `sdkconfig` and mismatches that bootloader.

Fix (the one action OTA structurally cannot perform): the installer's
**"UPDATE — keeps Wi-Fi + brain URL"** button rewrites `bootloader.bin`@0x2000,
`partitions.bin`@0x9000, `ota_data_initial.bin`@0x10000 and `firmware.bin`@0x20000
while leaving NVS (Wi-Fi + brain URL) intact. Pages currently serves **v0.1.23**
(proven 0.1.16 tree + black-box), so that one click both replaces the bootloader
with a known-good one and leaves breadcrumbs if anything still fails.

Lesson (mechanical): when a byte-identical app reproduces a crash, stop diffing
application code and diff the **flash artifacts** (`partitions.bin`,
`bootloader.bin`, image headers) — the fault is then in the layer OTA cannot
reach, and no amount of source bisecting will find it.

Fast-forward from the log snare (18:27, one full loop):
```
I (18846) esp_https_ota: Writing to <ota_1> partition at offset 0x3f0000
W (18879) ota: updating 0.1.17 -> 0.1.23 ...
I (38118) ota: update applied; rebooting into 0.1.23     <-- the WRITE COMPLETES
[ unreachable 18:27:37 ]
[ back as 0.1.17, its own boot already at t=18.8s by 18:27:50 ]
```
So the OTA write is clean and the panel **does** reboot into 0.1.23, then dies
within ~1-2 s — before `app_main`'s second statement (`mark_valid`), because
0.1.17 is already booting again ~2 s after the reboot.

What that rules out, precisely:
- Not the OTA write / download: `update applied` proves a valid image in `ota_1`.
- Not PSRAM, flash mode, or rollback config: the surviving 0.1.17 boot reports
  `psram=OK` and rolls back correctly **under the same flashed bootloader**, so
  that bootloader already does PSRAM init, flash-mode setup and rollback right.
- Not the application: a byte-identical-to-0.1.16 app dies identically.
The only thing that differs between the boot that works (0.1.17 from `ota_0`)
and the boot that dies (new image from `ota_1`) is **the slot the bootloader
cold-loads from**, and the death is in the bootloader/startup window.

Leading cause (and it needs no reflashing): the panel is running **on battery**
(88%, drained from 94% over the day). Booting a freshly-written 1.5 MB image
means the bootloader cold-reads that whole new region — peak flash current —
exactly when the battery is at its weakest. That is a textbook brownout, and it
lands in the bootloader phase, before `app_main`, killing the chip in 1-2 s and
triggering rollback. It also explains why the same image survives a browser
flash (USB powers the board through the write and first boot) but dies via OTA
on battery. The installer page already warns about exactly this.

Cheapest discriminating test, no flash involved: put the panel on a solid
5 V / 2 A+ supply (or its own PSU) and let it OTA to 0.1.23. Survives -> brownout
confirmed, ship the aurora UI. Still dies on strong power -> it is an
`ota_1`-specific bootloader defect and the UPDATE flash is the fix.

**Superseded:** the user rejected the power hypothesis (the panel's own hardware
reports are clean, and 0.1.23 carried `mark_valid` as the *second* statement of
`app_main` and still reverted — a 1–2 s death inside the bootloader window is not
a supply event, it is the new image never being entered). The repair below is
built on that, not on the brownout guess.

### P14 — OTA REPAIR: prove the landing, confirm early, read the flash (Dec 31, v0.1.18 re-release)

The loop, measured: autocheck ~18.4 s → `Writing to <ota_1> … 0x3f0000` ~18.9 s →
`update applied; rebooting into 0.1.23` ~38.1 s → ~12 s silence → back as
`fw=0.1.17 uptime 6-11`. The write is clean; the *landing* is what fails, and
nothing on the panel could see it.

Three firmware changes (`b332460`, `9c95f73`):

1. **`jarvis_ota_mark_valid()` is the FIRST statement of `app_main`** (rollback
   stays enabled). If a new image reaches application code at all, it confirms
   itself before anything else can kill it — so a later revert can no longer be
   blamed on a missed confirmation.
2. **Post-finish landing verification.** After `esp_https_ota_finish()`, the
   firmware reads back the slot it just wrote (`esp_ota_get_partition_description`
   — IDF's own reader, not a hand-rolled offset) and the otadata target, compares
   the version against what it downloaded, and **refuses to reboot** when they
   disagree. A bad OTA now reports itself instead of silently rebooting into a
   rollback.
3. **`ota` block in `/api/state`**: written-slot version, otadata target, and the
   **bootloader descriptor read out of flash** (IDF version + build stamp). That
   is the one link in the boot chain OTA structurally cannot replace, and it is
   now visible without a cable.

Proof built on the PC first, because "it should be right" is what produced the
phantom 0.1.17 and the deleted 0.1.25:

- **`/tmp/opencode/ota_test/ota_test.py`** (esptool 5.7 venv) — T1 served bytes
  reassemble intact, T2 image validates as a P4 app (checksum + validation hash
  `(valid)`), T3 OTA image == cable image (`factory[0x20000:] == firmware.bin`),
  T4 fits `ota_1`, T5 IDF state machine reproduces *installed → back on 0.1.17*
  (NEW → PENDING_VERIFY → ABORTED → old slot), T6 boot-critical header fields
  identical to the last known-good release, T7 the firmware's own landing check
  passes on the served bytes. **T1–T7 all PASS** against the re-released
  artifacts — the same bytes now published as v0.1.18.
- **`flash/inspect-core.js` + `firmware/tools/test_inspect_core.mjs`** — the flash
  layouts pinned to IDF 5.5.5's headers *and* to the exact bytes Pages serves,
  plus synthetic states no release can produce yet (fresh flash, both-slots-same-
  version, PENDING_VERIFY, ABORTED, stale bootloader, corrupt selector, layout
  drift). **ALL PASSED.**

Offsets that the test caught before they could mislead anyone at the panel:
partition magic is `0x50AA` (on-disk `aa 50`, not `0xAA50`); `esp_partition_info_t`
offset@**+4** size@**+8** label@+12 flags@+28, terminator `0xEBEB`; image header
entry@**+4**, chip_id is a **u16**@+12, `hash_appended`@**+23**, byte 3 = `0x4f`
= size nibble 4 (16 MB) in the HIGH nibble / freq `0xf` (80 MHz) in the LOW;
`esp_app_desc_t` is **256 B** with `mmu_page_size`@**+180** (not 160 B @+156);
otadata states are 0 NEW / **1 PENDING_VERIFY** / 2 VALID / 3 INVALID / 4 ABORTED
/ 0xFFFFFFFF UNDEFINED — the drafted `0xfffffffe` was invented and would never
have fired.

Release handling — and a rule I broke and had to restore. The user's rule is
**a failed flash is a re-release, not a new version**: a number is consumed only
when the build actually lands. The panel is on 0.1.17 and nothing after it ever
landed, so publishing 0.1.19 → 0.1.25 burned six numbers on failed attempts.
Those releases and tags are now **deleted** (each is still rebuildable from its
commit): 0.1.18 `ecceed1`, 0.1.19 `f801d84`, 0.1.20 `5a288d5`, 0.1.21 `6983352`,
0.1.22 `d1cf658`, 0.1.23 `4a74c1a`, 0.1.25 `9c95f73`. The corrected tree is
re-released as **v0.1.18** — the version 0.1.17 was always supposed to hop to —
tag == HEAD, preflight **ALL PASSED**, `firmware.bin` 2780208 B. Pages
re-mirrored from that tag (`workflow_dispatch` input `tag`), and it now also
serves `inspect.html` / `inspect-core.js`: a **read-only** USB inspector
(bootloader descriptor @0x2020, partition table @0x9000, both otadata copies,
image header + app descriptor in each OTA slot, and which slot the bootloader
will boot next) that writes nothing and finishes `after("no_reset")`.

Remaining blocker, stated plainly: **OTA cannot replace the flashed bootloader**,
and no build newer than the phantom 0.1.17 has ever run on this panel. One
browser flash of the full factory image (installer → **UPDATE — keeps Wi-Fi +
brain URL**) re-anchors bootloader + partitions + otadata and puts the aurora UI
on glass; the new `ota` block and the inspector then say which bootloader is
actually on flash, and the first OTA hop is observable instead of inferred.

Lesson (mechanical): when a device reports success and the world shows failure,
the missing layer is the one neither side can read. Build the reader *and its
test* against already-published artifacts — the offsets in a diagnostic page are
as load-bearing as the code it diagnoses.

### P15 — THE PROBE: our bring-up is innocent, the flashed bootloader is not (Dec 31, v0.1.18 asset)

The last open question had exactly two answers. Every image written to `ota_1`
since 0.1.17 dies **before the first statement of `app_main`**, so either our own
bring-up (MIPI-DSI display, ES8311 audio, GSL3680 touch, WS2812, renderer) kills
it, or the bootloader physically in flash does — and OTA can never replace that.

`env:jarvis-panel-probe` (`-D JARVIS_PROBE=1`) compiles every panel-hardware
stage out: display, touch, LED, battery, renderer, audio, turn engine, wake. What
survives is NVS / settings / net / Wi-Fi / WebUI / OTA, so the panel stays
reachable. **1167168 B instead of 2780208 B**, same IDF 5.5.5, same partitions,
same descriptor version 0.1.18.

Published without consuming a version number: the probe is an **asset of the same
release** (`v0.1.18/firmware.probe.bin`) and `flasher.yml`'s new `ota_probe_asset`
input swaps only the one file the panel fetches (`firmware.bin`).
`firmware.factory.bin` and both manifests keep pointing at the real 0.1.18, so a
browser flash is unaffected. (A draft release does not work here — drafts have no
tag, so CI cannot download from one.)

Result, one controlled hop:

```
I (18438) ota: checking https://alexxbody.github.io/jarvis-assistant/firmware.bin (running 0.1.17)
I (18915) esp_https_ota: Writing to <ota_1> partition at offset 0x3f0000
W (18989) ota: updating 0.1.17 -> 0.1.18 ...        <-- the 1.17 MB stripped probe
[ unreachable ]
[ back as 0.1.17, uptime 6-14 ]                     <-- identical to the 2.78 MB build
```

A stripped image with no screen, no audio and no renderer dies **exactly like**
the full aurora build. Put that next to 0.1.22 (the 86655a6 tree, byte-for-byte
the last known-good source) dying the same way, and the application is ruled out
twice from opposite directions: neither the newest tree nor the oldest one,
neither the heaviest build nor the lightest, lands.

So the variable is the **boot path the flashed bootloader takes when the target is
`ota_1`**, and two sub-cases remain — both fixed by the same action:

- **(a) it boots `ota_1` and faults in IDF startup before `app_main`**: the
  phantom bootloader's startup config (MMU page size, PSRAM init, chip-revision
  window) disagrees with every tree we build today.
- **(b) it never selects `ota_1` at all**: the flashed otadata/partition-table
  layout disagrees with what the app writes, so the "reboot into the new image"
  simply re-enters `ota_0`.

`flash/inspect.html` tells them apart in one read, no reflash: after a failed hop,
otadata **ABORTED** means (a) — it booted and was rolled back; otadata still
**NEW/PENDING_VERIFY** on the higher `ota_seq` while the panel is sitting on
0.1.17 means (b).

Operational warning found while watching the loop: the panel autochecks 18.4 s
into every boot, so a doomed hop writes **2.78 MB into the same 4 MB `ota_1`
region every ~40 s** — real P/E wear on one block, all day long. The loop is not
free, and the only thing that ends it is the browser flash that re-anchors
bootloader + partitions + otadata.

## Execution order

A → E → C → tool-discipline (P1.5) → D (STT vad + graceful no-speech)
→ panel gate tightening (committed, ships with the next flash)
→ (user flashes SR build + latest stack) → G → H → remaining P4 items.
