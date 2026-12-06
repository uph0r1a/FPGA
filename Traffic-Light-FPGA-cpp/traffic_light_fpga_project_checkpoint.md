# Traffic Light FPGA Project --- Checkpoint (HISTORICAL, 21 November 2026)

> **This is an early planning snapshot and is out of date.** It describes Python, YOLO and plans that were changed later.
> For what the project is now, read `README.md` and `docs/REPORT.md`; the C++ camera side, virtual board and tests are described there.

**Checkpoint date:** 21 November 2026

## 1. Project objective

Our group is developing an **intelligent traffic-light controller using
an FPGA and a smart camera**.

The system should:

1.  Monitor traffic approaching an intersection.
2.  Estimate the number of vehicles waiting in each direction.
3.  Send traffic-density information to the FPGA.
4.  Let the FPGA decide which direction receives a green light.
5.  Control the traffic-light sequence safely.

The professor's important requirement is that the camera must influence
traffic-light timing based on current traffic conditions.

## 2. Proposed system architecture

``` text
┌─────────────────────────────┐
│          Smart Camera       │
│   Webcam / simulated feed   │
└──────────────┬──────────────┘
               │
               ▼
┌─────────────────────────────┐
│    Python + OpenCV / YOLO   │
│ Vehicle detection and count │
└──────────────┬──────────────┘
               │
               ▼
┌─────────────────────────────┐
│      Traffic-density data   │
│ North-South / East-West     │
│ Potential interface: UART   │
└──────────────┬──────────────┘
               │
               ▼
┌─────────────────────────────┐
│       FPGA — SystemVerilog  │
│ Traffic FSM + timing logic  │
└──────────────┬──────────────┘
               │
               ▼
┌─────────────────────────────┐
│       Traffic-light outputs│
│ Red / Yellow / Green × 2    │
└─────────────────────────────┘
```

**Design principle:** The camera detects traffic, but the FPGA controls
the traffic lights. Python should not directly control the lights.

## 3. Decisions and constraints so far

  -----------------------------------------------------------------------
  Item                                Current decision
  ----------------------------------- -----------------------------------
  HDL language                        SystemVerilog preferred for current
                                      learning

  Main controller                     FPGA

  Camera processing                   Python + OpenCV, potentially YOLO

  Initial development                 Simulation first

  Likely FPGA                         Sipeed Tang Nano 20K

  Board status                        Not finalized; team is checking
                                      everyone's budget

  Traffic-light display               Initially considering the board's
                                      built-in LEDs

  Communication                       UART is a potential camera-to-FPGA
                                      interface

  Development IDE                     VS Code

  Simulation                          Icarus Verilog + GTKWave

  Linting                             Verilator
  -----------------------------------------------------------------------

A previous idea was to use six onboard LEDs to represent the two
directions' red, yellow, and green signals. This would allow a
demonstration without external traffic-light hardware, provided the
board's available LEDs and pin assignments support the implementation.

## 4. Development environment checkpoint

### Confirmed working on CachyOS / Hyprland

  -----------------------------------------------------------------------
  Tool                    Version / status        Purpose
  ----------------------- ----------------------- -----------------------
  VS Code                 Working                 SystemVerilog editing
                                                  and Code Runner

  Icarus Verilog          13.0                    SystemVerilog
                                                  compilation

  `vvp`                   Installed               Testbench simulation

  Verilator               5.052                   RTL linting

  GTKWave                 3.3.128                 Waveform inspection

  Yosys                   0.66                    Synthesis;
                                                  `synth_gowin` command
                                                  available

  `nextpnr-himbaechel`    Missing                 Gowin place-and-route

  `nextpnr-gowin`         Missing                 Not present; not
                                                  necessarily required
                                                  for the chosen flow

  `gowin_pack` / Apicula  Missing                 Gowin bitstream
                                                  generation

  `openFPGALoader`        Missing                 FPGA programming
  -----------------------------------------------------------------------

### First simulation test

The initial counter smoke test used:

-   `rtl/counter.sv`
-   `tb/tb_counter.sv`
-   `sim/counter.vcd`

The simulation passed:

``` text
PASS: counter simulation works; count = 4
```

Verilator also completed its lint check. GTKWave was able to open the
generated VCD waveform.

The global VS Code Code Runner configuration is working with the
SystemVerilog runner script. This means compilation and simulation can
be run without manually reconfiguring tools each time.

## 5. Development roadmap

  -----------------------------------------------------------------------
  Stage                   Work                    Status
  ----------------------- ----------------------- -----------------------
  1                       Environment setup: VS   Simulation completed;
                          Code, Icarus,           FPGA toolchain
                          Verilator, GTKWave,     incomplete
                          Code Runner, Yosys      

  2                       Learn SystemVerilog     Next
                          fundamentals            

  3                       Build basic             Not started
                          traffic-light FSM       

  4                       Implement adaptive      Not started
                          traffic control         

  5                       Build camera detection  Not started

  6                       Integrate camera and    Not started
                          FPGA                    

  7                       Complete FPGA synthesis In progress
                          toolchain               

  8                       Physical FPGA           Waiting for board
                          demonstration           decision
  -----------------------------------------------------------------------

### Stage 1 --- Environment setup

Completed for simulation:

-   VS Code and SystemVerilog extension
-   Icarus Verilog and `vvp`
-   Verilator
-   GTKWave
-   Code Runner workflow
-   Yosys installed, with Gowin synthesis support exposed

Still outstanding for FPGA implementation:

-   `nextpnr-himbaechel`
-   Apicula / `gowin_pack`
-   `openFPGALoader`

### Stage 2 --- Learn SystemVerilog fundamentals

Topics to learn:

-   Modules and ports
-   `logic` and basic data types
-   Combinational logic with `always_comb`
-   Sequential logic with `always_ff`
-   Clocks and resets
-   Counters and clock dividers
-   Finite state machines (FSMs)
-   Testbenches and waveform inspection

### Stage 3 --- Build the basic traffic-light controller

Start with a two-direction intersection:

1.  North-South green, East-West red.
2.  North-South yellow, East-West red.
3.  All-red clearance.
4.  East-West green, North-South red.
5.  East-West yellow, North-South red.
6.  All-red clearance.
7.  Repeat.

Use a testbench to verify every transition and timing interval. Keep the
initial timing values short in simulation so tests run quickly.

### Stage 4 --- Implement adaptive traffic control

Use vehicle counts to influence green-light allocation. Include safety
rules such as:

-   Minimum and maximum green durations
-   Yellow transition before changing right-of-way
-   All-red clearance between directions
-   Safe behavior when camera data is missing or invalid
-   No simultaneous green signals for conflicting directions

### Stage 5 --- Build camera detection

Start with simulated traffic. SUMO is a possible traffic simulator for
generating different traffic scenarios.

Then move toward Python/OpenCV vehicle counting, followed by a real
webcam if required. YOLO is an optional detection approach, not a
prerequisite for the first prototype.

### Stage 6 --- Integrate camera and FPGA

Define a simple data protocol between the camera-processing program and
the FPGA. UART is a possible first interface.

The camera-processing program should send validated traffic counts. The
FPGA should make the final traffic-light decision.

### Stage 7 --- Complete the FPGA synthesis toolchain

Install and verify:

-   `nextpnr-himbaechel`
-   Apicula / `gowin_pack`
-   `openFPGALoader`

Keep the FPGA toolchain separate from the working simulation tools where
practical. Wait until the board is confirmed before finalizing device
settings and pin constraints.

### Stage 8 --- Physical FPGA demonstration

After the board is confirmed:

-   Configure the correct FPGA device and package.
-   Add the board's pin constraints.
-   Map traffic-light signals to onboard LEDs or external LEDs.
-   Generate the bitstream.
-   Program the board.
-   Test the design on hardware.

## 6. Open project questions

These still need confirmation from the professor or group:

1.  Does the professor require an actual camera feed, or is simulated
    vehicle detection acceptable during the demonstration?
2.  Does the final demonstration require a physical FPGA board, or can
    simulation be part of the final deliverable?
3.  Will the group use the Sipeed Tang Nano 20K, or might the board
    change depending on everyone's budget?
4.  Are onboard LEDs sufficient for the demonstration, or are external
    traffic-light indicators required?

## 7. Recommended next milestone

The next technical milestone should be the **first traffic-light FSM in
SystemVerilog**, together with a testbench and GTKWave waveform.

The counter was only an environment smoke test. The traffic-light FSM
will be the first real project module.

Recommended order:

1.  Learn the SystemVerilog constructs needed for an FSM.
2.  Implement a fixed-timing two-direction traffic-light controller.
3.  Verify every state transition in simulation.
4.  Add adaptive timing based on traffic counts.
5.  Develop camera detection and communication.
6.  Deploy to the FPGA after the board and toolchain are confirmed.

This sequence establishes a working controller before adding camera
integration and physical hardware.
