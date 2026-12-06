# Camera-Controlled Traffic Light on an FPGA: Short Report

**28 Nov 2026. Complete for everything that can be tested without the physical board.** Everything below is
verified in simulation, on the virtual board (section 4b) or in the build tools. Section 7 is for the results on
the physical Tang Nano 20K and is empty on purpose: the board has not been run yet.

**Summary.** The camera program measures how much is moving in two zones and sends one byte every 0.5 s. The FPGA
design (UART receiver, 3 s watchdog, light controller) turns it into green times of 4 to 10 s, and falls back to
fixed 6 s / 6 s timing if the bytes stop. It passes every simulation test, runs end to end with the real camera
program on a virtual board (six of six runs in a row), and builds for the Nano 20K with a bitstream. Still to
do: the same tests on the physical board (`docs/BRINGUP.md`) and tuning the camera thresholds on a recording of
the final setup.

## 1. Goal

An intelligent traffic-light controller for a two-road intersection. A camera estimates how busy each road
is, and the **FPGA** uses that to set the length of each green. The professor's key requirement is that the
camera must influence the light timing based on current traffic. Design principle: the camera program only
sends numbers, the FPGA alone controls the lights.

## 2. System

```
Laptop camera --> C++ + OpenCV --> 1 byte over USB serial --> Tang Nano 20K --> 6 onboard LEDs
                  (busy level 0-3     115200 8N1, every 0.5 s     uart_rx -> watchdog -> traffic_fsm
                   per road)
```

| Part | File | Job |
|---|---|---|
| Camera side | `camera/sender.cpp` | Splits the picture in two halves (left = NS, right = EW), measures the fraction of moving pixels with OpenCV background subtraction, smooths it, maps it to a level 0-3 with three thresholds, sends one byte |
| `uart_rx` | `src/uart_rx.sv` | 8N1 receiver: two-flip-flop input synchronizer, samples in the middle of each bit, rejects glitches and bad stop bits |
| `watchdog` | `src/watchdog.sv` | Keeps the latest levels. After 3 s without a valid byte it reports level 1 for both roads. Also keeps the four mode flags (emergency, emergency road, night, pedestrian button), which read 0 while the camera is lost. Invalid bytes (bit 6 set without bit 7) are ignored and do not count as "alive" |
| `traffic_fsm` | `src/traffic_fsm.sv` | The sequence and the green time, plus pedestrian walk phase, emergency override and night mode. Lamps depend only on the current state |
| `traffic_top` | `src/traffic_top.sv` | Wires the above, flips the outputs for the active-low LEDs |

**Protocol:** one byte, bits `[3:2]` = NS level, `[1:0]` = EW level, bit 4 pedestrian button, bit 5 night, bit 6 emergency road (EW), bit 7 emergency vehicle. Bit 6 without bit 7 is invalid and ignored. Example NS 3, EW 1 = `0x0D`.

**Special modes** (details in the README): a press gives one 6 s walk phase (both roads red, `Walk` = 1, after the next yellow); an emergency vehicle gets its road's green as fast as is safe (yellow never skipped), held while the input stays 1, at most 30 s, then ignored until the input has been 0 once; night mode starts at the next all-red and flashes NS yellow / EW red, and ends through all-red. The watchdog clears every flag when the camera is lost. `Walk` has no pin on the Nano 20K build (no confirmed free pin); the board is built from `traffic_top_nano20k.sv`, which leaves it unconnected.

**Timing:** sequence all-red, NS green, NS yellow, all-red, EW green, EW yellow. Green = 4 s + 2 s x level of
the road about to go green (4 to 10 s), read once at the start of the green. Yellow 2 s, all-red 1 s.

## 3. Safety

| Rule | How it is enforced |
|---|---|
| Never two conflicting greens | Lamp outputs are a function of the state only, and no state has both roads non-red. Checked on every simulated tick in every testbench |
| Yellow and all-red independent of the camera | The levels are only used to load the green timer |
| No starvation | Maximum green 10 s, both roads get a green every round, even at level 0 |
| Camera data lost | Watchdog (3 s): both levels become 1, giving fixed 6 s / 6 s timing |
| Garbage on the serial line | Framing check, glitch rejection, upper-nibble check |
| Power-up | Starts all-red, then fallback timing until the first valid byte |
| A green is never changed while lit | Levels are sampled only when a green starts (tested with levels that change during greens) |

## 4. Verification

All testbenches are self-checking and run with `./run_tests.sh` (`--full` adds the replay of recorded sender sessions).

| Test | Result |
|---|---|
| `tb_traffic_fsm` | 17 scenarios (all 16 constant NS/EW level pairs + one with levels changing during greens), exact lamp timeline and safety rules on every tick. 10 injected bugs caught |
| `tb_uart_rx` | 143 bytes at 27 MHz / 115200 (also 50 MHz / 9600 and 12 MHz / 115200), back-to-back bytes, bad stop bits, line break, noise, +-3 % baud error. 7 injected bugs caught |
| `tb_traffic_modes` | A monitor on every tick (lamp rules, legal transitions, exact yellow / all-red / walk lengths) over directed tests (one press = one walk phase also when held 40 s, press during night ignored, emergency on each road, cut-short walk, 30 s limit and re-arming, night entry and exit through all-red, emergency beats night) and a random stress run. 13 injected bugs: 11 caught; the 2 that survived are equivalent behaviour (redundant guard, night entered one all-red later) |
| `tb_watchdog` | 236,939 ticks checked against an independent model: 42 fallbacks and recoveries, 569 garbage bytes ignored, all 16 level pairs seen. 8 injected bugs caught |
| `tb_traffic_top` | Real serial bytes in, green lengths measured on the lamps over several windows, the 3 s timeout boundary tested on both sides, active-low polarity. 9 injected bugs caught |
| `tb_sender_replay` | The **real `sender`** (C++) was run against a pseudo serial port (`camera/bin/capture_trace`), in keyboard mode (76 bytes over 37.6 s) and video mode (46 bytes over 25.4 s). The recorded bytes, with their real timing, were replayed into the simulated board at the real 234 clocks per bit. All checked greens had the right length, and the fallback was seen after the sender stopped. 2 injected bugs caught |
| `camera/test_sender.cpp` | 38 tests: byte format (all 16 pairs, also the flags), mode switches, keyboard commands, night schedule, the dark-picture night detector (needs 10 s of darkness, hysteresis), thresholds, the `--hold` level steadying, dry-run output, motion zones on a generated video with known traffic (empty reads 0, busy zone reads higher than idle, more cars read higher), isolated specks are not motion, warm-up boundary, a stopped car stays traffic, a light change is re-learned (and a big car is not mistaken for one), reconnect after a lost connection, the calibration formula and its two phases, the recorder's frame-rate measurement, the frozen-camera reader (does not block, reports a lost camera, keeps only the newest pictures). Every new test was shown to fail when its code was deliberately broken, except the frozen-camera timeout, which was checked with a named pipe that stops delivering video |
| `virtual_board/bin/test_e2e` | Real `sender` (C++) against the virtual board in real time, keyboard, modes and video scenarios (see 4b) |
| Jumpy-level test (virtual board, run ad hoc on 28 Nov, script not kept in the repository) | 567 random bytes over 170 s: a new level pair every 0.3 s, every other pair flipping NS/EW between 0 and 3. All 19 greens lasted exactly 4 s + 2 s x the level in force when that green started (4, 6, 8 and 10 s all seen), every yellow was 2 s, every all-red 1 s, never two non-red roads, no fallback while bytes kept arriving |
| Lint and synthesis | Verilator `-Wall` clean. Yosys: no latches |

### 4b. Virtual board (the demo without hardware)

![Virtual board, NS level 3 and EW level 0: NS gets a 10 s green](img/virtual_board_ns_busy.png)
![Virtual board after the sender stopped: watchdog fallback](img/virtual_board_fallback.png)

`virtual_board/bin/virtual_board` (virtual_board.cpp) runs the real `traffic_top` design (the SystemVerilog in `src/`, compiled by
Verilator) in real time. It turns bytes written to a serial port into real serial frames on the design's
`Uart_Rx` pin and shows the six output pins as the board's six LEDs and as a traffic-light drawing on a local
web page, together with the levels the FPGA uses, the watchdog state and the bytes it receives. `camera/sender.cpp`
connects to it exactly as it would to the board (`--port socket://localhost:7777`).

Honest scope: it is the same logic as the bitstream, not the physical board. It does not cover pins, LED
hardware, or the USB serial chip. To keep up in real time on an ordinary computer the simulated clock and baud
rate are 100 times slower (270 kHz, 1152 baud). The design divides everything by its clock, so every duration in
seconds is identical to the 27 MHz board (full speed was tried and is too slow here, so the option exists but
the default is the scaled clock).

`virtual_board/bin/test_e2e` drives it with the real `sender` (C++) in real time and checks, from what the simulated
FPGA itself reports: the bytes it received, the length of every green against the level in force when it
started, the 3 s watchdog fallback, the safety rules on every lamp change, and (video mode) that the right
levels arrive in each scene of a video with known traffic. Acceptance run (28 Nov 2026): both scenarios, three times in a row, 6 of 6 passed (each run: 42 to 46 bytes received at 2 per second, 4 to 5 greens checked with 0 skipped, a fallback green after the sender stopped, the simulation never fell behind real time). Two injected design bugs
(swapped NS/EW nibbles, wrong green step) were both caught.

**Build for the real chip (open-source flow, `build_oss.sh`):** Yosys, nextpnr-himbaechel and Apicula for
GW2AR-LV18QN88C8/I7 with `constraints/tang_nano_20k.cst`: 722 of 20,736 LUT4 (4 %), 158 flip-flops, 8 of 66 I/O,
maximum clock about 166 MHz against the 27 MHz needed, bitstream generated. This shows the pin file, device and
fit are consistent. It does not replace a test on the board.

**Pins** come from Sipeed's official examples (clock 4, LEDs 15-20 active-low, UART RX 70, all LVCMOS33); see `constraints/tang_nano_20k.cst`.

## 5. Camera side and its limits

- The measurement is **motion**, not a vehicle count. OpenCV's default settings made a stopped car fade into the background after about 4 s. The sender now uses a slow learning rate (0.0005) and background ratio 0.5, so a stopped car keeps counting for about 50 s at 30 fps (a test with a synthetic stopped car proves it, and a second test shows it fades in seconds with a fast rate). It still fades eventually, and a very long queue is under-counted; counting vehicles instead of motion is the real fix and is a larger change.
- A sudden change of the whole picture (lights on, auto-exposure) used to read as heavy traffic. When more than 60 % of the picture moves for 5 frames in a row, the sender now learns the background again (about 1 s) and keeps the previous levels meanwhile. Slow light changes are followed by the background model itself, slowly.
- The sender sends a byte only when it has processed a new camera frame, so a frozen camera or a hung program means silence and the board's watchdog takes over. A program that keeps sending a fixed byte from somewhere else would be trusted; that is not guarded against.
- The thresholds depend on camera position and lighting. `camera/tune_thresholds.cpp` chooses them from a recorded clip. On a generated test video with known traffic, the sender's default thresholds gave the right level for 65 % of the readings and thresholds chosen by the tool gave 100 %. This was a synthetic video with clean, high-contrast moving boxes, so the numbers on the real setup will be lower and must be measured there.
- The laptop camera must stay fixed during a demo, with steady light.
- **Jumpy levels mean jumpy green lengths.** The FPGA reads each road's level once, at the instant its green starts (this is what keeps a lit green from being cut short or stretched). If the camera levels flicker, the green length is effectively chosen by the level at that instant, anywhere from 4 to 10 s, as the jumpy-level test above shows. The design behaves correctly; steadying the levels is done on the camera side: `sender --hold SECONDS` lets a level rise at once but fall only after the lower reading has lasted that long, and the thresholds must suit the setup. Live runs so far used `--thresholds 0.0020 0.0173 0.0300 --hold 1.5`.
- With one camera split into two halves, a person or object that fills the picture makes both roads read busy at once.
- On Linux, closing the OpenCV preview window with `q` used to crash the sender with a segmentation fault inside OpenCV's window code. The sender now closes the camera and serial port and exits without calling OpenCV's window teardown, and the crash is gone on the author's machine. `--no-window` turns the preview off altogether.

## 5b. The camera side is C++ (29 Nov 2026)

The camera programs (`sender`, `tune_thresholds`, `make_synthetic_video`, tests) were ported from Python to C++ with OpenCV; the serial port is a small class (`camera/serial_port.cpp`: POSIX, and since 1 Dec 2026 also Win32/Winsock; a real port or `socket://host:port` for the virtual board), so no Python or pyserial is needed for the camera side. Checked against the Python version: on the same two videos the readings are identical (largest difference 0.000000 over 330 frames), the suggested thresholds are identical (0.0020 0.0173 0.0300), the same tests pass, and the replay and end-to-end tests pass with the C++ sender (the two recorded traces were re-recorded with it). Windows: code exists since 1 Dec 2026 (section 5d) but it has never run on Windows.

## 5c. Pedestrian button, emergency override, night mode (30 Nov 2026)

Protocol v2 (flags in the upper nibble). Verified in simulation with self-checking testbenches (`tb_traffic_modes`, `tb_watchdog`, `tb_traffic_top`), with injected bugs, and on the virtual board with the real sender (`test_e2e` modes scenario). The Nano 20K bitstream still builds and meets 27 MHz (722 LUT4 of 20736). Not verified: anything on the physical board; a real camera was never available here, so the keys `p`/`n`/`1`/`2` in the preview window were not exercised with a live camera (the same code path runs in the video scenario's preview-less mode and in the unit tests).


## 5d. Windows port and the preview window's X button (1 Dec 2026)

**Windows:** `camera/serial_port.cpp` has a Win32 version (COM ports through `CreateFile`/`SetCommState`, `socket://` through Winsock, ports listed from the registry), `camera/platform.hpp` hides the other differences (sleep, local time, process id, temp folder, sockets), the sender uses `signal` instead of `sigaction` there, CMake links `ws2_32`/`advapi32` and skips `capture_trace` (pty), and `build_windows.bat` plus `docs/WINDOWS.md` describe the build with Visual Studio Build Tools or MinGW and OpenCV. A new `windows_smoke_test` program checks the serial/socket code on a real Windows machine. **What was verified:** all camera sources compile without warnings with the MinGW Windows compiler and the smoke test links (`./check_windows_port.sh`, also run by `run_tests.sh` and the CI workflow); the Linux build and its tests are unchanged. **What was not:** running any of it. A Windows emulator (wine) crashed on start in my sandbox, so the COM port code, the Winsock code and the OpenCV window on Windows are untested. The virtual board is not ported (Verilator, fork, pty, file locks): use WSL2.

**X button:** after each frame the sender asks OpenCV whether the preview window is still visible and stops (like `q`) when it is not, printing "Preview window closed: stopping." Found by experiment: with OpenCV's Qt backend the window reads "not visible" for exactly one frame after the close (the next `imshow` would open a new window), so the check looks at a single reading right after `waitKey`, and skips the first 5 frames. `camera/test_preview_close.sh` tests it with a virtual screen, a window manager and `wmctrl -c` (the close request a click sends); with the check removed the test fails. Only the Linux Qt backend was tested; the GTK, Windows and macOS backends were not.

## 6. Open questions for the professor

1. Is an actual camera feed required, or is simulated vehicle detection acceptable in the demonstration? (The system works with a recorded video: `sender --video`.)
2. Is a physical FPGA board required for the final demonstration, or can simulation be part of the deliverable? (A complete demonstration already exists on the virtual board, section 4b.)
3. Are the six onboard LEDs enough, or are external traffic-light indicators required?
4. Is "busier road gets a longer green, with a safe fallback" enough as the adaptive rule, or is a counting approach (YOLO, SUMO) expected?

## 7. Results on the physical board (to fill in when the board is available)

Not run yet: the project was developed on the virtual board first, and the physical Tang Nano 20K is a later step. Follow `docs/BRINGUP.md`, then fill in:

| Check | Result | Date |
|---|---|---|
| Bitstream loads, LEDs show the fallback sequence (6 s greens) | | |
| LED order and polarity as expected | | |
| Keyboard sender: levels change the green lengths as in the table | | |
| Watchdog: stop the sender, greens return to 6 s about 3 s later | | |
| Camera in the loop, thresholds tuned: demo run 1 | | |
| Demo run 2 | | |
| Demo run 3 | | |
| Problems found and fixes | | |

## 8. Possible extensions

Vehicle counting (OpenCV contours or YOLO), a physical pedestrian button and Walk lamp (needs a confirmed pin), a checksum or sequence number in the
protocol, a status LED or UART reply showing "camera lost", more levels or a minimum/maximum green set from the PC.
