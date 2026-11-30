# On-device UI plan

Design for the touch-screen controller. The UI is built in layers: the screen
layout is fixed from the start, and elements are switched on as the matching
functionality is verified. Every rule in [SAFETY.md](SAFETY.md) applies.

Status labels follow the rest of the docs: *verified*, *inferred*, *unknown*.

## Target hardware

- LilyGo T-Display-S3, touch version: ESP32-S3, 170 x 320 ST7789 display on an
  8-bit parallel bus, CST816 capacitive touch (I2C).
  - Flash and PSRAM: **verified** with `esptool flash_id`: 16 MB quad flash,
    8 MB embedded PSRAM, so `qio_opi` with `default_16MB.csv`.
  - Touch pins (SDA 18, SCL 17, IRQ 16, RST 21) and the CST816 controller:
    **verified** (stage 0 test, serial log). Display pins and the 8-bit
    parallel TFT_eSPI config: **verified** by eye (screen shows the test text
    and updates on touch).
- **The one button is not a GPIO.** It is the capacitive "home" pad on the
  touch panel, below the screen. The touch controller reports it as a touch
  at raw (x=85, y=360), which is outside the 320 px screen
  (`setCenterButtonCoordinate(85, 360)`). **Verified** on this unit with the
  stage 0 test: the pad reported exactly `tx=85 ty=360`, and screen touches
  reported ty from about 8 to 313. The BOOT and second user keys are not
  reachable and are not used.

## Principles

1. **One joystick is the only drive input.** No sliders, no second control.
2. **The UI never builds frames.** It produces a normalised stick position
   (x, y in -1.0 to 1.0) and a held/not-held flag. The protocol layer applies
   the speed cap, the time cap and the whitelist, and it builds the frame.
3. **Fail to NEUTRAL.** Any doubt means NEUTRAL: finger lift, touch controller
   error, screen change, link loss, STOP.
4. **Drive is disabled until it is earned.** The joystick is inert (greyed)
   until the handshake and the mode 7 acknowledgment have both arrived.
5. **Landscape, 320 x 170.** The stick is operated by one thumb.

## Layout (landscape, 320 x 170)

```
+--------------------------------------------------+
| BLE state | heartbeat | battery mV      cap  30% |  status strip (~24 px)
+--------------------------------------------------+
|                                                  |
|                  ( joystick )                    |  stick area
|                                                  |
|      [ STOP  (button) ]                          |
+--------------------------------------------------+
```

- **Status strip:** connection state, heartbeat health, battery in mV only
  (no percentage), current speed cap.
- **Stick area:** a ring whose edge represents the cap, not the robot's
  maximum. Full deflection sends the cap and no more. A dead zone at the
  centre snaps to NEUTRAL. The knob springs back to centre on release.
- **STOP:** always on screen as a label and touch target.

## The one button

Proposal: the capacitive home pad is **STOP**.

- It sits outside the stick area at a fixed spot, so a thumb can find it
  without looking and it can never be hit by dragging the stick.
- Press sends NEUTRAL 3 to 4 times, about 150 ms apart, and puts the UI in a
  "stopped" state. The stick stays inert until the user touches a deliberate
  "re-arm" target.
- Connecting is a deliberate touch. The firmware starts idle ("NOT CONNECTED"),
  never connects by itself and never reconnects in a loop.
- **Limitation:** the pad is part of the touch controller, so it is not
  independent of the screen. If the controller hangs, both the pad and the
  stick stop reporting. The stick therefore treats "no touch data" as
  finger-up, and the firmware must detect a stalled controller and send
  NEUTRAL. The robot's own power switch remains the only hardware-independent
  stop.

## Behaviour of the stick

| Event | Result |
|---|---|
| Finger down in stick area | Stick active, drive frames sent at a fixed rate |
| Finger moves | (x, y) updated, scaled so full deflection = cap |
| Finger up | NEUTRAL immediately, then the 3 to 4 repeat |
| Touch read error or no touch events for a short timeout | NEUTRAL |
| Heartbeat gap above about 3 s | NEUTRAL, disconnect, show "LINK LOST". No auto-reconnect. |
| STOP pressed | NEUTRAL x3 to 4, stick inert until re-armed |
| Held continuously | The time cap in the protocol layer ends the drive |

How (x, y) maps to the two motor bytes is a protocol-layer question and is
*unknown* until verified on hardware. Remember that motor byte `0x00` is full
speed forward, so the UI must never reason in raw bytes.

## Build-up plan

Elements are added as the functionality behind them is verified.

| Stage | Adds | Gate |
|---|---|---|
| 1 | Status strip and STOP, BLE scan and connect, no drive | Brain off the robot, bench only |
| 2 | Heartbeat and battery mV in the strip | Telemetry verified on the bench |
| 3 | Joystick drawn but inert, speed cap shown | Mode 7 acknowledgment seen |
| 4 | Joystick live at a tiny cap (about 6 %) | Exact frame bytes shown and confirmed, robot lifted, hand on the power switch |
| 5 | Cap raised in steps (12 to 15 %, then the default) | One change at a time, NEUTRAL after each |
| 6 | Volume and mode controls | Verified on hardware |

## Stage 1 firmware (`firmware/src/stage1.cpp`)

Status: a first version ran against the brick on the bench (connect, handshake,
hello burst and mode 7 ack all worked). It reconnected in an endless loop after
a heartbeat gap, which was a design mistake. The version described here fixes
that, and the heartbeat limit is now 3 s. On the bench it connected, reached
mode 7 and held the link for 60 s with no drops (verified).

- Bench only, brick off the robot. The only frames it can send are handshake,
  mode 7 and NEUTRAL. `drive()` is not called anywhere in this file.
- BLE runs in its own task, so touch and drawing never block on a scan or
  connect. Sequence: scan for `Mibot` (name or NUS service), connect, subscribe,
  handshake, wait for the hello burst, wait 3 s, mode 7 (one retry), then run.
- Starts idle. A touch starts a connect with at most 3 attempts (backoff 1 s,
  then 2 s). After that it stops in "LINK FAILED" and waits for another touch.
- Heartbeat gap above 3 s (the robot normally pauses ~1.7 s around battery frames): NEUTRAL, disconnect, stop in "LINK LOST". It does
  not reconnect by itself.
- Serial log has millisecond timestamps, plus MTU and connection parameters on
  connect, and the heartbeat and battery-frame gap when a link is declared lost.
- Task watchdog (20 s) covers both the UI loop and the BLE task. A hang reboots.
- STOP on the home pad sets the "stopped" state and sends NEUTRAL four times.
  A screen touch re-arms. Nothing is armed to drive yet, so this only proves
  the path.
- Every sent and received frame is hex-logged to serial, with received frames
  checked for header, trailer and XOR.
- Status text always carries a label, never colour alone.

## Stage 3 (joystick UI, sends nothing)

Status: verified on the bench (splash, inert-until-connected, connect, stick
tracking and numbers, home-pad drop, re-arm). Same file as stage 1
(`firmware/src/stage1.cpp`).

- **Splash:** "MiRobot Controller" and the version for about 1.5 s at power-up.
  The version string is `FW_VERSION` in `firmware/src/version.h`. The project
  owner bumps it by hand.
- **Layout (320 x 170):** status strip on top (state, battery mV, heartbeat);
  left column cap (30 %), robot volume, tries; the stick ring in the middle;
  right column stick state and numbers; bottom line with the hint and
  "STOP: home pad".
- **Stick:** ring radius 48 px, dead zone 12 %, spring back to centre. A drag
  must begin inside the ring, so sliding in from outside does nothing. The ring
  and knob are drawn in an off-screen sprite, so no flicker.
- **Inert until earned:** the ring is grey with a hollow knob and says INERT
  until the mode 7 ack arrives (state LINK OK) and the UI is not stopped. Then
  it says READY, and HELD while a finger is on it.
- **Numbers:** x and y (-1 to 1, y up, after the dead zone) and "out", which is
  the stick magnitude times the 30 % UI cap. Full deflection reads 30 %. These
  are logged to serial at 5 Hz. **Nothing is sent**: there is no drive path in
  the firmware yet, and the track mixing is still undefined.
- Touching the home pad drops the stick at once.

## Stage 4 (the stick drives, `drive` env)

Status: verified on a real robot at 6 % and 20 % caps. Built from the same `stage1.cpp` with
`-DDRIVE_ENABLED -DDRIVE_CAP_PCT=<n>`. The `stage1` env has no drive path at all
(checked: the string `tx drive` is absent from its binary).

- **Mixing:** arcade mix, see [PROTOCOL.md](PROTOCOL.md#stick-mixing-controller-side-stage-4).
  The pure function and its vectors are tested on a PC.
- **One gate owns every drive frame.** It runs in the BLE task. The UI only
  publishes the stick as track percents and a held flag.
  - Frames go out at 5 Hz, only while the stick is held, the link is READY and
    the UI is not stopped.
  - UI data older than 400 ms means NEUTRAL (a hung UI cannot keep driving).
  - A continuous hold longer than 10 s sends NEUTRAL and shows LIFT. Lift the
    finger and touch again to continue.
  - A lifted finger, STOP, heartbeat loss, a link drop or session end all send
    NEUTRAL four times.
  - Every connect sends NEUTRAL four times after the mode 7 ack, before the
    stick can arm. Found in the first drive test: after a controller reset the
    robot's tracks kept running through the reconnect until a NEUTRAL arrived.
- **Cap:** set by `DRIVE_CAP_PCT` in the `drive` env and applied in
  `mibot::drive`, below the UI. It was 6 % for the first drive test (stick
  vectors verified on the robot at 6 %) and was raised to 20 % at V0.0.4 at the
  project owner's request. Raising it is always a deliberate, separate step.
- **Observed speed (verified):** at the 20 % cap the robot moves on carpet,
  but only barely. About 20 % is therefore the minimum cap that moves this
  robot on carpet. Hard floors and lifted-track tests need less (6 % is a
  visible creep with the tracks in the air).
- **On screen:** the splash adds "DRIVE BUILD cap 20%", the stick says LIVE
  (DRIVE while held) instead of READY, and the bottom line says "stick DRIVES".

## Stage 5 (speed cap on the device, `drive` env)

Status: verified on a real robot (V0.0.5): tap to lower, 0.5 s hold to raise one step, one step per press, buttons inert during a drive, "out" tracks the cap. No issues seen by the project owner.

- **Steps:** 5, 10, 20, 30 and 40 %. Deliberately coarse, because below about
  20 % the robot does not move on carpet. 40 % is the protocol hard cap and the
  top step. The step functions live in `protocol.h` and are tested on a PC.
- **Boot:** the cap starts at 20 % (`DRIVE_CAP_PCT`, which must be a step) and is
  never remembered across a reset.
- **Lowering:** tap "-" under the cap value. One tap is one step, at once.
- **Raising:** press and hold "+" for 0.5 s. A fill bar shows the progress. That
  takes **one** step. The finger must lift and press again for the next step.
  Sliding a finger onto a button does nothing.
- **Locked while the stick is held**, and a press on a cap button never counts
  as a connect or re-arm touch.
- **Scale:** full stick deflection always equals the current cap, and the "out"
  number follows it. STOP does not change the cap.
- **Layers:** the UI changes the cap value. The gate re-checks that it is a
  valid step on every frame (an invalid value falls to 5 %), `mibot::drive`
  clamps to it, and the protocol layer still clamps at 40 %.
- **Left column layout** (drive build): CAP label, value, "-" and "+" buttons,
  then VOL and TRY.

## Open questions

- Exact raw coordinates the home pad reports on this unit, and whether it
  reports while a finger is also on the screen.
- Touch sample rate and how to detect a stalled touch controller.
- Drive frame rate that the robot tolerates (*unknown*).
- Joystick mapping to the two motor bytes (*unknown*).
