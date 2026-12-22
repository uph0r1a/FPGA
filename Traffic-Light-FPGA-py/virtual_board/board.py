"""
THE DASHBOARD'S MODEL OF THE CHIP.

chip.py runs the simulated chip and calls the methods below (chip_started, lamps_changed, inside_changed, byte_received,
lag_changed) whenever something happens, always with the SIMULATED time in milliseconds. This file keeps the picture of
"what the chip is doing right now", so virtual_board.py can hand it to the web page as JSON.
It does NOT decide anything about the lights: the chip does (src/traffic_fsm.sv). This file only DISPLAYS.

Two classes:
    DashboardSender   what the buttons on the web page want to send (levels, night, pedestrian, emergency)
    Board             what the chip is doing (lamps, state, watchdog, last byte ...)
"""
from collections import deque
from pathlib import Path
import re
import time

import protocol

# ---------------------------------------------------------------------------------------------
# Numbers that must match the SystemVerilog
# ---------------------------------------------------------------------------------------------
# The state numbers the chip reports, in the same order as `typedef enum` in src/traffic_fsm.sv.
STATE_NAMES = [
    "all red (NS next)",            # 0
    "NS green",                     # 1
    "NS yellow",                    # 2
    "all red (EW next)",            # 3
    "EW green",                     # 4
    "EW yellow",                    # 5
    "pedestrians walk (after NS)",  # 6
    "pedestrians walk (after EW)",  # 7
    "night mode (flashing)",        # 8
]
NS_GREEN, EW_GREEN = 1, 4
WALK_STATES = (6, 7)

# The "modes" number the chip reports: emergency<<3 | emergency_ew<<2 | night<<1 | pedestrian button.
MODE_PEDESTRIAN_BUTTON = 1
MODE_NIGHT = 2
MODE_EMERGENCY_EW = 4
MODE_EMERGENCY = 8

# The six lamp outputs, from bit 5 down to bit 0 (1 = lit).
LAMP_BITS = [5, 4, 3, 2, 1, 0]      # NS red, NS yellow, NS green, EW red, EW yellow, EW green

# Timing: read from the SAME .sv files that the simulation is built from, so the page can never show
# numbers that differ from the chip. It looks for lines like "parameter int unsigned Yellow_Sec = 2".
SOURCE_FOLDER = Path(__file__).resolve().parents[1] / "src"
_sources = (SOURCE_FOLDER / "traffic_fsm.sv").read_text() + (SOURCE_FOLDER / "traffic_top.sv").read_text()
_seconds = dict(re.findall(r"parameter int unsigned (\w+)_Sec\s*=\s*([\d_]+)", _sources))
TIMING_MS = {name: 1000 * int(value) for name, value in _seconds.items()}   # e.g. TIMING_MS["Yellow"] = 2000
GREEN_MS_BY_LEVEL = [TIMING_MS["Base_Green"] + level * TIMING_MS["Green_Step"] for level in range(4)]   # 4, 6, 8, 10 s


def lamp_colour(red_yellow_green):
    """Takes three True/False values (red, yellow, green) and returns the colour letter that is on, or '-'."""
    for letter, is_lit in zip("RYG", red_yellow_green):
        if is_lit:
            return letter
    return "-"


# ---------------------------------------------------------------------------------------------
# The buttons on the web page
# ---------------------------------------------------------------------------------------------
class DashboardSender:
    """Remembers what the web page's buttons say, and builds the byte (like camera/sender.py does for the camera)."""

    def __init__(self):
        self.on = False                  # True while "Start sending" is active
        self.ns = 0
        self.ew = 0
        self.night = False
        self.emergency = "off"           # "off", "ns" or "ew"
        self.pedestrian_until = 0.0      # the pedestrian bit stays set until this time (time.monotonic)

    def configure(self, query):
        """Applies one request from the page. `query` holds the parts after the ? in /send?ns=3&ew=0&ped=1.
        A mode button also starts sending. 'stop' switches everything off."""
        if "stop" in query:
            self.on = False
            self.night = False
            self.emergency = "off"
            self.pedestrian_until = 0.0
            return
        self.ns = max(0, min(3, int(query.get("ns", self.ns))))      # clamp to 0..3 (int() raises ValueError for text)
        self.ew = max(0, min(3, int(query.get("ew", self.ew))))
        self.on = True
        if "night" in query:
            self.night = query["night"] in ("1", "on")
        if "em" in query:
            self.emergency = query["em"] if query["em"] in ("ns", "ew") else "off"
        if "ped" in query:
            self.pedestrian_until = time.monotonic() + 1.2           # same idea as PEDESTRIAN_PULSE_SECONDS in sender.py

    def build_byte(self):
        pedestrian_pressed = time.monotonic() < self.pedestrian_until
        return protocol.make_byte(self.ns, self.ew, pedestrian_pressed, self.night, self.emergency)

    def as_dict(self):
        return dict(on=self.on, ns=self.ns, ew=self.ew, night=self.night, emergency=self.emergency)


# ---------------------------------------------------------------------------------------------
# The chip
# ---------------------------------------------------------------------------------------------
class Board:
    """Everything the page shows about the chip. chip.py reports what happens; ask for the picture with snapshot()."""

    def __init__(self, serial_port_number=7777):
        self.serial_port_number = serial_port_number   # only shown on the page ("python camera/sender.py --port socket://localhost:7777")
        self.wall_clock_start = time.monotonic()   # real time when the simulation started (set again by chip_started)
        self.clock_hz, self.baud = 270000, 1152    # simulation speed (chip_started tells the real values)
        self.lamps = 0x00                          # the six lamp outputs, 1 = lit (all dark until the chip says otherwise)
        self.state = -1                            # -1 = the chip has not reported its inside state yet
        self.ns_level = self.ew_level = 1          # levels the light is using (the chip starts on fallback level 1)
        self.camera_lost = True                    # the watchdog's "no data" flag
        self.modes = 0                             # the MODE_* bits
        self.walk = 0                              # the Walk output
        self.pedestrian_pending = 0                # a pedestrian pressed the button and waits for the walk phase
        self.lagging = False                       # simulation currently slower than real time?
        self.has_lagged = False                    # has it ever been?
        self.sim_ms = 0                            # simulated time of the latest report from the chip
        self.phase_start_ms = 0                    # simulated time when the current state began
        self.phase_length_ms = 0                   # how long the current state lasts (0 = no fixed length)
        self.last_byte = None                      # last byte the chip received
        self.last_byte_ms = None                   # simulated time of that byte
        self.bytes_received = 0
        self.tcp_clients = 0                       # programs connected to the serial port (set by virtual_board.py)
        self.events = deque(maxlen=4096)           # for /events: every lamp / state / byte change
        self.event_count = 0                       # how many events there have ever been (= the number the next event gets)
        self.log = deque(maxlen=14)                # the last few lines of the page's log box

    # ----- what the chip tells us (chip.py calls these) -----------------------------------------
    def chip_started(self, clock_hz, baud):
        self.wall_clock_start = time.monotonic()
        self.clock_hz, self.baud = clock_hz, baud

    def lag_changed(self, ms, is_lagging):
        """The simulation fell behind real time (True) or caught up again (False)."""
        self.sim_ms = ms
        self.lagging = is_lagging
        self.has_lagged = self.has_lagged or is_lagging

    def lamps_changed(self, ms, lamps):
        self.sim_ms = ms
        self.lamps = lamps
        self._remember_event(dict(k="P", ms=ms, lamps=lamps))

    def byte_received(self, ms, value):
        self.sim_ms = ms
        self.bytes_received += 1
        self.last_byte_ms = ms
        if value != self.last_byte:                # the log only shows a byte when it is different from the one before
            invalid = value & 0xC0 == 0x40         # bit 6 without bit 7: the chip ignores it
            self._log(f"Received 0x{value:02X}" + (" (ignored)" if invalid else ""))
        self.last_byte = value
        self._remember_event(dict(k="R", ms=ms, byte=value))

    def inside_changed(self, ms, ns_level, ew_level, lost, state, modes, walk, pending):
        """Something inside the chip changed: the levels in use, the watchdog, the light's state, the modes."""
        self.sim_ms = ms
        self._remember_event(dict(k="S", ms=ms, ns=ns_level, ew=ew_level, lost=lost, state=state, modes=modes,
                                  walk=walk, pending=pending))
        self.ns_level, self.ew_level = ns_level, ew_level

        if self.camera_lost != bool(lost) or self.state == -1:
            self.camera_lost = bool(lost)
            self._log("Watchdog: fallback to level 1" if self.camera_lost else "Camera data OK")

        if pending and not self.pedestrian_pending:
            self._log("Pedestrian button pressed")

        if (self.modes >> 1) != (modes >> 1):      # emergency or night changed (the pedestrian bit is not logged here)
            emergency_text = ["off", "off", "NS", "EW"][modes >> 2]
            self._log("Emergency: " + emergency_text + (" · Night requested" if modes & MODE_NIGHT else " · Night off"))
        self.modes, self.walk, self.pedestrian_pending = modes, walk, pending

        # A new state begins: remember when, and how long it will last. A level change during a green does NOT
        # restart the timer: the chip reads the level once when the green starts.
        if self.state != state:
            self.state = state
            self.phase_start_ms = ms
            self.phase_length_ms = self._length_of_state(state)
            length_text = f" · {self.phase_length_ms / 1000:g} s" if self.phase_length_ms else ""
            self._log(STATE_NAMES[state] + length_text)

    def _remember_event(self, event):
        self.events.append(event)
        self.event_count += 1

    def _length_of_state(self, state):
        """How long the chip stays in `state`, in milliseconds (0 = no fixed length, the night mode)."""
        lengths = [TIMING_MS["All_Red"],                 # 0 all red before NS
                   GREEN_MS_BY_LEVEL[self.ns_level],     # 1 NS green: depends on the NS level
                   TIMING_MS["Yellow"],                  # 2 NS yellow
                   TIMING_MS["All_Red"],                 # 3 all red before EW
                   GREEN_MS_BY_LEVEL[self.ew_level],     # 4 EW green: depends on the EW level
                   TIMING_MS["Yellow"],                  # 5 EW yellow
                   TIMING_MS["Walk"], TIMING_MS["Walk"], # 6, 7 pedestrian walk phases
                   0]                                    # 8 night mode
        return lengths[state]

    def _log(self, message):
        self.log.append(f"{self.sim_ms / 1000:7.2f} s  {message}")

    # ----- what the page asks for ---------------------------------------------------------------
    def snapshot(self, dashboard_sender):
        """Everything the web page shows, as a dictionary (virtual_board.py turns it into JSON for /state)."""
        now_ms = int((time.monotonic() - self.wall_clock_start) * 1000)          # simulated time and real time run together
        elapsed_ms = min(self.phase_length_ms, max(0, now_ms - self.phase_start_ms))
        lamp_is_lit = [bool(self.lamps & (1 << bit)) for bit in LAMP_BITS]       # 6 True/False values, NS R Y G then EW R Y G
        modes = self.modes
        return dict(
            hz=self.clock_hz, baud=self.baud, lag=self.lagging, lag_ever=self.has_lagged,
            now_ms=now_ms, sim_ms=self.sim_ms,
            lamps=self.lamps, leds=lamp_is_lit,
            ns=lamp_colour(lamp_is_lit[:3]), ew=lamp_colour(lamp_is_lit[3:]),
            ns_level=self.ns_level, ew_level=self.ew_level, lost=self.camera_lost,
            state=self.state, state_name=STATE_NAMES[self.state] if self.state >= 0 else "Starting",
            phase=dict(len_ms=self.phase_length_ms, elapsed_ms=elapsed_ms, remaining_ms=self.phase_length_ms - elapsed_ms),
            modes=dict(emergency=bool(modes & MODE_EMERGENCY), emergency_ew=bool(modes & MODE_EMERGENCY_EW),
                       night=bool(modes & MODE_NIGHT), ped_button=bool(modes & MODE_PEDESTRIAN_BUTTON),
                       walk=bool(self.walk), ped_waiting=bool(self.pedestrian_pending),
                       emergency_max_ms=TIMING_MS["Emergency_Max"], walk_ms=TIMING_MS["Walk"]),
            timings=dict(green_ms=GREEN_MS_BY_LEVEL, yellow_ms=TIMING_MS["Yellow"], all_red_ms=TIMING_MS["All_Red"],
                         watchdog_ms=TIMING_MS["Watchdog"]),
            rx=dict(count=self.bytes_received, last=self.last_byte,
                    age_ms=None if self.last_byte is None else max(0, now_ms - self.last_byte_ms)),
            serial=dict(pty=None, tcp=self.serial_port_number, clients=self.tcp_clients),
            web=dashboard_sender.as_dict(), log=list(self.log))

    def events_since(self, first_wanted):
        """For /events: returns (number of the next event, the events from number `first_wanted` on)."""
        first_stored = self.event_count - len(self.events)                 # older events were pushed out of the deque
        return self.event_count, list(self.events)[max(0, first_wanted - first_stored):]

