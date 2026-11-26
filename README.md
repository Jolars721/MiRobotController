# MiRobotController

Open documentation of the Bluetooth LE control protocol used by the Xiaomi / iqi
"Mi Robot Builder Rover" (controller brick label `jmjqr03iqi`, BLE name `Mibot`),
plus a standalone ESP32-S3 touch-screen controller firmware built on it.

This repository has two goals:

1. **A public reference** for how the robot's BLE protocol works, how it was
   figured out, and what is still unknown.
2. **Working firmware** that drives the robot from a specific ESP32-S3 touch
   display board, without the vendor app or a phone.

> **Project status: early.** The protocol notes are verified on hardware.
> The firmware has not been written or run yet. See [Status](#status).

## Read this first: safety

The robot **keeps executing the last drive command it received**. It has no
command timeout, and disconnecting does not stop it. Keep a physical power
switch within reach, test with the robot lifted off the ground, and always end
movement with the explicit neutral frame. Read [docs/SAFETY.md](docs/SAFETY.md)
before sending anything to a real robot.

## Status

| Capability | Status |
|---|---|
| Connect, handshake, hello burst, heartbeat | Verified on hardware |
| Tank drive (per-track speed) and stop | Verified on hardware |
| Battery voltage, volume read/write, motor-port presence | Verified on hardware |
| Host-side move sequences (timed drive steps) | Verified (PC tool) |
| ESP32-S3 firmware | Not started |
| On-robot downloaded programs | Parked: behavior not understood, unsafe to use |
| Firmware update, balance/PID, calibration modes | Deliberately not implemented. Never send. |

"Verified" means observed working on a real robot. Anything not marked verified
should be treated as unknown. The documents say so explicitly where it matters.

## Repository layout

| Path | Contents |
|---|---|
| `docs/SAFETY.md` | Hazards and the rules every tool and UI must follow |
| `docs/PROTOCOL.md` | Frame format, session flow, known frames, test vectors *(in progress)* |
| `docs/INVESTIGATION.md` | How the protocol was found, and what remains unknown *(in progress)* |
| `tools/python/` | PC command-line client and sequence runner *(in progress)* |
| `firmware/` | ESP32-S3 PlatformIO project *(planned)* |
| `test/` | Offline tests built from real logged frames *(in progress)* |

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
