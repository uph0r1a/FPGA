# Camera-Controlled Traffic Light on an FPGA
### Two-direction traffic light, SystemVerilog on a Tang Nano 20K, timing driven by a laptop camera

![Platform](https://img.shields.io/badge/Platform-FPGA-blue)
![EDA](https://img.shields.io/badge/EDA-Gowin%20EDA-blue)
![Board](https://img.shields.io/badge/Board-Tang%20Nano%2020K-green)
![HDL](https://img.shields.io/badge/HDL-SystemVerilog-orange)
![License](https://img.shields.io/badge/License-GPL--3.0-darkgray)

A laptop camera watches two areas. A **C++ program using OpenCV** measures how much is moving in each one and sends a
number to the FPGA over USB. The **FPGA alone** runs the lights: the busier road gets a longer green, and
if the camera data stops the light falls back to plain fixed timing. The six onboard LEDs are the six lamps.
Three special modes ride in the same byte: a **pedestrian button**, an **emergency vehicle** override and a **night mode**
(see [Special modes](#special-modes)).

> **Status:** the whole system works end to end on a **virtual board** (the real design simulated in real
> time, driven by the real camera program, see below), and the design builds for the Nano 20K (fits, meets
> 27 MHz timing, bitstream generated). It has **not yet been run on the physical board**. Follow
> [`docs/BRINGUP.md`](docs/BRINGUP.md) for that. Progress and plan: [`docs/PLAN.md`](docs/PLAN.md). Short
> technical report: [`docs/REPORT.md`](docs/REPORT.md).

---

## How it works

```
Laptop camera
     |
     v
C++ + OpenCV        -->  busy level for NS and EW (0-3 each)         camera/sender.cpp
     |
     v  USB-C cable (serial, 115200 8N1, one byte about twice a second)
Tang Nano 20K (FPGA)
     |   uart_rx  -->  watchdog  -->  traffic_fsm  -->  traffic_top pins
     v
6 onboard LEDs = NS red/yellow/green + EW red/yellow/green
```

**Principle:** the camera program only sends numbers. The FPGA alone decides and controls the lights.

### Try it without a board: the virtual board

```bash
./build_cpp.sh                                             # once: builds all C++ programs (needs g++, cmake, OpenCV)
virtual_board/bin/virtual_board                            # builds the simulation the first time (needs verilator 5, g++, make); the web page says "compiling" meanwhile
#   add --listen-all to let a phone or a projector PC on your network open the page too
# open http://localhost:8080
camera/bin/sender --fake --port socket://localhost:7777     # in another terminal: type "3 1" and Enter
camera/bin/sender --port socket://localhost:7777            # or: laptop camera -> virtual board
```

**Shortcut for a demo:** `./run_demo.sh` (laptop camera), `./run_demo.sh fake` (type levels) or `./run_demo.sh video` (generated test video) or `./run_demo.sh modes` (scripted tour of the pedestrian button, emergency vehicle and night mode). It starts the board, opens the page, runs the sender and stops everything on Ctrl+C.

The page shows the intersection, the board's six LEDs (active-low pins, as on the real board), the levels the
FPGA is using, the watchdog state and every byte the board receives. It also has buttons to send levels
without any camera program, and for the three special modes (pedestrian button, night mode, emergency vehicle on NS or EW).

![Virtual board with NS busy: NS green for 10 s, EW red](docs/img/virtual_board_ns_busy.png)

What runs is the **real design** (`src/*.sv`, compiled by Verilator), fed through its real `Uart_Rx` pin with real
serial frames. What it does not cover is the physical board: pins, LED hardware, USB serial chip. By default the
simulated clock and baud rate are 100 times slower (270 kHz, 1152 baud), because simulating 27 MHz in real time
needs a fast computer. The design divides everything by its clock, so every duration in seconds is exactly the
same as on the real board. Use `--hz 27000000 --baud 115200` if your computer keeps up (the page warns if not).
The virtual board offers two serial ports: `socket://localhost:7777` and a `/dev/pts/N` port. The virtual board runs on Linux and macOS only (on Windows use WSL2). The camera programs also have a Windows version, see [docs/WINDOWS.md](docs/WINDOWS.md) (compiled and linked for Windows, but never run on Windows).

### The one-byte protocol

| Bits | Meaning |
|---|---|
| `7` | emergency vehicle present |
| `6` | the emergency vehicle is on the EW road (0 = NS). Only valid together with bit 7 |
| `5` | night mode |
| `4` | pedestrian button held down |
| `[3:2]` | NS busy level, 0-3 |
| `[1:0]` | EW busy level, 0-3 |

Example: NS = 3, EW = 1, no special mode gives `0b0000_1101` (`0x0D`). Serial: 115200 baud, 8 data bits, no parity, 1 stop bit.

A byte with bit 6 set but bit 7 clear is invalid: the FPGA ignores it completely (it does not even count as "the camera is alive").
The four flags are *levels*, not events: the sender repeats them twice a second, a pedestrian press is held for 1.2 s (the FPGA reacts to
the rising edge, so one press is one walk phase however long it is held). **Version note:** earlier versions of this project ignored every byte
whose upper nibble was not 0; the flags now use those bits, so an old sender and a new board (or the other way round) still work together
as long as no flag is used.

### Light sequence and timing

```
all-red -> NS green -> NS yellow -> all-red -> EW green -> EW yellow -> (repeat)
```

| Phase | Duration |
|---|---|
| Green | `4 s + 2 s x level` of the road about to go green (4, 6, 8 or 10 s). The level is read once, when the green starts |
| Yellow | 2 s, fixed |
| All-red | 1 s, fixed |

### Special modes

All three change only *where the sequence goes next*; the lamps still depend only on the state, and a green is only ever entered from an all-red state.

| Mode | What happens |
|---|---|
| **Pedestrian button** (`Ped_Request`) | A press is remembered. After the next yellow both roads stay red for 6 s and the `Walk` output is 1, then the sequence goes on. One press = exactly one walk phase, however long the button is held. Presses in night mode are ignored |
| **Emergency vehicle** (`Emergency`, `Emergency_EW`) | Its road gets green as fast as is safe: the other road's green goes to yellow at once (the yellow is never skipped), then all-red, then the emergency road's green, **held while the input stays 1**. After 30 s of continuous input the hold ends, the normal sequence goes on and the input is ignored until it has been 0 once (protection against a stuck input). If the vehicle changes road (NS to EW) without the input going to 0, the 30 s start again. It also cuts a walk phase short and ends night mode |
| **Night mode** (`Night`) | The running green is not cut short: the sequence runs on to the next all-red, then NS flashes yellow and EW flashes red (1 Hz, together, starting with the lamps lit), never a green. When the input ends, the light goes through all-red into the normal sequence |

**Fail-safe:** the watchdog sets all four flags to 0 as soon as the camera data is lost (3 s without a valid byte), so a dead sender can never leave night mode or an emergency switched on.
**The Walk output has no pin yet:** the board build (`src/traffic_top_nano20k.sv`) leaves it unconnected, because no free output pin is confirmed for the Nano 20K (see `constraints/tang_nano_20k.cst`). On the six LEDs a walk phase looks like a long all-red. On the virtual board the page shows a WALK lamp.

How to switch them on: in `sender --fake` type `ped`, `night on` / `night off`, `em ns` / `em ew` / `em off`; in the camera preview press `p` (pedestrian), `n` (night on/off), `1` / `2` (emergency vehicle on NS / EW on/off); `--night 22:00-06:00` switches night mode on by the clock, `--night-auto` when the picture stays dark; on the virtual board's web page use the buttons.

### Safety rules (all checked by the testbenches)

- Yellow and all-red never depend on the camera.
- The lamps depend only on the current state, so two conflicting greens at once cannot happen.
- Without an emergency vehicle the maximum green is 10 s, and both roads get a green every round, so neither is starved. An emergency vehicle can hold its own green, at most 30 s at a time.
- **Watchdog:** if no valid byte arrives for 3 s (camera program stopped, cable pulled, ...), both levels are treated as 1, which is plain 6 s / 6 s timing. At power-up the light also starts in that fallback until the first valid byte.
- A green never shares the junction with a non-red lamp of the other road (checked in every mode), every yellow is exactly 2 s and every all-red 1 s, and night mode starts only from an all-red.
- The light powers up in all-red.

---

## Repository layout

```text
Traffic-Light-FPGA/
├── src/
│   ├── traffic_top.sv       top level: uart_rx + watchdog + traffic_fsm, LED polarity, Walk output
│   ├── traffic_top_nano20k.sv   what is built for the board: traffic_top without the (pin-less) Walk output
│   ├── uart_rx.sv           8N1 serial receiver
│   ├── watchdog.sv          keeps the latest levels and mode flags, falls back to level 1 (flags off) after 3 s of silence
│   ├── traffic_fsm.sv       the light sequence, the level-dependent green time, pedestrian / emergency / night modes
│   └── traffic_light.sv     the original single 3-LED sequencer (Phase 0)
├── tb/                      self-checking testbenches (+ traces/: recorded sender sessions)
├── constraints/
│   ├── tang_nano_20k.cst    pins for traffic_top on the Nano 20K  <- use this one
│   └── traffic_light.cst    old Tang Primer 20K pins for traffic_light.sv
├── camera/                  the camera side, in C++ with OpenCV (build with ./build_cpp.sh -> camera/bin/)
│   ├── sender.cpp           camera (or keyboard) -> levels -> serial byte
│   ├── camera_common.*      byte format and mode switches, thresholds, level hold, motion measurement (ZoneMeter), output
│   ├── serial_port.*        the serial port (real port, COMx on Windows, or socket://host:port), no library needed
│   ├── platform.hpp         the few Linux/macOS/Windows differences (sleep, time, sockets)
│   ├── windows_smoke_test.cpp   Windows-only self-test of the serial/socket code
│   ├── test_preview_close.sh    checks that closing the preview window with X stops the sender
│   ├── tune_thresholds.cpp  choose the sender's thresholds from a recorded clip
│   ├── make_synthetic_video.cpp, synthetic_video.cpp   test video with known traffic
│   ├── test_sender.cpp      C++ tests (40)
│   ├── capture_trace.cpp    record what the sender sends (no board needed)
│   └── CMakeLists.txt
├── virtual_board/           the design simulated in real time (C++): virtual_board.cpp, harness.cpp (the chip), json_lite.hpp, web/, test_e2e.cpp
├── docs/                    PLAN.md, REPORT.md, BRINGUP.md, WINDOWS.md
├── build_cpp.sh             builds all C++ programs (camera/bin/, virtual_board/bin/)
├── Makefile                 make / make test / make quick / make full / make demo / make help / make clean
├── run_demo.sh              presentation in one command: virtual board + web page + sender (camera, fake, video or the modes tour)
├── run_tests.sh             runs everything
├── build_windows.bat        builds the camera programs on Windows (see docs/WINDOWS.md)
├── check_windows_port.sh    cross-compiles the camera programs for Windows on Linux (compile + link only)
├── build_oss.sh             open-source build (Yosys + nextpnr + Apicula) -> .fs bitstream
└── assets/                  photos and video of the Phase 0 build
```

---

## Hardware

- **Sipeed Tang Nano 20K** (FPGA GW2AR-18C, part GW2AR-LV18QN88C8/I7). Nothing else is needed: the six onboard LEDs are the lamps and the USB-C port carries the serial data.
- A laptop with a camera (or any camera OpenCV can open), and a C++ compiler, CMake and the OpenCV development files (`sudo apt install g++ cmake libopencv-dev` or `sudo pacman -S gcc cmake opencv`). The camera programs build on Linux and macOS (`./build_cpp.sh`) and on Windows (`build_windows.bat`, COM ports through the Win32 API: see [docs/WINDOWS.md](docs/WINDOWS.md)). **The Windows version has been compiled and linked with a cross-compiler (`./check_windows_port.sh`) but never run on Windows**: start with `camera\bin\windows_smoke_test.exe`. The virtual board and `capture_trace` are Linux/macOS only (WSL2 on Windows).

The Nano 20K build leaves the pedestrian `Walk` output unconnected (no confirmed free pin), so there is no pin for it in this table.

Pins (`constraints/tang_nano_20k.cst`, from Sipeed's [official examples](https://github.com/sipeed/TangNano-20K-example)):

| Port | Pin | Note |
|---|---|---|
| `Clock` | 4 | 27 MHz crystal |
| `NS_R`, `NS_Y`, `NS_G` | 15, 16, 17 | LED0 to LED2 |
| `EW_R`, `EW_Y`, `EW_G` | 18, 19, 20 | LED3 to LED5 |
| `Uart_Rx` | 70 | FPGA receive, from the board's USB-C serial bridge |

All pins are LVCMOS33. The LEDs are active-low (0 = lit); `traffic_top` handles that (`Lamps_Active_Low = 1`).

---

## Build and program

**Gowin EDA:** create a project for device **GW2AR-18C, GW2AR-LV18QN88C8/I7**, add `src/traffic_top.sv`, `src/uart_rx.sv`, `src/watchdog.sv`, `src/traffic_fsm.sv` (not `traffic_light.sv`), set `traffic_top` as top module, add `constraints/tang_nano_20k.cst`, run synthesis and place and route, and program over USB-C.

**Open-source flow:** `./build_oss.sh` runs Yosys, nextpnr-himbaechel and Apicula, prints whether the design fits and meets 27 MHz, and writes `build/traffic_top_nano20k.fs`. Load it with `openFPGALoader -b tangnano20k build/traffic_top_nano20k.fs` (add `-f` to write it to flash) or with Gowin Programmer.

First time on the board? Use [`docs/BRINGUP.md`](docs/BRINGUP.md).

---

## Run the camera side

```bash
./build_cpp.sh                                            # once (and after changing any .cpp file)
camera/bin/sender --list-ports                            # find the board's serial port
camera/bin/sender --fake --port /dev/ttyACM1              # no camera: type "3 1" = NS 3, EW 1
camera/bin/sender --dry-run                               # laptop camera, just print the levels
camera/bin/sender --port /dev/ttyACM1                     # laptop camera -> board
camera/bin/sender --port ... --hold 1.5                   # steadier levels: rise at once, fall only after 1.5 s lower
camera/bin/sender --calibrate                              # no clip needed: shows an empty scene, then busy traffic, prints --thresholds
camera/bin/sender --record clip.avi --dry-run             # save the camera picture to a clip (for tune_thresholds)
camera/bin/sender --list-cameras                          # which --camera N to use (Linux)
camera/bin/sender --night 22:00-06:00 --port ...          # night mode by the clock (local time; may cross midnight)
camera/bin/sender --night-auto --port ...          # night mode when the picture stays dark (mean brightness < 40 for 10 s; back to day above 70 for 10 s)
camera/bin/sender --port ... --learning-rate 0.0005       # how fast a stopped car fades into the background (default: about 50 s)
camera/bin/sender --video clip.avi --port ...             # a recorded video instead of the camera
```

Keys in the preview window: `q` quit (so does closing the window with its X button), `p` pedestrian button, `n` night mode on/off, `1` / `2` emergency vehicle on NS / EW on/off (`--no-window` turns the preview off).
The left half of the picture is the NS zone and the right half is the EW zone. The level is how much of
the zone is moving (OpenCV background subtraction, smoothed). Honest limit: this measures **motion**, not
a vehicle count, and an object that stops eventually stops counting as motion.

**Camera behaviour worth knowing:** the camera measures *movement*. A car that stops at the light stays counted for about 50 s (`--learning-rate`; if you change it, give `tune_thresholds` the same value). If the whole picture changes at once (lights switched on, auto-exposure), the sender notices, learns the background again for about a second, and keeps the previous levels meanwhile. Without a display (SSH, a server) the sender switches the preview off by itself instead of crashing; `--fake` cannot be combined with `--video` or `--record`. `--record` measures a live camera's real frame rate before it opens the clip, so the clip plays at the right speed. A live camera is read on its own thread: if the camera freezes the sender says so after 2 s, sends nothing (the board's watchdog takes over), and Ctrl+C still works; only the newest few pictures are kept, so it never acts on a backlog. If the board is unplugged the sender keeps running, says so, and reconnects by itself once a second.

**Easiest way to set the thresholds:** `camera/bin/sender --calibrate`. It learns the empty scene (keep the view empty), then asks you to make traffic for 8 s (move things in both halves), and prints the `--thresholds` line to use. Use `--calibrate-seconds N` for other durations. To tune from a recorded clip instead (see below), record one with `sender --record clip.avi`.

**Tuning the thresholds from a clip:** record a 30-60 s clip of your real setup (start with the table empty), then

```bash
camera/bin/tune_thresholds clip.avi --idle 3 9 --busy 20 30
camera/bin/sender --thresholds T1 T2 T3 --port ...        # with the numbers it prints
```

---

## Tests

```bash
./run_tests.sh          # quick: all testbenches, C++ camera tests, lint, latch check
./run_tests.sh --full   # also replays two recorded sender sessions and runs the real-time virtual-board test (about 5 min more; also builds the bitstream if the open-source FPGA tools are installed)
./run_tests.sh --quick-e2e # quick tests + the keyboard end-to-end test only (about 1 minute more)
```

Needs `iverilog`. The virtual board needs **Verilator 5 or newer** (Ubuntu 24.04 and Arch have it; Ubuntu 22.04 only has version 4, so install Verilator from source there; the board checks the version and says so). The camera tests also need `g++`, `cmake` and OpenCV (`./run_tests.sh` builds the C++ programs itself). Optional: `verilator` (lint), `yosys` (latch check). `--full` also needs `verilator` 5. No Python is used anywhere in the project.
Every testbench is self-checking (`PASS` / `FAIL`), and each was shown to catch deliberately injected bugs.

| Test | What it proves |
|---|---|
| `tb_traffic_fsm` | 17 copies: every constant NS/EW level pair plus changing levels; exact lamp timeline; never two greens |
| `tb_uart_rx` | back-to-back bytes, +-3 % baud error, bad stop bits and noise rejected, several clock/baud pairs |
| `tb_traffic_modes` | pedestrian button, emergency vehicle and night mode: a monitor checks lamps, transitions and state lengths on every tick (also under random stress), plus directed tests (one press = one walk phase, emergency hold and 30 s limit, night through all-red, ...) |
| `tb_watchdog` | latest levels and flags kept, fallback after 3 s with all flags off, invalid bytes ignored, checked tick by tick against a model |
| `tb_traffic_top` | real serial bytes in, green lengths measured on the lamps, 3 s timeout boundary, LED polarity, the three modes through the serial chain |
| `tb_sender_replay` | bytes written by the real `sender` (C++; keyboard and video modes) replayed into the board |
| `camera/test_preview_close.sh` | closing the preview window with X stops the sender (virtual screen + window manager; skipped if xvfb-run, openbox or wmctrl is missing) |
| `check_windows_port.sh` | all camera sources compile and the Windows self-test links with the MinGW cross-compiler (nothing is run; skipped if MinGW is missing) |
| `camera/test_sender` (C++) | byte format and flags, mode switches and keyboard commands, night schedule, thresholds, motion zones on a video with known traffic |
| `virtual_board/bin/test_e2e` | the real `sender` (C++; keyboard, modes and video scenarios) driving the virtual board in real time: bytes received, every green's length, watchdog fallback, safety, levels at the right moments in the video, and the three modes (one 6 s walk phase per press, night flashing, emergency greens held, fail-safe when the sender stops). `--runs 3` repeats it three times |

---

## History: Phase 0

The project started as a single three-LED red, yellow, green sequencer on a Tang Primer 20K
(`src/traffic_light.sv`, `tb/tb_traffic_light.sv`, `constraints/traffic_light.cst`), shown in `assets/`.
[Video of that first version](https://youtu.be/ONJCw0yPPp8?si=ygO_kFMLyOfD9sJu).

---

## License

Open source under the GPL-3.0 License.
