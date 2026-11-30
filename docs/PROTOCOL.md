# Protocol reference

BLE protocol of the Xiaomi / iqi "Mi Robot Builder Rover" controller brick
(label `jmjqr03iqi`, BLE name `Mibot`).

**Evidence labels.** *Verified* means observed working on a real robot (brain
with motors attached, robot lifted off the ground). *Inferred* means derived from
static analysis of the vendor app and not tested. *Unknown* means not understood.
Read [SAFETY.md](SAFETY.md) before sending any frame to a robot.

## Transport (verified)

- The robot is a BLE peripheral advertising the name `Mibot` and the Nordic UART
  Service (NUS). Find it by **name or service UUID**. Its address is a random
  address, so do not hardcode one.

  | Role | UUID | Direction |
  |---|---|---|
  | Service | `6e400001-b5a3-f393-e0a9-e50e24dcca9e` | |
  | RX characteristic | `6e400002-b5a3-f393-e0a9-e50e24dcca9e` | host writes (write and write-without-response both work) |
  | TX characteristic | `6e400003-b5a3-f393-e0a9-e50e24dcca9e` | robot notifies; enable notifications (CCCD) first |

- With the default ATT MTU of 23 there are exactly 20 payload bytes, so **every
  frame is 20 bytes**. Do not negotiate a larger MTU.
- Preferred connection parameters reported by the robot: 20 to 75 ms interval,
  slave latency 0, supervision timeout 4 s.
- Only one central can be connected. A connected phone or PC blocks other hosts.
- Connections stall or fail at weak signal. Retry with backoff.
- The robot plays a chime on connect and a two-tone, error-like beep on
  disconnect. Both are normal.

## Frame format (verified, both directions)

```
[0]=0x55  [1]=group  [2]=type  [3]=flag  [4..17]=payload (zero padded)  [18]=XOR(bytes 0..17)  [19]=0xAA
```

Discard received frames whose header, trailer or XOR is wrong.

## Session flow (verified)

1. Connect and subscribe to TX notifications.
2. Write the **handshake**. The robot replies within about 1 s with a *hello
   burst* (see [Telemetry](#telemetry)).
3. Wait about 3 s, then write **mode 7** (joystick/drive). The robot acknowledges
   with `55 01 05 01 07 ...`.
4. Send **NEUTRAL** (4 times, about 150 ms apart) as soon as mode 7 is
   acknowledged, before any drive frame. The robot keeps its last drive command
   across a dropped link, a reconnect, the handshake and mode 7, so a new
   session can inherit a running robot (verified on the bench: tracks kept
   running through a controller reset and reconnect until a NEUTRAL arrived).
5. In mode 7 the robot sends a **heartbeat** about every 225 ms.
6. Stream **drive frames** while moving, at 4 to 7 Hz (150 to 250 ms intervals
   worked). End with NEUTRAL.

The handshake is needed after every connect, and mode 7 is needed before drive
frames take effect.

## Commands (verified)

| Purpose | Frame (hex, 20 bytes) | Notes |
|---|---|---|
| Handshake | `55 01 01 00 00*14 55 AA` | |
| Set mode M | `55 01 05 00 M 00*13 xor AA` | ack `55 01 05 01 M ...`. Modes used: `01` idle, `07` drive, `0B` stop/exit |
| Set volume N | `55 02 03 00 N 00*13 xor AA` | N is 1 to 15, never 0. Robot plays a melodic confirmation. Persists across reconnects. |
| Drive | `55 02 02 00 R 00 L 00*11 xor AA` | mode 7 only. See below. |

`00*n` means n zero bytes.

### Drive frame

- Byte 4 (`R`) is the **right** track and byte 6 (`L`) is the **left** track.
  Byte 5 and the rest of the payload are zero.
- `0x80` is stopped. Values below `0x80` are forward (`0x00` is full speed).
  Values above `0x80` are reverse (`0xFF` is full speed). The scale is roughly
  linear.
- Percent to byte, with positive meaning forward:
  `byte = clamp(128 - round(pct * 128 / 100), 0, 255)`.
  Examples: 15 % forward is `0x6D`, 15 % reverse is `0x93`, 12.5 % is `0x70`.
- Observed behavior: 6 % (`0x88` reverse) is a barely visible creep or twitch.
  12.5 to 15 % is slow and clearly visible.
- Pivot right is left track forward plus right track reverse. Pivot left is the
  opposite.

**NEUTRAL** is `55 02 02 00 80 00 80 00*11 55 AA`. Send it 3 to 4 times at the end
of every move. The robot latches the last drive command, so stopping the stream
does not stop the robot.

> `55 02 02 00 80 80 00 ...` is **not** neutral. See [SAFETY.md](SAFETY.md).

## Telemetry

All frames below arrive on TX and were observed on hardware.

| Frame | Meaning | Status |
|---|---|---|
| `55 01 04 01 00 VV 01 ...` | Hello: current volume is byte 5 | Verified |
| `55 02 06 00 c8 .. [8][9] ..` | Battery in millivolts: `(b8 << 8) \| b9`. About 10.9 to 11.0 V at rest, about 10.92 V under load. | Verified |
| `55 02 06 00 ca ...` (mode 7) | Motor-port presence: bytes 13 and 14 are `0x2C` when a motor is connected to that port and `0xFF` when none is. | Verified. Which byte is which port is unconfirmed (byte 13 is probably left). |
| `55 01 02 00 ...` | Heartbeat, about every 225 ms. Stops in the program mode. Seen from an ESP32 central right after the handshake, **before** mode 7, as well as in mode 7. | Verified (both modes, ESP32 bench) |
| Heartbeat gap | With an ESP32 central (ATT MTU 23, 75 ms connection interval), in mode 7 the battery frame (`c8`) repeats about every 8.5 s, and the heartbeat pauses for about 1.7 s around it (timestamped: last heartbeat at 55155 ms, battery at 55455 ms, next heartbeat at 56880 ms). This tripped a 1.5 s watchdog in every session. A later run with a 3 s limit held the link for 60 s across four battery frames with no loss (battery frames about 10 s apart, longest heartbeat gap about 1.73 s, and the gap grew by one connection interval, 75 ms, on each of three successive pauses, so keep watching it). Heartbeats otherwise arrive every 150 to 600 ms. The `ca` ports frame arrives about once a second. Whether the pause is the robot's normal behavior or an effect of the central is not established, but nothing was being written during the gap. | Verified on the ESP32 bench, cause unknown |
| `55 01 05 01 M ...` | Mode acknowledgment | Verified |
| `55 01 07 00 15 2a 32 00 01 44 08 ...` | Hello burst, version or ID-like | Unknown |
| `55 01 06 00/01 ...` | Hello burst | Unknown |

Other bytes of the `ca` frame change when the motors run and are not decoded.
Do not rely on them.

## Test vectors

Check any implementation against these before it touches a robot. Each is the
full 20 bytes.

```
handshake            55 01 01 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 55 aa
mode 7               55 01 05 00 07 00 00 00 00 00 00 00 00 00 00 00 00 00 56 aa
mode 0x0B            55 01 05 00 0b 00 00 00 00 00 00 00 00 00 00 00 00 00 5a aa
volume 8             55 02 03 00 08 00 00 00 00 00 00 00 00 00 00 00 00 00 5c aa
volume 10            55 02 03 00 0a 00 00 00 00 00 00 00 00 00 00 00 00 00 5e aa
NEUTRAL              55 02 02 00 80 00 80 00 00 00 00 00 00 00 00 00 00 00 55 aa
both fwd 15 %        55 02 02 00 6d 00 6d 00 00 00 00 00 00 00 00 00 00 00 55 aa
pivot right 15 %     55 02 02 00 93 00 6d 00 00 00 00 00 00 00 00 00 00 00 ab aa   (L fwd, R back)
pivot left 15 %      55 02 02 00 6d 00 93 00 00 00 00 00 00 00 00 00 00 00 ab aa   (L back, R fwd)
both back 15 %       55 02 02 00 93 00 93 00 00 00 00 00 00 00 00 00 00 00 55 aa
right tiny rev 6 %   55 02 02 00 88 00 80 00 00 00 00 00 00 00 00 00 00 00 5d aa
left tiny rev 6 %    55 02 02 00 80 00 88 00 00 00 00 00 00 00 00 00 00 00 5d aa
stick up 6 %         55 02 02 00 78 00 78 00 00 00 00 00 00 00 00 00 00 00 55 aa   (arcade mix, see below)
stick down 6 %       55 02 02 00 88 00 88 00 00 00 00 00 00 00 00 00 00 00 55 aa
stick right 6 %      55 02 02 00 88 00 78 00 00 00 00 00 00 00 00 00 00 00 a5 aa   (= pivot right)
stick left 6 %       55 02 02 00 78 00 88 00 00 00 00 00 00 00 00 00 00 00 a5 aa   (= pivot left)
stick up-right 6 %   55 02 02 00 80 00 78 00 00 00 00 00 00 00 00 00 00 00 ad aa   (L fwd 6 %, R stopped)
stick up-left 6 %    55 02 02 00 78 00 80 00 00 00 00 00 00 00 00 00 00 00 ad aa   (R fwd 6 %, L stopped)
stick up 5 %         55 02 02 00 7a 00 7a 00 00 00 00 00 00 00 00 00 00 00 55 aa
stick up 10 %        55 02 02 00 73 00 73 00 00 00 00 00 00 00 00 00 00 00 55 aa
stick up 30 %        55 02 02 00 5a 00 5a 00 00 00 00 00 00 00 00 00 00 00 55 aa
stick up 40 %        55 02 02 00 4d 00 4d 00 00 00 00 00 00 00 00 00 00 00 55 aa
stick up 20 %        55 02 02 00 66 00 66 00 00 00 00 00 00 00 00 00 00 00 55 aa
stick down 20 %      55 02 02 00 9a 00 9a 00 00 00 00 00 00 00 00 00 00 00 55 aa
stick right 20 %     55 02 02 00 9a 00 66 00 00 00 00 00 00 00 00 00 00 00 a9 aa   (= pivot right)
stick left 20 %      55 02 02 00 66 00 9a 00 00 00 00 00 00 00 00 00 00 00 a9 aa   (= pivot left)
stick up-right 20 %  55 02 02 00 80 00 66 00 00 00 00 00 00 00 00 00 00 00 b3 aa   (L fwd 20 %, R stopped)
stick up-left 20 %   55 02 02 00 66 00 80 00 00 00 00 00 00 00 00 00 00 00 b3 aa   (R fwd 20 %, L stopped)
battery (received)   55 02 06 00 c8 00 00 00 2a ca 00 00 00 00 00 00 00 00 79 aa   (= 10954 mV)
ports, motors on     55 02 06 00 ca 00 00 00 00 00 00 00 00 2c 2c 00 00 00 9b aa
```

## Stick mixing (controller side, stage 4)

How the on-device joystick becomes a drive frame. This is a rule of the
controller firmware, not something the robot defines.

- Input: stick x (right is positive) and y (forward is positive), each -1 to 1,
  after a 12 % dead zone.
- `left = y + x`, `right = y - x`. If either exceeds 1 in size, both are divided
  by the larger one, which keeps the turn ratio.
- The result is multiplied by the cap, rounded to a whole percent, then built
  with the normal drive frame, which clamps again at the 40 % hard cap.
- Straight right gives left +cap, right -cap, the verified pivot-right frame.
  Up-right at 45 degrees gives left +cap and right 0, an arc.
- The stick vectors above are checked on a PC by `test/cpp/test_protocol.cpp`.
  The mix is *verified* on a PC only. How the robot actually moves under it is
  *unknown* until tested on hardware.

## On-robot programs (parked, do not use)

The robot can store and run a downloaded program. The mechanics below work, but
the motor step is not understood and made the robot behave dangerously. They are
documented only for completeness. **Do not implement or send them.**

- Download: mode `0x0C` (robot first sends `55 01 05 01 01 01`, then acks
  `55 01 05 01 0c`), then a START frame `55 01 03 00 01 02 07 01 <N as 4 bytes
  big-endian>`, then N step frames `55 02 07 00 <14-byte step>`, then END
  `55 01 03 01 01 02 07 01 <N as 4 bytes big-endian>`.
- The robot sends no per-frame acknowledgment and no heartbeats in this mode. If
  no run command follows, it falls back to mode `0x0B` on its own about 8.4 s
  after END.
- Run: mode `0x0A` (*inferred* from the vendor app, and the robot acked it).
- Decoded non-motor steps: begin `A1 00*13`, end `A2 00*13`, delay
  `A4 02 <n hi> <n lo> 00*10`.
- **Motor step is misunderstood.** A step decoded as
  `29 00 R 00 L FF Thi Tlo v4 v5 00*4` with `R = L = 0x6D` made both motors run
  fast in reverse, in repeating bursts of about half a second, until the robot
  was switched to another mode. The speed bytes in program steps do not follow the
  live-drive scale or direction, and the time field is not a simple duration.

Use host-side sequences (timed drive frames streamed from the controller) instead.

## Never send

- Mode `0x02` (firmware/sound update) or anything on the vendor app's
  firmware-update path.
- `55 03 00 0a ...` (PID/balance parameters) and calibration modes. Not
  understood on this hardware.

## Unknowns

- Behavior when the BLE link drops during motion.
- A safe low-battery threshold, and the meaning of telemetry bytes other than
  battery, volume and port presence.
- Which `ca` byte corresponds to which motor port.
- The hello-burst frames `55 01 07 ...` and `55 01 06 ...`.
- The motor step encoding in on-robot programs.
