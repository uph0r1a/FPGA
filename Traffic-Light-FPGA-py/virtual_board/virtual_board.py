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
import socket
import subprocess
import sys
import threading

FOLDER_OF_THIS_FILE = os.path.dirname(os.path.abspath(__file__))
PROJECT_FOLDER = os.path.dirname(FOLDER_OF_THIS_FILE)

SIMULATED_CLOCK_HZ = 270_000       # 100 times slower than the board's 27 MHz
SIMULATED_BAUD_RATE = 1152         # 100 times slower than 115200
WEB_PAGE_PORT = 8080               # open http://localhost:8080
SERIAL_PORT_NUMBER = 7777          # the camera program connects to socket://localhost:7777

CHIP_SOURCE_FILES = [
    os.path.join(PROJECT_FOLDER, "src", "traffic_top.sv"),
    os.path.join(PROJECT_FOLDER, "src", "uart_rx.sv"),
    os.path.join(PROJECT_FOLDER, "src", "traffic_fsm.sv"),
]

# What the web page asks for and shows. The simulation updates it; the web server reads it.
board_state = {
    "pins": 0x3F,            # the 6 LED pins, one bit each (0 = lamp lit). Bit 5 = NS_R ... bit 0 = EW_G
    "bytes_received": [],    # the last 10 bytes the chip received
    "too_slow": False,       # True if this computer cannot keep up with real time
}

simulation = None            # the running simulation program (set in main)


# ---------------------------------------------------------------------------------
# Part 1: build and start the simulated chip
# ---------------------------------------------------------------------------------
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


def send_bytes_to_the_chip(bytes_to_send):
    """Gives bytes to the simulated chip. It sends them into its Uart_Rx pin as real serial signals."""
    simulation.stdin.write(bytes_to_send)
    simulation.stdin.flush()


# ---------------------------------------------------------------------------------
# Part 2: read what the simulated chip reports
# ---------------------------------------------------------------------------------
def keep_reading_from_the_chip():
    """Runs in its own thread. The chip prints lines like:
         'P <time> <pins>'   the six LED pins changed
         'R <time> <byte>'   the chip received a byte
         'W'                 this computer is too slow"""
    for line_as_bytes in iter(simulation.stdout.readline, b""):
        words = line_as_bytes.decode().split()
        if len(words) == 0:
            continue
        if words[0] == "P":
            board_state["pins"] = int(words[2], 16)
        elif words[0] == "R":
            received_byte = int(words[2], 16)
            board_state["bytes_received"] = (board_state["bytes_received"] + [received_byte])[-10:]
        elif words[0] == "W":
            board_state["too_slow"] = True


# ---------------------------------------------------------------------------------
# Part 3: the fake serial port (the camera program connects here)
# ---------------------------------------------------------------------------------
def pass_bytes_from_one_client(client_connection):
    """Every byte the camera program sends is handed to the chip."""
    while True:
        data = client_connection.recv(64)
        if len(data) == 0:
            return                                  # the camera program disconnected
        send_bytes_to_the_chip(data)


def keep_accepting_serial_clients():
    """Runs in its own thread. Waits for the camera program to connect."""
    listener = socket.socket()
    listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    listener.bind(("localhost", SERIAL_PORT_NUMBER))
    listener.listen()
    while True:
        client_connection, _ = listener.accept()
        threading.Thread(target=pass_bytes_from_one_client, args=(client_connection,), daemon=True).start()


# ---------------------------------------------------------------------------------
# Part 4: the web page
# ---------------------------------------------------------------------------------
class WebPageHandler(http.server.BaseHTTPRequestHandler):
    """Answers the browser. Three kinds of request:
         /state     the page asks what the lamps are doing (answer: board_state as text)
         /send/N    a button on the page sends byte N (0 to 3) to the chip
         anything else: the page itself (web/index.html)"""

    def do_GET(self):
        if self.path == "/state":
            answer = json.dumps(board_state).encode()
            answer_type = "application/json"
        elif self.path.startswith("/send/"):
            byte_number = int(self.path[len("/send/"):])
            send_bytes_to_the_chip(bytes([byte_number & 3]))
            answer = b"ok"
            answer_type = "text/plain"
        else:
            answer = open(os.path.join(FOLDER_OF_THIS_FILE, "web", "index.html"), "rb").read()
            answer_type = "text/html"
        self.send_response(200)
        self.send_header("Content-Type", answer_type)
        self.end_headers()
        self.wfile.write(answer)

    def log_message(self, *arguments):
        pass                                        # do not print a line for every request


# ---------------------------------------------------------------------------------
# The main program
# ---------------------------------------------------------------------------------
def main():
    global simulation
    program_path = build_the_simulation()
    simulation = subprocess.Popen([program_path], stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)

    threading.Thread(target=keep_reading_from_the_chip, daemon=True).start()
    threading.Thread(target=keep_accepting_serial_clients, daemon=True).start()

    print(f"Virtual board is running.  Web page: http://localhost:{WEB_PAGE_PORT}   Serial port: socket://localhost:{SERIAL_PORT_NUMBER}   (Ctrl+C to stop)")
    web_server = http.server.ThreadingHTTPServer(("localhost", WEB_PAGE_PORT), WebPageHandler)
    try:
        web_server.serve_forever()
    except KeyboardInterrupt:
        simulation.kill()


if __name__ == "__main__":
    main()
