"""Offline tests: every expected value below is a REAL frame observed in hardware logs, and the same
values appear in docs/PROTOCOL.md.

Run from tools/python:  python -m unittest discover -s tests -v
"""
import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
import protocol as P

H = lambda s: bytes.fromhex(s.replace(" ", ""))


class TestBuilders(unittest.TestCase):
    def test_handshake(self):
        self.assertEqual(P.handshake(), H("55 01 01 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 55 aa"))

    def test_mode(self):
        self.assertEqual(P.set_mode(7), H("55 01 05 00 07 00 00 00 00 00 00 00 00 00 00 00 00 00 56 aa"))
        self.assertEqual(P.set_mode(0x0B), H("55 01 05 00 0b 00 00 00 00 00 00 00 00 00 00 00 00 00 5a aa"))

    def test_other_modes_are_refused(self):
        # 2 = firmware/sound update, 0x0C/0x0A = on-robot programs. None may be buildable.
        for bad in (0, 2, 3, 4, 0x0A, 0x0C, 255):
            with self.assertRaises(P.ProtocolError):
                P.set_mode(bad)

    def test_volume(self):
        self.assertEqual(P.set_volume(8), H("55 02 03 00 08 00 00 00 00 00 00 00 00 00 00 00 00 00 5c aa"))
        self.assertEqual(P.set_volume(10), H("55 02 03 00 0a 00 00 00 00 00 00 00 00 00 00 00 00 00 5e aa"))
        self.assertEqual(P.set_volume(3), H("55 02 03 00 03 00 00 00 00 00 00 00 00 00 00 00 00 00 57 aa"))

    def test_volume_limits(self):
        for bad in (0, 16, -1):
            with self.assertRaises(P.ProtocolError):
                P.set_volume(bad)

    def test_neutral(self):            # verified: robot did not move
        self.assertEqual(P.NEUTRAL, H("55 02 02 00 80 00 80 00 00 00 00 00 00 00 00 00 00 00 55 aa"))

    def test_drive_rungs(self):        # byte4 = RIGHT, byte6 = LEFT
        self.assertEqual(P.drive_frame_bytes(0x80, 0x88), H("55 02 02 00 80 00 88 00 00 00 00 00 00 00 00 00 00 00 5d aa"))  # left reverse tiny
        self.assertEqual(P.drive_frame_bytes(0x88, 0x80), H("55 02 02 00 88 00 80 00 00 00 00 00 00 00 00 00 00 00 5d aa"))  # right reverse tiny
        self.assertEqual(P.drive_frame_bytes(0x70, 0x70), H("55 02 02 00 70 00 70 00 00 00 00 00 00 00 00 00 00 00 55 aa"))  # both forward 12.5%

    def test_percent_mapping(self):
        self.assertEqual(P.percent_to_byte(0), 0x80)
        self.assertEqual(P.percent_to_byte(100), 0x00)       # full forward
        self.assertEqual(P.percent_to_byte(-100), 0xFF)      # full reverse (clamped)
        self.assertEqual(P.percent_to_byte(12.5), 0x70)      # the verified slow forward step
        self.assertEqual(P.percent_to_byte(-6.25), 0x88)     # the verified tiny reverse step

    def test_cap(self):
        P.drive_frame(40, 40)                                 # at the cap is fine
        for l, r in ((41, 0), (0, -41), (100, 100)):
            with self.assertRaises(P.ProtocolError):
                P.drive_frame(l, r)
        P.drive_frame(100, 100, max_pct=100)                  # explicit override allowed

    def test_no_forbidden_builders(self):
        # Names that would indicate a firmware-update, PID, on-robot-program or motor-step builder.
        for name in ("firmware", "update", "set_speed", "pid", "program", "step", "motor", "calib"):
            self.assertFalse([n for n in dir(P) if name in n.lower()], name)


class TestParsers(unittest.TestCase):
    HEARTBEAT = H("55 01 02 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 56 aa")
    HELLO_VOL8 = H("55 01 04 01 00 08 01 00 00 00 00 00 00 00 00 00 00 00 58 aa")
    HELLO_VOL10 = H("55 01 04 01 00 0a 01 00 00 00 00 00 00 00 00 00 00 00 5a aa")
    BATTERY = H("55 02 06 00 c8 00 00 00 2a ca 00 00 00 00 00 00 00 00 79 aa")
    PORTS_MOTORS = H("55 02 06 00 ca 00 00 00 00 00 00 00 00 2c 2c 00 00 00 9b aa")
    PORTS_NONE = H("55 02 06 00 ca 00 00 00 00 00 00 00 00 ff ff 00 00 00 9b aa")
    MODE7_ACK = H("55 01 05 01 07 00 00 00 00 00 00 00 00 00 00 00 00 00 57 aa")

    def test_checksums_of_real_frames_verify(self):
        for f in (self.HEARTBEAT, self.HELLO_VOL8, self.HELLO_VOL10, self.BATTERY, self.PORTS_MOTORS, self.MODE7_ACK):
            self.assertTrue(P.verify_frame(f), f.hex(" "))

    def test_classify(self):
        self.assertEqual(P.classify(self.HEARTBEAT), "heartbeat")
        self.assertEqual(P.classify(self.HELLO_VOL8), "hello_volume")
        self.assertEqual(P.classify(self.BATTERY), "battery")
        self.assertEqual(P.classify(self.PORTS_MOTORS), "ports")
        self.assertEqual(P.classify(self.MODE7_ACK), "mode_ack")
        self.assertEqual(P.classify(b"\x00" * 20), "invalid")

    def test_values(self):
        self.assertEqual(P.parse_volume(self.HELLO_VOL8), 8)
        self.assertEqual(P.parse_volume(self.HELLO_VOL10), 10)
        self.assertEqual(P.parse_battery_mv(self.BATTERY), 0x2ACA)   # 10954 mV
        self.assertEqual(P.parse_ports(self.PORTS_MOTORS), (True, True))
        self.assertEqual(P.parse_ports(self.PORTS_NONE), (False, False))
        self.assertEqual(P.parse_mode_ack(self.MODE7_ACK), 7)


if __name__ == "__main__":
    unittest.main()
