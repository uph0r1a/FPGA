# Camera-Controlled Traffic Light on an FPGA (simple version)

A laptop camera watches two areas. Python + OpenCV decides whether each one is busy and sends one byte over
USB serial. The **FPGA** (Sipeed Tang Nano 20K) alone runs the lights: a busy road gets a longer green.
The six onboard LEDs are the six lamps. No board? A **virtual board** runs the same design on your computer.

```
Camera -> sender.py (OpenCV: is the left / right half moving?) -> 1 byte -> uart_rx -> traffic_fsm -> 6 LEDs
```

![virtual board](docs/img/virtual_board.png)

## The idea in 5 lines

- Picture split in two: **left half = North-South (NS)**, **right half = East-West (EW)**.
- A half is **busy** when, over the last half second, more than 1 % of its pixels were moving.
- The byte sent every 0.5 s: **bit 1 = NS busy, bit 0 = EW busy** (0, 1, 2 or 3). Example: NS busy only = `0x02`.
- The light cycles `all red 1 s -> NS green -> NS yellow 2 s -> all red 1 s -> EW green -> EW yellow 2 s`.
- Green is **4 s**, or **8 s if that road was busy when its green started**. Python only sends data; the FPGA decides.

## Reading order (about 2 hours)

| # | File | Lines | What to understand |
|---|---|---|---|
| 1 | `camera/sender.py` | 174 | read one function at a time: split the picture in two, measure movement, average, pack one byte |
| 2 | `src/traffic_fsm.sv` | 138 | the state machine: 6 states, `state_after()`, `ticks_to_stay_in()`, lamps depend only on the state |
| 3 | `src/uart_rx.sv` | 107 | how a serial byte is read: count clock ticks, read each bit in its middle |
| 4 | `src/traffic_top.sv` | 71 | wiring, remembering the busy bits, flipping the signals for the active-low LEDs |
| 5 | `tb/*.sv` | 361 | the three self-checking tests |
| 6 | `virtual_board/` | 3 files | `harness.cpp` = the simulated chip, `virtual_board.py` = serial port + web server, `web/index.html` = the picture |

Most of those lines are comments that explain the code, and the code uses only plain `if` / `else` and small functions.

## Demo without a board (3 steps)

```bash
pip install -r camera/requirements.txt
python virtual_board/virtual_board.py                  # first run builds the simulation (needs verilator 5, g++, make); then open http://localhost:8080
python camera/sender.py --port socket://localhost:7777 # in a second terminal: laptop camera -> virtual board. Press q in the window to quit
```

No camera? `python camera/make_test_video.py` then `python camera/sender.py --video test.avi --port socket://localhost:7777`
(a box moves on the left, then the right, then nothing). Or click the buttons on the web page.
Just want to see what the camera sees: `python camera/sender.py --dry-run`. If the road never becomes busy (or always is), change `BUSY_THRESHOLD` in `sender.py`.

The virtual board compiles the real `src/*.sv` with Verilator and feeds it real serial frames. It runs the clock 100 times slower than 27 MHz
(a normal computer cannot do 27 MHz in real time); the design divides by its clock, so every time in seconds is the same as on the board.

## Tests

```bash
./run_tests.sh      # 3 testbenches (light, serial receiver, whole chip), lint, latch check; needs iverilog
```

Each testbench prints PASS or FAIL. They were checked by breaking the design on purpose (wrong green length, swapped roads, short yellow,
no stop-bit check, sampling a bit at its edge): every one was caught.

## On the real board (not tried yet)

Device **GW2AR-18C, GW2AR-LV18QN88C8/I7**. Gowin EDA: add `src/traffic_top.sv`, `uart_rx.sv`, `traffic_fsm.sv`, top module `traffic_top`, constraints
`constraints/tang_nano_20k.cst` (clock pin 4, LEDs 15 to 20 active-low, UART RX pin 70, from Sipeed's examples). Or `./build_oss.sh`
(Yosys + nextpnr + Apicula) and `openFPGALoader -b tangnano20k build/traffic_top_nano20k.fs`. Then
`python camera/sender.py --list-ports` and `--port <port>`. Details and what could go wrong: ROADMAP.md, item 1.

## What was left out, and what comes next

**See [`ROADMAP.md`](ROADMAP.md).** Levels 0 to 3, the watchdog, tuning tools, the large test suite, the richer virtual board, and ideas such as vehicle counting.

Open source, GPL-3.0.
