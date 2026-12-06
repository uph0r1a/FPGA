`timescale 1ns / 1ps  // Simulation time units: delays like "#5" mean 5 ns, with 1 ps precision.

// =====================================================================================
// READING GUIDE: this is the "unit test" for traffic_light. It only runs in a simulator
// (never on the FPGA), so here we may use software-style constructs: delays, printing,
// "initial" blocks, etc. Analogy: the module under test is a class; this file is main()
// plus a test harness that creates the object, feeds it a clock, and asserts on outputs.
// =====================================================================================

// Self-checking testbench for traffic_light.
// A small Clock_Frequency keeps simulation short (at 27 MHz one second is 27 million cycles).
// Expected behavior, per LED step of F + F/2 cycles: LED on for F cycles, all off for F/2 cycles;
// steps go red -> yellow -> green -> red ...
module tb_traffic_light;                                     // The test is itself a module, but with NO pins (nothing outside it). Like a class containing only main().

    parameter int unsigned TB_FREQ = 100;                    // Test setting: how many ticks count as "1 second" here. A "parameter" can be overridden from the command line (-P), like a command-line argument / argv.

    localparam int unsigned STEP   = TB_FREQ + TB_FREQ / 2;  // const: ticks per LED step = lit time + dark time (1.5 "seconds").
    localparam int unsigned CYCLES = 7 * STEP;               // const: how long to run: 7 steps = 2 full red/yellow/green rounds + 1 step.

    logic Clock;                                             // A wire/variable we drive ourselves as the clock. In software terms: a bool the test toggles.
    logic R_LED, Y_LED, G_LED;                               // Variables that will receive the module's outputs; declaring several of one type on one line is like "bool r, y, g;" in C.

    traffic_light #(.Clock_Frequency(TB_FREQ)) uut (         // Create ONE instance of the module named "uut" (unit under test), like  TrafficLight<TB_FREQ> uut(...)  / new TrafficLight(...). "#(.Name(value))" passes the parameter by name, like Python keyword args.
        .Clock(Clock),                                       // Connect the module's pin ".Clock" to our variable "Clock". Not a copy: it is a physical connection (a wire), always in sync.
        .R_LED(R_LED),                                       // Connect the module's red output to our R_LED variable so we can observe it.
        .Y_LED(Y_LED),                                       // Same for yellow.
        .G_LED(G_LED)                                        // Same for green.
    );                                                       // End of the instantiation.

    // 100 MHz clock (10 ns period)
    initial Clock = 1'b0;                                    // "initial" = runs ONCE at time 0, like code at the top of main(). Start the clock low.
    always #5 Clock = ~Clock;                                // "always" = repeat forever. "#5" = wait 5 ns (like sleep). "~" = bitwise NOT, as in C. So: while(true){ sleep(5ns); clock = !clock; }  -> a 10 ns period clock.

    // Number of rising edges seen so far
    int unsigned n = 0;                                      // A plain 32-bit unsigned counter (like uint32_t n = 0). Test-only variable; not hardware.
    always @(posedge Clock) n <= n + 1;                      // On every rising clock edge, n++ (a tick counter). Runs in parallel with everything else, like a separate thread.

    int unsigned errors = 0;                                 // Count of mismatches found so far (like a failure counter in a test framework).
    int unsigned pos, which;                                 // Scratch variables: position inside the current step, and which LED (0=red,1=yellow,2=green) is expected.
    logic [2:0]  exp_ryg;                                    // 3-bit expected value, one bit per LED: bit2 = red, bit1 = yellow, bit0 = green. ("exp" because "expect" is a reserved word.)

    // Check outputs in the middle of each cycle, against the expected pattern
    always @(negedge Clock) begin                            // Runs on every FALLING clock edge: half a cycle after the module updated, so outputs have settled. Like a monitor thread that wakes up each tick.
        pos     = n % STEP;                                  // Position inside the current LED step. "%" is the same modulo operator as in C/Java/Python. In test code "=" assigns immediately, like normal software.
        which   = (n / STEP) % 3;                            // Integer division gives the step number; "% 3" cycles it 0,1,2,0,1,2... = red, yellow, green.
        exp_ryg = 3'b000;                                    // Assume all LEDs expected off (3-bit binary 000).
        if (pos < TB_FREQ) exp_ryg[2 - which] = 1'b1;        // During the first TB_FREQ ticks of a step the LED should be lit. "[i]" indexes a single bit, like arr[i]; red is bit 2, yellow bit 1, green bit 0, hence 2 - which.

        if ({R_LED, Y_LED, G_LED} !== exp_ryg) begin         // "{a,b,c}" joins bits into one 3-bit value (concatenation; like packing flags into a byte). "!==" is "not equal" that also treats unknown 'x' values as a mismatch, like !== in JavaScript.
            errors++;                                        // Count the failure; same as C.
            if (errors <= 10)                                // Only report the first 10 so a broken design doesn't flood the screen.
                $error("cycle %0d: got RYG=%b%b%b, expected %b", n, R_LED, Y_LED, G_LED, exp_ryg);  // Print an error message, like printf/fprintf(stderr,...). Format codes: %d decimal, %b binary.
        end                                                  // End of the mismatch if.
    end                                                      // End of checker block.

    initial begin                                            // A second one-time block: the "main()" of the test; it controls how long the simulation runs.
        $dumpfile("sim/traffic_light.vcd");                  // "$name" are built-in system functions. This one opens a waveform file, like opening a log file for GTKWave to read later.
        $dumpvars(0, tb_traffic_light);                      // Record every signal in this module (and everything inside it) into that waveform file.

        #(10 * CYCLES);                                      // Wait (sleep) for the whole test: 10 ns per cycle x number of cycles. Meanwhile the clock and checker blocks above keep running in parallel.

        if (errors == 0) $display("PASS: traffic_light sequence correct over %0d cycles (TB_FREQ=%0d)", CYCLES, TB_FREQ);  // $display ~ printf / print() / Console.WriteLine. Success message.
        else             $display("FAIL: %0d mismatches (TB_FREQ=%0d)", errors, TB_FREQ);  // Failure message with the number of mismatches.
        $finish;                                             // Stop the simulator, like exit(0).
    end                                                      // End of main-like block.

endmodule                                                    // End of the testbench module.
