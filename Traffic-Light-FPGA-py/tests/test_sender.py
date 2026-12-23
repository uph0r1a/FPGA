"""Tests for camera/sender.py (everything that does not need a camera)."""
import importlib.util
import subprocess
import sys
import threading
import unittest
from pathlib import Path
from unittest import mock

PROJECT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("sender", PROJECT / "camera" / "sender.py")
sender = importlib.util.module_from_spec(spec)
spec.loader.exec_module(sender)

try:
    import numpy
except ImportError:                      # OpenCV (which brings numpy) is optional for these tests
    numpy = None


class LevelTests(unittest.TestCase):
    def test_levels_with_the_default_thresholds(self):
        thresholds = [0.01, 0.04, 0.10]
        cases = [(0.0, 0), (0.0099, 0), (0.01, 1), (0.039, 1), (0.04, 2), (0.099, 2), (0.10, 3), (1.0, 3)]
        for fraction, expected in cases:
            self.assertEqual(sender.level_from_motion(fraction, thresholds), expected, fraction)


class CommandTests(unittest.TestCase):
    def setUp(self):
        self.state = sender.TrafficState()

    def test_levels(self):
        self.state.apply_command("3 1")
        self.assertEqual((self.state.ns_level, self.state.ew_level), (3, 1))
        self.assertEqual(self.state.build_byte(), 0x0D)

    def test_night_and_emergency(self):
        self.state.apply_command("night on")
        self.state.apply_command("em ew")
        self.assertEqual(self.state.build_byte(), 0x20 | 0xC0)
        self.state.apply_command("night off")
        self.state.apply_command("em off")
        self.assertEqual(self.state.build_byte(), 0x00)

    def test_extra_spaces_and_capitals_are_fine(self):
        self.state.apply_command("  EM   NS ")
        self.assertEqual(self.state.emergency, "ns")

    def test_pedestrian_bit_lasts_only_a_moment(self):
        with mock.patch.object(sender.time, "monotonic", return_value=100.0):
            self.state.apply_command("ped")
            self.assertTrue(self.state.build_byte() & 0x10)
        with mock.patch.object(sender.time, "monotonic", return_value=100.0 + sender.PEDESTRIAN_PULSE_SECONDS + 0.1):
            self.assertFalse(self.state.build_byte() & 0x10)

    def test_nonsense_changes_nothing(self):
        with mock.patch("builtins.print") as printed:
            for text in ("hello", "4 1", "3", "em left", "night maybe"):
                self.state.apply_command(text)
        self.assertEqual(self.state.build_byte(), 0x00)
        self.assertEqual(printed.call_count, 5)               # each one printed the "Use: ..." help


class WindowKeyTests(unittest.TestCase):
    def test_keys(self):
        self.assertEqual(sender.window_key_to_command(ord("p"), False), "ped")
        self.assertEqual(sender.window_key_to_command(ord("n"), False), "night on")
        self.assertEqual(sender.window_key_to_command(ord("n"), True), "night off")
        self.assertEqual(sender.window_key_to_command(ord("1"), False), "em ns")
        self.assertEqual(sender.window_key_to_command(ord("2"), False), "em ew")
        self.assertEqual(sender.window_key_to_command(ord("0"), False), "em off")
        self.assertIsNone(sender.window_key_to_command(255, False))      # 255 = no key pressed


@unittest.skipIf(numpy is None, "numpy is not installed")
class MotionAveragerTests(unittest.TestCase):
    def test_fractions_of_the_two_halves(self):
        mask = numpy.zeros((10, 20), numpy.uint8)
        mask[:, :10] = 255                                    # the whole left half moves
        mask[:5, 10:] = 255                                   # the upper half of the right half moves
        averager = sender.MotionAverager()
        averager.add(mask)
        averager.add(numpy.zeros((10, 20), numpy.uint8))      # then a picture where nothing moves
        left, right = averager.average()
        self.assertAlmostEqual(left, 0.5)                     # (1.0 + 0.0) / 2
        self.assertAlmostEqual(right, 0.25)                   # (0.5 + 0.0) / 2
        averager.reset()
        self.assertEqual(averager.pictures, 0)


class CommandLineTests(unittest.TestCase):
    def run_sender(self, *arguments):
        return subprocess.run([sys.executable, str(PROJECT / "camera" / "sender.py"), *arguments],
                              capture_output=True, text=True, timeout=20)

    def test_keyboard_dry_run_prints_the_bytes(self):
        program = subprocess.Popen([sys.executable, str(PROJECT / "camera" / "sender.py"), "--fake", "--dry-run"],
                                   stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        give_up = threading.Timer(15, program.kill)              # never let the test hang
        give_up.start()
        program.stdin.write("3 1\n")
        program.stdin.flush()
        # Read the output until the typed levels show up, and only then type q. (Whether a "0 0" byte is printed before
        # them depends on which of the program's two threads is quicker, so the test must not expect it.)
        seen = []
        for line in program.stdout:
            seen.append(line)
            if "NS 3  EW 1  byte 0x0D" in line:
                break
        output, errors = program.communicate("q\n", timeout=10)
        give_up.cancel()
        self.assertEqual(program.returncode, 0, errors)
        self.assertIn("NS 3  EW 1  byte 0x0D", "".join(seen))

    def test_thresholds_must_increase(self):
        result = self.run_sender("--fake", "--dry-run", "--thresholds", "0.2", "0.1", "0.3")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("increasing", result.stderr)

    def test_a_missing_virtual_board_gives_a_clear_message(self):
        result = self.run_sender("--fake", "--port", "socket://localhost:1")        # nothing listens on port 1
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Is the virtual board running?", result.stderr)
        self.assertNotIn("Traceback", result.stderr)

    def test_one_of_port_or_dry_run_is_required(self):
        result = self.run_sender("--fake")
        self.assertNotEqual(result.returncode, 0)


if __name__ == "__main__":
    unittest.main()
