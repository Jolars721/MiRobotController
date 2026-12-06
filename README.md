# MiRobotController

Open documentation of the Bluetooth LE control protocol used by the Xiaomi / iqi
"Mi Robot Builder Rover" (controller brick label `jmjqr03iqi`, BLE name `Mibot`),
plus a standalone ESP32-S3 touch-screen controller firmware built on it.

This repository has two goals:

1. **A public reference** for how the robot's BLE protocol works, how it was
   figured out, and what is still unknown.
2. **Working firmware** that drives the robot from a specific ESP32-S3 touch
   display board, without the vendor app or a phone.

> **Project status: early.** The protocol notes and the ESP32-S3 controller
> firmware (V0.0.5) are verified on one small robot. Volume and mode controls
> on the device are not built yet. See [Status](#status).

## Read this first: safety

The robot **keeps executing the last drive command it received**. It has no
command timeout, and disconnecting does not stop it. Keep a physical power
switch within reach, test with the robot lifted off the ground, and always end
movement with the explicit neutral frame. Read [docs/SAFETY.md](docs/SAFETY.md)
before sending anything to a real robot.

**Known open hazard:** if the Bluetooth link drops, or the controller resets,
while the robot is driving, the robot keeps its last drive command until a
neutral frame arrives (verified). The firmware cannot recover from this by
itself. Mitigations are a low speed cap and the robot's power switch. Use this
only on a robot you can switch off or unplug at any moment.

## Status

| Capability | Status |
|---|---|
| Connect, handshake, hello burst, heartbeat | Verified on hardware |
| Tank drive (per-track speed) and stop | Verified on hardware |
| Battery voltage, volume read/write, motor-port presence | Verified on hardware |
| Host-side move sequences (timed drive steps) | Verified (PC tool) |
| C++ protocol header (`firmware/lib/mibot_protocol`) | Passes host tests on a PC and is the frame layer of the ESP32 firmware (verified on a robot). |
| ESP32-S3 firmware (`drive` build, V0.0.5) | On-device joystick drives the robot over BLE: arcade mix, speed cap selectable on the device (5, 10, 20, 30, 40 %; boots at 20 %), STOP on the touch home pad, NEUTRAL on every connect. **Verified on a robot.** Plan in [docs/UI.md](docs/UI.md). |
| On-robot downloaded programs | Parked: behavior not understood, unsafe to use |
| Firmware update, balance/PID, calibration modes | Deliberately not implemented. Never send. |

"Verified" means observed working on a real robot. Anything not marked verified
should be treated as unknown. The documents say so explicitly where it matters.

## Repository layout

| Path | Contents |
|---|---|
| `docs/SAFETY.md` | Hazards and the rules every tool and UI must follow |
| `docs/PROTOCOL.md` | Frame format, session flow, known frames, test vectors |
| `docs/INVESTIGATION.md` | How the protocol was found, and what remains unknown |
| `tools/python/` | PC command-line client, sequence runner and their tests |
| `firmware/lib/mibot_protocol/` | Header-only C++ frame builders and parsers (no BLE, no Arduino) |
| `firmware/` | ESP32-S3 PlatformIO project (LilyGo T-Display-S3 touch) |
| `test/cpp/` | Host-side C++ tests that check the header against the vectors in `docs/PROTOCOL.md` |

## Quick start (PC tool)

Requirements: Python 3.10+, `pip install -r tools/python/requirements.txt`, Bluetooth on,
the robot powered, and nothing else connected to it (BLE allows one central, so close phone apps).
Run these from `tools/python/`. Read [docs/SAFETY.md](docs/SAFETY.md) first.

```
python mibot_cli.py info                       # volume, battery mV, motor ports
python mibot_cli.py volume 8                   # 1..15 (0 is refused on purpose)
python mibot_cli.py stop                       # send neutral
python mibot_cli.py drive 15 15 1              # LEFT RIGHT SECONDS, percent, + = forward (asks to confirm)
python mibot_cli.py run examples/first_run.txt --dry-run   # preview a sequence, sends nothing
python mibot_cli.py run examples/first_run.txt             # run it (asks to confirm)
```

Motor commands print the exact frames and ask for confirmation. Speed is capped at 40 % and
every move ends with the neutral frame. The robot plays a chime on connect and a two-tone beep
on disconnect, both normal.

## Firmware (ESP32-S3 touch controller)

Target board: LilyGo T-Display-S3, touch version (16 MB quad flash, 8 MB PSRAM).
Toolchain: [PlatformIO](https://platformio.org/) with the Arduino framework. Run
from `firmware/`. Read [docs/SAFETY.md](docs/SAFETY.md) and
[docs/UI.md](docs/UI.md) first.

| Env | What it does | Can move the robot? |
|---|---|---|
| `hwtest` | Display, touch and home-pad test only. No Bluetooth. | No |
| `stage1` | Splash, status strip, bounded BLE connect, handshake, heartbeat, battery, joystick UI. | **No**, it has no drive path |
| `drive` | Same as `stage1`, plus the stick sends drive frames. | **Yes** |

```
pio run -e stage1 -t upload      # safe bench build
pio run -e drive  -t upload      # can drive the robot
```

`drive` boots with a speed cap set by `-DDRIVE_CAP_PCT=<n>` in
`firmware/platformio.ini` (default 20). `<n>` must be one of 5, 10, 20, 30 or 40.
On the device, tap the cap to lower it and press and hold for 0.5 s to raise it
one step. The touch home pad is STOP. Every connect sends neutral first.

Flash `drive` only with the robot lifted, a hand on the power switch, and the
rules in [docs/SAFETY.md](docs/SAFETY.md) read. Do not open a serial monitor
while the robot can move: opening the port resets the ESP32, drops the Bluetooth
link, and the robot keeps its last command.

## Running the tests (no robot needed)

```
cd tools/python && python -m unittest discover -s tests -v
```

C++ (needs a compiler; from the repo root in an MSVC developer prompt):

```
cl /nologo /EHsc /std:c++17 /W4 /I firmware\lib\mibot_protocol test\cpp\test_protocol.cpp /Fe:test_protocol.exe
test_protocol.exe docs\PROTOCOL.md
```

Both suites read the test vectors from `docs/PROTOCOL.md` and fail if the docs and the code disagree.

## How the protocol was found

Static analysis of the vendor Android app (never installed or run), followed by
cautious, one-step-at-a-time verification on a real robot. No vendor software or
decompiled code is included here, only the resulting findings. See
[ACKNOWLEDGMENTS.md](ACKNOWLEDGMENTS.md) for the tooling credited, and the
disclaimer that this is independent interoperability research, unaffiliated with
the manufacturer.

## Contributing

Protocol corrections and additional hardware observations are welcome. Because a
wrong drive frame can make the robot run away, please:

- mark every claim as verified, unverified or unknown, and say how it was observed;
- never add builders or UI for frames outside the verified whitelist
  (see [docs/SAFETY.md](docs/SAFETY.md));
- keep captures free of personal data, and do not commit device addresses.

## License

[MIT](LICENSE)
