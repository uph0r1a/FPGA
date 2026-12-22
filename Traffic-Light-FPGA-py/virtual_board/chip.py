"""
THE SIMULATED CHIP, seen from Python.

The chip itself is the SystemVerilog design in src/*.sv. Verilator turns it into C++, and the tiny shim chip_shim.cpp makes
it callable from Python as a shared library (build/libchip.so). This file does everything else that used to need C++:

    1. SERIAL TRANSMITTER   turns each byte we are given into a serial frame (start bit, 8 data bits, stop bit)
                            and puts it, bit by bit, on the chip's Uart_Rx input
    2. REAL-TIME PACING     runs the chip's clock so that simulated time equals real time (and notices when the
                            computer is too slow to keep up)
    3. REPORTING            tells a "listener" (board.py) whenever something the page shows has changed

Two classes:
    ChipShim        the ctypes wrapper around libchip.so (the only code that touches the C++)
    SimulatedChip   the three jobs above. It only needs an object that behaves like a ChipShim, so tests can use a fake one.

The listener (board.Board) gets these calls, always with the SIMULATED time in milliseconds:
    chip_started(clock_hz, baud)
    lamps_changed(ms, lamps)
    inside_changed(ms, ns_level, ew_level, lost, state, modes, walk, pending)
    byte_received(ms, value)
    lag_changed(ms, is_lagging)
"""
import collections
import ctypes
import threading
import time

# What the shim tells us after running the chip. The fields are the same, in the same order, as `struct ChipStatus`
# in chip_shim.cpp (which also explains what each of them means).
STATUS_FIELDS = ["lamps", "ns_level", "ew_level", "lost", "state", "modes", "walk", "pending", "rx_pulse", "rx_data"]
Status = collections.namedtuple("Status", STATUS_FIELDS)

# The part of the status that is reported as "the inside of the chip changed" (the lamps and the received byte have their own calls).
INSIDE_FIELDS = ["ns_level", "ew_level", "lost", "state", "modes", "walk", "pending"]

MAX_TICKS_AT_ONCE = 400_000          # never stay inside the chip longer than this in one go, so stopping stays quick
LAG_STARTS_AFTER_SECONDS = 0.25      # the simulation is "lagging" when it is more than this far behind real time ...
LAG_ENDS_BELOW_SECONDS = 0.05        # ... and it is "back" when it is within this
REST_SECONDS = 0.0005                # when ahead of real time, rest this long instead of using the whole processor


# ---------------------------------------------------------------------------------------------
# The C++ shim
# ---------------------------------------------------------------------------------------------
class ChipShim:
    """Wraps libchip.so. There is only ONE chip per program (the shim keeps it in a global variable)."""

    class _CStatus(ctypes.Structure):
        _fields_ = [(name, ctypes.c_int) for name in STATUS_FIELDS]

    def __init__(self, library_path):
        self.library = ctypes.CDLL(str(library_path))
        self.library.chip_run.argtypes = [ctypes.c_int, ctypes.POINTER(self._CStatus)]
        self.library.chip_run.restype = ctypes.c_int
        self.library.chip_set_uart_rx.argtypes = [ctypes.c_int]
        self.library.chip_init()
        self._status = self._CStatus()

    def set_uart_rx(self, level):
        self.library.chip_set_uart_rx(level)

    def run(self, max_ticks):
        """Runs the chip for up to `max_ticks` clock ticks; it stops early when something changed.
        Returns (ticks that were run, Status after the last tick)."""
        ticks = self.library.chip_run(max_ticks, ctypes.byref(self._status))
        return ticks, Status(*(getattr(self._status, name) for name in STATUS_FIELDS))


# ---------------------------------------------------------------------------------------------
# The simulation
# ---------------------------------------------------------------------------------------------
class SimulatedChip:
    def __init__(self, shim, clock_hz, baud, listener):
        self.shim = shim
        self.clock_hz = clock_hz
        self.listener = listener
        # Same rounding as src/uart_rx.sv uses for the length of one serial bit, in clock ticks.
        self.ticks_per_bit = (clock_hz + baud // 2) // baud
        self.baud = baud

        self.ticks = 0                              # how many clock ticks have been simulated
        self.bytes_waiting = collections.deque()    # bytes given to queue_bytes() that are not on the wire yet
        self.frame_bits = None                      # the 10 bits of the frame being sent (None = the wire is idle)
        self.bit_index = 0                          # which of the 10 bits is on the wire now
        self.ticks_left_in_bit = 0
        self.previous_status = None
        self.thread = None

    # ----- giving bytes to the chip -------------------------------------------------------------
    def queue_bytes(self, data):
        """Safe to call from any thread."""
        self.bytes_waiting.extend(data)             # deque.extend and popleft are safe to use from different threads

    # ----- the serial transmitter ---------------------------------------------------------------
    def _start_frame_if_idle(self):
        if self.frame_bits is None and self.bytes_waiting:
            value = self.bytes_waiting.popleft()
            # start bit (0), then the 8 data bits with the LOWEST bit first, then the stop bit (1)
            self.frame_bits = [0] + [(value >> bit) & 1 for bit in range(8)] + [1]
            self.bit_index = 0
            self.ticks_left_in_bit = self.ticks_per_bit
            self.shim.set_uart_rx(self.frame_bits[0])

    def _move_serial_on(self, ticks_run):
        if self.frame_bits is None:
            return
        self.ticks_left_in_bit -= ticks_run
        if self.ticks_left_in_bit > 0:
            return
        self.bit_index += 1                         # this bit is finished: put the next one on the wire
        if self.bit_index == len(self.frame_bits):
            self.frame_bits = None                  # the frame is complete: the wire goes back to idle (1)
            self.shim.set_uart_rx(1)
        else:
            self.ticks_left_in_bit = self.ticks_per_bit
            self.shim.set_uart_rx(self.frame_bits[self.bit_index])

    # ----- reporting ----------------------------------------------------------------------------
    def _report_changes(self, status):
        ms = self.ticks * 1000 // self.clock_hz     # simulated time in milliseconds
        before = self.previous_status
        if before is None or status.lamps != before.lamps:
            self.listener.lamps_changed(ms, status.lamps)
        if before is None or any(getattr(status, name) != getattr(before, name) for name in INSIDE_FIELDS):
            self.listener.inside_changed(ms, *(getattr(status, name) for name in INSIDE_FIELDS))
        if status.rx_pulse:
            self.listener.byte_received(ms, status.rx_data)
        self.previous_status = status

    # ----- running ------------------------------------------------------------------------------
    def run_until_tick(self, ticks_wanted):
        """Runs the chip until `ticks_wanted` clock ticks have been simulated (or MAX_TICKS_AT_ONCE ticks were run, whichever
        comes first). Between the chip's own events it also steps the serial transmitter."""
        ran_now = 0
        while self.ticks < ticks_wanted and ran_now < MAX_TICKS_AT_ONCE:
            self._start_frame_if_idle()
            ticks_to_run = min(ticks_wanted - self.ticks, MAX_TICKS_AT_ONCE - ran_now)
            if self.frame_bits is not None:
                ticks_to_run = min(ticks_to_run, self.ticks_left_in_bit)   # stop where the next serial bit begins
            ran, status = self.shim.run(ticks_to_run)
            self.ticks += ran
            ran_now += ran
            self._move_serial_on(ran)
            self._report_changes(status)

    def run_in_real_time(self, stop, clock=time.monotonic, rest=time.sleep):
        """The main loop: keeps simulated time equal to real time until `stop` (a threading.Event) is set."""
        self.listener.chip_started(self.clock_hz, self.baud)
        start_time = clock()
        lagging = False
        while not stop.is_set():
            ticks_wanted = int((clock() - start_time) * self.clock_hz)
            behind_seconds = (ticks_wanted - self.ticks) / self.clock_hz
            ms = self.ticks * 1000 // self.clock_hz
            if behind_seconds > LAG_STARTS_AFTER_SECONDS and not lagging:
                lagging = True
                self.listener.lag_changed(ms, True)
            elif lagging and behind_seconds <= LAG_ENDS_BELOW_SECONDS:
                lagging = False
                self.listener.lag_changed(ms, False)

            self.run_until_tick(ticks_wanted)
            if self.ticks >= ticks_wanted:
                rest(REST_SECONDS)                  # ahead of real time: let the processor rest a moment

    def start_thread(self):
        """Runs run_in_real_time in a background thread. Returns the Event that stops it."""
        stop = threading.Event()
        self.thread = threading.Thread(target=self.run_in_real_time, args=(stop,), daemon=True)
        self.thread.start()
        return stop

    def is_running(self):
        """False before start_thread() and after the thread has ended (for example because of an error)."""
        return self.thread is not None and self.thread.is_alive()
