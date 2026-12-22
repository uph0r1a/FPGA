#!/usr/bin/env python3
"""
THE VIRTUAL BOARD: runs the real FPGA design (src/*.sv) on your computer and shows it on a web page.

    python3 virtual_board/virtual_board.py                start it (the first time it builds the simulation, about a minute)
    python3 virtual_board/virtual_board.py --listen-all   the same, and other computers on your network can open the page too
    then open http://localhost:8080 in a browser, and run  python3 camera/sender.py --port socket://localhost:7777

What is in the box:

    camera/sender.py  --bytes over a TCP "serial port"-->  THIS FILE  --bytes-->  chip.py  --->  the simulated chip
    web page in the browser  <--JSON over HTTP--          THIS FILE  <--events--  chip.py  <---  (src/*.sv by Verilator)

  * The chip is the SystemVerilog in src/. Verilator turns it into C++, and chip_shim.cpp (a few lines of C++, no logic)
    makes it callable from Python as a shared library, build/libchip.so.
  * chip.py plays the serial wire (every byte we give it is sent into the chip's Uart_Rx input as a real serial frame),
    keeps simulated time equal to real time, and reports every change inside the chip.
  * board.py turns those reports into the data the page shows. protocol.py defines the one-byte message.
  * THIS FILE builds the library, starts the chip's thread, passes bytes in, and answers the web page.

The simulated clock runs 100 times slower than the design's 27 MHz (270 kHz), because a normal computer cannot simulate
27 million clock ticks per second in real time. The design counts clock ticks, so every duration in SECONDS (a 4 s green ...)
is exactly the same as at full speed.

Needs: verilator (version 5 or newer), g++ and make, to build the simulation once.
"""
import argparse
import http.server
import json
import socketserver
import subprocess
import sys
import threading
import time
from pathlib import Path
from urllib.parse import parse_qsl, urlsplit

# The project folder holds protocol.py. Make it importable before board.py (which imports it) is loaded.
VIRTUAL_BOARD_FOLDER = Path(__file__).resolve().parent
PROJECT_FOLDER = VIRTUAL_BOARD_FOLDER.parent
sys.path.insert(0, str(PROJECT_FOLDER))
sys.path.insert(0, str(VIRTUAL_BOARD_FOLDER))
from board import Board, DashboardSender  # noqa: E402
from chip import ChipShim, SimulatedChip  # noqa: E402

# ---------------------------------------------------------------------------------------------
# Settings
# ---------------------------------------------------------------------------------------------
SIMULATED_CLOCK_HZ = 270_000        # 100 times slower than the design's 27 MHz
SIMULATED_BAUD_RATE = 1152          # 100 times slower than 115200 (the clock and the baud rate must slow down together)
DEFAULT_WEB_PORT = 8080             # the web page:      http://localhost:8080
DEFAULT_SERIAL_PORT = 7777          # the camera program connects to socket://localhost:7777
SEND_EVERY_SECONDS = 0.5            # while "Start sending" is on, the page's byte is repeated this often

# The SystemVerilog files that make up the chip, and the C++ shim around it. If one of them is newer than the built
# library (or the settings above changed), the library is rebuilt automatically.
CHIP_SOURCE_FILES = [PROJECT_FOLDER / "src" / name for name in ("traffic_top.sv", "uart_rx.sv", "watchdog.sv", "traffic_fsm.sv")]
SHIM_FILE = VIRTUAL_BOARD_FOLDER / "chip_shim.cpp"
BUILD_FOLDER = VIRTUAL_BOARD_FOLDER / "build"
LIBRARY_NAME = "libchip.so"

# ---------------------------------------------------------------------------------------------
# Things shared by all threads
# ---------------------------------------------------------------------------------------------
# Several threads work at the same time (reading the chip, the serial port, the web page, the repeating sender).
# Every access to the shared objects below happens while holding `lock`, so they never see each other half-finished.
lock = threading.Lock()
board = None               # board.Board: what the chip is doing (created in main)
dashboard_sender = None    # board.DashboardSender: what the page's buttons say (created in main)
chip = None                # chip.SimulatedChip: the running simulation (created in main)


class LockedBoard:
    """Sits between the chip's thread and the Board: every report takes the lock first, so the web page (another thread)
    never sees the Board half-updated."""

    def __getattr__(self, method_name):
        method = getattr(board, method_name)

        def call_with_lock(*arguments):
            with lock:
                method(*arguments)
        return call_with_lock


def send_to_chip(data):
    """The ONE place that gives bytes to the chip. Safe to call from any thread."""
    chip.queue_bytes(data)


# ---------------------------------------------------------------------------------------------
# Step 1: build the simulation
# ---------------------------------------------------------------------------------------------
def build_the_simulation():
    """Turns the SystemVerilog + chip_shim.cpp into a shared library with Verilator. Skipped if it is already up to date.
    Returns the path of the library."""
    library = BUILD_FOLDER / LIBRARY_NAME
    settings_file = BUILD_FOLDER / "settings.txt"
    settings = f"clock_hz={SIMULATED_CLOCK_HZ} baud={SIMULATED_BAUD_RATE}"     # a different speed needs a new build
    newest_source = max(path.stat().st_mtime for path in CHIP_SOURCE_FILES + [SHIM_FILE])
    if (library.exists() and library.stat().st_mtime >= newest_source
            and settings_file.exists() and settings_file.read_text() == settings):
        return library

    print("Building the simulation (only the first time, about a minute) ...", flush=True)
    BUILD_FOLDER.mkdir(exist_ok=True)
    command = [
        "verilator", "--cc", "--exe", "--build", "-j", "2",
        "--public-flat-rw",                                     # lets chip_shim.cpp look at signals inside the chip
        "-Wno-fatal", "-Wno-lint", "-Wno-style",                # the strict checking is done by run_tests.sh, not here
        "--top-module", "traffic_top",
        f"-GClock_Frequency={SIMULATED_CLOCK_HZ}", f"-GBaud_Rate={SIMULATED_BAUD_RATE}",   # slow the chip's clock down
        "-CFLAGS", "-O2 -fPIC", "-LDFLAGS", "-shared",          # make a shared library (not a program) that Python can load
        "-Mdir", str(BUILD_FOLDER), "-o", LIBRARY_NAME,
        *map(str, CHIP_SOURCE_FILES), str(SHIM_FILE),
    ]
    result = subprocess.run(command, capture_output=True, text=True)
    if result.returncode != 0:
        sys.exit("Building the simulation failed. Is verilator (version 5 or newer), g++ and make installed?\n"
                 + (result.stdout + result.stderr)[-2000:])
    settings_file.write_text(settings)
    return library


# ---------------------------------------------------------------------------------------------
# Step 2: the other threads
# ---------------------------------------------------------------------------------------------
def repeat_dashboard_byte():
    """Thread: while the page's "Start sending" is on, send its byte every half second (like the camera program does)."""
    while True:
        with lock:
            if dashboard_sender.on:
                send_to_chip(bytes([dashboard_sender.build_byte()]))
        time.sleep(SEND_EVERY_SECONDS)


class SerialConnection(socketserver.BaseRequestHandler):
    """One connected program (camera/sender.py). Whatever bytes it sends are given to the chip unchanged."""

    def handle(self):
        with lock:
            board.tcp_clients += 1
        try:
            while data := self.request.recv(64):               # waits for bytes; an empty result means "disconnected"
                with lock:
                    send_to_chip(data)
        finally:
            with lock:
                board.tcp_clients -= 1


class SerialServer(socketserver.ThreadingTCPServer):
    allow_reuse_address = True        # restart quickly without "Address already in use"
    daemon_threads = True             # do not keep the program alive just because a sender is still connected


# ---------------------------------------------------------------------------------------------
# Step 3: the web page
# ---------------------------------------------------------------------------------------------
class WebPage(http.server.BaseHTTPRequestHandler):
    """Answers the browser. Addresses (called from web/index.html):
        /            the page itself
        /state       what the chip is doing, as JSON (the page asks ten times a second)
        /events      every lamp/state/byte change since a number: /events?since=0   (useful for tests)
        /send        what the buttons do: /send?ns=3&ew=0 | &ped=1 | &night=1 | &em=ns | /send?stop=1
    """

    def reply(self, content, status=200, content_type="application/json"):
        if not isinstance(content, bytes):
            content = json.dumps(content).encode()
        self.send_response(status)
        self.send_header("Content-Type", content_type + "; charset=utf-8")
        self.send_header("Content-Length", str(len(content)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(content)

    def do_GET(self):
        url = urlsplit(self.path)
        query = dict(parse_qsl(url.query, keep_blank_values=True))

        if url.path in ("/", "/index.html"):
            return self.reply((VIRTUAL_BOARD_FOLDER / "web" / "index.html").read_bytes(), content_type="text/html")
        if not chip.is_running():                              # the simulation thread has stopped
            return self.reply({"error": "The simulation stopped"}, 503)

        try:
            with lock:
                if url.path == "/state":
                    answer = board.snapshot(dashboard_sender)
                elif url.path == "/events":
                    next_number, events = board.events_since(int(query.get("since", 0)))
                    answer = dict(next=next_number, events=events)
                elif url.path == "/send":
                    dashboard_sender.configure(query)
                    if dashboard_sender.on:                    # do not wait for the next repeat: send at once
                        send_to_chip(bytes([dashboard_sender.build_byte()]))
                    answer = dashboard_sender.as_dict()
                else:
                    answer = None
        except ValueError:                                     # int() failed: /send?ns=abc
            return self.reply({"error": "Expected a whole number"}, 400)

        if answer is None:
            return self.reply({"error": "Not found"}, 404)
        self.reply(answer)

    def log_message(self, *args):
        pass                                                   # do not print a line for every one of the 10 requests per second


# ---------------------------------------------------------------------------------------------
# Step 4: put it all together
# ---------------------------------------------------------------------------------------------
def read_options():
    parser = argparse.ArgumentParser(description="The virtual board: the real FPGA design, simulated, with a web page.")
    parser.add_argument("--listen-all", action="store_true",
                        help="let other computers on the network open the web page too (default: only this computer)")
    parser.add_argument("--web-port", type=int, default=DEFAULT_WEB_PORT, help=f"port of the web page (default {DEFAULT_WEB_PORT})")
    parser.add_argument("--serial-port", type=int, default=DEFAULT_SERIAL_PORT,
                        help=f"TCP port the camera program connects to (default {DEFAULT_SERIAL_PORT})")
    return parser.parse_args()


def main():
    global board, dashboard_sender, chip
    options = read_options()
    library = build_the_simulation()

    board = Board(serial_port_number=options.serial_port)
    dashboard_sender = DashboardSender()
    web_address = "0.0.0.0" if options.listen_all else "localhost"
    try:
        serial_server = SerialServer(("localhost", options.serial_port), SerialConnection)
        web_server = http.server.ThreadingHTTPServer((web_address, options.web_port), WebPage)
    except OSError as problem:
        sys.exit(f"Could not open the ports ({problem}). Is another virtual board still running? "
                 f"Stop it, or use --web-port and --serial-port to choose other numbers.")

    chip = SimulatedChip(ChipShim(library), SIMULATED_CLOCK_HZ, SIMULATED_BAUD_RATE, LockedBoard())
    stop_chip = chip.start_thread()
    for work in (repeat_dashboard_byte, serial_server.serve_forever):
        threading.Thread(target=work, daemon=True).start()

    print(f"Virtual board is running.  Web page: http://localhost:{options.web_port}   "
          f"Serial port: socket://localhost:{options.serial_port}   (Ctrl+C to stop)", flush=True)
    if options.listen_all:
        print(f"Other computers on your network can open the page too: http://<the IP address of this computer>:{options.web_port}",
              flush=True)

    try:
        web_server.serve_forever()                             # the main thread serves the web page until Ctrl+C
    except KeyboardInterrupt:
        pass
    finally:
        stop_chip.set()


if __name__ == "__main__":
    main()
