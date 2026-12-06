# Board bring-up checklist (Tang Nano 20K)

Do the steps in order and stop at the first one that fails. Each step says what you should see and what
a failure usually means. Nothing here has been run on the board yet: if reality differs from this page,
fix the page.

Needed: the Tang Nano 20K, a USB-C cable that carries **data** (some are charge-only), the project folder,
The camera programs built once with `./build_cpp.sh` (needs g++, cmake and OpenCV; see the README). The programs are then in `camera/bin/`.

---

## 0. Rehearse on the virtual board first (optional, recommended)

`virtual_board/bin/virtual_board`, then `camera/bin/sender --fake --port socket://localhost:7777`. Steps 2 to 6
below behave the same way on the virtual board and on the real one (same design, same byte format), so you can
practise the keyboard test, the watchdog test and the camera test, and tune the thresholds, before the board arrives.
The only things it cannot show are physical: pins, LED order on the board, polarity, the USB serial port.

## 1. Program the board

Pick one:

- **Gowin EDA:** project for **GW2AR-18C, GW2AR-LV18QN88C8/I7**; add `src/traffic_top.sv`, `uart_rx.sv`, `watchdog.sv`, `traffic_fsm.sv` (not `traffic_light.sv`); top module `traffic_top`; constraints `constraints/tang_nano_20k.cst`; run synthesis, place and route; program over USB-C (SRAM program is fine for testing, embedded flash if it must survive power-off).
- **Prebuilt bitstream** (from `./build_oss.sh`, built with the open-source flow, not yet tried on hardware): `openFPGALoader -b tangnano20k build/traffic_top_nano20k.fs`, or load the `.fs` file in Gowin Programmer. `openFPGALoader` writes SRAM (lost at power-off); add `-f` for flash.

| Problem | Likely cause |
|---|---|
| Programmer sees no device | Charge-only cable, or no driver (Windows: use the one that comes with Gowin Programmer; Linux: udev rule or `sudo`) |
| Gowin complains about pins or device | Wrong device selected (the README's old `GW2A-LV18PG256` is the Primer 20K). Use GW2AR-18C / `GW2AR-LV18QN88C8/I7` |
| Gowin reports a missing constraint for a port | Constraint file not added to the project, or an old `.cst` added as well |

## 2. Watch the lights with no software running

Power the board and do **not** start the sender. You should see, repeating:

| Time | LEDs lit |
|---|---|
| 0 - 1 s (only at power-up) | LED0 and LED3 (both roads red) |
| next 6 s | LED2 (NS green) + LED3 (EW red) |
| next 2 s | LED1 (NS yellow) + LED3 |
| next 1 s | LED0 + LED3 (all red) |
| next 6 s | LED0 (NS red) + LED5 (EW green) |
| next 2 s | LED0 + LED4 (EW yellow) |
| next 1 s | LED0 + LED3, then back to the NS green |

Order on the board: `LED0 LED1 LED2 | LED3 LED4 LED5` = `NS_R NS_Y NS_G | EW_R EW_Y EW_G`. Every green lasts 6 s because
no bytes have arrived, so the watchdog is on fallback (level 1 for both roads).

| Problem | Likely cause |
|---|---|
| Nothing lights | Not programmed, or programmed to SRAM and power was cycled |
| Sequence is right but inverted (everything lit except the active lamp) | Polarity: set `Lamps_Active_Low` to `0` in `traffic_top`. Sipeed's own example drives these LEDs active-low, so this would be surprising |
| Wrong order or wrong LED for a lamp | Edit the pin numbers in `constraints/tang_nano_20k.cst` |
| Timing looks wrong (greens clearly not 6 s) | Clock: `Clock_Frequency` is 27 MHz by default. Time a green with a stopwatch: 6 s |

## 3. Find the serial port

```bash
camera/bin/sender --list-ports
```

The board's USB bridge normally shows **two** serial ports (one is the debugger, one is the FPGA UART).
The second one is usually the FPGA UART, but try both. On Linux you may need to be in the `dialout` group
(`sudo usermod -aG dialout $USER`, then log in again). On Windows the port is a `COM` port (`sender.exe --list-ports`, or Device Manager) and the camera programs are built with `build_windows.bat`: see `docs/WINDOWS.md` (that version was compiled for Windows but never run on it, so run `windows_smoke_test.exe` first).

## 4. Keyboard test (Phase 4)

```bash
camera/bin/sender --fake --port <port>
```

Type `3 0` and Enter. Within about one cycle you should see, with a stopwatch:

| You type (NS EW) | NS green | EW green |
|---|---|---|
| `0 0` | 4 s | 4 s |
| `3 0` | 10 s | 4 s |
| `0 3` | 4 s | 10 s |
| `3 3` | 10 s | 10 s |
| `1 2` | 6 s | 8 s |

A green that is already lit is never cut short or stretched: a new level takes effect at the next green.
Then press Ctrl+C in the sender. About 3 s later, the next green should be 6 s again for both roads
(watchdog fallback).

| Problem | Likely cause |
|---|---|
| "could not open port" / permission denied | Wrong port, port already open in another program, or missing `dialout` group |
| Greens always 6 s whatever you type | The byte is not arriving. Try the other serial port. Check pin 70 in the `.cst`. Check `--baud 115200` |
| Greens change but NS and EW look swapped | Check lamp pins (step 2) and that you type `ns ew` in that order |
| Works for a few seconds, then back to 6 s | Sender stopped (it must keep running; it re-sends every 0.5 s) |

### Special modes (optional, after the keyboard test works)

In the same `sender --fake` session: `night on` (after the running green and the all-red, NS flashes yellow and EW flashes red, once a second), `night off` (all-red, then normal), `em ns` / `em ew` (that road gets green within about 3 s and keeps it, at most 30 s; `em off` releases it), `ped` (after the next yellow, both roads stay red for 6 s: on the six LEDs this looks like a long all-red, because the Walk output has no pin). Stop the sender while `night on` or `em ns` is active: about 3 s later the light must return to the normal sequence by itself.

## 5. Camera test (Phase 5)

1. `camera/bin/sender --dry-run` : move a hand or a toy car in the left half, then the right half. The printed levels should rise and fall for the matching side only.
2. Keep the camera and lighting fixed. Start with the table empty for the first second or two (the background model learns it).
3. If levels are too jumpy or never reach 3: the quickest fix is `camera/bin/sender --calibrate` (empty scene, then busy traffic; it prints the `--thresholds` to use). Or record a clip with `--record clip.avi` and run `camera/bin/tune_thresholds clip.avi --idle A B --busy A B`, then use the thresholds it prints.

## 6. Full demo (Phase 6)

`camera/bin/sender --port <port> --thresholds T1 T2 T3`

Move toy cars in one zone: that road's green should grow to about 10 s while the other road gets 4 s. Stop
moving: levels fall back to 0. Close the sender: the light carries on with 6 s / 6 s. The phase is done when
this works **three times in a row**. Write the three results in `docs/REPORT.md`, section "Results on the board".

## Quick reference

| Level | Green time |
|---|---|
| 0 | 4 s |
| 1 | 6 s |
| 2 | 8 s |
| 3 | 10 s |

Yellow 2 s, all-red 1 s, watchdog 3 s, byte sent every 0.5 s, 115200 baud 8N1.
