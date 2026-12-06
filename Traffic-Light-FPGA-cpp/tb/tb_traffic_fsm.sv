`timescale 1ns / 1ps  // Simulation time units: "#5" means 5 ns.

// =====================================================================================
// Self-checking testbench for traffic_fsm (Phase 2), plain sequence only (the three special modes are
// switched off here; they have their own testbench, tb_traffic_modes.sv). Simulation only.
//
// It builds 17 copies ("scenarios") of the module, all running at the same time:
//   - MODE 0..15 : the levels are held constant, one copy for every (NS level, EW level) pair.
//                  This covers "NS busy", "EW busy", "both busy", "both idle" and everything between.
//   - MODE 16    : the levels change all the time, including in the middle of greens. This proves
//                  a green is not cut short or stretched when the level moves while it is lit.
//
// Every scenario does TWO independent kinds of checking on every clock tick:
//   1. SEQUENCE/TIMING: compare all 6 lamps against a timeline written by a separate model
//      (it works out start and length of every state from the spec, not from the module's code).
//   2. SAFETY RULES that must always hold, whatever the levels do:
//        - the two roads are never both non-red (so never two greens, or green + yellow, at once)
//        - each road shows exactly one lamp at a time
// =====================================================================================

// ---- One scenario: one module copy + the level stimulus + its model + its checker ----
module scenario #(
    parameter int unsigned MODE   = 0,                    // 0..15: constant levels, NS = MODE[3:2], EW = MODE[1:0]. 16: changing levels.
    parameter int unsigned F      = 100,                  // Ticks that count as "1 second".
    parameter int unsigned NTICKS = 1000                  // How many ticks to check.
) (
    input  logic        Clock,
    output logic [31:0] seq_errors,
    output logic [31:0] safety_errors
);

    localparam int unsigned BASE = 4, STEP = 2, Y_SEC = 2, R_SEC = 1;   // The spec numbers, written out here on purpose (not taken from the module).

    logic [1:0] NS_Level, EW_Level;
    logic NS_R, NS_Y, NS_G, EW_R, EW_Y, EW_G, Walk;

    traffic_fsm #(
        .Clock_Frequency(F),
        .Base_Green_Sec(BASE), .Green_Step_Sec(STEP), .Yellow_Sec(Y_SEC), .All_Red_Sec(R_SEC)
    ) uut (
        .Clock(Clock), .NS_Level(NS_Level), .EW_Level(EW_Level),
        .Night(1'b0), .Ped_Request(1'b0), .Emergency(1'b0), .Emergency_EW(1'b0),   // Special modes off: this file checks the plain sequence. tb_traffic_modes.sv covers the modes.
        .NS_R(NS_R), .NS_Y(NS_Y), .NS_G(NS_G),
        .EW_R(EW_R), .EW_Y(EW_Y), .EW_G(EW_G), .Walk(Walk)
    );

    // ---- Level stimulus: a pure function of the tick number n ----
    function automatic logic [1:0] ns_at(input int unsigned n);
        if (MODE < 16) ns_at = 2'(MODE >> 2);
        else           ns_at = 2'((n / 13 + n / 41) % 4);  // Changes every few ticks, so it moves inside every green.
    endfunction
    function automatic logic [1:0] ew_at(input int unsigned n);
        if (MODE < 16) ew_at = 2'(MODE & 3);
        else           ew_at = 2'((n / 29 + n / 7 + 1) % 4);
    endfunction

    int unsigned n = 0;                                   // Rising edges seen so far.
    always @(posedge Clock) n <= n + 1;

    initial begin NS_Level = ns_at(0); EW_Level = ew_at(0); end
    always @(negedge Clock) begin                         // Change inputs half a tick away from the rising edge, like a well-behaved synchronous source.
        NS_Level <= ns_at(n);
        EW_Level <= ew_at(n);
    end
    // So the edge number e samples the levels ns_at(e-1) / ew_at(e-1).

    // ---- Model: lay out the whole timeline up front, state by state ----
    logic [5:0] exp_lamps [0:NTICKS+8*F*(BASE+3*STEP)];   // exp_lamps[p] = lamps {NS_R,NS_Y,NS_G,EW_R,EW_Y,EW_G} after p rising edges. Sized with slack.

    initial begin : build_model
        int unsigned p, len, k, lvl;
        bit ns_turn;
        // Power-up: everything red for R_SEC seconds, then NS goes first.
        p = 0;
        for (k = 0; k < R_SEC * F; k++) begin exp_lamps[p] = 6'b100_100; p++; end
        ns_turn = 1'b1;
        while (p < NTICKS + 1) begin
            // Green. The state is entered at edge p, which sampled the level at tick p-1.
            lvl = ns_turn ? int'(ns_at(p - 1)) : int'(ew_at(p - 1));
            len = (BASE + STEP * lvl) * F;
            for (k = 0; k < len; k++) begin exp_lamps[p] = ns_turn ? 6'b001_100 : 6'b100_001; p++; end
            // Yellow of the same road.
            for (k = 0; k < Y_SEC * F; k++) begin exp_lamps[p] = ns_turn ? 6'b010_100 : 6'b100_010; p++; end
            // Everything red before the other road.
            for (k = 0; k < R_SEC * F; k++) begin exp_lamps[p] = 6'b100_100; p++; end
            ns_turn = ~ns_turn;
        end
    end

    // ---- Checker ----
    logic [5:0] got;
    initial begin seq_errors = 0; safety_errors = 0; end

    always @(negedge Clock) begin                         // Half a tick after the module updated, so the outputs have settled.
        if ($time > 0 && n <= NTICKS) begin               // $time > 0 skips the fake falling edge at time 0 (clock goes x -> 0 before anything has settled).
            got = {NS_R, NS_Y, NS_G, EW_R, EW_Y, EW_G};

            // 1. sequence and timing
            if (got !== exp_lamps[n]) begin               // "!==" also flags unknown (x) values.
                seq_errors++;
                if (seq_errors <= 5) $error("[mode %0d] tick %0d: lamps NS=%b%b%b EW=%b%b%b, expected %b_%b",
                                            MODE, n, NS_R, NS_Y, NS_G, EW_R, EW_Y, EW_G, exp_lamps[n][5:3], exp_lamps[n][2:0]);
            end

            // 2. safety rules, checked separately from the table above
            if (!(NS_R === 1'b1 || EW_R === 1'b1)) begin  // At least one road must be red at all times.
                safety_errors++;
                if (safety_errors <= 5) $error("[mode %0d] tick %0d: CONFLICT, neither road is red", MODE, n);
            end
            if (Walk !== 1'b0) begin                      // No pedestrian press, so no walk phase, ever.
                safety_errors++;
                if (safety_errors <= 5) $error("[mode %0d] tick %0d: Walk lit without a request", MODE, n);
            end
            if ((NS_R + NS_Y + NS_G) != 1 || (EW_R + EW_Y + EW_G) != 1) begin  // Exactly one lamp per road.
                safety_errors++;
                if (safety_errors <= 5) $error("[mode %0d] tick %0d: a road does not show exactly one lamp", MODE, n);
            end
        end
    end

endmodule


module tb_traffic_fsm;

    parameter int unsigned TB_FREQ = 100;                 // Ticks that count as "1 second" (27 million would be far too slow to simulate). Override with -P.

    localparam int unsigned NSCEN  = 17;                  // 16 constant-level pairs + 1 changing-level scenario.
    // Longest possible round = 2 * (1 + 10 + 2) s = 26 s. Run 4 of them so even the slowest pair repeats 4 times.
    localparam int unsigned NTICKS = 4 * 26 * TB_FREQ;

    logic Clock;
    initial Clock = 1'b0;                                 // 100 MHz clock: low at time 0...
    always #5 Clock = ~Clock;                             // ...flip every 5 ns -> 10 ns period.

    logic [NSCEN-1:0][31:0] seq_err;                      // One 32-bit error count per scenario (packed, because Icarus cannot drive an unpacked array from module outputs).
    logic [NSCEN-1:0][31:0] saf_err;

    for (genvar m = 0; m < NSCEN; m++) begin : scen      // Builds NSCEN copies of "scenario" at compile time.
        scenario #(.MODE(m), .F(TB_FREQ), .NTICKS(NTICKS)) s (
            .Clock(Clock), .seq_errors(seq_err[m]), .safety_errors(saf_err[m])
        );
    end

    initial begin                                         // The "main()" of the test: sets how long we run.
        int unsigned total_seq, total_saf;
        $dumpfile("sim/traffic_fsm.vcd");                 // Waveform file for GTKWave (scenario 0 and the shared clock are the easiest to read).
        $dumpvars(0, tb_traffic_fsm.Clock, tb_traffic_fsm.scen[5].s);   // Mode 5 = NS level 1, EW level 1. Dumping all 17 would make a huge file.

        #(10 * (NTICKS + 2));

        total_seq = 0; total_saf = 0;
        for (int m = 0; m < NSCEN; m++) begin
            total_seq += seq_err[m];
            total_saf += saf_err[m];
            if (seq_err[m] != 0 || saf_err[m] != 0)
                $display("  scenario %0d: %0d sequence errors, %0d safety errors", m, seq_err[m], saf_err[m]);
        end
        if (total_seq == 0 && total_saf == 0)
            $display("PASS: traffic_fsm correct in all %0d scenarios over %0d ticks each (TB_FREQ=%0d)", NSCEN, NTICKS, TB_FREQ);
        else
            $display("FAIL: %0d sequence errors, %0d safety errors (TB_FREQ=%0d)", total_seq, total_saf, TB_FREQ);
        $finish;
    end

endmodule
