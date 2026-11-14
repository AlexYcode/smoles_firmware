"""Receiver checks need no BLE hardware or third-party packages."""
import binascii
from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from ble_benchmark import Capture


def packets(sequence=0, timestamp=10000, flags=0):
    frame = bytearray(74)
    struct.pack_into("<HBBBBIQQ", frame, 0, 0x534D, 1, 1, flags, 0,
                     sequence, timestamp, 1700000000000)
    struct.pack_into("<H", frame, 72, binascii.crc_hqx(frame[:72], 0xFFFF))
    return [struct.pack("<HBBIHH", 0x4348, 1, 2, sequence, i, 10) + frame[i*8:i*8+8]
            for i in range(10)]


class CaptureTests(unittest.TestCase):
    def test_reassembles_out_of_order_and_detects_sequence_loss(self):
        capture = Capture()
        for seq in (0, 2):
            for packet in reversed(packets(seq, (seq + 1) * 10000)):
                capture.feed(packet, seq)
        result = capture.summary(1, 10)
        self.assertEqual(result["complete_crc_valid_frames"], 2)
        self.assertEqual(result["observed_missing_frames"], 1)
        self.assertFalse(result["transport_pass"])

    def test_crc_corruption_is_not_counted_as_delivered(self):
        capture = Capture()
        damaged = packets()
        damaged[3] = damaged[3][:-1] + bytes([damaged[3][-1] ^ 1])
        for packet in damaged:
            capture.feed(packet, 0)
        self.assertEqual(capture.errors["crc_failure"], 1)
        self.assertFalse(capture.frames)

    def test_incomplete_tail_and_unavailable_imu(self):
        capture = Capture()
        for packet in packets(flags=1):
            capture.feed(packet, 0)
        capture.feed(packets(1)[0], 0)
        result = capture.summary(1, 1)
        self.assertEqual(result["observed_missing_frames"], 1)
        self.assertEqual(result["imu_unavailable_frames"], 1)
        self.assertFalse(result["imu_present"])

    def test_micros_wrap_is_not_a_huge_gap(self):
        capture = Capture()
        for seq, timestamp in ((0, 0xFFFFFF00), (1, 9744)):
            for packet in packets(seq, timestamp):
                capture.feed(packet, seq)
        result = capture.summary(1, 2)
        self.assertEqual(result["device_interval_median_ms"], 10)
        self.assertTrue(result["transport_pass"])

    def test_truncated_chunk_is_rejected(self):
        capture = Capture()
        capture.feed(packets()[0][:-1], 0)
        self.assertEqual(capture.errors["invalid_chunk_length"], 1)


if __name__ == "__main__":
    unittest.main()
