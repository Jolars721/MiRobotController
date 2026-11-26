# Investigation notes

How the protocol in [PROTOCOL.md](PROTOCOL.md) was found and verified, what went
wrong along the way, and what is still unknown. The aim is that someone else can
judge how much to trust each claim, and extend the work safely.

This repository contains findings only. No vendor software, binaries or
decompiled code are included. See [ACKNOWLEDGMENTS.md](../ACKNOWLEDGMENTS.md).

## Approach

The work had two stages, deliberately kept apart:

1. **Static analysis** of the vendor's Android app to recover the BLE service
   layout, frame format and command set. The app was **never installed or run**.
   It was treated as untrusted input throughout.
2. **Hardware verification**, one small step at a time, to confirm or reject each
   finding on a real robot before relying on it.

Static analysis produced hypotheses. Only the hardware stage produced the
*verified* labels used in these docs.

## Stage 1: static analysis

- The app's protocol logic lives in a native library (the app is built on the
  Cocos2d-x game engine), not in readable Java. The analysis therefore worked on
  the compiled ARM code.
- Tooling: [REA](https://github.com/morluto/rea) did most of the heavy lifting for
  inspecting the binary, tracing how frames are assembled, and following
  references from the UI handlers to the byte-level code. Small throwaway scripts
  using Capstone and pyelftools were used for targeted checks of the machine code.
- What this stage recovered:
  - the Nordic UART transport and the 20-byte frame shape (header `0x55`,
    trailer `0xAA`, XOR checksum over bytes 0 to 17);
  - the group/type/flag layout and the command families (handshake, mode
    change, volume, drive, firmware update, PID/balance, program download);
  - the mode numbers, including the ones that were later deliberately never used.
- What it could **not** settle: exact numeric scales, units and timing, and which
  paths are safe. Several things that looked clear in code behaved differently on
  the robot (see [Findings that surprised us](#findings-that-surprised-us)).

## Stage 2: hardware verification

Every frame type was introduced through the same ladder, and nothing was skipped:

1. **Scan and connect only.** Confirm the advertised name, the NUS service and
   the characteristics. No writes.
2. **Handshake.** Confirm the hello burst, and compare the volume byte with the
   robot's actual setting.
3. **Harmless writes first.** Volume changes (audible, easy to confirm, persistent)
   and mode changes with their acknowledgments.
4. **Neutral.** Send the stop frame and confirm nothing moves.
5. **Tiny drive deflections** on one track at a time, robot lifted off the ground,
   with a hand on the power switch. Check direction and which byte is which track.
6. **Climb gradually:** about 6 %, then 12 to 15 %, then both tracks, then pivots.
7. **Host-side sequences** built from verified drive frames, always ending in
   neutral.

Rules applied during testing (these became [SAFETY.md](SAFETY.md)):

- print the exact bytes, with checksum, and the expected result before every drive
  frame;
- change one thing at a time;
- keep speed and time caps in every tool;
- never send a frame that has not been verified.

Offline unit tests were built from **real logged frames**, so the test vectors in
[PROTOCOL.md](PROTOCOL.md#test-vectors) are observations, not just what the code
happens to produce.

## Findings that surprised us

These are the reasons for the safety rules:

- **The robot latches its last drive command.** There is no timeout, and
  disconnecting does not stop it. Stopping requires sending an explicit neutral
  frame.
- **Neutral is not "all zeros" and is easy to get wrong.** A drive frame with a
  stray `0x00` in a motor byte means full speed forward. One mistyped frame of
  this kind caused a full-speed runaway and strained a motor. The test suite now
  includes a check that guards the neutral frame.
- **On-robot programs do not use the live-drive scale.** Downloading and running a
  stored program works mechanically. But a program step built with the speed
  value that gives a slow forward in live drive made both motors run fast in
  reverse in repeating bursts. The direction and speed encoding in program steps,
  and the meaning of the time field, are not understood. This path was parked and
  is not implemented.
- **Weak signal looks like a software bug.** With a PC Bluetooth adapter at a very
  weak signal (around -95 dBm), connects and notifications stalled. Retry with
  backoff fixed it, which is why reconnection logic and a heartbeat watchdog are
  design requirements and not extras.
- **Heartbeats are mode-dependent.** They appear in drive mode and stop in the
  program mode, so they are used as the link-alive signal only in drive mode.

## What a firmware author should do with this

- Port the pure frame builders and parsers first, and check them against the
  test vectors on a PC before any hardware is involved.
- Keep the frame whitelist, speed cap and neutral-on-any-error behavior in the
  lowest layer, below the UI, so no UI path can bypass them.
- Bring the device up without motors, then with a lifted robot, then test link
  loss (unknown behavior) last and with the power switch in reach.

## Open questions

These are the best places to contribute:

1. What the robot does when the BLE link drops while it is moving.
2. A safe low-battery threshold, and how battery voltage maps to charge.
3. The motor-step encoding in on-robot programs.
4. Meaning of the undecoded telemetry bytes and the hello-burst frames.
5. Which port byte in the `ca` frame corresponds to which motor.

## Reproducing or extending this work

- Treat any vendor app as untrusted. Analyze it statically, in an isolated
  environment, and do not install or run it on a device you care about.
- Keep captures and notes free of personal data and device addresses. Do not
  commit vendor binaries or decompiled output.
- Label every new claim *verified*, *inferred* or *unknown*, and record how it
  was observed.
