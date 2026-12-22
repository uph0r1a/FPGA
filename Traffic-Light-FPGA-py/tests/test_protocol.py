"""Tests for protocol.py: the one-byte message layout."""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import protocol  # noqa: E402


class ProtocolTests(unittest.TestCase):
    def test_known_bytes(self):
        # The examples written in README.md and in the chip's testbenches.
        self.assertEqual(protocol.make_byte(3, 0), 0x0C)                      # NS busy 3, EW 0
        self.assertEqual(protocol.make_byte(3, 1), 0x0D)
        self.assertEqual(protocol.make_byte(0, 0, pedestrian=True), 0x10)
        self.assertEqual(protocol.make_byte(0, 0, night=True), 0x20)
        self.assertEqual(protocol.make_byte(0, 0, emergency="ns"), 0x80)
        self.assertEqual(protocol.make_byte(0, 0, emergency="ew"), 0xC0)
        self.assertEqual(protocol.make_byte(3, 3, True, True, "ew"), 0xFF)

    def test_every_valid_byte_survives_a_round_trip(self):
        for value in range(256):
            parts = protocol.split_byte(value)
            if parts["invalid"]:
                continue
            rebuilt = protocol.make_byte(parts["ns_level"], parts["ew_level"], parts["pedestrian"],
                                         parts["night"], parts["emergency"])
            self.assertEqual(rebuilt, value, hex(value))

    def test_the_invalid_combination_is_bit_6_without_bit_7(self):
        invalid = [value for value in range(256) if protocol.split_byte(value)["invalid"]]
        self.assertEqual(len(invalid), 64)                                    # bit 6 = 1, bit 7 = 0, six free bits
        self.assertTrue(all(value & 0xC0 == 0x40 for value in invalid))

    def test_levels_are_limited_to_two_bits(self):
        self.assertEqual(protocol.make_byte(7, 5), protocol.make_byte(3, 1))  # only the lowest two bits count

    def test_unknown_emergency_choice_is_an_error(self):
        with self.assertRaises(ValueError):
            protocol.make_byte(0, 0, emergency="left")


if __name__ == "__main__":
    unittest.main()
