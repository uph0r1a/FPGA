"""Tests for virtual_board/chip.py with a FAKE chip, so the serial transmitter and the real-time loop can be checked exactly."""
import sys
import threading
import unittest
from pathlib import Path

PROJECT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(PROJECT / "virtual_board"))
import chip as chip_module  # noqa: E402
from chip import SimulatedChip, Status  # noqa: E402

QUIET = Status(lamps=0x24, ns_level=1, ew_level=1, lost=1, state=0, modes=0, walk=0, pending=0, rx_pulse=0, rx_data=0)


class FakeShim:
    """Behaves like ChipShim, but is not a chip: it runs exactly as many ticks as asked and reports a status we script."""

    def __init__(self):
        self.tick = 0
        self.rx_changes = []                    # (tick, level) every time the Uart_Rx wire was set
        self.script = {}                        # tick -> Status to report in the run that ends at that tick
        self.status = QUIET

    def set_uart_rx(self, level):
        self.rx_changes.append((self.tick, level))

    def run(self, max_ticks):
        reported = self.status
        for upcoming in sorted(self.script):    # stop early at a scripted moment, like the real shim does
            if self.tick < upcoming <= self.tick + max_ticks:
                max_ticks = upcoming - self.tick
                reported = self.script.pop(upcoming)
                self.status = reported._replace(rx_pulse=0)     # a received byte is flagged for ONE tick only
                break
        self.tick += max_ticks
        return max_ticks, reported


class Recorder:
    """Plays the part of board.Board and writes down every call."""

    def __init__(self):
        self.calls = []

    def __getattr__(self, name):
        return lambda *arguments: self.calls.append((name, *arguments))


class SerialTransmitterTests(unittest.TestCase):
    def setUp(self):
        self.shim = FakeShim()
        self.recorder = Recorder()
        self.chip = SimulatedChip(self.shim, clock_hz=270_000, baud=1152, listener=self.recorder)

    def levels_by_bit(self):
        """The Uart_Rx wire as a list of (start tick, level)."""
        return self.shim.rx_changes

    def test_one_bit_is_234_ticks_like_in_uart_rx_sv(self):
        self.assertEqual(self.chip.ticks_per_bit, 234)               # 270000 / 1152 = 234.375, rounded
        self.assertEqual(SimulatedChip(FakeShim(), 27_000_000, 115200, self.recorder).ticks_per_bit, 234)

    def test_a_byte_becomes_start_bit_eight_data_bits_lowest_first_and_stop_bit(self):
        self.chip.queue_bytes(bytes([0b0000_1100]))                   # 0x0C
        self.chip.run_until_tick(20 * 234)
        # data bits of 0x0C, lowest first: 0 0 1 1 0 0 0 0
        expected_levels = [0] + [0, 0, 1, 1, 0, 0, 0, 0] + [1]        # start, data, stop (the wire then stays idle = 1)
        expected = []
        for index, level in enumerate(expected_levels):
            expected.append((index * 234, level))
        expected.append((10 * 234, 1))                                # back to idle after the stop bit
        self.assertEqual(self.levels_by_bit(), expected)

    def test_two_bytes_go_back_to_back_without_a_gap(self):
        self.chip.queue_bytes(bytes([0xFF, 0x00]))
        self.chip.run_until_tick(30 * 234)
        starts = [tick for tick, level in self.levels_by_bit() if level == 0 and tick % 234 == 0]
        self.assertIn(0, starts)                                      # the first start bit
        self.assertIn(10 * 234, starts)                               # the second frame starts right after the first one
        bit_starts = [tick for tick, _ in self.levels_by_bit()]
        self.assertTrue(all(tick % 234 == 0 for tick in bit_starts))  # every change of the wire is exactly on a bit boundary

    def test_the_wire_stays_idle_without_bytes(self):
        self.chip.run_until_tick(5000)
        self.assertEqual(self.levels_by_bit(), [])                    # nothing was ever set: the wire is idle (1) from the start

    def test_the_chip_is_never_run_past_the_wanted_tick(self):
        self.chip.queue_bytes(bytes([0xAA]))
        self.chip.run_until_tick(1000)
        self.assertEqual(self.chip.ticks, 1000)
        self.assertEqual(self.shim.tick, 1000)

    def test_a_long_catch_up_is_done_in_pieces(self):
        self.chip.run_until_tick(chip_module.MAX_TICKS_AT_ONCE * 3)
        self.assertEqual(self.chip.ticks, chip_module.MAX_TICKS_AT_ONCE)   # one call does at most that much (the loop calls again)


class ReportingTests(unittest.TestCase):
    def setUp(self):
        self.shim = FakeShim()
        self.recorder = Recorder()
        self.chip = SimulatedChip(self.shim, clock_hz=1000, baud=100, listener=self.recorder)   # 1 tick = 1 ms

    def test_first_status_reports_everything(self):
        self.chip.run_until_tick(5)
        names = [call[0] for call in self.recorder.calls]
        self.assertEqual(names, ["lamps_changed", "inside_changed"])
        self.assertEqual(self.recorder.calls[0], ("lamps_changed", 5, 0x24))
        self.assertEqual(self.recorder.calls[1], ("inside_changed", 5, 1, 1, 1, 0, 0, 0, 0))

    def test_only_changes_are_reported_with_the_right_time(self):
        self.chip.run_until_tick(5)                                                # the first report (everything) ...
        self.recorder.calls.clear()                                                # ... is not what this test is about
        self.shim.script[100] = QUIET._replace(lamps=0x0C)                         # the lamps change at tick 100
        self.shim.script[250] = QUIET._replace(lamps=0x0C, lost=0, ns_level=3)     # something inside changes at tick 250
        self.chip.run_until_tick(300)
        self.assertEqual(self.recorder.calls, [
            ("lamps_changed", 100, 0x0C),
            ("inside_changed", 250, 3, 1, 0, 0, 0, 0, 0),
        ])

    def test_a_received_byte_is_reported_once(self):
        self.shim.script[40] = QUIET._replace(rx_pulse=1, rx_data=0x0C)
        self.chip.run_until_tick(100)
        received = [call for call in self.recorder.calls if call[0] == "byte_received"]
        self.assertEqual(received, [("byte_received", 40, 0x0C)])


class RealTimeLoopTests(unittest.TestCase):
    def test_simulated_time_follows_the_clock_and_lag_is_reported(self):
        shim = FakeShim()
        recorder = Recorder()
        chip = SimulatedChip(shim, clock_hz=1000, baud=100, listener=recorder)
        stop = threading.Event()
        # A fake clock that jumps: 0 s, 0.1 s, then suddenly 1.0 s (the computer "froze"), then 1.01 s, then we stop.
        times = iter([0.0, 0.0, 0.1, 1.0, 1.01])
        rests = []

        def fake_clock():
            try:
                return next(times)
            except StopIteration:
                stop.set()
                return 1.01

        chip.run_in_real_time(stop, clock=fake_clock, rest=rests.append)
        self.assertEqual(recorder.calls[0], ("chip_started", 1000, 100))
        lag = [call for call in recorder.calls if call[0] == "lag_changed"]
        self.assertEqual(lag[0], ("lag_changed", 100, True))               # 0.9 s behind real time at simulated time 100 ms
        self.assertEqual(lag[-1][2], False)                                # and it caught up again
        self.assertGreaterEqual(chip.ticks, 1000)                          # simulated time reached real time
        self.assertTrue(rests)                                             # when ahead of real time it rests


if __name__ == "__main__":
    unittest.main()
