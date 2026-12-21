# ROADMAP (historical)

> This document describes the earlier two-flag version. The dashboard, four levels, watchdog and special modes have since been restored. See [README.md](README.md) for current usage.

This project was cut down on 28 Nov 2026 to the smallest version that is still a camera-controlled traffic
light, so it can be read, understood and presented in a week. **Everything that was removed is listed here**,
with why it was removed, where the finished code is, and how to add it back.

**Where the removed code is:** the full version you sent me on 28 Nov 2026,
`4e2ba92d-Traffic-Light-FPGA-full.zip` (called "the full zip" below). Keep that file. Nothing in it was changed.

---

## 1. What the simple version does, and what it does not

| | Simple version (this folder) | Full version (the full zip) |
|---|---|---|
| Camera program | `camera/sender.py`, 174 lines (small functions, many comments) | `sender.py` 238 lines + 4 helper scripts |
| FPGA | 3 files, 316 lines (most of it comments and plain, step-by-step code) | 6 files (with watchdog and the Phase 0 light), about 465 lines |
| Busy information | 1 bit per road: busy or not | level 0 to 3 per road |
| Green time | 4 s, or 8 s if that road is busy | 4, 6, 8 or 10 s |
| Yellow / all-red | 2 s / 1 s | same |
| Camera stops | the light keeps the **last** value it got | falls back to 6 s / 6 s after 3 s |
| Byte on the wire | bit 1 = NS busy, bit 0 = EW busy | bits 3:2 = NS level, bits 1:0 = EW level, upper nibble 0 |
| Tests | 3 testbenches, lint, latch check | 6 testbenches, Python tests, replay of real sender sessions, real-time end-to-end test |
| Virtual board | 3 small files | 4 files, many more displays |

**Honest limits of the simple version (say these in the presentation, they are fine):**
- It measures **motion**, not a vehicle count. A car that stops stops counting after a few seconds.
- If the camera program stops, the light is not told. It keeps working safely (greens are never longer than 8 s,
  yellow and all-red never change, two greens at once is impossible) but it does not return to a default.
- Nothing has been run on the physical board yet (see item 1).
- The threshold (`BUSY_THRESHOLD` in `sender.py`) depends on your camera position and light. It is a guess until tuned.

---

## 2. Suggested order

| Order | Item | Why this order | Effort |
|---|---|---|---|
| 1 | Run it on the real board (item 1) | Biggest risk, and the pin file is already done | half a day, when the board arrives |
| 2 | Watchdog (item 3) | The safety feature a professor will ask about | 1 to 2 hours |
| 3 | Levels 0 to 3 (item 2) | Makes the green time follow the traffic smoothly | 1 to 2 hours |
| 4 | Tune thresholds on a real clip (item 5) | Needed for a good live demo | 1 hour |
| 5 | Tests and extras (items 6 to 9) | Quality | as wanted |
| 6 | Ideas never built (item 11) | Only if the course asks | days |

---

## 3. Removed features

For each one: **what** it is, **why** it was removed, **where** the code is in the full zip, **how** to add it back.

### 1. Run on the physical Tang Nano 20K  (was Phase 0 board part, Phase 4 to 6 on the board)

- **What:** program the board, check the LED order and polarity, find the USB serial port, run the camera program against the real board.
- **Status:** never done, there was no board. The pin file `constraints/tang_nano_20k.cst` is in this folder and is the same as before (pins from Sipeed's official examples: clock 4, LEDs 15 to 20 active-low, UART RX 70). The design builds for the chip with the open-source tools: 476 of 20,736 LUT4 (2 %), 87 flip-flops, about 212 MHz against the 27 MHz needed.
- **Where:** `docs/BRINGUP.md` in the full zip is the step-by-step checklist (it also has the "problem / likely cause" tables).
- **How, in short:**
  1. Gowin EDA: device **GW2AR-18C, GW2AR-LV18QN88C8/I7**, add the 3 files in `src/`, top module `traffic_top`, add `constraints/tang_nano_20k.cst`, synthesise, place and route, program over USB-C. Or `./build_oss.sh` and `openFPGALoader -b tangnano20k build/traffic_top_nano20k.fs`.
  2. With no software running, all greens last 4 s. LED order is `NS_R NS_Y NS_G | EW_R EW_Y EW_G` = LED0 to LED5.
  3. `python camera/sender.py --list-ports`, then `python camera/sender.py --port <port>`. The board's USB bridge shows two serial ports, the second is usually the FPGA one.
  4. If every lamp is inverted, remove the six `~` in the "Part 4" lines at the end of `src/traffic_top.sv` (`assign NS_R = ~ns_red_on;` becomes `assign NS_R = ns_red_on;`, and so on).

### 2. Busy level 0 to 3 instead of busy / not busy  (was Phase 2)

- **What:** each road sends a level 0 to 3 (2 bits) and the green is `4 s + 2 s x level` (4, 6, 8, 10 s). Level is read once, when the green starts.
- **Why removed:** a second bit per road and a 4-way choice add a lot to explain for little gain in a demo. One bit already shows "the camera changes the light".
- **Where:** `src/traffic_fsm.sv` (`green_reload`, the four `Green_Cycles_*` constants), `camera/sender.py` (`to_level`, 3 thresholds), `tb/tb_traffic_fsm.sv` (all 16 level pairs).
- **How:**
  - `traffic_fsm.sv`: change `NS_Is_Busy`, `EW_Is_Busy` to `[1:0] NS_Level`, `[1:0] EW_Level`; in `ticks_to_stay_in()` use `(4 + 2 * level) * Clock_Frequency` for the green states.
  - `traffic_top.sv`: keep `received_byte[3:2]` and `received_byte[1:0]` as the two levels.
  - `sender.py`: replace the `... > options.threshold` tests by `level = number of thresholds the fraction is above` (0 to 3), and `make_byte` by `ns_level * 4 + ew_level`.
  - Update `tb_traffic_fsm.sv` (expected green length) and `tb_traffic_top.sv` (bytes 0 to 15).

### 3. Watchdog (fallback when the camera stops)  (was Phase 3)

- **What:** if no valid byte arrives for 3 s the light uses level 1 for both roads (6 s / 6 s). At power-up it also starts in that fallback until the first byte. A byte whose upper 4 bits are not 0 is ignored and does not count as "alive".
- **Why removed:** a whole extra module (and its testbench) for a feature that only matters when something breaks.
- **Where:** `src/watchdog.sv`, `tb/tb_watchdog.sv` (checked tick by tick against an independent model), wiring in `src/traffic_top.sv` (parameter `Watchdog_Sec`, signal `camera_lost`).
- **How:** needs item 2 first (the fallback is "level 1"). Copy `watchdog.sv`, put it between `uart_rx` and `traffic_fsm` in `traffic_top.sv` as in the full zip. In the simple version, a cheaper variant is a counter in `traffic_top.sv` that resets on every `rx_valid` and, when it reaches 3 s, forces `ns_is_busy` and `ew_is_busy` to 0.

### 4. A more robust UART receiver  (was Phase 3)

- **What:** the full receiver also (a) checks the start bit again in the middle and ignores noise blips shorter than half a bit, (b) waits for the line to go high after a bad stop bit before listening again, (c) rounds the ticks per bit to the nearest integer.
- **Why removed:** the compact receiver (about 40 lines of logic) is much easier to read and is correct for a clean USB serial line. The simple testbench still checks 7 bytes, 3 % too fast and too slow senders, and a bad stop bit.
- **Where:** `src/uart_rx.sv` and `tb/tb_uart_rx.sv` (143 bytes, back-to-back bytes, line break, noise, several clock/baud pairs, 7 injected bugs).
- **How:** replace `src/uart_rx.sv` by the full one. Same ports, nothing else changes.

### 5. Better camera measurement and tuning  (was Phase 5 and 6)

- **What:**
  - three thresholds (levels) per road,
  - smoothing of the reading over time (`ALPHA = 0.3`), and a **level hold** (`--hold 1.5`: a level rises at once, falls only after 1.5 s lower) to stop flicker,
  - a warm-up flag (`ZoneMeter.warming_up`), and `--camera N`, `--list-ports`, `--thresholds T1 T2 T3`, a friendly "could not open port / connection refused" message,
  - **keyboard mode** `--fake`: type `3 1` and Enter to send NS 3, EW 1 without a camera,
  - `tune_thresholds.py`: picks the thresholds from a recorded clip of the real setup (`--idle A B --busy A B`).
- **Why removed:** the simple sender averages over half a second and uses one threshold; that is enough to show the idea.
- **Where:** `camera/sender.py` (`ZoneMeter`, `LevelHold`, `Output`), `camera/tune_thresholds.py`.
- **How:** needs item 2 for the levels. For a quick improvement in the simple version, just change `BUSY_THRESHOLD` after looking at `python camera/sender.py --dry-run` while you move something in each half. The virtual board page has buttons that replace keyboard mode.

### 6. Test video with a known answer  (was Phase 5)

- **What:** `make_synthetic_video.py` makes a 24 s video with a known number of "cars" in each zone and a `truth.csv`, used to check the camera code and to tune thresholds automatically.
- **Why removed:** the simple `camera/make_test_video.py` (a moving box on the left, then the right, then nothing) is enough for the demo.
- **Where:** `camera/make_synthetic_video.py`, `camera/capture_trace.py` (records what `sender.py` sends to a pretend serial port, no board needed).

### 7. The larger test suite  (was Phases 1 to 7)

- **What:** `tb_watchdog`, `tb_sender_replay` + `tb/traces/` (bytes recorded from the real `sender.py` and replayed into the simulated chip with real timing), `camera/test_sender.py` (14 Python tests), `virtual_board/test_e2e.py` (the real sender drives the virtual board in real time and checks every green length, the byte sequence, the fallback, safety on every lamp change), the **mutation testing** habit (break the design on purpose, the tests must fail), and `run_tests.sh --full`.
- **Why removed:** it is a lot of code to read. The simple version keeps three testbenches (light, receiver, whole chip) and the lint / latch checks. I also ran the simple system end to end once by hand (real sender, test video, virtual board, greens measured: 8 s for the busy road, 4 s otherwise).
- **How:** copy the files you want from the full zip and adapt the expected values (green lengths, byte format).

### 8. The richer virtual board  (was Phase 7 extras)

- **What:** the page also showed the levels the FPGA was using, the watchdog state, a log of every byte, the current phase with a countdown, the board's six LEDs with pin numbers, a lag warning, sliders; `--hz` / `--baud` options, a `/dev/pts/N` serial port on Linux/macOS, an events API used by `test_e2e.py`.
- **Why removed:** the simple page shows the two lights, the bytes received and 4 buttons.
- **Where:** `virtual_board/virtual_board.py`, `virtual_board/harness.cpp`, `virtual_board/web/index.html` in the full zip.

### 9. Small design options

- `Lamps_Active_Low` parameter (the simple top always inverts, because the Nano 20K LEDs are active-low).
- Parameters for the base green, the step, yellow and all-red times (the simple FSM has the numbers 4, 8, 2, 1 as four named constants at the top, `Normal_Green_Seconds` and so on; easy to change).
- FSM recovery from unused state codes (the simple FSM uses a 3-bit state with 6 used codes; the final `else` in `state_after()` returns to the start, and in the unused codes the lamps stay all red, so a glitch cannot show two greens).
- 3-bit counter width computed with `$clog2` (the simple version uses plain 32-bit counters for readability).

### 10. Documents

All in the full zip: `docs/PLAN.md` (phases and status), `docs/REPORT.md` (short technical report with safety table, verification results and the 4 open questions), `docs/BRINGUP.md` (board day checklist), `traffic_light_fpga_project_checkpoint.md` (the 21 Nov notes), `README.md` (full), `docs/img/` (screenshots of the full virtual board).

### 11. Phase 0 and old files

- `src/traffic_light.sv`, `tb/tb_traffic_light.sv` (the first 3-LED red / yellow / green sequencer), `constraints/traffic_light.cst` (Tang Primer 20K pins), `assets/` (photos, schematic and video of that build, [video](https://youtu.be/ONJCw0yPPp8?si=ygO_kFMLyOfD9sJu)). Only the history, not needed for the system.

### 12. Ideas that were never built

From the report's "possible extensions", in a sensible order:
1. **Count vehicles** instead of measuring motion (OpenCV contours, or a YOLO model) so a stopped car still counts.
2. **Camera-lost indicator**: use a spare pin or a UART reply to show the fallback state.
3. **Checksum or sequence number** in the byte (needs more than one byte).
4. **Pedestrian button** that asks for an all-red phase.
5. **More levels, or a minimum / maximum green set from the PC.**
6. **SUMO** (traffic simulator) as the source of traffic instead of a camera.
7. **External lamps** (three LEDs per road on a breadboard) instead of the six onboard LEDs.

---

## 4. Questions for the professor (still open)

1. Is a real camera feed required, or is a recorded video acceptable? (`sender.py --video` works.)
2. Is a physical board required for the final demonstration, or can the virtual board count? (The virtual board runs the real design.)
3. Are the six onboard LEDs enough, or are external lights required?
4. Is "busy road gets a longer green" enough as the adaptive rule, or is vehicle counting expected?

---

## 5. What was checked on 28 Nov 2026 (full version, before simplifying)

Everything below was run again on the full zip as received:

| Phase | Done when | Result |
|---|---|---|
| 0 | 3-LED design works | Simulation, lint, injected bug caught: **pass**. **Board part not checked: there is no board** |
| 1 | FSM sequence correct, never two greens | `tb_traffic_fsm`: **pass** |
| 2 | Levels change the green | `tb_traffic_fsm` (17 scenarios): **pass** |
| 3 | UART + watchdog | `tb_uart_rx`, `tb_watchdog`, `tb_traffic_top`: **pass**; lint clean, no latches |
| 4 | Keyboard changes green times | virtual-board end-to-end, keyboard scenario: **pass** (3 of 3 runs) |
| 5 | Camera zones raise levels | `camera/test_sender.py` 14 tests and the video scenario: **pass** |
| 6 | Camera to board, three times in a row | virtual board: **pass** 3 of 3 runs, each run 42 to 46 bytes, 4 to 5 greens checked, fallback seen. **Physical board not checked** |
| 7 | README and report | present; report section 7 (results on the board) still empty |

Also: the open-source build for the real chip works (bitstream generated, fits, 27 MHz met).
The simple version was checked the same way: 3 testbenches pass, each broken on purpose and caught; lint clean;
no latches; builds for the chip; end to end on the virtual board with the real `sender.py`.
