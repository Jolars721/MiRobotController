"""Offline tests for the host-side sequence parser. Run: python -m unittest discover -s tests -v"""
import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
import protocol as P
import sequence as S

H = lambda s: bytes.fromhex(s.replace(" ", ""))


class TestParse(unittest.TestCase):
    def test_basic_script(self):
        steps = S.parse("""
            # demo
            forward 2            # comment after a command
            right 0.5
            pause 1
            back 1 speed 30
            drive 20 -20 1.5
        """)
        self.assertEqual([(s.left, s.right, s.seconds) for s in steps], [
            (20.0, 20.0, 2.0), (20.0, -20.0, 0.5), (0.0, 0.0, 1.0), (-30.0, -30.0, 1.0), (20.0, -20.0, 1.5)])
        self.assertAlmostEqual(S.total_seconds(steps), 6.0)

    def test_pivot_signs_match_hardware(self):
        # Verified on the robot: left forward + right back turned it RIGHT (clockwise).
        (r,) = S.parse("right 1")
        self.assertGreater(r.left, 0); self.assertLess(r.right, 0)
        (l,) = S.parse("left 1")
        self.assertLess(l.left, 0); self.assertGreater(l.right, 0)

    def test_frames_match_verified_drive_frames(self):
        (a,) = S.parse("drive 15 15 1")                      # hardware-validated: both forward slowly
        self.assertEqual(a.frame(40), H("55 02 02 00 6d 00 6d 00 00 00 00 00 00 00 00 00 00 00 55 aa"))
        (p,) = S.parse("pause 1")
        self.assertEqual(p.frame(40), P.NEUTRAL)             # pause = the verified neutral frame

    def test_errors(self):
        bad = ["jump 1", "forward", "forward x", "forward 0", "forward -1", "forward 11", "forward 1 speed 0",
               "forward 1 speed 41", "drive 41 0 1", "drive 0 -41 1", "drive 10 10", "pause", "pause 1 2",
               "forward nan", "forward inf", "", "# only a comment"]
        for text in bad:
            with self.assertRaises(S.ScriptError, msg=text):
                S.parse(text)

    def test_error_reports_line_number(self):
        with self.assertRaises(S.ScriptError) as cm:
            S.parse("forward 1\nforward 1\nbogus 3")
        self.assertIn("line 3", str(cm.exception))

    def test_total_time_cap(self):
        S.parse("\n".join(["forward 10"] * 6))               # exactly 60 s is allowed
        with self.assertRaises(S.ScriptError):
            S.parse("\n".join(["forward 10"] * 7))

    def test_cap_can_be_raised_explicitly(self):
        S.parse("forward 1 speed 60", max_pct=60)
        with self.assertRaises(S.ScriptError):
            S.parse("forward 1 speed 61", max_pct=60)

    def test_describe_lists_frames_and_neutral(self):
        text = S.describe(S.parse("forward 1\npause 0.5"))
        self.assertIn("55 02 02 00", text)
        self.assertIn(P.NEUTRAL.hex(" "), text)


if __name__ == "__main__":
    unittest.main()
