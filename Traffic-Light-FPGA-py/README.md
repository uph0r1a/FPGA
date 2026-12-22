# Camera-Controlled Traffic Light on an FPGA: Python version

A laptop camera watches two areas. A **Python program with OpenCV** measures how much is moving in each one and sends one byte
over a serial connection. The **FPGA design** (SystemVerilog) alone runs the lights: the busier road gets a longer green, and if the
bytes stop, the light falls back to plain fixed timing. There is **no physical board**: the design runs on a **virtual board**
(it is compiled with Verilator and shown on a web page).

**New here? Follow [`GUIDE.md`](GUIDE.md): install, run, and see it work, step by step with pictures (Arch Linux and Windows,
including the real laptop camera).**


```
camera --> camera/sender.py --> 1 byte, twice a second --> virtual board (the real chip, simulated) --> web page
           OpenCV: how much moves in the left half (NS road) and the right half (EW road)?
```

![the virtual board](docs/img/guide_2_buttons_ns_busy.png)

## Quick start

```bash
python3 virtual_board/virtual_board.py                                  # 1st terminal; the first start builds the simulation (about a minute)
# open http://localhost:8080 and use the buttons, or:
python3 camera/sender.py --port socket://localhost:7777                 # 2nd terminal: laptop camera -> virtual board (q in the window quits)
```

You need Python 3 with OpenCV and pyserial, Verilator 5 or newer, `g++` and `make`. The web buttons alone need no Python packages.
See the guide for the exact installation steps.

## What the chip does

| Rule              | Value                                                                                                                               |
| ----------------- | ----------------------------------------------------------------------------------------------------------------------------------- |
| Sequence          | all red 1 s, NS green, NS yellow 2 s, all red 1 s, EW green, EW yellow 2 s, ...                                                     |
| Green length      | `4 s + 2 s x level` of the road whose green starts (level 0 to 3: 4, 6, 8 or 10 s). The level is read once, when the green starts |
| Watchdog          | no valid byte for 3 s: both roads use level 1 (6 s greens) and all mode flags are cleared                                           |
| Pedestrian button | one walk phase: after the next yellow both roads stay red for 6 s                                                                   |
| Emergency vehicle | that road gets green (the other road goes through yellow and red first), for at most 30 s                                           |
| Night mode        | flashing yellow on both roads                                                                                                       |

## The one-byte message (`protocol.py`)

```
bit:   7           6              5       4            3 2         1 0
       emergency   emergency EW   night   pedestrian   NS level    EW level
```

Example: NS level 3, EW level 1 = `0b0000_1101` = `0x0D`. Bit 6 without bit 7 is invalid and ignored by the chip.

## Where everything is

```text
Traffic-Light-FPGA-py/
├── GUIDE.md                 step-by-step: install, run, see it work (Arch Linux and Windows)
├── protocol.py              the one-byte message: how to build it and take it apart (used by both Python programs)
├── camera/
│   ├── sender.py            THE CAMERA PROGRAM: camera / video / keyboard  ->  levels  ->  byte  ->  serial port
│   ├── make_test_video.py   makes test.avi: a box moves on the left, then on the right, then nothing
│   └── requirements.txt     opencv-python, pyserial
├── virtual_board/
│   ├── virtual_board.py     builds and starts the simulated chip, TCP serial port, web server (the "glue")
│   ├── chip.py              the simulated chip in Python: plays the serial wire, keeps simulated time equal to real time, reports changes
│   ├── chip_shim.cpp        the only C++ left (about 90 lines, mostly comments, no logic): lets Python run the Verilator model and look inside it
│   ├── board.py             turns the chip's reports into what the page shows (DashboardSender and Board)
│   └── web/index.html       the page: two traffic lights, six LEDs, levels, watchdog, byte log, buttons
├── src/                     the FPGA design (SystemVerilog)
│   ├── traffic_top.sv       wires the pieces together; the six lamp outputs and Walk
│   ├── uart_rx.sv           8N1 serial receiver
│   ├── watchdog.sv          keeps the latest levels and flags; falls back after 3 s of silence
│   └── traffic_fsm.sv       the light: states, green times, pedestrian / emergency / night
├── tb/                      testbenches for the design (self-checking)
├── tests/                   Python tests (unittest)
├── run_tests.sh             runs all tests
└── docs/img/                the pictures used in the guide
```

## Follow one byte through the code

1. `camera/sender.py` splits each picture into a left half (NS road) and a right half (EW road), measures the fraction of **moving pixels**
   in each half, averages it for half a second and turns it into a level with three thresholds (default 1 %, 4 %, 10 %).
2. `protocol.py` packs both levels and the mode flags into one byte. `sender.py` writes it to the serial port `socket://localhost:7777`.
3. `virtual_board/virtual_board.py` receives the byte on that port and hands it to `chip.py`.
4. `chip.py` sends it into the chip's `Uart_Rx` input as a real serial frame (start bit, 8 data bits, stop bit), bit by bit, at a clock 100 times slower than 27 MHz.
   `chip_shim.cpp` is the thin layer that lets Python run the Verilator-built chip.
5. In the chip: `uart_rx.sv` reads the byte, `watchdog.sv` checks it and detects silence, `traffic_fsm.sv` controls the lamps, `traffic_top.sv` connects them.
6. `chip.py` reports every change to `board.py`, and `virtual_board.py` gives the page JSON at `/state`
   (and `/events?since=0`). The Python code only **displays** what the chip does; it never decides which road gets green.

## Where do I change X?

| I want to ...                             | Change                                                                                                                                                                                                                                                              |
| ----------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| make the camera more or less sensitive    | `--thresholds` / `--threshold` on the command line, or `DEFAULT_THRESHOLDS` at the top of `camera/sender.py`                                                                                                                                                |
| use another camera                        | the `0` in `cv2.VideoCapture(options.video or 0)` in `camera/sender.py` (`camera_loop`)                                                                                                                                                                     |
| send bytes more or less often             | `SEND_EVERY_SECONDS` in `camera/sender.py` (the chip's watchdog waits 3 s, keep it well below that)                                                                                                                                                             |
| change the green, yellow or all-red times | the `parameter ... _Sec` lines at the top of `src/traffic_fsm.sv`. The page and the tests read them from there, so nothing else needs to change (the testbenches compare against the same numbers, so update the expected values in `tb/` and `tests/` too) |
| change the watchdog time                  | `Watchdog_Sec` in `src/traffic_top.sv`                                                                                                                                                                                                                          |
| change the byte layout                    | `protocol.py`, then `src/watchdog.sv` and the small decoder in `virtual_board/web/index.html`, then the tests                                                                                                                                                 |
| change what the page shows                | `virtual_board/web/index.html` (it only reads `/state`; the fields are built in `Board.snapshot()` in `board.py`)                                                                                                                                           |
| change what the chip reports to the page  | the signals read in `chip_shim.cpp` (`read_status`), the reporting in `SimulatedChip._report_changes()` in `chip.py`, and the matching methods of `Board` in `board.py`                                                                                 |
| make the simulation faster or slower      | `SIMULATED_CLOCK_HZ` and `SIMULATED_BAUD_RATE` at the top of `virtual_board/virtual_board.py` (change both by the same factor)                                                                                                                                |
| let another computer open the page        | start the board with `--listen-all`                                                                                                                                                                                                                               |

## Tests

```bash
./run_tests.sh          # about 1 minute: 5 SystemVerilog testbenches, lint, latch check, 43 Python tests (needs iverilog and python3)
./run_tests.sh --full   # also starts the virtual board and runs real bytes through the whole chain (about 1 more minute)
```

The testbenches print PASS or FAIL; each was checked by breaking the design on purpose.

## Limits

- The camera program measures **motion**, not vehicle count. A car that stops fades into the background after a while.
- The virtual board runs on Linux and macOS (it needs Verilator). On Windows see Part B of the guide.

Open source, GPL-3.0.
