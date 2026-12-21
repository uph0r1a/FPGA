#!/usr/bin/env python3
"""
VIRTUAL BOARD: the real FPGA design (src/*.sv), simulated on your computer, so you can demo without a board.

    python virtual_board/virtual_board.py                          start it (the first time it builds the simulation, about a minute)
    open http://localhost:8080 in a browser                        the traffic light
    python camera/sender.py --port socket://localhost:7777         the camera program sends its bytes here

The three parts:
    harness.cpp      the simulated chip: your SystemVerilog turned into a program by Verilator
    virtual_board.py THIS FILE: pretends to be the USB serial port, and serves the web page
    web/index.html   the picture of the two traffic lights

The simulated clock runs 100 times slower than the real 27 MHz (270 kHz), because a normal computer
cannot simulate 27 million ticks per second in real time. The design counts clock ticks, so every
time in SECONDS (4 s green, ...) is exactly the same as on the real board.

Needs: verilator (version 5), g++ and make, to build the simulation once.
"""

import http.server
import json
import os
import socketserver
from urllib.parse import urlsplit, parse_qsl
from board import Board
import subprocess
import sys
import threading
import time

FOLDER_OF_THIS_FILE = os.path.dirname(os.path.abspath(__file__))
PROJECT_FOLDER = os.path.dirname(FOLDER_OF_THIS_FILE)

SIMULATED_CLOCK_HZ = 270_000       # 100 times slower than the board's 27 MHz
SIMULATED_BAUD_RATE = 1152         # 100 times slower than 115200
WEB_PAGE_PORT = 8080               # open http://localhost:8080
SERIAL_PORT_NUMBER = 7777          # the camera program connects to socket://localhost:7777

CHIP_SOURCE_FILES = [
    os.path.join(PROJECT_FOLDER, "src", "traffic_top.sv"),
    os.path.join(PROJECT_FOLDER, "src", "uart_rx.sv"),
    os.path.join(PROJECT_FOLDER, "src", "watchdog.sv"),
    os.path.join(PROJECT_FOLDER, "src", "traffic_fsm.sv"),
]

board = Board()
lock = threading.Lock()  # Only one thread updates the board at a time.


def build_the_simulation():
    """Turns the SystemVerilog + harness.cpp into one program. Skipped if it is already built and up to date."""
    build_folder = os.path.join(FOLDER_OF_THIS_FILE, "build")
    program_path = os.path.join(build_folder, "vboard")
    harness_path = os.path.join(FOLDER_OF_THIS_FILE, "harness.cpp")
    all_sources = CHIP_SOURCE_FILES + [harness_path]

    if os.path.exists(program_path):
        newest_source_time = max(os.path.getmtime(path) for path in all_sources)
        if os.path.getmtime(program_path) >= newest_source_time:
            return program_path

    print("Building the simulation (only the first time, about a minute) ...", flush=True)
    os.makedirs(build_folder, exist_ok=True)
    command = ["verilator", "--cc", "--exe", "--build", "-j", "2", "--public-flat-rw",
               "-Wno-fatal", "-Wno-lint", "-Wno-style",
               "--top-module", "traffic_top",
               f"-GClock_Frequency={SIMULATED_CLOCK_HZ}", f"-GBaud_Rate={SIMULATED_BAUD_RATE}",
               "-CFLAGS", f"-O2 -DCLOCK_HZ={SIMULATED_CLOCK_HZ} -DBAUD={SIMULATED_BAUD_RATE}",
               "-Mdir", build_folder, "-o", "vboard", *all_sources]
    result = subprocess.run(command, capture_output=True, text=True)
    if result.returncode != 0:
        sys.exit("Building failed. Is verilator (version 5) installed?\n" + (result.stdout + result.stderr)[-2000:])
    return program_path


def read_chip():
    for line in simulation.stdout:
        with lock:
            board.read(line.decode())


def repeat_web_byte():
    while True:
        with lock:
            if board.web['on']:
                simulation.stdin.write(bytes([board.web_byte()]))
        time.sleep(0.5)


class Camera(socketserver.BaseRequestHandler):
    """Forward raw serial bytes from camera/sender.py to the chip."""
    def handle(self):
        with lock:
            board.clients += 1
        try:
            while data := self.request.recv(64):
                simulation.stdin.write(data)
        finally:
            with lock:
                board.clients -= 1


class SerialServer(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


class Website(http.server.BaseHTTPRequestHandler):
    def reply(self, data, status=200, content_type='application/json'):
        if not isinstance(data, bytes):
            data = json.dumps(data).encode()
        self.send_response(status)
        self.send_header('Content-Type', content_type + '; charset=utf-8')
        self.send_header('Content-Length', str(len(data)))
        self.send_header('Cache-Control', 'no-store')
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        url = urlsplit(self.path)
        query = dict(parse_qsl(url.query, keep_blank_values=True))
        if url.path in ('/', '/index.html'):
            with open(os.path.join(FOLDER_OF_THIS_FILE, 'web', 'index.html'), 'rb') as page:
                return self.reply(page.read(), content_type='text/html')
        if simulation.poll() is not None:
            return self.reply({'error': 'Simulation stopped'}, 503)
        try:
            with lock:
                if url.path == '/state':
                    data = board.snapshot()
                elif url.path == '/events':
                    since = int(query.get('since', 0))
                    first = board.next_event - len(board.events)
                    data = dict(next=board.next_event, events=list(board.events)[max(0, since - first):])
                elif url.path == '/send':
                    board.configure(query)
                    if board.web['on']:
                        simulation.stdin.write(bytes([board.web_byte()]))
                    data = board.web.copy()
                else:
                    data = None
        except ValueError:
            return self.reply({'error': 'Expected an integer'}, 400)
        if data is None:
            return self.reply({'error': 'Not found'}, 404)
        self.reply(data)

    def log_message(self, *args):
        pass  # Do not print ten /state requests per second.


def main():
    global simulation
    program = build_the_simulation()
    with SerialServer(('localhost', SERIAL_PORT_NUMBER), Camera) as serial, \
         http.server.ThreadingHTTPServer(('localhost', WEB_PAGE_PORT), Website) as web:
        simulation = subprocess.Popen([program], stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)
        for task in (read_chip, repeat_web_byte, serial.serve_forever):
            threading.Thread(target=task, daemon=True).start()
        print('Open http://localhost:8080   Camera: socket://localhost:7777', flush=True)
        try:
            web.serve_forever()
        except KeyboardInterrupt:
            pass
        finally:
            simulation.terminate()
            simulation.wait()


if __name__ == '__main__':
    main()
