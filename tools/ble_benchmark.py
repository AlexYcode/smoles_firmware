"""Measure complete SMOLEs frames; no firmware upload or synthetic sensor data.

Install bleak, then use --scan, --baseline, or --rates 10 25 50 100.
Two named devices are tested concurrently on the same BLE central.
"""

import argparse
import asyncio
import binascii
from collections import Counter
import json
import math
import statistics
import struct
import time

RX = "4ac8a682-9736-4e5d-932b-e9b31405049c"
TX = "0972ef8c-7613-4075-ad52-756f33d4da91"
SERVICE = "ab0828b1-198e-4351-b779-901fa0e0371e"
NAMES = ("SMOLEsDevice-Left", "SMOLEsDevice-Right")


class Capture:
    def __init__(self):
        self.parts = {}
        self.frames = {}
        self.errors = Counter()
        self.highest_sequence = -1
        self.notifications = 0
        self.value_bytes = 0

    def feed(self, packet, now):
        self.notifications += 1
        self.value_bytes += len(packet)
        if len(packet) < 13:
            self.errors["invalid_chunk"] += 1
            return
        magic, version, kind, seq, index, count = struct.unpack_from("<HBBIHH", packet)
        if (magic, version, kind, count) != (0x4348, 1, 2, 10) or index >= count:
            self.errors["invalid_chunk"] += 1
            return
        self.highest_sequence = max(seq, self.highest_sequence)
        if len(packet) != (20 if index < 9 else 14):
            self.errors["invalid_chunk_length"] += 1
            return
        for old in list(self.parts):
            if now - self.parts[old][0] > 2:
                del self.parts[old]
                self.errors["expired_frame"] += 1
        if seq in self.frames:
            self.errors["duplicate_frame_chunk"] += 1
            return
        started, chunks = self.parts.setdefault(seq, (now, {}))
        value = bytes(packet[12:])
        if index in chunks and chunks[index] != value:
            self.errors["conflicting_duplicate"] += 1
            del self.parts[seq]
            return
        chunks[index] = value
        if len(chunks) != count:
            return
        frame = b"".join(chunks[i] for i in range(count))
        del self.parts[seq]
        if (len(frame) != 74 or frame[:4] != b"MS\x01\x01" or
                struct.unpack_from("<I", frame, 6)[0] != seq):
            self.errors["invalid_frame"] += 1
            return
        if binascii.crc_hqx(frame[:72], 0xFFFF) != struct.unpack_from("<H", frame, 72)[0]:
            self.errors["crc_failure"] += 1
            return
        self.frames[seq] = (now, struct.unpack_from("<Q", frame, 10)[0], frame[4])

    def summary(self, seconds, requested_hz):
        sequences = sorted(self.frames)
        missing = max(0, self.highest_sequence + 1 - len(sequences))
        # Every benchmark start_recording resets sequence to zero. No estimate
        # can count a missing tail beyond the last observed chunk.
        intervals = []
        for first, second in zip(sequences, sequences[1:]):
            if second == first + 1:
                delta = (self.frames[second][1] - self.frames[first][1]) & 0xFFFFFFFF
                intervals.append(delta / 1000)
        imu_missing = sum(bool(self.frames[s][2] & 1) for s in sequences)
        delivery_hz = len(sequences) / seconds
        result = {
            "requested_hz": requested_hz, "duration_s": round(seconds, 3),
            "complete_crc_valid_frames": len(sequences),
            "delivered_frames_per_s": round(delivery_hz, 3),
            "observed_missing_frames": missing,
            "incomplete_frames": len(self.parts), "errors": dict(self.errors),
            "imu_unavailable_frames": imu_missing,
            "notification_values_per_s": round(self.notifications / seconds, 3),
            "notification_value_bytes_per_s": round(self.value_bytes / seconds, 3),
            "device_interval_median_ms": round(statistics.median(intervals), 3) if intervals else None,
            "device_interval_max_ms": round(max(intervals), 3) if intervals else None,
            "pressure_signal_quality": "not established by transport test",
        }
        result["transport_pass"] = (len(sequences) >= 2 and missing == 0 and
                                    not self.parts and not self.errors and
                                    (requested_hz is None or requested_hz == 0 or
                                     delivery_hz >= 0.95 * requested_hz))
        result["imu_present"] = bool(sequences) and imu_missing == 0
        return result


class Session:
    def __init__(self, device, name):
        from bleak import BleakClient
        self.client = BleakClient(device)
        self.name = name
        self.pending = {}
        self.json_buffer = bytearray()
        self.capture = None
        self.command_number = 0
        self.changed = False
        self.started = False

    def notification(self, _sender, value):
        if value[:4] == b"HC\x01\x02":
            if self.capture is not None:
                self.capture.feed(value, time.perf_counter())
            return
        self.json_buffer.extend(value)
        while b"\n" in self.json_buffer:
            line, _, rest = self.json_buffer.partition(b"\n")
            self.json_buffer = bytearray(rest)
            try:
                response = json.loads(line)
            except (ValueError, UnicodeError):
                continue
            future = self.pending.get(response.get("id"))
            if future is not None and not future.done():
                future.set_result(response)
        if len(self.json_buffer) > 4096:
            self.json_buffer.clear()

    async def command(self, cmd, **fields):
        self.command_number += 1
        request_id = f"bench-{self.command_number}"
        future = asyncio.get_running_loop().create_future()
        self.pending[request_id] = future
        payload = (json.dumps(dict(id=request_id, cmd=cmd, **fields), separators=(",", ":")) + "\n").encode()
        try:
            for offset in range(0, len(payload), 20):
                await self.client.write_gatt_char(RX, payload[offset:offset + 20], response=True)
            response = await asyncio.wait_for(future, 10)
            if not response.get("ok"):
                raise RuntimeError(f"{self.name}: {cmd}: {response}")
            return response
        finally:
            self.pending.pop(request_id, None)

    async def connect(self):
        await self.client.connect()
        if self.client.services.get_service(SERVICE) is None:
            raise RuntimeError(f"{self.name}: SMOLEs service not found")
        await self.client.start_notify(TX, self.notification)
        status = await self.command("get_status")
        print(json.dumps(dict(device=self.name, mtu=self.client.mtu_size, initial_status=status)), flush=True)
        if status["status"]["recording"]:
            raise RuntimeError(f"{self.name}: stop the existing recording before benchmarking")

    async def measure(self, rate, args):
        if rate is not None:
            await self.command("set_sampling", rate_hz=rate, settle_us=args.settle_us,
                               post_read_us=args.post_read_us, keep_awake=True)
            self.changed = True
        capture = Capture()
        self.capture = capture
        started = time.perf_counter()
        self.started = True
        await self.command("start_recording")
        await asyncio.sleep(args.seconds)
        await self.command("stop_recording")
        elapsed = time.perf_counter() - started
        self.started = False
        await asyncio.sleep(1) # Drain trailing queued chunks before counting loss.
        self.capture = None
        result = dict(device=self.name, mtu=self.client.mtu_size,
                      settle_us=args.settle_us if rate is not None else "firmware default",
                      post_read_us=args.post_read_us if rate is not None else "firmware default",
                      **capture.summary(elapsed, rate))
        print(json.dumps(result), flush=True)
        return result

    async def close(self):
        if not self.client.is_connected:
            return
        try:
            if self.started:
                await self.command("stop_recording")
            if self.changed:
                await self.command("set_sampling", rate_hz=0, settle_us=1000,
                                   post_read_us=1000, keep_awake=False)
        finally:
            await self.client.disconnect()


async def run(args):
    from bleak import BleakScanner
    found = await BleakScanner.discover(timeout=10, return_adv=True)
    devices = []
    for device, adv in found.values():
        name = adv.local_name or device.name or ""
        if "SMOLE" in name.upper():
            print(json.dumps(dict(discovered_name=name, address=device.address)), flush=True)
        if name in args.names:
            devices.append((device, name))
    if args.scan:
        return
    for name in args.names:
        if sum(n == name for _, n in devices) != 1:
            raise RuntimeError(f"Expected exactly one {name}; wake it, close other BLE apps, and scan again")
    sessions = [Session(device, name) for device, name in devices]
    results = []
    try:
        for session in sessions:
            await session.connect()
        for rate in ([None] if args.baseline else args.rates):
            print(f"Testing {len(sessions)} simultaneous connections, requested rate={rate}", flush=True)
            # Wait for all workers, including failed ones, before restoring settings.
            stage = await asyncio.gather(*(s.measure(rate, args) for s in sessions), return_exceptions=True)
            for item in stage:
                if isinstance(item, BaseException):
                    raise item
                results.append(item)
    finally:
        closed = await asyncio.gather(*(s.close() for s in sessions), return_exceptions=True)
        for error in closed:
            if isinstance(error, BaseException):
                print(f"Cleanup warning: {error}", flush=True)
    passing = [r for r in results if r["transport_pass"] and r["imu_present"]
               and r["requested_hz"] is not None and r["requested_hz"] > 0]
    joint_rates = [rate for rate in args.rates if rate > 0 and
                   all(any(r["device"] == name and r["requested_hz"] == rate
                           for r in passing) for name in args.names)]
    print(json.dumps({"results": results, "qualification":
          "Windows receiver measurement; repeat on Android with pressure settling validation",
          "highest_passing_requested_hz_per_device": {
              name: max((r["requested_hz"] for r in passing if r["device"] == name), default=None)
              for name in args.names},
          "highest_joint_passing_requested_hz": max(joint_rates, default=None)}), flush=True)


def main():
    from bleak.exc import BleakError
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scan", action="store_true")
    parser.add_argument("--baseline", action="store_true", help="Works with older firmware; does not change timing")
    parser.add_argument("--names", nargs="+", default=list(NAMES))
    parser.add_argument("--rates", nargs="+", type=int, default=[10, 25, 50, 100, 200])
    parser.add_argument("--seconds", type=float, default=60)
    parser.add_argument("--settle-us", type=int, default=1000)
    parser.add_argument("--post-read-us", type=int, default=0)
    args = parser.parse_args()
    if (not math.isfinite(args.seconds) or args.seconds < 5 or
            not 50 <= args.settle_us <= 2000 or not 0 <= args.post_read_us <= 2000 or
            any(not 0 <= rate <= 500 for rate in args.rates)):
        parser.error("seconds >=5; settle-us 50..2000; post-read-us 0..2000; rates 0..500")
    try:
        asyncio.run(run(args))
    except (BleakError, RuntimeError, OSError, TimeoutError) as error:
        raise SystemExit(f"Benchmark could not complete: {error}") from error


if __name__ == "__main__":
    main()
