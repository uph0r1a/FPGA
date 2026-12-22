"""Tests for virtual_board/board.py: the dashboard's model of the chip, and the page's buttons."""
import sys
import unittest
from pathlib import Path
from unittest import mock

PROJECT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(PROJECT))
sys.path.insert(0, str(PROJECT / "virtual_board"))
import board  # noqa: E402


class TimingTests(unittest.TestCase):
    def test_timings_are_read_from_the_systemverilog(self):
        # If someone renames a parameter in src/*.sv, board.py can no longer find it: this test notices.
        self.assertEqual(board.GREEN_MS_BY_LEVEL, [4000, 6000, 8000, 10000])
        self.assertEqual(board.TIMING_MS["Yellow"], 2000)
        self.assertEqual(board.TIMING_MS["All_Red"], 1000)
        self.assertEqual(board.TIMING_MS["Walk"], 6000)
        self.assertEqual(board.TIMING_MS["Watchdog"], 3000)
        self.assertEqual(board.TIMING_MS["Emergency_Max"], 30000)


class BoardTests(unittest.TestCase):
    def feed(self, *reports):
        """Each report is a short text like the chip used to print: "H clock baud", "P ms lamps", "S ms ns ew lost state modes walk pending",
        "R ms byte", "W ms lag|ok" (numbers P and R in hex). It is turned into the call chip.py would make."""
        for report in reports:
            kind, *fields = report.split()
            if kind == "H":
                self.board.chip_started(int(fields[0]), int(fields[1]))
            elif kind == "P":
                self.board.lamps_changed(int(fields[0]), int(fields[1], 16))
            elif kind == "R":
                self.board.byte_received(int(fields[0]), int(fields[1], 16))
            elif kind == "S":
                self.board.inside_changed(int(fields[0]), *map(int, fields[1:]))
            elif kind == "W":
                self.board.lag_changed(int(fields[0]), fields[1] == "lag")

    def setUp(self):
        self.board = board.Board()
        self.sender = board.DashboardSender()

    def test_lamps_become_colours(self):
        self.feed("H 270000 1152", "P 0 24")                       # 0x24 = NS red + EW red
        snapshot = self.board.snapshot(self.sender)
        self.assertEqual((snapshot["ns"], snapshot["ew"]), ("R", "R"))
        self.assertEqual(snapshot["leds"], [True, False, False, True, False, False])
        self.feed("P 1000 0c")                                      # 0x0C = NS green + EW red
        snapshot = self.board.snapshot(self.sender)
        self.assertEqual((snapshot["ns"], snapshot["ew"]), ("G", "R"))
        self.assertEqual(snapshot["lamps"], 0x0C)

    def test_all_lamps_dark_before_the_chip_says_anything(self):
        snapshot = self.board.snapshot(self.sender)
        self.assertEqual((snapshot["ns"], snapshot["ew"]), ("-", "-"))
        self.assertEqual(snapshot["state_name"], "Starting")

    def test_green_length_follows_the_level_when_the_green_starts(self):
        self.feed("H 270000 1152", "S 0 1 1 1 0 0 0 0")             # all red, fallback level 1
        self.feed("S 1000 3 0 0 1 0 0 0")                            # NS green begins, the NS level is now 3
        self.assertEqual(self.board.phase_length_ms, 10000)
        self.feed("S 2000 1 0 0 1 0 0 0")                            # the level drops during the green ...
        self.assertEqual(self.board.phase_length_ms, 10000)          # ... the running green keeps its length
        self.assertEqual(self.board.phase_start_ms, 1000)
        self.feed("S 11000 1 0 0 2 0 0 0", "S 13000 1 0 0 3 0 0 0")  # yellow, then all red
        self.feed("S 14000 1 0 0 4 0 0 0")                           # EW green with EW level 0
        self.assertEqual(self.board.phase_length_ms, 4000)

    def test_the_log_tells_what_happened(self):
        self.feed("H 270000 1152", "S 0 1 1 1 0 0 0 0")
        self.feed("R 500 0c", "S 500 3 0 0 0 0 0 0")
        self.feed("R 1000 40")                                       # bit 6 without bit 7: the chip ignores it
        text = "\n".join(self.board.log)
        self.assertIn("Watchdog: fallback to level 1", text)
        self.assertIn("Camera data OK", text)
        self.assertIn("Received 0x0C", text)
        self.assertIn("Received 0x40 (ignored)", text)
        self.assertIn("all red (NS next)", text)

    def test_received_bytes_are_counted(self):
        self.feed("H 270000 1152", "R 500 0c", "R 1000 0c", "R 1500 0d")
        snapshot = self.board.snapshot(self.sender)
        self.assertEqual(snapshot["rx"]["count"], 3)
        self.assertEqual(snapshot["rx"]["last"], 0x0D)

    def test_modes_and_walk(self):
        # modes = emergency<<3 | emergency_ew<<2 | night<<1 | pedestrian button.  11 = 0b1011: emergency (on NS) + night + button.
        # Fields of the S line: ms, ns level, ew level, lost, state (6 = walk after NS), modes, walk, pending.
        self.feed("H 270000 1152", "S 0 1 1 0 6 11 1 0")
        modes = self.board.snapshot(self.sender)["modes"]
        self.assertTrue(modes["emergency"] and modes["night"] and modes["ped_button"])
        self.assertFalse(modes["emergency_ew"])
        self.assertTrue(modes["walk"])
        self.assertEqual(self.board.phase_length_ms, 6000)

    def test_lag_warning(self):
        self.feed("H 270000 1152", "W 100 lag")
        self.assertTrue(self.board.snapshot(self.sender)["lag"])
        self.feed("W 900 ok")
        snapshot = self.board.snapshot(self.sender)
        self.assertFalse(snapshot["lag"])
        self.assertTrue(snapshot["lag_ever"])

    def test_events(self):
        self.feed("H 270000 1152", "P 0 24", "S 0 1 1 1 0 0 0 0", "R 500 0c")
        next_number, events = self.board.events_since(0)
        self.assertEqual(next_number, 3)
        self.assertEqual([event["k"] for event in events], ["P", "S", "R"])
        self.assertEqual(events[0]["lamps"], 0x24)
        self.assertEqual(self.board.events_since(2)[1][0]["k"], "R")       # only what is newer than number 2
        self.assertEqual(self.board.events_since(3)[1], [])


class DashboardSenderTests(unittest.TestCase):
    def setUp(self):
        self.sender = board.DashboardSender()

    def test_starts_switched_off(self):
        self.assertFalse(self.sender.on)

    def test_levels_start_sending_and_make_the_byte(self):
        self.sender.configure({"ns": "3", "ew": "0"})
        self.assertTrue(self.sender.on)
        self.assertEqual(self.sender.build_byte(), 0x0C)

    def test_levels_are_clamped(self):
        self.sender.configure({"ns": "9", "ew": "-4"})
        self.assertEqual((self.sender.ns, self.sender.ew), (3, 0))

    def test_text_instead_of_a_number_is_an_error(self):
        with self.assertRaises(ValueError):
            self.sender.configure({"ns": "abc"})

    def test_modes(self):
        self.sender.configure({"ns": "0", "ew": "0", "night": "1", "em": "ew"})
        self.assertEqual(self.sender.build_byte(), 0x20 | 0xC0)
        self.sender.configure({"em": "off", "night": "0"})
        self.assertEqual(self.sender.build_byte(), 0x00)

    def test_pedestrian_pulse(self):
        with mock.patch.object(board.time, "monotonic", return_value=50.0):
            self.sender.configure({"ped": "1"})
            self.assertTrue(self.sender.build_byte() & 0x10)
        with mock.patch.object(board.time, "monotonic", return_value=52.0):
            self.assertFalse(self.sender.build_byte() & 0x10)

    def test_stop_switches_everything_off(self):
        self.sender.configure({"ns": "2", "ew": "2", "night": "1", "em": "ns"})
        self.sender.configure({"stop": "1"})
        self.assertFalse(self.sender.on)
        self.assertFalse(self.sender.night)
        self.assertEqual(self.sender.emergency, "off")
        self.assertEqual((self.sender.ns, self.sender.ew), (2, 2))         # the chosen levels are kept for the next start


if __name__ == "__main__":
    unittest.main()
