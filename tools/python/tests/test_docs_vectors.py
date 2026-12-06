"""Ties docs/PROTOCOL.md to the code: every test vector in the docs must match what protocol.py
builds (sent frames) or parses (received frames), and every vector in the docs must be covered here.

Also guards the most dangerous mistake in the protocol: a drive frame that looks like neutral but is not.
See docs/SAFETY.md.

Run from tools/python:  python -m unittest discover -s tests -v
"""
import os
import re
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
import protocol as P

DOC = os.path.join(os.path.dirname(__file__), "..", "..", "..", "docs", "PROTOCOL.md")
HEX20 = re.compile(r"((?:[0-9a-f]{2} ){19}[0-9a-f]{2})")


def doc_vectors():
    """label -> 20 bytes, read from the code block under '## Test vectors'."""
    with open(DOC, encoding="utf-8") as fh:
        text = fh.read()
    section = text.split("## Test vectors", 1)[1]
    block = section.split("```", 2)[1]
    vectors = {}
    for line in block.splitlines():
        m = HEX20.search(line)
        if m:
            label = line[:m.start()].strip()
            vectors[label] = bytes.fromhex(m.group(1).replace(" ", ""))
    return vectors


# Frames the host SENDS: label in docs -> what protocol.py builds.
SENT = {
    "handshake": lambda: P.handshake(),
    "mode 7": lambda: P.set_mode(7),
    "mode 0x0B": lambda: P.set_mode(0x0B),
    "volume 8": lambda: P.set_volume(8),
    "volume 10": lambda: P.set_volume(10),
    "NEUTRAL": lambda: P.NEUTRAL,
    "both fwd 15 %": lambda: P.drive_frame(15, 15),
    "pivot right 15 %": lambda: P.drive_frame(15, -15),    # left forward, right back
    "pivot left 15 %": lambda: P.drive_frame(-15, 15),     # left back, right forward
    "both back 15 %": lambda: P.drive_frame(-15, -15),
    "right tiny rev 6 %": lambda: P.drive_frame(0, -6),
    "left tiny rev 6 %": lambda: P.drive_frame(-6, 0),
}

# Frames the host RECEIVES: label in docs -> check on the parsed frame.
RECEIVED = {
    "battery (received)": lambda f: (P.classify(f), P.parse_battery_mv(f)) == ("battery", 10954),
    "ports, motors on": lambda f: (P.classify(f), P.parse_ports(f)) == ("ports", (True, True)),
}


class TestDocVectors(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.vectors = doc_vectors()

    def test_every_doc_vector_is_covered(self):
        covered = set(SENT) | set(RECEIVED)
        # Stick-mixing vectors are controller-side only; test/cpp covers them.
        documented = {k for k in self.vectors if not k.startswith("stick ")}
        self.assertEqual(documented, covered,
                         "docs/PROTOCOL.md and this test disagree on the list of vectors")

    def test_sent_frames_match_docs(self):
        for label, build in SENT.items():
            self.assertEqual(build(), self.vectors[label], label)

    def test_received_frames_match_docs(self):
        for label, check in RECEIVED.items():
            frame = self.vectors[label]
            self.assertTrue(P.verify_frame(frame), label)
            self.assertTrue(check(frame), label)


class TestNeutralGuard(unittest.TestCase):
    # The runaway frame: right=0x80, byte 5 = 0x80, left=0x00. It is NOT neutral (left track full forward).
    RUNAWAY = P.make_frame(0x02, 0x02, 0x00, bytes([0x80, 0x80, 0x00]))

    def test_neutral_layout(self):
        self.assertEqual((P.NEUTRAL[4], P.NEUTRAL[5], P.NEUTRAL[6]), (0x80, 0x00, 0x80))

    def test_runaway_frame_is_not_neutral(self):
        self.assertNotEqual(self.RUNAWAY, P.NEUTRAL)
        self.assertEqual(self.RUNAWAY[6], 0x00)                # left track byte = full speed forward

    def test_zero_percent_is_neutral(self):
        self.assertEqual(P.drive_frame(0, 0), P.NEUTRAL)

    def test_drive_frames_keep_byte5_zero_and_stay_in_the_cap(self):
        for pct in range(-P.DEFAULT_MAX_PERCENT, P.DEFAULT_MAX_PERCENT + 1):
            f = P.drive_frame(pct, -pct)
            self.assertEqual(f[5], 0x00, pct)
            for b in (f[4], f[6]):
                # 40 % of full scale is 128 - 51 = 0x4D forward .. 128 + 51 = 0xB3 reverse
                self.assertTrue(0x4D <= b <= 0xB3, (pct, hex(b)))


if __name__ == "__main__":
    unittest.main()
