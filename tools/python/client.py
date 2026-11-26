"""PC (Windows/bleak) client for the Mibot brain. All frame logic lives in protocol.py.

Safety behaviour:
  * speed is capped (default 40%) by protocol.drive_frame
  * any move ends with NEUTRAL, also on error / Ctrl+C / exit (the robot LATCHES its last command)
  * drive time is limited (default max 10 s)
"""
import asyncio
import time

from bleak import BleakClient, BleakScanner

import protocol as P

DRIVE_INTERVAL_S = 0.2      # the vendor app streams continuously; ~5 Hz is plenty and was tested at 4-7 Hz
MAX_DRIVE_SECONDS = 10.0


class Mibot:
    def __init__(self, log=print):
        self.log = log
        self.client = None
        self.volume = None
        self.battery_mv = None
        self.ports = None            # (byte13_present, byte14_present)
        self.mode = None
        self.heartbeats = 0
        self._moving = False
        self._events = asyncio.Event()

    # ------------------------------------------------------------ connection
    async def _find(self, scan_timeout):
        found = await BleakScanner.discover(timeout=scan_timeout, return_adv=True)
        for _addr, (dev, adv) in found.items():
            name = (dev.name or adv.local_name or "")
            if name == P.ADV_NAME or P.NUS_SERVICE in [u.lower() for u in (adv.service_uuids or [])]:
                return dev, adv
        return None, None

    async def connect(self, retries=4, scan_timeout=8.0):
        for attempt in range(1, retries + 1):
            dev, adv = await self._find(scan_timeout)
            if not dev:
                self.log(f"[connect {attempt}/{retries}] robot not seen")
                continue
            self.log(f"[connect {attempt}/{retries}] {dev.address} rssi={adv.rssi}")
            client = BleakClient(dev, timeout=20.0)
            try:
                await client.connect()
            except Exception as e:                      # weak signal makes this flaky; retry
                self.log(f"   connect failed: {e!r}")
                continue
            self.client = client
            await client.start_notify(P.NUS_TX_NOTIFY, self._on_notify)
            return True
        return False

    async def disconnect(self):
        if self.client and self.client.is_connected:
            try:
                await self.client.disconnect()
            except Exception:
                pass

    async def __aenter__(self):
        return self

    async def __aexit__(self, exc_type, exc, tb):
        try:
            if self._moving or exc_type is not None:
                await self.stop()
        finally:
            await self.disconnect()

    # ------------------------------------------------------------ notifications
    def _on_notify(self, _handle, data):
        d = bytes(data)
        kind = P.classify(d)
        if kind == "heartbeat":
            self.heartbeats += 1
        elif kind == "hello_volume":
            self.volume = P.parse_volume(d)
        elif kind == "battery":
            self.battery_mv = P.parse_battery_mv(d)
        elif kind == "ports":
            self.ports = P.parse_ports(d)
        elif kind == "mode_ack":
            self.mode = P.parse_mode_ack(d)
        self._events.set()

    # ------------------------------------------------------------ writes
    async def _write(self, frame, response=False):
        await self.client.write_gatt_char(P.NUS_RX_WRITE, frame, response=response)

    async def handshake(self, settle=3.0):
        await self._write(P.handshake(), response=True)
        await asyncio.sleep(settle)         # hello burst + first status frames arrive

    async def set_mode(self, state, wait_ack=3.0):
        await self._write(P.set_mode(state), response=True)
        t0 = time.monotonic()
        while time.monotonic() - t0 < wait_ack and self.mode != state:
            await asyncio.sleep(0.05)
        return self.mode == state

    async def set_volume(self, level):
        await self._write(P.set_volume(level), response=True)

    async def stop(self, repeats=4):
        """Send the verified neutral frame several times (never raises)."""
        self._moving = False
        for _ in range(repeats):
            try:
                await self._write(P.NEUTRAL, response=False)
            except Exception as e:
                self.log(f"   (stop write failed: {e!r})")
            await asyncio.sleep(0.15)

    async def drive_for(self, left_pct, right_pct, seconds, max_pct=P.DEFAULT_MAX_PERCENT,
                        max_seconds=MAX_DRIVE_SECONDS):
        frame = P.drive_frame(left_pct, right_pct, max_pct)      # raises if over cap
        if not 0 < seconds <= max_seconds:
            raise P.ProtocolError(f"seconds must be within 0..{max_seconds}")
        self._moving = True
        try:
            end = time.monotonic() + seconds
            while time.monotonic() < end:
                await self._write(frame, response=False)
                await asyncio.sleep(DRIVE_INTERVAL_S)
        finally:
            await self.stop()

    async def run_steps(self, steps, max_pct=P.DEFAULT_MAX_PERCENT, progress=None):
        """Run a validated list of sequence.Step. Frames are streamed ~5 Hz; NEUTRAL always follows (finally)."""
        frames = [s.frame(max_pct) for s in steps]            # validate everything BEFORE moving
        self._moving = True
        try:
            for i, (s, frame) in enumerate(zip(steps, frames), 1):
                if progress:
                    progress(f"step {i}/{len(steps)}: {s.text}")
                end = time.monotonic() + s.seconds
                while True:
                    remaining = end - time.monotonic()
                    if remaining <= 0:
                        break
                    await self._write(frame, response=False)
                    await asyncio.sleep(min(DRIVE_INTERVAL_S, max(remaining, 0)))
        finally:
            await self.stop()

    # ------------------------------------------------------------ high level
    async def start_session(self):
        """handshake + joystick mode. Returns True when the mode acknowledgment arrived."""
        await self.handshake()
        return await self.set_mode(P.MODE_JOYSTICK)
