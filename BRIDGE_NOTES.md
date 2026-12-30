# JARVIS — Voice Bridge Deployment Notes

Live on the NAS host (`192.0.2.20`). Brain = **OpenCode** (`opencode serve`),
not Hermes — the Hermes/llmproxy/ollama stack on `192.0.2.10` was decommissioned
on 2026-12-30 (archive: `/root/brain-archive-2026-12-30.tgz` there).

## Services (all systemd, enabled at boot)

| Service | Port | Binary | Purpose |
|---|---|---|---|
| `opencode-voice` | 127.0.0.1:4910 | `opencode serve --hostname 127.0.0.1 --port 4910` (HOME=/home/truenas_admin) | OpenCode API for the voice brain; agents incl. `voice` (`~/.config/opencode/agent/voice.md`); auth `opencode:<OPENCODE_SERVER_PASSWORD>` |
| `jarvis-voice` | 0.0.0.0:8765 | `/opt/jarvis/venv/bin/python3 server.py` (cwd `/opt/jarvis/jarvis_ai/server`) | voice WS `/ws` + HUD; brain client inside |

Shared env file: `/opt/jarvis/jarvis.env` (`JARVIS_OPENCODE_PASSWORD` +
`OPENCODE_SERVER_PASSWORD`, both the same value, chmod 600).

Key files: `/opt/jarvis/venv` (faster-whisper, piper-tts, fastapi, uvicorn, websockets),
`/opt/jarvis/voices/en_GB-alan-medium.onnx` (+`.json`),
`/opt/jarvis/jarvis_ai/server/config/server.yaml` (source of truth: repo `bridge/server.yaml`),
`/opt/jarvis/voice-brain/AGENTS.md` (lean workspace AGENTS.md for the serve).

OpenCode API notes (v2.6.4, verified):
- routes live under **`/api/...`** (`/api/session`, `/api/session/{id}/prompt`, `/api/session/{id}/message`, `/api/agent`)
- `POST /api/session/{id}/agent` binds an agent (204) — **the agent must exist in the
  serve's config tree, else the session silently stops running turns** (204 ≠ success)
- `prompt_async` does NOT exist in this build; `POST /api/session/{id}/prompt` returns
  immediately with the user message; stream by **polling** `/api/session/{id}/message`
  (~0.35 s) — `/api/event` does not carry text parts on this build
- the assistant message carries `time.firstToken/streamed/completed` and token counts

## Satellite WS contract — `ws://192.0.2.10:8765/ws`

Client → server (JSON text / binary):
- `{"type":"start","sample_rate":16000,"format":"pcm_s16le","channels":1,"conversation":"jarvis-main"}` + binary int16 PCM chunks
- `{"type":"stop"}` — end speech, process turn · `{"type":"stop_run","run_id":...}` — halt agent · `{"type":"approval_decision",...}`

Server → client: `status`, `partial_transcript`, `transcript`, `run_started{run_id}`,
`agent_status{thinking|tool_use|speaking|stopped}`, `approval_request`, `error`,
`done{timing}` + **binary int16 PCM @16 kHz mono** TTS audio.

Test harness: probe scripts in this repo (`bridge/tests/probe_audio_timing.py`) or the inline `ws_probe.py` used on the NAS.

## Latency tuning (current, measured on this host)

- Voice brain = opencode `voice` agent on the default online model
  (`opencode-go/glm-5.3-flash`). Measured full e2e (panel-shaped WAV, real WS):
  STT 2.8–2.9 s, LLM TTFT 1.4–1.8 s, first TTS audio ~0.12 s after text,
  **end-of-speech → first audio ≈ 4.3–4.9 s**.
- The spoken ack (2.0 s after end-of-speech) covers tool-heavy turns; with
  unbound-fast replies it is cancelled before it starts.
- TODO (ledger P5-b): pin the voice agent to a local model
  (`ollama/qwen3-fast`) — the agent frontmatter model pin did not load under
  `opencode serve` (turns died when pinned; the agent runs unpinned today).
  Reintroduce the ollama warm ping when that lands.

## Streaming & spoken-ack tuning (this repo's `bridge/server.py`)

Two knobs shape how a reply reaches the ear. Both are in `config/server.yaml`
(`voice:` / `opencode:` blocks) and both degrade to the old behaviour if unset.

- **`voice.min_chunk_chars`** (default `60`) — the reply is synthesized in
  clauses, not whole sentences. A chunk always ends at `.!?`; it may also end at
  `,;:` once it has reached this many characters. This is what makes the first
  words audible sooner: an agent sentence can run to 300 characters, and waiting
  for its full stop costs a second of silence before any audio. Every chunk pays
  Piper's startup, so going much below ~40 makes the reply choppy and no faster
  overall. `0` restores full-sentence-only splitting.
- **`opencode.ack_after_seconds`** (default `0` = off, live = `2.0`) +
  **`ack_texts`** — if the reply has not started within this many seconds of the
  **end of your speech**, speak the next ack text as filler (rotating through the
  list across turns). The reference point is the last word, *not* the transcript:
  `_start_ack` only runs once STT has finished, so the elapsed STT time is
  subtracted — without that, a `2` setting was heard at ~4.8 s. If STT alone
  overran the setting, the delay clamps to zero and the cue speaks as soon as the
  transcript lands. It is cancelled the moment real reply audio starts and
  skipped when the agent answers quickly, so a snappy turn is never prefixed with
  filler — but with turns this slow, any useful value speaks on most turns, and
  that silence is exactly what the cue exists to cover. The ack's audio is
  written under `conn.tts_lock` and the sentence loop waits on that lock, so the
  two PCM streams never interleave (two overlapping streams arrive as noise, not
  two voices). Ack metrics are kept out of the turn's latency numbers.

### Startup warm-up

STT is warmed at startup — and so is Piper, because its lazy model load costs
~3 s and landed *inside the first turn*, delaying the first audible byte
including the ack whose entire job is to cover that pause. Measured on the live
host with `probe_audio_timing.py`, same turn shape, time to the first audio byte
after end-of-speech:

| `ack_after_seconds` | Piper warm | first audio | reply burst |
|---|---|---|---|
| `0` (off) | — | 14.8 s | — |
| `2.0` | no | 8.3 s | 25.2 s |
| `2.0` | yes | 4.8 s | 26.2 s |
| `2.0`, delay corrected | yes | **2.9 s** | 13.0 s |

Turn-to-turn LLM variance is large (prefix-cache warmth), so the reply-burst
column is not comparable across rows; the first-audio column is the point.

The chunker and ack task have stdlib-only tests — run them anywhere the repo is
checked out, no venv or models needed:

```
python3 bridge/tests/test_chunker.py
python3 bridge/tests/test_ack.py
```

To measure what a tuning change actually does to the listener's experience, use
`bridge/tests/probe_audio_timing.py` (needs the service venv): it streams a WAV
through the real endpoint and reports when the first audio byte arrives, and how
many separate bursts follow.

## Disconnect handling (this repo's `bridge/server.py`)

Starlette reports a client going away in two unrelated ways, and only one of
them is a `WebSocketDisconnect`:

- `WebSocketDisconnect` — a close frame arrived, or a send hit `OSError`;
- `WebSocketDisconnected` — `receive()`/`send()` was called once the socket was
  already closed. It is a plain **`RuntimeError`, not a subclass**, and FastAPI
  does not re-export it.

`receive()` *returns* the `{"type": "websocket.disconnect"}` frame (it does not
raise), so a loop that only checks for `text`/`bytes` spins once and then dies on
the next `receive()` with an uncaught `WebSocketDisconnected`. On the live host
that produced **8 unhandled ASGI tracebacks** (16 occurrences of the exception
name) in the unit's three-day life, all from ordinary panel
disconnects. The endpoint now (a) stops when the close frame arrives, (b) catches
both exception types, and (c) cancels an in-flight turn in a `finally:` — a
disconnect mid-turn used to leave the turn running against a socket nobody read.

Its regression test drives the real endpoint with a real Starlette `WebSocket`
fed by a scripted `receive()`, so it needs the service's own venv:

```
/opt/jarvis/venv/bin/python3 bridge/tests/test_ws_disconnect.py
```

Run it under a bare `python3` and it prints `SKIP` and exits 0.

**Deploying:** the live host runs a *copy* at
`/opt/jarvis/jarvis_ai/server/server.py` with its own
`config/server.yaml`. Copy both files across (or re-apply the two knobs by hand)
and restart `jarvis-voice`; the ack stays off until `ack_after_seconds > 0`.

## Restart order / recovery

1. `systemctl start opencode-voice`; sanity: `curl -su opencode:$(grep OPENCODE_SERVER_PASSWORD /opt/jarvis/jarvis.env | cut -d= -f2) http://127.0.0.1:4910/api/agent` — must list `voice`.
2. `systemctl start jarvis-voice`; sanity: `curl -s http://127.0.0.1:8765/api/usage`.
3. e2e: play a 16 kHz mono WAV into `ws://127.0.0.1:8765/ws` (see probe) and expect
   transcript → speaking → audio bytes.
4. Panel brain URL must point at this host: `ws://192.0.2.20:8765/ws`
   (setup sheet or console `srv` command; persisted in NVS).

