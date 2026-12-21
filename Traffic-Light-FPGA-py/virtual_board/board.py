"""Translate Verilator's text messages into the dashboard's JSON data."""
from collections import deque
from pathlib import Path
import re
import time

SRC = Path(__file__).resolve().parents[1] / 'src'
NAMES = ['all red (NS next)', 'NS green', 'NS yellow', 'all red (EW next)',
         'EW green', 'EW yellow', 'pedestrians walk (after NS)',
         'pedestrians walk (after EW)', 'night mode (flashing)']

# Read the timing constants from the same files that Verilator compiles.
source = (SRC / 'traffic_fsm.sv').read_text() + (SRC / 'traffic_top.sv').read_text()
seconds = dict(re.findall(r'parameter int unsigned (\w+)_Sec\s*=\s*([\d_]+)', source))
ms = {name: 1000 * int(value) for name, value in seconds.items()}
GREEN = [ms['Base_Green'] + level * ms['Green_Step'] for level in range(4)]


def color(lights):
    for lamp, lit in zip('RYG', lights):
        if lit:
            return lamp
    return '-'


class Board:
    def __init__(self):
        self.start = time.monotonic()
        self.hz, self.baud = 270000, 1152
        self.pins = 0x3f
        self.state = -1
        self.ns = self.ew = 1
        self.lost = True
        self.flags = self.walk = self.pending = 0
        self.lag = self.lag_ever = False
        self.sim_ms = self.phase_start = self.duration = 0
        self.last = self.last_ms = None
        self.count = self.clients = self.next_event = 0
        self.events = deque(maxlen=4096)
        self.log = deque(maxlen=14)
        self.web = dict(on=False, ns=0, ew=0, night=False, emergency='off')
        self.ped_until = 0

    def configure(self, query):
        """A mode button also starts the sender. Stop clears all switches."""
        if 'stop' in query:
            self.web.update(on=False, night=False, emergency='off')
            self.ped_until = 0
            return
        levels = {road: max(0, min(3, int(query.get(road, self.web[road]))))
                  for road in ('ns', 'ew')}
        self.web.update(levels, on=True)
        if 'night' in query:
            self.web['night'] = query['night'] in ('1', 'on')
        if 'em' in query:
            self.web['emergency'] = query['em'] if query['em'] in ('ns', 'ew') else 'off'
        if 'ped' in query:
            self.ped_until = time.monotonic() + 1.2

    def web_byte(self):
        w = self.web
        value = (w['ns'] << 2) | w['ew']
        if time.monotonic() < self.ped_until:
            value |= 0x10
        if w['night']:
            value |= 0x20
        return value | {'off': 0, 'ns': 0x80, 'ew': 0xc0}[w['emergency']]

    def note(self, message):
        self.log.append(f'{self.sim_ms / 1000:7.2f} s  {message}')

    def read(self, line):
        kind, timestamp, *fields = line.split()
        if kind == 'H':
            self.start = time.monotonic()
            self.hz, self.baud = int(timestamp), int(fields[0])
            return
        self.sim_ms = int(timestamp)
        event = dict(k=kind, ms=self.sim_ms)
        if kind == 'W':
            self.lag = fields[0] == 'lag'
            self.lag_ever |= self.lag
            return
        if kind == 'P':
            self.pins = event['pins'] = int(fields[0], 16)
        elif kind == 'R':
            value = int(fields[0], 16)
            self.count += 1
            self.last_ms = self.sim_ms
            if value != self.last:
                self.note(f'Received 0x{value:02X}' + (' (ignored)' if value & 0xc0 == 0x40 else ''))
            self.last = event['byte'] = value
        elif kind == 'S':
            keys = 'ns ew lost state modes walk pending'.split()
            event.update(zip(keys, map(int, fields)))
            self.update_signals(event)
        self.events.append(event)
        self.next_event += 1

    def update_signals(self, event):
        self.ns, self.ew = event['ns'], event['ew']
        if self.lost != event['lost'] or self.state == -1:
            self.lost = bool(event['lost'])
            self.note('Watchdog: fallback to level 1' if self.lost else 'Camera data OK')
        if event['pending'] and not self.pending:
            self.note('Pedestrian button pressed')
        if self.flags >> 1 != event['modes'] >> 1:
            self.note('Emergency: ' + ['off', 'off', 'NS', 'EW'][event['modes'] >> 2]
                      + (' · Night requested' if event['modes'] & 2 else ' · Night off'))
        self.flags, self.walk, self.pending = event['modes'], event['walk'], event['pending']
        # Latch duration only at a transition. Changing levels during green does not restart it.
        if self.state != event['state']:
            self.state = event['state']
            self.phase_start = self.sim_ms
            durations = [ms['All_Red'], GREEN[self.ns], ms['Yellow'], ms['All_Red'],
                         GREEN[self.ew], ms['Yellow'], ms['Walk'], ms['Walk'], 0]
            self.duration = durations[self.state]
            self.note(NAMES[self.state] + (f' · {self.duration / 1000:g} s' if self.duration else ''))

    def snapshot(self):
        now = int((time.monotonic() - self.start) * 1000)
        elapsed = min(self.duration, max(0, now - self.phase_start))
        leds = [not (self.pins & (1 << bit)) for bit in range(5, -1, -1)]
        return dict(
            hz=self.hz, baud=self.baud, lag=self.lag, lag_ever=self.lag_ever,
            now_ms=now, sim_ms=self.sim_ms, pins=self.pins, leds=leds, led_pins=list(range(15, 21)),
            ns=color(leds[:3]), ew=color(leds[3:]), ns_level=self.ns, ew_level=self.ew,
            lost=self.lost, state=self.state, state_name=NAMES[self.state] if self.state >= 0 else 'Starting',
            phase=dict(len_ms=self.duration, elapsed_ms=elapsed, remaining_ms=self.duration - elapsed),
            modes=dict(emergency=bool(self.flags & 8), emergency_ew=bool(self.flags & 4),
                       night=bool(self.flags & 2), ped_button=bool(self.flags & 1),
                       walk=bool(self.walk), ped_waiting=bool(self.pending),
                       emergency_max_ms=ms['Emergency_Max'], walk_ms=ms['Walk']),
            timings=dict(green_ms=GREEN, yellow_ms=ms['Yellow'], all_red_ms=ms['All_Red'],
                         watchdog_ms=ms['Watchdog']),
            rx=dict(count=self.count, last=self.last, age_ms=None if self.last is None else max(0, now - self.last_ms)),
            serial=dict(pty=None, tcp=7777, clients=self.clients), web=self.web.copy(), log=list(self.log))
