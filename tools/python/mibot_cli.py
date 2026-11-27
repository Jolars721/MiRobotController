"""Command line for the Mibot brain.  Run from this folder with a normal `python` (needs: pip install --user bleak).

  python mibot_cli.py info
  python mibot_cli.py volume 8
  python mibot_cli.py stop
  python mibot_cli.py drive LEFT RIGHT SECONDS [--max-percent 40] [--yes]
  python mibot_cli.py run SCRIPT.txt [--dry-run] [--max-percent 40] [--default-speed 20] [--yes]

LEFT/RIGHT are percent, -100..100, positive = forward. Speeds above the cap (default 40) are refused.
Motor commands ask for confirmation unless --yes. Neutral (stop) is always sent at the end.
"""
import argparse
import asyncio
import sys

import protocol as P
import sequence as S
from client import Mibot


def confirm_motors(args, what):
    if args.yes:
        return True
    print(f"About to: {what}")
    print("Robot must be raised (tracks off the ground) or in a clear area, with a hand near the power switch.")
    return input("Type 'yes' to continue: ").strip().lower() == "yes"


async def main(argv):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("info")
    sub.add_parser("stop")
    v = sub.add_parser("volume"); v.add_argument("level", type=int)
    d = sub.add_parser("drive")
    d.add_argument("left", type=float); d.add_argument("right", type=float); d.add_argument("seconds", type=float)
    d.add_argument("--max-percent", type=float, default=P.DEFAULT_MAX_PERCENT)
    d.add_argument("--yes", action="store_true")
    r = sub.add_parser("run")
    r.add_argument("script")
    r.add_argument("--dry-run", action="store_true")
    r.add_argument("--max-percent", type=float, default=P.DEFAULT_MAX_PERCENT)
    r.add_argument("--default-speed", type=float, default=S.DEFAULT_SPEED)
    r.add_argument("--yes", action="store_true")
    args = ap.parse_args(argv)

    steps = None
    if args.cmd == "run":
        try:
            with open(args.script, encoding="utf-8") as fh:
                steps = S.parse(fh.read(), args.default_speed, args.max_percent)
        except (OSError, S.ScriptError) as e:
            print(f"script error: {e}"); return 3
        print(S.describe(steps, args.max_percent))
        if args.dry_run:
            print("(dry run: nothing was sent)"); return 0
        if not confirm_motors(args, f"run {len(steps)} steps ({S.total_seconds(steps):.1f}s total) from {args.script}"):
            print("cancelled"); return 1

    if args.cmd == "drive":
        frame = P.drive_frame(args.left, args.right, args.max_percent)      # validate before connecting
        print(f"frame to be streamed: {frame.hex(' ')}")
        print(f"neutral sent at the end: {P.NEUTRAL.hex(' ')}")
        if not confirm_motors(args, f"drive left={args.left}% right={args.right}% for {args.seconds}s"):
            print("cancelled"); return 1
    if args.cmd == "volume":
        P.set_volume(args.level)

    async with Mibot() as bot:
        if not await bot.connect():
            print("could not connect (is the robot on, and nothing else connected to it?)"); return 2
        if args.cmd in ("info", "drive", "stop", "run"):
            ok = await bot.start_session()
            if not ok:
                print("warning: joystick-mode acknowledgment not received")
        else:
            await bot.handshake()

        if args.cmd == "info":
            await asyncio.sleep(2.0)
            print(f"volume      : {bot.volume}")
            print(f"battery     : {bot.battery_mv} mV" if bot.battery_mv else "battery     : (not seen yet)")
            print(f"motor ports : {bot.ports}  (True = motor present; byte13, byte14)")
            print(f"heartbeats  : {bot.heartbeats}")
        elif args.cmd == "stop":
            await bot.stop(); print("neutral sent")
        elif args.cmd == "volume":
            await bot.set_volume(args.level); await asyncio.sleep(1.0); print(f"volume set to {args.level}")
        elif args.cmd == "drive":
            await bot.drive_for(args.left, args.right, args.seconds, args.max_percent)
            print("done; neutral sent")
        elif args.cmd == "run":
            await bot.run_steps(steps, args.max_percent, progress=print)
            print("sequence finished; neutral sent")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(asyncio.run(main(sys.argv[1:])))
    except KeyboardInterrupt:
        print("\ninterrupted (neutral was sent on the way out)")
