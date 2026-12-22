"""
The whole chain, for real: virtual_board.py starts the simulated chip, bytes go in over the TCP "serial port",
and we watch the lamps through the web interface. Takes about a minute (plus the one-time build of the simulation).
"""
import json
import socket
import subprocess
import sys
import threading
import time
import unittest
import urllib.error
import urllib.request
from pathlib import Path

PROJECT = Path(__file__).resolve().parents[1]
WEB_PORT, SERIAL_PORT = 18080, 17777          # not the default ports, so this test never clashes with a running board

NS_GREEN, EW_GREEN = 0x08, 0x01               # lamp bits in the "lamps_changed" reports (see chip_shim.cpp)
NS_NOT_RED, EW_NOT_RED = 0x18, 0x03           # yellow or green


def get(path):
    with urllib.request.urlopen(f"http://localhost:{WEB_PORT}{path}", timeout=5) as answer:
        return json.loads(answer.read())


def green_lengths_ms(events, green_bit):
    """From the lamp-change events: how long each green lasted (only greens that were seen starting AND ending)."""
    lengths, started = [], None
    for event in events:
        if event["k"] != "P":
            continue
        if event["lamps"] & green_bit and started is None:
            started = event["ms"]
        elif not event["lamps"] & green_bit and started is not None:
            lengths.append(event["ms"] - started)
            started = None
    return lengths


class LiveTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.board = subprocess.Popen(
            [sys.executable, str(PROJECT / "virtual_board" / "virtual_board.py"),
             "--web-port", str(WEB_PORT), "--serial-port", str(SERIAL_PORT)],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        cls.output = []
        threading.Thread(target=lambda: [cls.output.append(line) for line in cls.board.stdout], daemon=True).start()
        deadline = time.time() + 300                                     # the first build can take a while
        while not any("is running" in line for line in cls.output):
            if cls.board.poll() is not None or time.time() > deadline:
                raise RuntimeError("the virtual board did not start:\n" + "".join(cls.output))
            time.sleep(0.5)

    @classmethod
    def tearDownClass(cls):
        cls.board.terminate()
        cls.board.wait(timeout=10)

    def test_the_whole_chain(self):
        # 1. Before any data the watchdog is on fallback (level 1 for both roads).
        state = get("/state")
        self.assertTrue(state["lost"])
        self.assertEqual((state["ns_level"], state["ew_level"]), (1, 1))

        # 2. Send "NS level 3, EW level 0" (0x0C) twice a second for about 34 seconds, like the camera program.
        with socket.create_connection(("localhost", SERIAL_PORT)) as wire:
            end = time.time() + 34
            while time.time() < end:
                wire.sendall(bytes([0x0C]))
                time.sleep(0.5)
            state = get("/state")
            self.assertFalse(state["lost"], "data is arriving, the watchdog must be happy")
            self.assertEqual((state["ns_level"], state["ew_level"]), (3, 0))
            self.assertEqual(state["rx"]["last"], 0x0C)
            self.assertEqual(state["serial"]["clients"], 1)

        events = get("/events?since=0")["events"]

        # 3. The busy road got the long green, the empty road the short one: 4 s + 2 s * level.
        ns_greens = green_lengths_ms(events, NS_GREEN)
        ew_greens = green_lengths_ms(events, EW_GREEN)
        self.assertIn(10000, ns_greens, f"NS (level 3) green lengths seen: {ns_greens}")
        self.assertEqual(ew_greens[-1], 4000, f"EW (level 0) green lengths seen: {ew_greens}")

        # 4. Safety: the two roads were never open at the same time.
        for event in events:
            if event["k"] == "P":
                both_open = event["lamps"] & NS_NOT_RED and event["lamps"] & EW_NOT_RED
                self.assertFalse(both_open, f"both roads open at {event['ms']} ms: lamps 0x{event['lamps']:02X}")

        # 5. Silence: after the data stops, the watchdog takes over within about 3 seconds.
        time.sleep(4.5)
        self.assertTrue(get("/state")["lost"])

        # 6. The page's own buttons: /send starts sending, /send?stop=1 stops.
        answer = get("/send?ns=2&ew=2")
        self.assertTrue(answer["on"])
        time.sleep(1.5)
        state = get("/state")
        self.assertEqual(state["rx"]["last"], 0x0A)                      # NS 2, EW 2 = 0b1010
        self.assertFalse(state["lost"])
        self.assertFalse(get("/send?stop=1")["on"])

        # 7. Bad requests are answered politely.
        with self.assertRaises(urllib.error.HTTPError) as problem:
            get("/send?ns=abc")
        self.assertEqual(problem.exception.code, 400)
        with self.assertRaises(urllib.error.HTTPError) as problem:
            get("/nothing-here")
        self.assertEqual(problem.exception.code, 404)


if __name__ == "__main__":
    unittest.main()
