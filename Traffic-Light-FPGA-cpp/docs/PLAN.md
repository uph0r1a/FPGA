# Camera-Controlled Traffic Light — Barebone Plan

A two-direction traffic light on a **Tang Nano 20K**. A **laptop camera** watches two areas, **C++ + OpenCV** measures how busy each one is, and the **FPGA** decides the light timing.

> **Working method (decided 28 Nov 2026):** everything is built and tested on the **virtual board** first: the real design, simulated in real time and driven by the real camera program. The physical Tang Nano 20K comes later, when the board is in hand; `docs/BRINGUP.md` is the checklist for that day. (This replaces the original rule "no new code until the 3-LED version is confirmed on the board".)

---

## Status (28 Nov 2026)

| Item | State |
|---|---|
| Phase 0, simulation | Done: `traffic_light.sv` passes its testbench (TB_FREQ=100 and 37), Verilator lint is clean, and a deliberately broken copy fails the testbench |
| Phase 0, board | **Not yet confirmed on the Tang Nano 20K.** `constraints/traffic_light.cst` is still the Tang Primer 20K one (it only suits the 3-LED `traffic_light.sv`). The Nano 20K pin file for the real design is done: `constraints/tang_nano_20k.cst` (see section 6) |
| Phase 1 (`src/traffic_fsm.sv`, `tb/tb_traffic_fsm.sv`) | Done in simulation: fixed-time 2-direction FSM with 6 outputs; passes at TB_FREQ=100/37/7, lint clean, no latches in synthesis, and 4 injected bugs (conflicting greens, short yellow, missing all-red, wrong lamp) were all caught. Not yet on the board |
| Phase 2 (`src/traffic_fsm.sv`, `tb/tb_traffic_fsm.sv`) | Done in simulation: FSM now has `NS_Level[1:0]` / `EW_Level[1:0]` inputs; green = `4 s + 2 s * level` of the road about to go green, read once when the green starts. Testbench runs 17 copies (all 16 constant NS/EW level pairs + one with levels changing mid-green) at TB_FREQ=100/37/7; lint clean, no latches in Gowin synthesis, 10 injected bugs (swapped levels, level ignored, level 3 too long, yellow depends on level, green stretched live, conflicting greens, short yellow, missing all-red, wrong lamp, EW never green) all caught. Not yet on the board |
| Phase 3 (`src/uart_rx.sv`, `src/watchdog.sv`, `src/traffic_top.sv`, `tb/tb_uart_rx.sv`, `tb/tb_watchdog.sv`, `tb/tb_traffic_top.sv`) | Done in simulation. `uart_rx`: 8N1 receiver with 2-flip-flop input synchronizer; tested at 27 MHz/115200 (also 50 MHz/9600 and 12 MHz/115200) with 143 bytes, back-to-back bytes, bad stop bits, a long line break, noise blips, sender baud error of +-3 % and random start moments. `watchdog`: keeps the latest levels, falls back to level 1 for both roads after 3 s without a good byte (and at power-up until the first one); a byte with the upper 4 bits not 0 is ignored and does not restart the timer; checked tick by tick against an independent model. `traffic_top`: wires uart_rx -> watchdog -> traffic_fsm, with a `Lamps_Active_Low` parameter (default 1 for the Nano 20K LEDs; polarity confirmed active-low from Sipeed's `flow_led` example, see section 6). End-to-end test sends real serial bytes and measures green lengths on the lamps (fallback / 10-4 / 4-8 / fallback / 6-10 windows, plus two boundary cases around the 3 s timeout). Lint clean, no latches in synthesis. 7 uart_rx, 8 watchdog and 9 top-level injected bugs were all caught. `./run_tests.sh` runs everything. Not yet on the board |
| C++ sender (`camera/sender.cpp`) | Dry run confirmed on the real laptop camera (levels rise and fall with movement in each half). **Real laptop camera driving the virtual board works** (28 Nov): the levels follow movement, the lights react, and the board falls back to level 1 after the sender stops. Motion measurement is a shared `ZoneMeter` class; `--hold SECONDS` (`LevelHold`) makes levels rise at once but fall only after the lower reading lasted that long. The recorded bytes of the real sender (keyboard and video modes) were also replayed into the simulated board (`tb/tb_sender_replay.sv`, `./run_tests.sh --full`). C++ tests in `camera/test_sender.cpp` (15 at that time, 38 now). **Preview-window crash fixed (28 Nov):** on Linux, closing the OpenCV preview with `q` crashed with SIGSEGV inside OpenCV's window code (`--no-window` never did). The sender no longer calls `cv2.destroyAllWindows()` and exits directly after closing the camera and serial port; confirmed gone on the author's machine. **Not yet tested sending to the real board** |
| Threshold tuning (`camera/tune_thresholds.cpp`) | Done and tested on a generated video with known traffic (defaults 65 % right, tuned 100 %). Live runs so far used `--thresholds 0.0020 0.0173 0.0300 --hold 1.5`. **Still needs a recorded clip of the real setup** run through the tool (`--idle A B --busy A B`) to confirm those numbers |
| Virtual board (`virtual_board/`) | **Done.** The real `traffic_top` design is compiled with Verilator and run in real time (clock and baud divided by 100 by default, so every duration in seconds is the real one), with a serial port for `sender` (`socket://localhost:7777`, plus `/dev/pts/N` on Linux/macOS) and a web page (lamps, board LEDs, levels, watchdog, byte log, manual level buttons). `virtual_board/bin/test_e2e` (C++) runs the real `sender` in keyboard and video modes against it and checks the bytes received, every green length, the watchdog fallback, safety and the levels in each scene of a video with known traffic |
| Jumpy-level test (virtual board, 28 Nov) | The virtual board was fed 567 random bytes over 170 s (a new level pair every 0.3 s, every other pair flipping NS/EW between 0 and 3). All 19 greens lasted exactly `4 s + 2 s * level` of the level in force when that green started (4, 6, 8 and 10 s all seen), every yellow was 2 s, every all-red 1 s, never two non-red roads, no fallback while bytes kept arriving. Consequence of the design: the level is read **once per green**, so jumpy input means green lengths that vary between 4 and 10 s. Calming the levels is done on the camera side (`--hold`, tuned thresholds) |
| Camera side migrated to C++ (29 Nov 2026) | `sender`, `tune_thresholds`, `make_synthetic_video`, the 15 tests and a small serial port class (real port or `socket://`) are now C++ with OpenCV, built by `./build_cpp.sh` into `camera/bin/`. The Python/OpenCV/pyserial versions were removed. On the same videos the C++ and the old Python measurement gave identical readings (largest difference 0.000000 over 330 frames) and the same suggested thresholds. Windows was not supported at that point (POSIX serial port only; added 1 Dec, see below). |
| Virtual board and tests migrated to C++ (29 Nov 2026) | `virtual_board.py`, `test_e2e.py` and `capture_trace.py` are now C++ (`virtual_board.cpp`, `test_e2e.cpp`, `camera/capture_trace.cpp`, no libraries beyond the standard one and POSIX). The project contains no Python. Same web page, same JSON, same serial endpoints, same checks; the e2e test was shown to fail when the design is deliberately broken (green step 2 s -> 3 s). Linux/macOS only. |
| Review and fixes (29 Nov 2026) | Fixed: video with the preview window played about 13 times too fast; stopped cars faded into the background after about 4 s (now about 50 s: learning rate 0.0005, background ratio 0.5, shown by a test with a synthetic stopped car); a sudden light change counted as traffic (now detected, background learned again, levels held meanwhile); no message when the video or camera ended; sender stops when the board is unplugged (now reconnects every second). Added: `run_demo.sh`, `sender --list-cameras`, `--learning-rate`, `test_e2e --web-port/--tcp-port`, a "compiling" page while the chip is built. 5 new tests (20 in total), each shown to fail when the matching code is broken. Not done at that point (Windows and the special modes were added later, see below): reset button and lost-camera indicator on real pins, camera picture in the web page. |
| Second review (29 Nov 2026) | Fixed: `tune_thresholds` crashed on a non-number (clear message now); the page's lag warning never cleared (the simulation now reports `W ... ok` when it catches up, the end-to-end test still fails on any lag); two programs starting on a fresh checkout both compiled the chip (a lock makes the second wait); the progress bar and log text now take the timings from the design source instead of hard-coded numbers; an old Verilator now gets a clear message. Added: `sender --calibrate` (empty scene, then busy, prints the thresholds; same formula as `tune_thresholds`), `--record` (measures a live camera's real frame rate), a settings line at start, `make` targets, `./run_tests.sh --quick-e2e`, a GitHub Actions workflow (written but never run on GitHub), the old checkpoint marked historical. 24 camera tests in all, the new ones shown to fail when their code is broken. |
| Third review (29 Nov 2026) | Fixed: a frozen camera could block the sender (and Ctrl+C) inside the camera read; a live camera is now read on its own thread, the loop reports a stall after 2 s, Ctrl+C stops it in under 0.1 s, and only the newest 8 pictures are kept so the controller never acts on a backlog; the sender now leaves with `_Exit` always, so a stuck camera thread cannot delay shutdown; `--thresholds` values outside 0..1 are rejected. Added: `virtual_board --listen-all` (page reachable from other devices; default stays this computer only). Also fixed (found by the 3-runs-in-a-row end-to-end test): since the "compiling" page was added, the simulation process inherited the open web port, so restarting the board right after killing it could fail with "port in use"; the simulation now starts with only its two pipes, and `test_e2e` stops the board politely. The freeze was tested with a named pipe that stops delivering video, because no camera exists in the test machine. 27 camera tests. |
| Fourth review (29-30 Nov 2026) | Checked with the compiler's thread, address and undefined-behaviour checkers (camera tests, sender, virtual board under load with web, TCP and pty clients and garbage input): no runtime problems, but the virtual board could touch destroyed data while shutting down (worker threads still running when the program ended): it now exits immediately instead. Input checks added: `virtual_board` rejects bad `--hz/--baud` combinations (they used to fail with a misleading "verilator 5 required" error), ports outside 1..65535, equal ports, and numbers like `12abc`; `sender` rejects negative `--hold`, bad `--camera` and `--baud`; `virtual_board --help` and `tune_thresholds --help` print real help. Added: the camera preview shows the raw "moving" fraction per half (to compare with the thresholds); `./run_tests.sh --full` also builds the Nano 20K bitstream and checks 27 MHz timing when the open-source FPGA tools are installed (LUT4 513 of 20736, passes); `make clean` also removes `build/`. README: virtual board and camera programs are Linux/macOS only. |
| Special modes (30 Nov 2026) | Pedestrian button, emergency-vehicle override and night mode: protocol v2 (bits 4-7 now carry flags; bit 6 without bit 7 is invalid), `traffic_fsm` with 9 states, `Walk` output, watchdog clears flags when the camera is lost; sender: `ped` / `night on|off` / `em ns|ew|off` commands, keys `p n 1 2`, `--night HH:MM-HH:MM`; virtual board page buttons and WALK lamp; new `tb_traffic_modes`, extended watchdog/top testbenches, 7 new camera tests (34), e2e modes scenario. Also fixed: a log line of the virtual board passed a `std::string` to `%s` (garbage text). `Walk` has no pin (none confirmed): the board build uses `src/traffic_top_nano20k.sv`. GitHub Actions workflow checked with actionlint and run by hand in a clean copy; it has still never run on GitHub. Still not done: reset button and lost-camera indicator on real pins, camera picture in the web page, a Walk pin. |
| Windows port and X button (1 Dec 2026) | Camera programs have a Win32/Winsock serial port, `platform.hpp`, `build_windows.bat`, `docs/WINDOWS.md`, `windows_smoke_test`; cross-compile check `check_windows_port.sh` (compiles and links, never run: no Windows machine, wine crashed in the sandbox). Closing the preview window with X now stops the sender, tested with Xvfb + openbox + `wmctrl -c` (`camera/test_preview_close.sh`; only the Qt backend). Virtual board and `capture_trace` stay Linux/macOS (WSL2). |
| Review round (1 Dec 2026) | Fixed: an emergency vehicle that changes road (NS to EW) while the input stays 1 now re-arms the 30 s limit (it used to inherit the old timer; found by review, failing directed test added in `tb_traffic_modes`); stale resource numbers in the report (722 LUT4, 158 flip-flops); `build_cpp.sh` works on macOS (no `nproc`); quick-test time comment (about 45 s). Added: `sender --night-auto` (night mode when the mean picture brightness stays below 40 for 10 s, back to day above 70 for 10 s), 4 new unit tests (38 in total, mutation-checked). Not tested: with a real camera in a dark room. |
| Second review round (1 Dec 2026) | Added `./run_demo.sh modes` (also `make demo MODE=modes`): a scripted 65 s tour of the pedestrian button, emergency vehicle and night mode on the virtual board, checked headless through the board's `/state` page. Tidied a shellcheck note in `check_windows_port.sh`. Nothing else found: no compiler warnings, all tests pass. |
| Third review round (1 Dec 2026) | `sender --fake --night-auto` now stops with a clear message (it used to ignore the option silently, because there is no picture to measure). When the typed input of `--fake` ends (a pipe), the sender says that it keeps sending the last values instead of looking frozen. Nothing else found. |
| Fourth review round (1 Dec 2026) | Only a stale number in `docs/WINDOWS.md` (it said 34 camera tests). The 38 camera tests also pass under AddressSanitizer and UBSan with the new night detector code. No code changes. |
| Cleanup (1 Dec 2026) | Searched all C++ (unused functions, members, constants; compiler `-Wunused`) and SystemVerilog (`verilator -Wall`): the only unused code was `Json::is_null()`, removed. Everything meant for the physical board was kept. Docs: old rows in this file that said Windows and the special modes were not done now point to the later rows, and the layout section lists the newer files. The Phase 0 files in `assets/` and `constraints/traffic_light.cst` are kept (the README refers to them). |
| Open-source build (`build_oss.sh`) | Yosys + nextpnr-himbaechel + Apicula for GW2AR-LV18QN88C8/I7 with `tang_nano_20k.cst`: 722/20736 LUT4 (with the modes), 158 DFF, 8/66 I/O, about 116-167 MHz against 27 MHz needed, bitstream generated (`build/traffic_top_nano20k.fs`, untested on hardware) |
| Docs | `README.md` rewritten for this design, `docs/REPORT.md` finished for everything testable without the board (the physical-board results section is empty on purpose), `docs/BRINGUP.md` is the checklist for the first day with the board, this plan updated 28 Nov |

### Next steps

1. Record a 30-60 s clip of the real setup (start with the table empty) and run `camera/tune_thresholds.cpp` on it; use the thresholds it prints. If the levels are still jumpy, try a longer `--hold` (for example 3).
2. When the Tang Nano 20K arrives: follow `docs/BRINGUP.md` (program the board, watch the lights with no software, keyboard test, watchdog test, camera test), then fill in section 7 of `docs/REPORT.md`. That is the last open item of Phase 7.
3. On the board, confirm the three things only hardware can show: the LED order and polarity, the serial port name, and Phase 0 (the original 3-LED design).

---

## 1. Goal and scope

**In scope**

- Two directions: North-South (NS) and East-West (EW), 6 lights total
- Real laptop camera, real Tang Nano 20K
- Busier direction gets a longer green
- Safe fallback if the camera data stops

**Out of scope (maybe later)**

- Counting individual vehicles, YOLO, C++ camera code
- Extra sensors, checksums, fancy protocols (pedestrian button, emergency override and night mode were added later, see the log)

---

## 2. Architecture

```
Laptop camera
     │
     ▼
C++ + OpenCV     ──►  busy level for NS and EW (0–3 each)
     │
     ▼  USB cable (serial / UART, 1 byte)
Tang Nano 20K (FPGA, SystemVerilog)
     │
     ▼
6 onboard LEDs = NS R/Y/G + EW R/Y/G
```

**Principle:** the camera program only sends numbers. The FPGA alone controls the lights.

---

## 3. The one-byte protocol

The camera program sends **one byte** about twice per second:

| Bits | Meaning |
|---|---|
| `[3:2]` | NS busy level, 0–3 |
| `[1:0]` | EW busy level, 0–3 |
| `[7:4]` | always 0 |

Example: NS = 3, EW = 1 → `0b0000_1101`.

Serial settings: 115200 baud, 8 data bits, no parity, 1 stop bit.

---

## 4. FPGA design

Four small pieces:

| Module | Job |
|---|---|
| `uart_rx` | Turns the serial line into a byte |
| `watchdog` | Keeps the latest levels; falls back to level 1 for both roads after 3 s without a good byte |
| `traffic_fsm` | Runs the light sequence and sets green time |
| `traffic_top` | Connects the three and drives the LED pins (with the LED polarity fix) |

**State sequence**

```
NS_GREEN → NS_YELLOW → ALL_RED → EW_GREEN → EW_YELLOW → ALL_RED → (repeat)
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
- The maximum green (10 s) means the other side is never starved
- **Watchdog:** if no byte arrives for about 3 s, treat both levels as 1 (plain fixed timing)
- Starts in all-red after power-up
- Times are parameters, so simulation can use tiny values

---

## 5. Camera side (C++ with OpenCV)

1. Open the laptop camera (`cv::VideoCapture(0)`).
2. Convert to grayscale and blur slightly.
3. Detect motion (frame difference or background subtraction).
4. Split the frame into two zones: **left half = NS**, **right half = EW** (or whatever you choose).
5. For each zone, compute the fraction of moving pixels.
6. Smooth over a few frames, optionally hold the levels steady (`--hold`), then map to level 0–3 using thresholds.
7. Send the byte over the serial port (`camera/serial_port.cpp`, plain POSIX, no library).
8. Show the live frame with the zones and levels drawn on it, for the demo (press `q` to close it; `--no-window` turns the preview off).

**Also build a fake mode first:** keyboard keys set NS/EW levels by hand and send them. This lets you test the FPGA without any vision code.

**Demo idea:** put the laptop camera over a table. Move toy cars or your hand in one zone to make it "busy".

> Honest limit: this measures **motion**, not vehicle count, and a stopped object eventually stops counting as motion. That is acceptable for a barebone demo.

---

## 6. Hardware notes (Tang Nano 20K)

Pins are in `constraints/tang_nano_20k.cst`, taken from Sipeed's official examples ([TangNano-20K-example](https://github.com/sipeed/TangNano-20K-example)) and cross-checked against the real `traffic_top` ports (names match, 8 unique pins). The [Sipeed wiki](https://wiki.sipeed.com/hardware/en/tang/tang-nano-20k/example/led.html) text itself confirms the clock (PIN04) and LED0 (PIN15); the rest is only in its pin-diagram image, so the example repo is the source for the other pins.

| Signal (`traffic_top` port) | Pin | Notes |
|---|---|---|
| `Clock` | 4 | 27 MHz crystal |
| `NS_R`, `NS_Y`, `NS_G` | 15, 16, 17 | LED0, LED1, LED2 |
| `EW_R`, `EW_Y`, `EW_G` | 18, 19, 20 | LED3, LED4, LED5 |
| `Uart_Rx` | 70 | FPGA receive, fed by the BL616 USB-C bridge. Pin 69 is the FPGA transmit (unused) |

- All pins are **LVCMOS33**.
- The LEDs are **active-low** (0 = lit): Sipeed's `flow_led` example drives them with `assign leds = ~leds_value`. `traffic_top` already handles this (`Lamps_Active_Low = 1`).
- Gowin EDA device: **GW2AR-18C, part GW2AR-LV18QN88C8/I7** (QFN88). Not the GW2A-LV18PG256 of the Tang Primer 20K.
- The serial port on the PC is the board's USB-C bridge. A BL616 board normally shows two serial ports; the second one is usually the FPGA UART, so try both (`--port` in `camera/sender.cpp`).
- Two build flows: **Gowin EDA**, or `./build_oss.sh` (Yosys + nextpnr-himbaechel + Apicula), which already produces a bitstream (`build/traffic_top_nano20k.fs`, untested on hardware). Load it with `openFPGALoader -b tangnano20k` or Gowin Programmer.

---

## 7. Phases

| Phase | Work | Done when | Status (28 Nov 2026) |
|---|---|---|---|
| 0 | Confirm the current 3-LED design works on the Nano 20K; learn the pin file | Blinking works and you can explain each block | Simulation done; **board pending** |
| 1 | Two-direction fixed-time FSM, 6 outputs, testbench | Waveform shows correct sequence, never two greens | Done (simulation, virtual board) |
| 2 | Add 2-bit NS/EW level inputs to the FSM (no UART yet) | Tests pass: NS busy, EW busy, both busy, both idle | Done (simulation, virtual board) |
| 3 | Add `uart_rx` and the watchdog | Testbench sends a byte and sees the levels change; stops sending and fallback starts | Done (simulation, virtual board) |
| 4 | Fake sender (keyboard), board running | Pressing keys visibly changes green times on the LEDs | Done on the virtual board; **board pending** |
| 5 | OpenCV motion zones with the laptop camera | Moving in a zone raises its level reliably | Done; thresholds still to be tuned on a real clip |
| 6 | Connect camera to the board, tune thresholds | Full demo works three times in a row | Camera to virtual board works; **physical board pending** |
| 7 | Final README and short report | Deliverable ready | Done for everything testable without the board (28 Nov). Only the report's section 7, the physical-board results, is empty, and it waits for Phase 6 on the board |

---

## 8. Project layout

```
src/            traffic_top.sv, traffic_top_nano20k.sv (board wrapper, Walk unconnected), traffic_fsm.sv, uart_rx.sv, watchdog.sv   (traffic_light.sv = the original 3-LED version)
tb/             tb_traffic_fsm.sv, tb_traffic_modes.sv, tb_uart_rx.sv, tb_watchdog.sv, tb_traffic_top.sv, tb_sender_replay.sv (+ traces/), tb_traffic_light.sv
constraints/    tang_nano_20k.cst (the real design), traffic_light.cst (old Primer 20K pins for traffic_light.sv)
camera/         C++: sender.cpp (keyboard or camera -> serial), tune_thresholds.cpp, make_synthetic_video.cpp, test_sender.cpp, serial_port.cpp, camera_common.cpp, platform.hpp; capture_trace.cpp, windows_smoke_test.cpp, test_preview_close.sh
virtual_board/  virtual_board.cpp (+ harness.cpp, json_lite.hpp, web/), test_e2e.cpp (C++)
docs/           PLAN.md, REPORT.md, BRINGUP.md, WINDOWS.md, img/
run_demo.sh, Makefile, build_cpp.sh, build_windows.bat, check_windows_port.sh   (demo, shortcuts, builds, Windows cross-compile check)
run_tests.sh    runs all testbenches, the C++ camera tests, lint and the latch check (--full adds the replay and virtual-board tests)
build_oss.sh    open-source build -> build/traffic_top_nano20k.fs
```

---

## 9. Main risks

| Risk | Mitigation |
|---|---|
| Wrong pins or LED polarity | Pins and active-low polarity come from Sipeed's examples; `docs/BRINGUP.md` step 2 shows the LED order on the real board |
| Serial port not found or wrong one | Test with the fake sender before any vision work; the board's USB-C normally shows two serial ports, try both |
| Lighting changes break motion detection | Fixed camera position, steady light, tuned thresholds (`tune_thresholds`) |
| Jumpy levels give jumpy green lengths (the level is read once per green) | `--hold` on the sender, thresholds tuned on a real clip |
| OpenCV preview window crashed when closed with `q` (Linux) | Fixed in the sender (28 Nov; also the C++ version); `--no-window` is the fallback |
| Toolchain trouble | Gowin EDA, or `./build_oss.sh` |


## Review pass (3 Dec 2026)

Full project scan; all tests (`./run_tests.sh --full`) were green before and after. Fixed: the sender aborted inside Qt when no display was available (now runs without the preview); `--fake` with `--video`/`--record` was silently ignored (now an error); a stuck Linux serial port could hang the sender forever (now an error after 1 s, then the normal reconnect); `ZoneMeter` threw on grey or 4-channel camera frames; `tune_thresholds` crashed on a malformed truth file and did not notice an unwritable `--csv`; `capture_trace` could not find `sender` on macOS; the web page showed hardcoded 4/6/8/10 s, 3 s and 30 s (now read from the design); `platform.hpp` lacked `<ctime>`; stale `build_camera.sh` and `sender.py` mentions. Two tests added (40 in total).

Second pass the same day: night-mode flashing now starts lit with a whole first half second (a directed check in `tb_traffic_modes`, shown to fail without the change); the sender announces level 1/1 (the board's own fallback) while its background model warms up instead of 0/0; `run_tests.sh` rejects unknown options instead of silently running the quick set; `make help` added. Full suite green.

Third pass (3 Dec 2026): sanitizer run (ASan/UBSan) of the camera tests and tools and a fuzz of the virtual board's web and serial ports found no crashes. Fixed: a web `/send` request with one bad value (`ns=2&ew=abc`) answered 400 but had already applied the good one; `run_demo.sh` could drive an old virtual board still holding port 7777 (now stops with a message); an unused function removed from `tune_thresholds.cpp`.
