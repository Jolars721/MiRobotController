"""Host-side move sequences for the Mibot: a tiny script language that turns into timed live-drive steps.

Pure logic (no Bluetooth), portable to an ESP32 controller. Every step is validated BEFORE anything is sent:
speed cap, per-step time cap, total time cap. Pauses are neutral frames.

Script (one command per line, '#' starts a comment, case-insensitive):
    forward 2              both tracks forward 2 s at the default speed
    forward 2 speed 30     ... at 30 %
    back 1                 both tracks reverse
    left 0.5               pivot left  (left track back,  right track forward)
    right 0.5              pivot right (left track forward, right track back)
    pause 1                stopped for 1 s
    drive 20 -20 1.5       explicit LEFT RIGHT percent (positive = forward), seconds
"""
from dataclasses import dataclass

import protocol as P

DEFAULT_SPEED = 20.0          # percent
MAX_STEP_SECONDS = 10.0
MAX_TOTAL_SECONDS = 60.0


class ScriptError(ValueError):
    pass


@dataclass(frozen=True)
class Step:
    line: int
    text: str
    left: float       # percent, positive = forward
    right: float
    seconds: float

    def frame(self, max_pct: float) -> bytes:
        return P.drive_frame(self.left, self.right, max_pct)


def _num(tok: str, what: str, line: int) -> float:
    try:
        v = float(tok)
    except ValueError:
        raise ScriptError(f"line {line}: {what} must be a number, got {tok!r}")
    if v != v or v in (float("inf"), float("-inf")):
        raise ScriptError(f"line {line}: {what} must be finite")
    return v


def _seconds(tok: str, line: int, max_step: float) -> float:
    s = _num(tok, "seconds", line)
    if not 0 < s <= max_step:
        raise ScriptError(f"line {line}: seconds must be > 0 and <= {max_step}")
    return s


def _speed(rest, line, default_speed, max_pct):
    """Optional trailing 'speed N'. Returns (speed, leftover tokens)."""
    speed = default_speed
    if len(rest) >= 2 and rest[-2] == "speed":
        speed = _num(rest[-1], "speed", line)
        rest = rest[:-2]
    if not 0 < speed <= max_pct:
        raise ScriptError(f"line {line}: speed must be > 0 and <= the cap of {max_pct}%")
    return speed, rest


def parse(text: str, default_speed: float = DEFAULT_SPEED, max_pct: float = P.DEFAULT_MAX_PERCENT,
          max_step: float = MAX_STEP_SECONDS, max_total: float = MAX_TOTAL_SECONDS):
    steps = []
    for n, raw in enumerate(text.splitlines(), 1):
        src = raw.split("#", 1)[0].strip()
        if not src:
            continue
        tok = src.lower().split()
        cmd, args = tok[0], tok[1:]
        if cmd in ("forward", "fwd", "back", "reverse", "left", "right"):
            speed, rest = _speed(args, n, default_speed, max_pct)
            if len(rest) != 1:
                raise ScriptError(f"line {n}: usage: {cmd} SECONDS [speed PERCENT]")
            s = _seconds(rest[0], n, max_step)
            if cmd in ("forward", "fwd"):
                l, r = speed, speed
            elif cmd in ("back", "reverse"):
                l, r = -speed, -speed
            elif cmd == "right":
                l, r = speed, -speed
            else:                         # left
                l, r = -speed, speed
        elif cmd in ("pause", "wait"):
            if len(args) != 1:
                raise ScriptError(f"line {n}: usage: pause SECONDS")
            l, r, s = 0.0, 0.0, _seconds(args[0], n, max_step)
        elif cmd == "drive":
            if len(args) != 3:
                raise ScriptError(f"line {n}: usage: drive LEFT RIGHT SECONDS")
            l, r = _num(args[0], "left", n), _num(args[1], "right", n)
            if abs(l) > max_pct or abs(r) > max_pct:
                raise ScriptError(f"line {n}: speed exceeds the cap of {max_pct}%")
            s = _seconds(args[2], n, max_step)
        else:
            raise ScriptError(f"line {n}: unknown command {cmd!r}")
        steps.append(Step(n, src, l, r, s))
    if not steps:
        raise ScriptError("script has no steps")
    total = sum(s.seconds for s in steps)
    if total > max_total:
        raise ScriptError(f"total time {total:.1f}s exceeds the limit of {max_total}s")
    return steps


def total_seconds(steps) -> float:
    return sum(s.seconds for s in steps)


def describe(steps, max_pct: float = P.DEFAULT_MAX_PERCENT) -> str:
    """Human-readable plan (used by --dry-run): timeline plus the exact frame for each step."""
    out, t = [], 0.0
    for s in steps:
        out.append(f"{t:6.2f}s -> {t + s.seconds:6.2f}s  L={s.left:+6.1f}%  R={s.right:+6.1f}%   [{s.text}]")
        out.append(f"           frame: {s.frame(max_pct).hex(' ')}")
        t += s.seconds
    out.append(f"total {t:.2f}s; neutral is sent at the end and on any error: {P.NEUTRAL.hex(' ')}")
    return "\n".join(out)
