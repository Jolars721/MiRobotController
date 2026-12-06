# Safety

This protocol drives motors with no safety net on the robot's side. These rules
come from problems seen during testing. They apply to every tool, firmware build
and UI in this repository, and to any code you write against the protocol.

## Hazards

1. **The robot latches its last drive command.** There is no timeout, and
   disconnecting does not stop it. If the link drops mid-move, or the controller
   resets, the robot keeps moving (verified on the bench) until a NEUTRAL
   arrives.
2. **A wrong byte can mean full speed.** In a drive frame, `0x80` is stopped,
   values below it are forward (`0x00` is full speed) and values above it are
   reverse (`0xFF` is full speed). A frame with a motor byte of `0x00` is not
   "off". It is full speed forward.
3. **Easy-to-make mistake:** `55 02 02 00 80 80 00 ...` is **not** neutral. Its
   left-track byte is `0x00`. During testing this frame caused a full-speed
   runaway and strained a motor. The neutral frame is
   `55 02 02 00 80 00 80 ...` (see [PROTOCOL.md](PROTOCOL.md) for the byte layout).
4. **Some frames are dangerous or not understood.** A firmware/sound update
   mode, a PID/balance frame, calibration modes, and the on-robot program mode
   are not safe to use. The program mode in particular once made both motors
   run fast in reverse, in repeating bursts, until stopped.

## Rules for any tool or UI

1. **End every motion with NEUTRAL.** Send it 3 to 4 times, about 150 ms apart.
   Also send it on error, disconnect, user cancel and shutdown, if the link is
   still up. **Also send it on every connect**, right after the mode 7
   acknowledgment and before arming any control. A dropped link does not stop
   the robot, and a reconnect, the handshake and mode 7 do not either (verified
   on the bench), so a new session can start with the tracks still running.
2. **Whitelist frames.** Only build frames that are verified: handshake, modes
   1, 7 and 0x0B, volume 1 to 15, drive and neutral. There must be no builder or
   code path for firmware update, PID, calibration, or on-robot programs. Refuse
   volume 0.
3. **Cap speed.** Default cap 40 %. A lower default (about 30 %) is better for a
   UI. Raising the cap should need a deliberate, separate action. Around 6 % is
   a barely visible creep. 12 to 15 % is slow and clearly visible. On carpet
   about 20 % is the least that moves the robot. The on-device UI uses steps of
   5, 10, 20, 30 and 40 %, boots at 20 %, lowers with a tap and raises with a
   0.5 s press-and-hold, one step per press.
4. **Cap time** for scripted motion: 10 s per step and 60 s total.
5. **Dead-man control.** Send drive frames only while the user is actively
   holding the control. On release, send NEUTRAL immediately.
6. **Always show a STOP control** that sends NEUTRAL several times.
7. **Watch link health.** In mode 7 the robot sends a heartbeat about every
   225 ms. If none arrives for more than about 3 s, send NEUTRAL and tear down
   the connection. Do not reconnect automatically: tell the user and wait for
   them to start a new, bounded connect attempt. The limit must stay above the
   roughly 1.7 s heartbeat pause seen around battery frames (see
   [PROTOCOL.md](PROTOCOL.md)).
8. **Do not invent telemetry.** Battery readings are known only in millivolts.
   There is no verified percentage mapping or safe low-battery threshold.

## Rules for testing on a real robot

1. **Lift the robot** so the tracks are off the ground, and keep a hand near the
   physical power switch.
2. **Bench first, without motors.** Remove the controller brick from the robot
   and verify connection, handshake and telemetry before any motor can move.
3. **Show the exact bytes first.** Before sending any drive frame, print the
   full frame (with checksum) and the expected result, and confirm it.
4. **Climb a ladder.** Start at a tiny deflection (about 6 %), then 12 to 15 %,
   one change at a time. Always follow each step with NEUTRAL.
5. **Check your frames against the test vectors** in [PROTOCOL.md](PROTOCOL.md)
   before connecting to a robot.
6. **Only one BLE central can connect at a time.** Close phone apps before
   testing.
7. **Never open a serial monitor, or run any tool that opens the controller's
   USB port, while the robot can move.** Opening the port resets the ESP32,
   which drops the BLE link, and the robot keeps its last drive command. This
   happened on the bench in the first drive test (verified). Capture logs only
   with the robot stopped, or with the brick off the robot. Do not rely on log
   capture during a live drive.

## Known limitations of the controller firmware

- If the BLE link drops, or the controller resets, while the robot is driving,
  the robot keeps its last drive command until a NEUTRAL arrives. The firmware
  sends NEUTRAL on every new connect, but it cannot send anything while it is
  down or reconnecting. Nothing in the firmware recovers automatically from a
  drop.
- Mitigations in place: a low speed cap, the 10 s hold limit, NEUTRAL on every
  connect, and the robot's own power switch.
- Not implemented, by choice: a bounded NEUTRAL-only recovery connect after a
  drop or reset, a "robot may still be moving" banner, controller low-battery
  warning, and a hardware interlock. Anyone using this firmware on a robot that
  is heavier, faster or more dangerous than this small one should add them.

## Reporting a problem

If you find a frame that behaves unexpectedly or unsafely, open an issue with
the exact bytes, the robot state, and what you observed. Please do not include
device addresses or other personal data.
