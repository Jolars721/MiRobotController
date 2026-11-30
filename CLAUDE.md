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
- **No unbounded loops on the device.** BLE connect attempts are started by the
  user, are bounded (a few tries with backoff), and then stop and say why. A lost
  link after a working session is never retried automatically. Keep BLE
  non-blocking and keep a watchdog from the start, not as a retrofit.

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
- Target board: LilyGo T-Display-S3 (touch), 16 MB quad flash, 8 MB PSRAM
  (`qio_opi`). Design and staging are in `docs/UI.md`. The one button is the
  capacitive home pad on the touch controller, not a GPIO.
- Build targets (`firmware/platformio.ini`): `hwtest` (display, touch, home pad
  only) and `stage1` (the controller firmware so far: splash, status strip,
  BLE session, joystick UI). `stage1` is bench-only and has no drive path.
  `drive` is the same file built with `-DDRIVE_ENABLED -DDRIVE_CAP_PCT=<n>`
  (`<n>` is the boot cap and must be a step in `mibot::CAP_STEPS`: 5, 10, 20, 30,
  40; the cap is changed on the device from there); it is the only build that can
  send drive frames. Flash it only under the
  rules in `docs/SAFETY.md`.
- The version shown on the splash is `FW_VERSION` in `firmware/src/version.h`.
  The project owner bumps it by hand. Never change it automatically.
- Display and touch: TFT_eSPI 2.5.43 with the T-Display-S3 parallel setup in
  build flags, SensorLib 0.2.0 (CST816). Touch raw (x, y) maps to landscape as
  `lx = y`, `ly = 170 - x`. The home pad reports raw y of 360.
- Serial logging: opening the ESP32-S3 USB port resets the chip, even with
  DTR/RTS set low first. A screen flicker was this. **Never open the port while
  the robot can move**: the reset drops the BLE link and the robot keeps its last
  drive command (this happened in the first drive test). See `docs/SAFETY.md`.
- Every frame sent and received is hex-logged with a millisecond timestamp.
  Read that log before changing BLE behavior.
- Heartbeat: the robot pauses it for about 1.7 s around each battery frame, so
  the watchdog limit is 3 s (see `docs/PROTOCOL.md`).

## Stage status

Stages 0 to 5 are verified on hardware: display and touch, BLE session, the
joystick UI, the `drive` build driving the robot, and the on-device speed cap
(V0.0.5: steps of 5, 10, 20, 30 and 40 %, boot cap 20 %, which is about the
minimum that moves the robot on carpet; tap to lower, 0.5 s hold to raise one
step). Every connect sends NEUTRAL first. Keep the ladder in `docs/SAFETY.md` for any change that raises the cap:
exact frames shown and confirmed, hand on the power switch.

Known open hazard: a link drop or controller reset leaves the robot on its last
drive command until a NEUTRAL arrives (verified). There is no firmware fix for the
reboot window; the mitigations are the cap and the robot's power switch.

Accepted limitation: link-drop and reset hardening (a bounded NEUTRAL-only
recovery connect, a "robot may still be moving" banner, a reset-reason line, a
controller low-battery warning, an interlock relay) was considered and
deliberately not built. The owner accepts the current level of safety for this
small hobby robot, which can be unplugged at any time. Do not add that work
unprompted. If the cap is raised or the robot changes, revisit it.
