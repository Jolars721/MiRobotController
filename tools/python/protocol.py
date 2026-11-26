"""Pure protocol layer for the Xiaomi/iqi "Mibot" controller brick (label JMJQR03IQI). NO I/O, NO Bluetooth.

See docs/PROTOCOL.md. Written so it ports almost line-for-line to C++ (firmware/lib/mibot_protocol/protocol.h).

Safety design: this module can only BUILD a small whitelist of frames (handshake, modes 1/7/0x0B, volume 1..15,
drive, neutral). It deliberately has no builder for firmware-update frames, PID/balance frames, calibration,
or on-robot programs. See docs/SAFETY.md before adding anything.
"""

NUS_SERVICE = "6e400001-b5a3-f393-e0a9-e50e24dcca9e"
NUS_RX_WRITE = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"   # host -> robot (write / write-without-response)
NUS_TX_NOTIFY = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"  # robot -> host (notify)
ADV_NAME = "Mibot"

FRAME_LEN = 20
HEADER = 0x55
TRAILER = 0xAA
STOP_BYTE = 0x80            # track speed byte meaning "stopped"

# Modes we are willing to build. Mode 2 (firmware/sound update) and the on-robot program modes are NEVER built.
MODE_IDLE = 0x01
MODE_JOYSTICK = 0x07
MODE_STOP_EXIT = 0x0B
ALLOWED_MODES = (MODE_IDLE, MODE_JOYSTICK, MODE_STOP_EXIT)

DEFAULT_MAX_PERCENT = 40    # default cap on track speed (percent of full)


class ProtocolError(ValueError):
    pass


def checksum(first18: bytes) -> int:
    """XOR of bytes 0..17."""
    x = 0
    for b in first18[:18]:
        x ^= b
    return x


def make_frame(group: int, ftype: int, flag: int, payload: bytes = b"") -> bytes:
    """55 | group | type | flag | payload (zero padded to 14 bytes) | xor | AA"""
    if len(payload) > 14:
        raise ProtocolError("payload longer than 14 bytes")
    f = bytearray([HEADER, group, ftype, flag]) + bytearray(payload) + bytearray(14 - len(payload))
    f.append(0)             # checksum placeholder (index 18)
    f.append(TRAILER)       # index 19
    f[18] = checksum(f)
    return bytes(f)


def verify_frame(data: bytes) -> bool:
    return (len(data) == FRAME_LEN and data[0] == HEADER and data[19] == TRAILER
            and checksum(data) == data[18])


# ---------------------------------------------------------------- frames we send

def handshake() -> bytes:
    """First frame after connecting; robot answers with a 'hello' burst."""
    return make_frame(0x01, 0x01, 0x00)


def set_mode(state: int) -> bytes:
    if state not in ALLOWED_MODES:
        raise ProtocolError(f"mode 0x{state:02x} is not on the allowed list {[hex(m) for m in ALLOWED_MODES]}")
    return make_frame(0x01, 0x05, 0x00, bytes([state]))


def set_volume(level: int) -> bytes:
    """Speaker volume 1..15 (0 is refused on purpose: a silent robot is hard to debug)."""
    if not 1 <= level <= 15:
        raise ProtocolError("volume must be 1..15")
    return make_frame(0x02, 0x03, 0x00, bytes([level]))


def percent_to_byte(pct: float) -> int:
    """-100..+100 (positive = forward) -> track speed byte. 0x80 stop, 0x00 full forward, 0xFF full reverse."""
    if not -100 <= pct <= 100:
        raise ProtocolError("percent must be within -100..100")
    return max(0, min(255, STOP_BYTE - round(pct * 128 / 100)))


def drive_frame_bytes(right_byte: int, left_byte: int) -> bytes:
    """Raw drive frame: byte4 = RIGHT track, byte6 = LEFT track (byte5 is always 0)."""
    for v in (right_byte, left_byte):
        if not 0 <= v <= 255:
            raise ProtocolError("track byte out of range")
    return make_frame(0x02, 0x02, 0x00, bytes([right_byte, 0x00, left_byte]))


def drive_frame(left_pct: float, right_pct: float, max_pct: float = DEFAULT_MAX_PERCENT) -> bytes:
    """Tank drive in percent (positive = forward). Refuses anything above the cap."""
    if abs(left_pct) > max_pct or abs(right_pct) > max_pct:
        raise ProtocolError(f"requested speed exceeds the safety cap of {max_pct}% (raise the cap explicitly if intended)")
    return drive_frame_bytes(percent_to_byte(right_pct), percent_to_byte(left_pct))


NEUTRAL = drive_frame_bytes(STOP_BYTE, STOP_BYTE)    # the verified "stop": always the LAST frame of any move


# ---------------------------------------------------------------- frames we receive

def _key(f: bytes):
    return (f[1], f[2], f[3])


def classify(frame: bytes) -> str:
    """Name a received frame. Unknown kinds return 'other'."""
    if not verify_frame(frame):
        return "invalid"
    k = _key(frame)
    if k == (1, 2, 0):
        return "heartbeat"
    if k == (1, 4, 1):
        return "hello_volume"
    if k == (1, 5, 1):
        return "mode_ack"
    if k == (2, 6, 0) and frame[4] == 0xC8:
        return "battery"
    if k == (2, 6, 0) and frame[4] == 0xCA:
        return "ports"
    return "other"


def parse_volume(frame: bytes) -> int:
    return frame[5]


def parse_battery_mv(frame: bytes) -> int:
    return (frame[8] << 8) | frame[9]


def parse_ports(frame: bytes):
    """(byte13_present, byte14_present). 0x2C = motor present, 0xFF = nothing (observed).
    Which byte is which physical port is NOT confirmed; byte 13 is probably the left motor's port."""
    return (frame[13] != 0xFF, frame[14] != 0xFF)


def parse_mode_ack(frame: bytes) -> int:
    return frame[4]
