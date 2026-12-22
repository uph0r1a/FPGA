# Camera-Controlled Traffic Light — Plan and Status

A two-direction traffic light, run on a **virtual board**. A **laptop camera** watches two areas, **C++ + OpenCV** measures how busy each one is, and the **FPGA design** (SystemVerilog, simulated in real time with Verilator) decides the light timing.

> **Decision (20 Dec 2026): the physical Tang Nano 20K board is dropped.** The project now targets the virtual board only: the real design, simulated in real time and driven by the real camera program. The pin file, the open-source bitstream build, the bring-up checklist, the original 3-LED Phase 0 design and the active-low LED inversion were removed; the six lamp outputs are plain "1 = lamp lit" signals. (Before that, since 28 Nov 2026, everything was already built and tested on the virtual board first.)

---

## Status (20 Dec 2026)

Everything planned is **done and tested on the virtual board**. `./run_tests.sh --full` runs it all.

| Item | State |
|---|---|
| `src/traffic_fsm.sv`, `tb/tb_traffic_fsm.sv` | Done: two-direction FSM with 6 lamp outputs; green = `4 s + 2 s * level` of the road about to go green, read once when the green starts. 17 testbench copies (all 16 constant NS/EW level pairs + changing levels). Injected bugs (swapped levels, level ignored, level 3 too long, yellow depends on level, green stretched live, conflicting greens, short yellow, missing all-red, wrong lamp, EW never green) were all caught |
| `src/uart_rx.sv`, `tb/tb_uart_rx.sv` | Done: 8N1 receiver with a 2-flip-flop input synchronizer, tested with 143 bytes, back-to-back bytes, bad stop bits, a long line break, noise blips, sender baud error of +-3 %, several clock/baud pairs. 7 injected bugs caught |
| `src/watchdog.sv`, `tb/tb_watchdog.sv` | Done: keeps the latest levels and mode flags, falls back to level 1 for both roads (flags off) after 3 s without a good byte and at power-up until the first one; a byte with bit 6 set but bit 7 clear is ignored; checked tick by tick against an independent model. 8 injected bugs caught |
| `src/traffic_top.sv`, `tb/tb_traffic_top.sv` | Done: wires uart_rx -> watchdog -> traffic_fsm to six active-high lamp outputs and `Walk`. The end-to-end test sends real serial bytes and measures green lengths on the lamps (fallback / 10-4 / 4-8 / fallback / 6-10 windows, two boundary cases around the 3 s timeout, the three modes). 9 injected bugs caught |
| Special modes (`tb/tb_traffic_modes.sv`) | Done: pedestrian button, emergency-vehicle override and night mode (protocol v2: bits 4-7 carry flags; bit 6 without bit 7 is invalid). A monitor checks lamps, transitions and state lengths on every tick, plus directed tests and a random stress run |
| C++ sender (`camera/sender.cpp`) | Done: motion zones (shared `ZoneMeter`), thresholds, `--hold` (`LevelHold`), `--calibrate`, `--record`, `--night`, `--night-auto`, keyboard mode (`--fake`), video mode, preview keys `p n 1 2 q`, closing the preview with X stops it, frozen-camera detection, reconnect when the virtual board restarts. 40 C++ tests (`camera/test_sender.cpp`), each shown to fail when its code is broken. The recorded bytes of the real sender (keyboard and video) are replayed into the simulation (`tb/tb_sender_replay.sv`) |
| Threshold tuning (`camera/tune_thresholds.cpp`) | Done and tested on a generated video with known traffic (defaults 65 % right, tuned 100 %). **Still needs a recorded clip of the real camera setup** (`--idle A B --busy A B`) to choose the live thresholds |
| Virtual board (`virtual_board/`) | Done: the real `traffic_top` compiled with Verilator and run in real time (clock and baud divided by 100 by default, so every duration in seconds is the full-speed one), a serial port for `sender` (`socket://localhost:7777`, plus `/dev/pts/N`), and a web page (two traffic lights, the six LEDs, levels, watchdog, byte log, manual level and mode buttons). `virtual_board/bin/test_e2e` runs the real `sender` (keyboard, modes and video scenarios) against it and checks bytes received, every green length, the watchdog fallback, safety on every lamp change and the levels in each scene of a video with known traffic |
| Demo and tooling | `run_demo.sh` (camera, fake, video, modes tour), `Makefile`, GitHub Actions workflow (written and checked with actionlint, never run on GitHub), Windows camera port with a cross-compile check (never run on Windows, see `docs/WINDOWS.md`) |
| Docs | `README.md`, `docs/REPORT.md` (short technical report), this plan |

### Next steps

1. Record a 30-60 s clip of the real camera setup (start with the table empty) and run `camera/bin/tune_thresholds` on it, or run `sender --calibrate`; use the thresholds it prints. If the levels are still jumpy, try a longer `--hold` (for example 3).
2. Optional ideas: count vehicles instead of measuring motion, a camera picture in the web page, a reset button.

---

## 1. Goal and scope

**In scope**

- Two directions: North-South (NS) and East-West (EW), 6 lamps total
- A real laptop camera (or a recorded video, or typed levels), the design on the virtual board
- Busier direction gets a longer green
- Safe fallback if the camera data stops
- Pedestrian button, emergency vehicle, night mode

**Out of scope**

- A physical FPGA board (dropped on 20 Dec 2026)
- Counting individual vehicles, YOLO
- Extra sensors, checksums, fancy protocols

---

## 2. Architecture

```
Laptop camera
     │
     ▼
C++ + OpenCV     ──►  busy level for NS and EW (0–3 each) + mode flags
     │
     ▼  serial link, 1 byte (socket://localhost:7777 or a /dev/pts/N port)
Virtual board  (traffic_top compiled by Verilator, run in real time)
     │
     ▼
6 lamps = NS R/Y/G + EW R/Y/G   (web page: two traffic lights + six LEDs)
```

**Principle:** the camera program only sends numbers. The FPGA design alone controls the lights.

---

## 3. The one-byte protocol

The camera program sends **one byte** about twice per second:

| Bits | Meaning |
|---|---|
| `7` | emergency vehicle present |
| `6` | the emergency vehicle is on the EW road (0 = NS); only valid with bit 7 |
| `5` | night mode |
| `4` | pedestrian button held down |
| `[3:2]` | NS busy level, 0–3 |
| `[1:0]` | EW busy level, 0–3 |

Example: NS = 3, EW = 1 → `0b0000_1101`.

Serial settings: 115200 baud, 8 data bits, no parity, 1 stop bit.

---

## 4. FPGA design

Four small pieces:

| Module | Job |
|---|---|
| `uart_rx` | Turns the serial line into a byte |
| `watchdog` | Keeps the latest levels and flags; falls back to level 1 for both roads (flags off) after 3 s without a good byte |
| `traffic_fsm` | Runs the light sequence and sets the green time; pedestrian, emergency and night modes |
| `traffic_top` | Connects the three and drives the six lamp outputs and `Walk` |

**State sequence**

```
all-red → NS green → NS yellow → all-red → EW green → EW yellow → (repeat)
```

**Timing rules (adjustable parameters)**

| Phase | Duration |
|---|---|
| Green | `4 s + 2 s × level of the green direction` (so 4–10 s) |
| Yellow | 2 s, fixed |
| All-red | 1 s, fixed |

**Safety rules**

- Yellow and all-red never depend on the camera
- Outputs come only from the current state, so two greens at once is impossible
- The maximum normal green (10 s) means the other side is never starved
- **Watchdog:** if no byte arrives for about 3 s, treat both levels as 1 (plain fixed timing) and clear every mode flag
- Starts in all-red after power-up
- Times are parameters, so simulation can use tiny values

---

## 5. Camera side (C++ with OpenCV)

1. Open the laptop camera (`cv::VideoCapture(0)`), or a video file.
2. Convert to grayscale and blur slightly.
3. Detect motion (background subtraction).
4. Split the frame into two zones: **left half = NS**, **right half = EW**.
5. For each zone, compute the fraction of moving pixels.
6. Smooth over a few frames, optionally hold the levels steady (`--hold`), then map to level 0–3 using thresholds.
7. Send the byte over the serial link (`camera/serial_port.cpp`, no library).
8. Show the live frame with the zones and levels drawn on it (press `q` or close the window to stop; `--no-window` turns the preview off).

**Fake mode:** keyboard input sets the levels by hand (`--fake`), so the design can be tested without any vision code.

> Honest limit: this measures **motion**, not vehicle count, and a stopped object eventually stops counting as motion. That is acceptable for this demo.

---

## 6. Phases

| Phase | Work | Status |
|---|---|---|
| 1 | Two-direction fixed-time FSM, 6 outputs, testbench | Done |
| 2 | 2-bit NS/EW level inputs on the FSM | Done |
| 3 | `uart_rx`, `watchdog`, `traffic_top` | Done |
| 4 | Fake (keyboard) sender driving the virtual board | Done |
| 5 | OpenCV motion zones with the laptop camera | Done; thresholds still to be tuned on a clip of the real setup |
| 6 | Camera to the virtual board, demo works three times in a row | Done |
| 7 | README and short report | Done |
| 8 | Special modes: pedestrian, emergency vehicle, night | Done |

---

## 7. Project layout

```
src/            traffic_top.sv, traffic_fsm.sv, uart_rx.sv, watchdog.sv
tb/             tb_traffic_fsm.sv, tb_traffic_modes.sv, tb_uart_rx.sv, tb_watchdog.sv, tb_traffic_top.sv, tb_sender_replay.sv (+ traces/)
camera/         C++: sender.cpp (keyboard or camera -> serial), tune_thresholds.cpp, make_synthetic_video.cpp, test_sender.cpp, serial_port.cpp, camera_common.cpp, platform.hpp; capture_trace.cpp, windows_smoke_test.cpp, test_preview_close.sh
virtual_board/  virtual_board.cpp (+ harness.cpp, json_lite.hpp, web/), test_e2e.cpp (C++)
docs/           PLAN.md, REPORT.md, WINDOWS.md, img/
run_demo.sh, Makefile, build_cpp.sh, build_windows.bat, check_windows_port.sh   (demo, shortcuts, builds, Windows cross-compile check)
run_tests.sh    runs all testbenches, the C++ camera tests, lint and the latch check (--full adds the replay and virtual-board tests)
```

---

## 8. Main risks

| Risk | Mitigation |
|---|---|
| The simulation falls behind real time on a slow computer | The default clock is 100 times slower than the design's 27 MHz (every duration in seconds stays the same); the page warns on lag, `--hz` lowers it further |
| Lighting changes break motion detection | Fixed camera position, steady light, tuned thresholds (`--calibrate`, `tune_thresholds`) |
| Jumpy levels give jumpy green lengths (the level is read once per green) | `--hold` on the sender, thresholds tuned on a real clip |
| Verilator older than 5 | The virtual board checks the version and says so (Ubuntu 22.04 needs Verilator built from source) |

---

## Development log (condensed)

- **28 Nov 2026:** Phases 1–7 finished in simulation; the virtual board was built and the real laptop camera drove it. `--hold` added to steady the levels; a crash when closing the preview window with `q` was fixed. Jumpy-level test: 567 random bytes over 170 s, all 19 greens exactly `4 s + 2 s × level` of the level in force when that green started.
- **29 Nov 2026:** camera side, virtual board and end-to-end test ported to C++ (no Python left; the C++ readings are identical to the Python ones on the same videos). Review fixes: stopped cars fading after 4 s (now about 50 s), sudden light changes counted as traffic, sender reconnect, `run_demo.sh`, `--calibrate`, `--record`, `make` targets, a thread for the live camera so a frozen camera cannot block Ctrl+C, `--listen-all`, input checks, sanitizer runs (no problems).
- **30 Nov 2026:** special modes (pedestrian button, emergency vehicle, night mode), protocol v2, `tb_traffic_modes`, 9-state FSM, page buttons and WALK lamp.
- **1 Dec 2026:** Windows port of the camera programs (cross-compile check only), closing the preview with X stops the sender, `--night-auto`, `run_demo.sh modes`. Review rounds found only small things (a stale number, a silently ignored option).
- **3 Dec 2026:** review pass: sender no longer aborts without a display; `--fake` with `--video` is an error; a stuck serial port no longer hangs; the web page shows the design's real timings; night flashing starts lit; a bad `/send` request no longer applies half of its values; sanitizer run and a fuzz of the virtual board found no crashes.
- **20 Dec 2026:** physical board dropped; project cleaned up for the virtual board only (see the decision at the top). The `traffic_light.sv` Phase 0 design, the pin files, `build_oss.sh` (bitstream build), `traffic_top_nano20k.sv`, `BRINGUP.md` and the old checkpoint notes were removed; lamp outputs became active-high; the virtual board page lost its pin numbers and its Tang Nano 20K title.
