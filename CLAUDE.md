# CLAUDE.md

Guidance for AI coding assistants and human contributors working in this repo.

## Project

Open documentation of the BLE control protocol for the Xiaomi / iqi "Mi Robot
Builder Rover" (controller brick `jmjqr03iqi`, BLE name `Mibot`), plus ESP32-S3
touch-screen controller firmware built on it. Start with `README.md`, then
`docs/SAFETY.md` and `docs/PROTOCOL.md`.

## Layout

| Path | Purpose |
|---|---|
| `docs/SAFETY.md` | Hazards and rules every tool and UI must follow |
| `docs/PROTOCOL.md` | Frame format, session flow, telemetry, test vectors |
| `docs/INVESTIGATION.md` | Method, findings, open questions |
| `tools/python/` | PC client and sequence runner (pure frame code kept separate from I/O) |
| `firmware/lib/mibot_protocol/` | Header-only C++ frame builders and parsers, shared by the firmware and the host test |
| `firmware/` | ESP32-S3 PlatformIO project |
| `test/cpp/` | Host-side C++ tests (vectors read from `docs/PROTOCOL.md`) |

## Hard safety rules (do not relax)

The robot is a motorized device that latches its last drive command. Full
details are in `docs/SAFETY.md`. In short:

1. Every motion ends with the NEUTRAL frame `55 02 02 00 80 00 80 ...`. Assume
   the robot keeps moving if the link drops.
2. `55 02 02 00 80 80 00 ...` is **not** neutral. A motor byte of `0x00` is full
   speed forward.
3. Only build frames from the verified whitelist: handshake, modes `01`/`07`/`0B`,
   volume 1 to 15, drive, neutral. Never add builders or UI for firmware update
   (mode `02`), PID/balance frames, calibration, or on-robot programs.
4. Keep speed caps (40 % hard, lower UI default) and time caps (10 s per step,
   60 s total) at the lowest layer, so no UI path can bypass them.
5. Never send a drive frame to a real robot without showing the exact bytes and
   expected result first and getting explicit confirmation. The robot must be
   lifted, with a hand near the power switch.

## Working rules

- **Evidence labels.** Mark every protocol claim *verified* (observed on
  hardware), *inferred* (static analysis only) or *unknown*. Never present an
  unverified guess as safe.
- **Keep docs in sync.** Whenever work (especially firmware bring-up) reveals
  something new, update the relevant doc in the same change: `docs/PROTOCOL.md`
  for protocol facts, `docs/SAFETY.md` for hazards, `docs/INVESTIGATION.md` for
  method and open questions, and the README status table.
- **Log before changing.** Capture raw frames and serial output before
  modifying code to fix an unknown issue.
- **One small change at a time**, tested on its own. No multi-file structural
  changes to chase a single unknown.
- **Confirm before** hardware writes, flashing, commits, deletions and anything
  hard to reverse.
- **Tests first for protocol code.** Frame builders and parsers must pass the
  vectors in `docs/PROTOCOL.md` on a PC before they go near a robot. If you
  change them, rerun the tests.
- **Always-on BLE needs** non-blocking reconnect with backoff and a watchdog from
  the start, not as a retrofit.

## Privacy and publishing

This repo is public. Never commit:

- personal information (names, emails, usernames beyond the repo owner, local
  paths, network names or credentials);
- device addresses, serial numbers or captures that contain them;
- vendor binaries, decompiled output or analysis databases;
- private notes. Local-only guidance belongs in `CLAUDE.local.md`, which is
  gitignored.

Before any commit, scan the diff for the above.

## Firmware notes

- Toolchain: PlatformIO with the Arduino framework, NimBLE-Arduino as the BLE
  central (2.x API: durations in ms, async `start()`, blocking scan via
  `getResults()`).
- Confirm the board's real flash and PSRAM type before choosing a build config,
  and set `board_build.arduino.memory_type` explicitly.
- Target board and wiring details will be documented in `firmware/` when the
  project is created.
