# Step-by-step guide (Python version, virtual board) — Arch Linux and Windows

Follow the steps in order. After every step there is **"You should see"**: if you see that, the step worked and you can go on.
All commands are typed in a terminal, inside the project folder, unless a step says otherwise.

**How the pieces fit** (this is also the answer to "does it work with a real laptop camera?" — yes):

```
laptop camera --> camera/sender.py (Python, OpenCV) --> 1 byte, twice a second --> virtual board --> the web page
                  decides "how busy is the left half / the right half?"            (the real FPGA design, simulated)
```

The virtual board never looks at the camera. It only receives bytes. `sender.py` reads the camera (or a video file, or your keyboard) and sends the bytes.
So the same virtual board works with the page's own buttons, a test video, typed numbers, and a real laptop camera.
Steps 1 to 6 need no camera. **Step 7 is the real camera (Hot Wheels).**

Time needed: about 15 minutes (most of it is the one-time installation).

**Which part do I read?**

| You have | Read |
|---|---|
| an **Arch Linux** laptop (runs the virtual board, the camera program, everything) | **Part A**, steps 1 to 8 |
| a **Windows** PC that is connected to the projector | **Part B** (after Part A has worked on the Arch laptop) |

The virtual board needs Verilator, which does not run on Windows itself. That is why Part A comes first, and why Part B has two ways to
use a Windows PC.

---

# Part A: Arch Linux

## Step 1. Open a terminal in the project folder

Unzip `Traffic-light.zip`, then:

```bash
cd Traffic-Light-FPGA-py
ls
```

**You should see** `README.md  GUIDE.md  ROADMAP.md  protocol.py  camera  virtual_board  src  tb  tests  run_tests.sh ...`.

## Step 2. Install the tools (once)

You need: Python 3 with OpenCV and pyserial, Verilator 5 or newer, a C++ compiler with `make`, and iverilog (for the tests).

```bash
sudo pacman -S --needed base-devel verilator iverilog python python-opencv python-pyserial
```

**Alternative for the Python part:** a virtual environment instead of the system Python packages (install only `base-devel verilator iverilog python` with pacman):

```bash
python3 -m venv .venv
source .venv/bin/activate
pip install -r camera/requirements.txt
```

(Run `source .venv/bin/activate` again in every new terminal.)

Check everything:

```bash
verilator --version     # must say Verilator 5.something (5 or newer)
iverilog -V | head -1
python3 -c "import cv2, serial; print('python packages ok, OpenCV', cv2.__version__)"
```

(With Icarus 13 the `iverilog` line may be followed by `Unable to get version from ...`. That is harmless: `head` cut the rest of the output off.)

**You should see** a Verilator version of 5 or more, an Icarus Verilog line, and `python packages ok, OpenCV ...`.

## Step 3. Run the self-tests (about 1 minute)

```bash
./run_tests.sh
```

**You should see** these lines (the numbers after the text can differ a little):

```
== simulation (SystemVerilog testbenches) ==
PASS: traffic_fsm correct in all 17 scenarios ...
PASS: traffic modes correct: ...
PASS: watchdog correct on all ... ticks ...
PASS: uart_rx received all 143 bytes correctly ...
PASS: traffic_top correct end to end: ...
== lint (verilator) ==
PASS: lint
== latch check (yosys) ==
PASS: no latches
== Python tests (protocol, sender, dashboard model) ==
PASS: Ran 43 tests in ...s
ALL OK
```

(The yosys lines only appear if yosys is installed; that is fine either way.) If a line says `FAIL`, see "If something goes wrong" at the bottom.

## Step 4. Start the virtual board

```bash
python3 virtual_board/virtual_board.py
```

**The first start compiles the simulated chip and takes about a minute.** You should see:

```
Building the simulation (only the first time, about a minute) ...
Virtual board is running.  Web page: http://localhost:8080   Serial port: socket://localhost:7777   (Ctrl+C to stop)
```

Now open **http://localhost:8080** in your browser. Nobody is sending data yet, so the badge says **"no data: fallback, level 1 (6 s greens)"**:
the light runs on plain fixed timing all by itself. That is the watchdog, a safety feature working.

![start](docs/img/guide_1_start.png)

**You should see:** "virtual board running" at the top right, and the lights cycle: all red 1 s, NS green 6 s, NS yellow 2 s, all red 1 s, EW green 6 s, ...

**Leave this terminal open.** Open a second terminal (in the same project folder) for the next steps.

## Step 5. Check it with the page's own buttons (no camera, no video)

On the page, in the box **"Send levels (instead of the camera)"**:

1. Click **3** in the **North – South** row, and **0** in the **East – West** row.
2. Click **Start sending**. The page now sends one byte every half second, like the camera program would.

![buttons](docs/img/guide_2_buttons_ns_busy.png)

**You should see**, within a few seconds:

- the badge turns green: **"data OK"**;
- "NS level the light uses: 3", "EW level the light uses: 0";
- "Last byte received: **0x0C = 0000 1100**" (NS 3, EW 0);
- **NS gets a long green: 10 seconds** (4 s + 2 s × 3), and EW only **4 seconds** when its turn comes.

Now click **Stop sending** and wait 3 seconds. The badge turns red again: the watchdog noticed that the data stopped and went back to the safe fixed timing.

![fallback](docs/img/guide_3_fallback.png)

That is the whole idea of the project: **a busier road gets a longer green, and if the data stops the light stays safe.**
Try the other numbers (0 to 3 on each road), and the **Pedestrian button**, **Night mode** and **Emergency vehicle** buttons (they also start sending).
Click **Stop sending** when you are done.

## Step 6. Check it with a test video (this runs the real camera program)

**First make sure the page is not sending** (the button says "Start sending"): two senders at the same time would fight each other.
Then, in the **second terminal**:

```bash
python3 camera/make_test_video.py
python3 camera/sender.py --video test.avi --port socket://localhost:7777
```

**You should see**, after `wrote test.avi`, a window titled *"Motion: NS (left half) | EW (right half)"*. It is **black where nothing moves and white where something moves**:

![camera window](docs/img/guide_4_camera_window.png)

The video is 25 seconds long. The first second is only used to learn the empty background.

| Seconds | In the video | What the page should show |
|---|---|---|
| 0 – 10 | a box moves in the **left** half | "Last byte received" `0x04` or `0x08` (NS level 1 or 2, it varies a little); EW level stays 0 |
| 10 – 20 | a box moves in the **right** half | `0x01` or `0x02` (EW level 1 or 2) |
| 20 – 25 | nothing moves | `0x00` |

Here the page while the box moves on the left (NS level 2, so the byte is `0x08`; at another moment it can be `0x04`):

![page driven by the video](docs/img/guide_5_page_camera.png)

When the video ends the program ends by itself, and 3 seconds later the page goes back to the red fallback badge. That is correct.

**If this step works, everything works except your own camera.** To stop earlier press **q** in the window or **Ctrl+C** in the terminal.

Without any window or video you can also type the levels: `python3 camera/sender.py --fake --port socket://localhost:7777`, then `3 1`, `ped`, `night on`, `night off`,
`em ns`, `em ew`, `em off` or `q`.

## Step 7. Use the real laptop camera (and Hot Wheels)

### 7.1 Set up the scene (this matters more than any setting)

The program measures **movement** in two halves of the camera picture: **left half = North–South road, right half = East–West road.**

- Build **two straight tracks side by side**: one in the left half of the picture, one in the right half, with a gap in between.
- The camera must **look down at the table** and must **not move**. A laptop camera looks forward, so tilt the screen back and put the tracks on the table in front
  of it, or tape the laptop to a stand. A phone used as a webcam (DroidCam, Camo, ...) or an external USB camera is easier to place above the tracks;
  see 7.2 for choosing the camera number.
- Use a **plain background** that contrasts with the cars (a sheet of white or dark paper under the tracks) and **steady light** (a lamp, no flicker, no clouds
  moving over a window). Moving shadows count as movement, so soft light is better.
- **Keep your hands out of the picture** while testing. A hand is movement too, and it counts as traffic. Release the cars from outside the picture, or use a ramp at the edge.
- The cars must **move**. A car that stops fades into the background after a while (roughly 15 to 20 seconds) and stops counting. Rolling cars repeatedly down a ramp works best.
- **Keep the picture empty for the first 2 seconds** after starting the program: it learns the empty scene from the first 30 pictures.

### 7.2 Which camera?

The program uses camera number **0** (the laptop camera). If you use a phone or a USB camera and the wrong picture shows up, open `camera/sender.py`,
find the line

```python
    video = cv2.VideoCapture(options.video or 0)             # 0 = the first camera. To use another camera, change the 0.
```

and change the final `0` to `1` (or `2`, ...). Save the file and start the program again.

### 7.3 Look at the camera without the virtual board

```bash
python3 camera/sender.py --dry-run
```

**You should see** the black-and-white window and, in the terminal, a line every half second:

```
NS 0  EW 0  byte 0x00
```

Roll a Hot Wheels car on the **left** track: the white shape in the window follows it and the terminal should show `NS 1  EW 0  byte 0x04` (or a higher level).
Roll one on the **right** track: `EW` rises (`byte 0x01` or more). Stop with **q**.

### 7.4 Adjust how sensitive it is

A half of the picture reaches **level 1** when more than **1 %** of it is moving, **level 2** at **4 %** and **level 3** at **10 %**. Toy cars are small, so these may be too high.
Roll the cars and watch the levels printed in 7.3:

| What you see in 7.3 | What to do |
|---|---|
| rolling cars never raise the level (always `NS 0  EW 0`) | make it **more sensitive**: for example `--thresholds 0.003 0.01 0.03` (start low, then raise until it looks right) |
| the levels are high even with no cars | make it **less sensitive**: for example `--thresholds 0.02 0.08 0.20`; and check for flicker, shadows, your hands, a moving camera |
| you only want to change the lowest step | `--threshold 0.003` changes only the first one |

Example: `python3 camera/sender.py --dry-run --thresholds 0.003 0.01 0.03`. When the levels follow your cars correctly, use the same `--thresholds` in the next step.
(This version has no automatic calibration. The C++ project has `--calibrate`.)

### 7.5 Run the real thing

Make sure the virtual board from step 4 is still running and the page is **not** sending, then in the second terminal:

```bash
python3 camera/sender.py --port socket://localhost:7777
```

(add `--thresholds ...` with the values you found in 7.4.)

**You should see:** the black-and-white window, the page badge "data OK", and the light following your cars: cars on the left track give NS a longer green, cars on the right
track give EW a longer green, no cars at all gives short greens (4 s).

To show it to an audience, open the page full-screen (F11) and put the camera window beside it.

### 7.6 Keys in the camera window

| Key | What it does |
|---|---|
| `q` | quit |
| `p` | pedestrian button: one press = one walk phase. After the next yellow both roads stay red for 6 s and the WALK lamp lights |
| `n` | night mode on/off (NS flashes yellow, EW flashes red) |
| `1` / `2` | emergency vehicle on NS / EW (that road gets green after the other road went through yellow and red) |
| `0` | emergency vehicle off |

## Step 8. Stop everything

- In the camera window press **q** (or **Ctrl+C** in its terminal).
- In the first terminal press **Ctrl+C** to stop the virtual board.

---

# Part B: Windows

The projector is connected to a Windows PC, so here is how to use it. **Pick one way.** Way 1 is simple and much safer.

| | Way 1: Windows PC only shows the page | Way 2: board in WSL2, camera program on Windows |
|---|---|---|
| Where the board, the sender and the camera are | on the Arch laptop (Part A) | the board in WSL2 on the Windows PC, the sender on Windows |
| What the Windows PC does | opens the web page in a browser, full screen | everything |
| Installation on the Windows PC | none (just a browser) | WSL2 and Python |
| Tested | the network feature (`--listen-all`) is tested on Linux | **never run on Windows** |

## Way 1 (recommended): the Arch laptop does the work, the Windows PC shows the page

1. **Connect both computers to the same network.** If the venue's Wi-Fi does not let devices talk to each other, make a hotspot with your phone and join both computers to it.

2. **On the Arch laptop**, find its address:

   ```bash
   ip -brief address
   ```

   **You should see** a line for your Wi-Fi (named like `wlan0` or `wlp3s0`) with an address like `192.168.1.23/24`. Write down `192.168.1.23` (yours will differ).

3. **Start the virtual board with one extra option** (instead of step 4 of Part A):

   ```bash
   python3 virtual_board/virtual_board.py --listen-all
   ```

   **You should see** an extra line: `Other computers on your network can open the page too: ...`.

4. **On the Windows PC** open a browser (Edge or Chrome) and go to:

   ```
   http://192.168.1.23:8080
   ```

   (use the address from step 2). **You should see** the same page as in step 4 of Part A. Press **F11** for full screen and send it to the projector.
   The buttons on that page work too.

5. **On the Arch laptop** run the camera program exactly as in Part A (step 6 with the test video, or step 7 with the real camera). The Windows page follows it live.

**If the Windows page does not load:**

- Check on the Arch laptop that it works there: `curl -s localhost:8080/state` must print some text.
- The Arch firewall may block port 8080. If you use `ufw`: `sudo ufw allow 8080/tcp`. If you use `firewalld`: `sudo firewall-cmd --add-port=8080/tcp` .
- Both computers must be on the same network (step 1). Phone hotspots usually work; some hotel and school networks do not allow it.
- Without `--listen-all` only the Arch laptop itself can open the page. That is the default on purpose.

## Way 2: the board in WSL2, the camera program on Windows (never run on Windows, rehearse it first)

The virtual board runs inside **WSL2** (a small Linux inside Windows). WSL2 cannot use the laptop camera, so the **camera program runs on Windows** and sends its bytes to the board in WSL2.
The Python camera program needs no compiling on Windows, which makes this the easier of the two versions to use on Windows.

**B2.1 Install WSL2 with the board** (once). In PowerShell as administrator:

```powershell
wsl --install -d Ubuntu-24.04
```

Restart Windows if it asks, open "Ubuntu 24.04" from the Start menu and create a user name and password. Then, inside the Ubuntu window:

```bash
sudo apt update
sudo apt install -y g++ make verilator iverilog python3
verilator --version        # must say Verilator 5 or newer
```

**B2.2 Copy the project into WSL2 and start the board** (building inside the Windows folders is very slow). Unzip `Traffic-light.zip` somewhere in Windows,
for example in `C:\Users\you\Downloads`, then inside Ubuntu:

```bash
cp -r /mnt/c/Users/you/Downloads/Traffic-light/Traffic-Light-FPGA-py ~/
cd ~/Traffic-Light-FPGA-py
python3 virtual_board/virtual_board.py
```

(Change `you` and the folder to your own. The first start compiles for about a minute.)
**You should see** the same text as in step 4 of Part A. Now open `http://localhost:8080` in the **Windows** browser: the page appears. Leave the Ubuntu window open.

**B2.3 Install the camera program's tools on Windows** (once):

1. Install **Python 3** from python.org. On the first installer screen tick **"Add python.exe to PATH"**.
2. Open **PowerShell** (or Command Prompt) and run:

   ```bat
   pip install opencv-python pyserial
   ```

**B2.4 Run the camera program on Windows** (the virtual board from B2.2 must be running). In PowerShell, in the **Windows** copy of the project folder
(`cd C:\Users\you\Downloads\Traffic-light\Traffic-Light-FPGA-py`):

```bat
python camera\make_test_video.py
python camera\sender.py --video test.avi --port socket://localhost:7777
```

**You should see** the black-and-white window and the page following the video (as in step 6 of Part A). Then the real camera:

```bat
python camera\sender.py --port socket://localhost:7777
```

For the Hot Wheels set-up and the `--thresholds` advice use step 7 of Part A. If the wrong camera shows up, change the `0` in `cv2.VideoCapture(options.video or 0)` in `camera\sender.py` to `1` (step 7.2).

If the sender says `Could not open socket://localhost:7777 ... Is the virtual board running?`, the board in WSL2 is not running (B2.2), or WSL2 does not forward `localhost` on your PC. In that case use Way 1.

**Before the presentation, rehearse Way 1 or Way 2 once on the exact Windows PC you will present from.**

---

## If something goes wrong (Part A)

| What you see | What to do |
|---|---|
| `verilator: command not found`, or the version is below 5 | repeat step 2 (Arch has Verilator 5); Verilator **5 or newer** is required |
| `ModuleNotFoundError: No module named 'cv2'` (or `serial`) | repeat step 2 for the Python packages, or activate the virtual environment (`source .venv/bin/activate`) |
| the board prints a compiler error while building | the last lines show the reason; most often `g++` / `make` / Verilator 5 is missing |
| `Could not open the ports ... Address already in use` when starting the board | an old virtual board is still running. Stop it (Ctrl+C in its terminal), or start another with `--web-port 8081 --serial-port 7778` and use `--port socket://localhost:7778` in the sender |
| the sender says `Could not open socket://localhost:7777 ... Is the virtual board running?` | the virtual board is not running yet. Start it first (step 4), then start the sender again |
| `Could not open the camera or the video file.` | another program uses the camera (close video calls), or the camera number is wrong (7.2); for a video check the file name |
| the window is black and never shows white | the scene was not empty at the start, the camera moved, or the thresholds are too high (7.4) |
| the levels are always high | too much of the picture changes: steady light, a fixed camera, nothing but the cars moving, higher `--thresholds` |
| the page and the camera program seem to fight (levels jump between two values) | the page is still sending: click **Stop sending** (step 5) |
| the page says the simulation is lagging | the computer cannot keep up in real time; close other programs. The times in seconds are still correct, the page only warns |
| a `FAIL:` line in the tests | send me the whole output of `./run_tests.sh` |

More details: [`README.md`](README.md) (how it works, where to change what) and [`ROADMAP.md`](ROADMAP.md) (ideas and limits).
More about presenting from Windows: Part B above, and `Traffic-Light-FPGA-cpp/docs/WINDOWS.md` in the sister project.
