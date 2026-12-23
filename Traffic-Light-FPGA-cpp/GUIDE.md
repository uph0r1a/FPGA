# Step-by-step guide (C++ version, virtual board) — Arch Linux and Windows

Follow the steps in order. After every step there is **"You should see"**: if you see that, the step worked and you can go on.
All commands are typed in a terminal, inside the project folder, unless a step says otherwise.

**How the pieces fit** (this is also the answer to "does it work with a real laptop camera?" — yes):

```
laptop camera --> camera/bin/sender (C++, OpenCV) --> 1 byte, twice a second --> virtual board --> the web page
                  decides "how busy is the left half / the right half"          (the real FPGA design, simulated)
```

The virtual board never looks at the camera. It only receives bytes. The **sender** reads the camera (or a video file, or your keyboard) and
sends the bytes. So the same virtual board works with a test video, with typed numbers, with the page's buttons, and with a real laptop camera.
Steps 1 to 7 need no camera. **Step 8 is the real camera (Hot Wheels).**

Time needed: about 20 minutes (most of it is the one-time installation).

**Which part do I read?**

| You have | Read |
|---|---|
| an **Arch Linux** laptop (runs the virtual board, the camera program, everything) | **Part A**, steps 1 to 9 |
| a **Windows** PC that is connected to the projector | **Part B** (after Part A has worked on the Arch laptop) |

The virtual board needs Verilator, which does not run on Windows itself. That is why Part A comes first, and why Part B has two ways to
use a Windows PC.

---

# Part A: Arch Linux

## Step 1. Open a terminal in the project folder

Unzip `Traffic-light.zip`, then:

```bash
cd Traffic-Light-FPGA-cpp
ls
```

**You should see** files such as `README.md  GUIDE.md  build_cpp.sh  run_tests.sh  src  tb  camera  virtual_board`.

## Step 2. Install the tools (once)

```bash
sudo pacman -S --needed base-devel cmake opencv verilator iverilog
```

Check the versions:

```bash
verilator --version     # must say Verilator 5.something (5 or newer)
iverilog -V | head -1
g++ --version | head -1
cmake --version | head -1
```

(With Icarus 13 the `iverilog` line may be followed by `Unable to get version from ...`. That is harmless: `head` cut the rest of the output off.)

**You should see** four version lines, and Verilator must be **5 or newer**.

## Step 3. Build the C++ programs

```bash
./build_cpp.sh
```

**You should see**, after a short compile:

```
OK: programs are in camera/bin/ and virtual_board/bin/
```

Check:

```bash
ls camera/bin virtual_board/bin
```

**You should see** `sender`, `test_sender`, `tune_thresholds`, `make_synthetic_video`, `capture_trace` in `camera/bin`, and `virtual_board` and `test_e2e` in `virtual_board/bin`.

## Step 4. Run the self-tests (about 1 minute)

```bash
./run_tests.sh
```

**You should see** a list of lines starting with `PASS:` (testbenches for the light, serial receiver, watchdog, whole chip, special modes, and
`camera/test_sender (Ran 40 tests ...)`), then `PASS: lint ...`, and the last line:

```
ALL OK
```

If any line says `FAIL`, stop and see "If something goes wrong" at the bottom.

## Step 5. Start the virtual board

```bash
virtual_board/bin/virtual_board --open
```

`--open` opens the web page for you. If no browser opens, open `http://localhost:8080` yourself.

**The first start compiles the simulated chip and takes up to a minute.** The page tells you so and refreshes by itself:

![compiling](docs/img/guide_compiling.png)

After that the page looks like this. Nobody is sending data yet, so the red badge says **"no data: fallback, level 1"**: the light runs on plain
fixed timing (6 s green) all by itself. That is the watchdog, a safety feature working.

![start](docs/img/guide_start.png)

**You should see:** "virtual board running" at the top right; the lights cycle: all red 1 s, NS green 6 s, NS yellow 2 s, all red 1 s, EW green 6 s, ...
The terminal prints the addresses and then one line per light change:

```
virtual board running (clock 270000 Hz, baud 1152; times in seconds are the same as at full speed)
  web page : http://localhost:8080
  serial   : socket://localhost:7777   or   /dev/pts/0
   1.00 s  NS green  EW red     (NS level 1, EW level 1, camera lost)
```

**Leave this terminal open.** Open a second terminal (in the same project folder) for the next steps.

## Step 6. Check it with the page's own buttons (no camera, no video)

On the page, in the box **"Send levels (instead of the camera)"**:

1. Click **3** in the **North – South** row, and **0** in the **East – West** row.
2. Click **Start sending**.

![ns busy](docs/img/virtual_board_ns_busy.png)

**You should see**, within a few seconds:

- the badge turns green: **"data OK"**;
- "NS level the light uses: 3", "EW level the light uses: 0";
- "Last byte received: **0x0C = 0000 1100**" (NS 3, EW 0);
- **NS gets a long green: 10 seconds** (4 s + 2 s × 3), while EW gets only **4 seconds** when its turn comes.

Now click **Stop sending** and wait 3 seconds. The badge turns red again: the watchdog noticed that the data stopped and went back to the safe fixed timing.

![fallback](docs/img/virtual_board_fallback.png)

That is the whole idea of the project: **a busier road gets a longer green, and if the data stops the light stays safe.**
You can try the other numbers (0 to 3 on each road) and the **Pedestrian button**, **Night mode** and **Emergency vehicle** buttons.

## Step 7. Check it with a test video (this runs the real camera program)

In the **second terminal**:

```bash
camera/bin/make_synthetic_video sim/demo_video.avi
camera/bin/sender --port socket://localhost:7777 --video sim/demo_video.avi --hold 1.5
```

The first command makes a video with dark "cars" driving in the left half, in the right half, in both, and in neither.
The second one runs the real camera program on that video and sends the result to the virtual board.

**You should see** a window with three pictures side by side: the left half of the camera picture (**NS zone**), the right half (**EW zone**) and a black-and-white picture
of what the program thinks is **moving** (white = moving). The text says the level for each road and how much of the zone is moving:

![camera window, cars on the NS side](docs/img/guide_camera_ns.png)

and a bit later, with cars on the EW side:

![camera window, cars on the EW side](docs/img/guide_camera_ew.png)

In the terminal the sender prints a line each time the levels change, for example:

```
NS=1 EW=0  byte=0x04 (00000100)
```

On the page the badge says "data OK", the "Last byte received" line follows the video, and the road with the cars in the video gets the longer green:

![page driven by the camera program](docs/img/guide_page_camera_ew.png)

When the video ends the sender says so, and 3 seconds later the page goes back to the red fallback badge. That is correct.

**If this step works, everything works except your own camera.** Close the window (**q**, or the X button) to stop the sender.

## Step 8. Use the real laptop camera (and Hot Wheels)

### 8.1 Set up the scene (this matters more than any setting)

The program measures **movement** in two halves of the camera picture: **left half = North–South road, right half = East–West road.**

- Build **two straight tracks side by side**: one in the left half of the picture, one in the right half, with a gap between them. Put the middle of
  the picture between the two tracks.
- The camera must **look down at the table** and must **not move**. A laptop camera looks forward, so tilt the screen back and put the tracks on the
  table in front of it, or tape the laptop to a stand. A phone used as a webcam (DroidCam, Camo, ...) or an external USB camera is easier to
  place above the tracks. They show up as another camera number, see 8.2.
- Use a **plain background** that contrasts with the cars (a sheet of white or dark paper under the tracks) and **steady light** (a lamp, no flicker, no
  clouds moving over a window). The camera also gets confused if auto-exposure keeps changing; a sudden change of the whole picture is ignored, but
  slow drifting light is not.
- **Keep your hands out of the picture** while testing. A hand is movement too, and it counts as traffic. Release the cars from outside the picture, or use a
  ramp at the edge.
- The cars must **move**. A car that stops is still counted for about 50 seconds, and then it fades into the background and stops counting.
  Rolling cars repeatedly down a ramp works best.
- Toy cars are small. A small car covers only a small part of the picture, so the default thresholds (level 1 above 1 % of the zone moving, level 2 above 4 %,
  level 3 above 10 %) may be too high. Step 8.4 fixes that automatically.

### 8.2 Find your camera

```bash
camera/bin/sender --list-cameras
```

**You should see** lines such as `--camera 0 : <camera name> (/dev/video0)`. The laptop camera is normally `0` (the default). If you use a phone or a USB camera, add `--camera 1`
(or the number shown) to every sender command below.

### 8.3 Look at the camera without the virtual board

```bash
camera/bin/sender --dry-run
```

**You should see** the same three-picture window as in step 7, now with your own camera, and the terminal prints the levels. Keep the scene **empty for the first 2 seconds**
(the program learns the empty background), then roll a car on the left track: the NS level should rise and the white "moving" shape should follow the car.
Roll one on the right track: EW should rise. Stop with **q**.

If the levels never rise, or always stay at 3, go to 8.4.

### 8.4 Let the program choose the thresholds (recommended for toy cars)

```bash
camera/bin/sender --calibrate
```

It first asks you to keep the scene **empty** (about 8 seconds), then asks you to **make traffic** in both halves (about 8 seconds): roll cars on both tracks the whole time.
At the end it prints a line like:

```
Use:  --thresholds 0.00400 0.01500 0.04000
```

(your numbers will differ). Use exactly the three numbers it prints in the next step.

### 8.5 Run the real thing

Make sure the virtual board from step 5 is still running, then in the second terminal:

```bash
camera/bin/sender --port socket://localhost:7777 --hold 1.5 --thresholds 0.00400 0.01500 0.04000
```

(Replace the three numbers with the ones from 8.4. Add `--camera 1` if needed.)

**You should see:** the camera window, the page badge "data OK", and the light following your cars: cars on the left track give NS a longer green, cars on the right track give EW a longer green,
no cars at all gives short greens (4 s). `--hold 1.5` stops the levels from jumping up and down with every little change.

To show it to an audience, open the page full-screen (F11) and put the camera window beside it. Stop with **q** in the camera window or **Ctrl+C** in the terminal.

### 8.6 Keys in the camera window

| Key | What it does |
|---|---|
| `q` | quit |
| `p` | pedestrian button: one press = one walk phase. After the next yellow both roads stay red for 6 s and the WALK lamp lights |
| `n` | night mode on/off (NS flashes yellow, EW flashes red) |
| `1` / `2` | emergency vehicle on NS / EW on/off (the other road goes to yellow and red, and the emergency road gets green while the key is on) |

## Step 9. Stop everything

- In the camera window press **q**.
- In the first terminal press **Ctrl+C** to stop the virtual board.

---

# Part B: Windows

The projector is connected to a Windows PC, so here is how to use it. **Pick one way.** Way 1 is simple and much safer.

| | Way 1: Windows PC only shows the page | Way 2: everything on the Windows PC |
|---|---|---|
| Where the board, the sender and the camera are | on the Arch laptop (Part A) | on the Windows PC (the board inside WSL2) |
| What the Windows PC does | opens the web page in a browser, full screen | everything |
| Installation on the Windows PC | none (just a browser) | WSL2, Visual Studio Build Tools, CMake, OpenCV |
| Tested | the network feature (`--listen-all`) is tested on Linux | **never run on Windows** (only cross-compiled) |

## Way 1 (recommended): the Arch laptop does the work, the Windows PC shows the page

1. **Connect both computers to the same network.** If the venue's Wi-Fi does not let devices talk to each other, make a hotspot with your phone and join both computers to it.

2. **On the Arch laptop**, find its address:

   ```bash
   ip -brief address
   ```

   **You should see** a line for your Wi-Fi (named like `wlan0` or `wlp3s0`) with an address like `192.168.1.23/24`. Write down `192.168.1.23` (yours will differ).

3. **Start the virtual board with one extra option** (instead of step 5 of Part A):

   ```bash
   virtual_board/bin/virtual_board --listen-all
   ```

4. **On the Windows PC** open a browser (Edge or Chrome) and go to:

   ```
   http://192.168.1.23:8080
   ```

   (use the address from step 2). **You should see** the same page as in step 5 of Part A. Press **F11** for full screen and send it to the projector.

5. **On the Arch laptop** run the camera program exactly as in Part A (step 7 with the test video, or step 8 with the real camera). The Windows page follows it live.

**If the Windows page does not load:**

- Check on the Arch laptop that it works there: `curl -s localhost:8080/state` must print some text.
- The Arch firewall may block port 8080. If you use `ufw`: `sudo ufw allow 8080/tcp`. If you use `firewalld`: `sudo firewall-cmd --add-port=8080/tcp` .
- Both computers must be on the same network (step 1). Phone hotspots usually work; some hotel and school networks do not allow it.
- Without `--listen-all` only the Arch laptop itself can open the page. That is the default on purpose.

## Way 2: everything on the Windows PC (never run on Windows, rehearse it first)

The virtual board runs inside **WSL2** (a small Linux inside Windows). WSL2 cannot use the laptop camera, so the **camera program runs on Windows** (`sender.exe`) and sends its bytes to the board in WSL2.

**B2.1 Install WSL2 with the board** (once). In PowerShell as administrator:

```powershell
wsl --install -d Ubuntu-24.04
```

Restart Windows if it asks, open "Ubuntu 24.04" from the Start menu and create a user name and password. Then, inside the Ubuntu window:

```bash
sudo apt update
sudo apt install -y g++ make cmake libopencv-dev verilator iverilog
verilator --version        # must say Verilator 5 or newer
```

**B2.2 Copy the project into WSL2** (building inside the Windows folders is very slow). Unzip `Traffic-light.zip` somewhere in Windows, for example in `C:\Users\you\Downloads`, then inside Ubuntu:

```bash
cp -r /mnt/c/Users/you/Downloads/Traffic-light/Traffic-Light-FPGA-cpp ~/
cd ~/Traffic-Light-FPGA-cpp
chmod +x *.sh
./build_cpp.sh
virtual_board/bin/virtual_board
```

(Change `you` and the folder to your own. The first start compiles for up to a minute.)
**You should see** the same terminal text as in step 5 of Part A. Now open `http://localhost:8080` in the **Windows** browser: the page appears. Leave the Ubuntu window open.

**B2.3 Build the camera program for Windows** (once). Install, in this order:

1. **Visual Studio Build Tools** (free, from visualstudio.microsoft.com): choose the workload "Desktop development with C++".
2. **CMake** (cmake.org, tick "Add CMake to the system PATH" in the installer).
3. **OpenCV** for Windows (opencv.org, Releases, Windows): run the downloaded file and extract to `C:\opencv`.
4. Add `C:\opencv\build\x64\vc16\bin` to the Windows PATH (Start menu: "Edit the system environment variables", Environment Variables, Path, New). Open a new window afterwards.

Then open **"x64 Native Tools Command Prompt for VS"** from the Start menu, go to the project folder in Windows (`cd C:\Users\you\Downloads\Traffic-light\Traffic-Light-FPGA-cpp`) and run:

```bat
build_windows.bat -DOpenCV_DIR=C:\opencv\build
camera\bin\windows_smoke_test.exe
```

**You should see** `SMOKE OK` at the end of the second command. If the build or the smoke test fails, use Way 1 instead.

**B2.4 Run the camera program on Windows** (the virtual board from B2.2 must be running):

```bat
camera\bin\sender.exe --camera 0 --port socket://localhost:7777 --hold 1.5
```

**You should see** the camera window and, in the browser, the light following your cars. For the Hot Wheels set-up use the same advice as step 8 of Part A.
On Windows there is no `--list-cameras`: try `--camera 0`, `--camera 1`, `--camera 2` until the right picture appears. To choose the sensitivity run
`camera\bin\sender.exe --camera 0 --calibrate` and use the numbers it prints with `--thresholds` as in step 8.4.
For a first test without a camera, use the page's buttons (step 6 of Part A).

If `sender.exe` says it cannot connect to `socket://localhost:7777`, the board in WSL2 is not running (B2.2), or WSL2 does not forward `localhost` on your PC. In that case use Way 1.

**Before the presentation, rehearse Way 1 or Way 2 once on the exact Windows PC you will present from.**

---

## If something goes wrong (Part A)

| What you see | What to do |
|---|---|
| `verilator: command not found`, or the version is below 5 | repeat step 2 (Arch has Verilator 5); Verilator **5 or newer** is required |
| `build_cpp.sh` stops with a message about OpenCV or cmake | install `opencv` and `cmake` (step 2), then run `./build_cpp.sh` again |
| the page says "Compiling the simulated chip" for more than 3 minutes | look at the terminal where the board runs: the last lines show the compiler error |
| "Address already in use" / the page does not load | an old virtual board is still running. Stop it (Ctrl+C in its terminal), or start another with `--web-port 8081 --tcp-port 7778` and use those numbers in the sender's `--port socket://localhost:7778` |
| the sender says "Could not open socket://localhost:7777: Connection refused" | the virtual board is not running yet. Start it first (step 5), then start the sender again |
| the sender says it cannot open the camera | another program uses the camera (close video calls); check `--list-cameras` and try `--camera 1` |
| the camera window never shows any "moving" | the scene was not empty at the start, the camera moved, or the thresholds are too high: run `--calibrate` (8.4) |
| the levels are always 3 | too much of the picture changes: steady light, a fixed camera, nothing but the cars moving, then `--calibrate` again |
| the page warns that the simulation is lagging | the computer is too slow: start the board with a lower speed, for example `--hz 100000 --baud 400`; the times in seconds stay the same |
| a `FAIL:` line in the tests | send me the whole output of `./run_tests.sh` |

More details: [`README.md`](README.md) (all sender options), [`docs/PLAN.md`](docs/PLAN.md), [`docs/REPORT.md`](docs/REPORT.md).
More about Windows: [`docs/WINDOWS.md`](docs/WINDOWS.md).
