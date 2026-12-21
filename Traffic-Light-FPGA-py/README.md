# Tang Nano 20K traffic lights — Python version

## Run the dashboard

From this directory on Linux (or WSL), install Python 3.9+, Verilator 5, g++ and make. On Debian 12: `sudo apt install python3 verilator g++ make iverilog`.

```sh
python3 virtual_board/virtual_board.py
```

The first launch compiles the simulated chip. Open **http://localhost:8080**. No board, camera, Node.js or Python packages are needed for the web controls.

1. Select North–South level 3 and East–West level 0. Click **Start sending**. The page sends `0x0C` every half second.
2. The next NS green lasts 10 seconds and the next EW green lasts 4 seconds. A change of level never shortens an active green.
3. Try the pedestrian button, night flashing or an emergency vehicle. These buttons also start the sender. Emergency priority still respects yellow and all-red transitions.
4. Click **Stop sending**. After three seconds without a valid byte the watchdog returns both roads to level 1 (6-second greens) and clears the incoming mode flags.

## Optional keyboard, video or camera input

Stop the dashboard sender first so two sources do not compete. Leave the virtual board running and open another terminal here.

```sh
python3 -m pip install -r camera/requirements.txt
python3 camera/sender.py --fake --port socket://localhost:7777
```

Type `3 1`, `ped`, `night on`, `night off`, `em ns`, `em ew`, `em off` or `q`. `--fake --dry-run` needs only Python.

For the webcam, omit `--fake`. For a sample video, run `python3 camera/make_test_video.py` then `python3 camera/sender.py --video test.avi --port socket://localhost:7777`. In the video window use **p** for pedestrians, **n** for night, **1/2/0** for emergency NS/EW/off, **q** to quit. `--no-window` works without a display. Replace `--port ...` with `--dry-run` to print the bytes instead.

## Follow one byte through the code

- `camera/sender.py` measures movement on the left (NS) and right (EW). The default thresholds are 1%, 4%, 10%. Each threshold reached adds one level. Change them with `--thresholds 0.01 0.04 0.10`.
- Bits 3–2 hold NS, bits 1–0 hold EW. Add `0x10` for pedestrian, `0x20` for night, `0x80` for emergency NS or `0xC0` for emergency EW. Bit 6 without bit 7 is invalid.
- `virtual_board/virtual_board.py` serves the website and passes bytes from TCP port 7777 or `/send` to `harness.cpp`. This small Verilator bridge simulates the UART wire at a scaled clock. Durations in seconds stay the same.
- `src/uart_rx.sv` reads the byte. `watchdog.sv` checks it and detects silence. `traffic_fsm.sv` controls the lamps. `traffic_top.sv` wires them together.
- `virtual_board/board.py` translates the chip's output into `/state` and `/events?since=0`. `virtual_board/web/index.html` displays it. The Python server does not decide which road gets green.

## Test and build

`bash run_tests.sh` runs five Icarus testbenches plus optional Verilator lint and Yosys latch checks. `bash build_oss.sh` requires Yosys, nextpnr-himbaechel and Apicula. For Gowin, add all five files in `src/`, use `traffic_top_nano20k` as top and `constraints/tang_nano_20k.cst`. The six LEDs are active-low. WALK has no assigned physical pin; the pedestrian phase still holds both roads red. Use `python3 -m serial.tools.list_ports` to find a USB port, then `python3 camera/sender.py --port /dev/ttyUSB1` (replace with your port).

This is the simplified Python dashboard and sender, not a port of the C++ calibration utilities, automatic night detection or platform-specific tools.

GPL-3.0.
