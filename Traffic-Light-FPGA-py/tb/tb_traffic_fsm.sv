`timescale 1ns / 1ps

// =====================================================================================
// TEST 1: the traffic light on its own.
//
// We build 4 traffic lights side by side, one for each combination of busy inputs:
//     NS not busy / EW not busy,  NS busy / EW not busy,  NS not busy / EW busy,  both busy.
// Each one has a "light_checker" watching its lamps. The checker verifies, for more than
// two full rounds: (1) the lamps appear in the right order, (2) each one stays on for the
// right number of seconds, (3) the two roads are never green at the same time.
//
// To be fast, the test uses Clock_Frequency = 100, so "1 second" is only 100 clock ticks.
// =====================================================================================
module light_checker #(
    parameter bit NS_Busy_Value = 0,
    parameter bit EW_Busy_Value = 0
) (
    input  logic Clock,
    output logic Finished,         // becomes 1 when enough has been checked
    output int   Error_Count       // number of mistakes found
);

    localparam int Ticks_Per_Second = 100;

    logic ns_red, ns_yellow, ns_green, ew_red, ew_yellow, ew_green;

    traffic_fsm #(.Clock_Frequency(Ticks_Per_Second)) light_under_test (
        .Clock(Clock),
        .NS_Is_Busy(NS_Busy_Value), .EW_Is_Busy(EW_Busy_Value),
        .NS_R(ns_red), .NS_Y(ns_yellow), .NS_G(ns_green),
        .EW_R(ew_red), .EW_Y(ew_yellow), .EW_G(ew_green)
    );

    // The lamps as one 6-bit number: {NS red, NS yellow, NS green, EW red, EW yellow, EW green}.
    logic [5:0] lamps_now;
    assign lamps_now = {ns_red, ns_yellow, ns_green, ew_red, ew_yellow, ew_green};

    // The 6 steps of a round, after the first all-red. Step numbers 0 to 5.
    function logic [5:0] expected_lamps(input int step);
        if      (step == 0) expected_lamps = 6'b001_100;   // NS green,  EW red
        else if (step == 1) expected_lamps = 6'b010_100;   // NS yellow, EW red
        else if (step == 2) expected_lamps = 6'b100_100;   // all red
        else if (step == 3) expected_lamps = 6'b100_001;   // NS red,    EW green
        else if (step == 4) expected_lamps = 6'b100_010;   // NS red,    EW yellow
        else                expected_lamps = 6'b100_100;   // all red
    endfunction

    function int expected_seconds(input int step);
        if (step == 0) begin
            if (NS_Busy_Value) expected_seconds = 8;
            else               expected_seconds = 4;
        end
        else if (step == 3) begin
            if (EW_Busy_Value) expected_seconds = 8;
            else               expected_seconds = 4;
        end
        else if (step == 1 || step == 4) expected_seconds = 2;   // yellow
        else                             expected_seconds = 1;   // all red
    endfunction

    logic [5:0] lamps_in_previous_tick = 6'b100_100;   // the light starts all red
    int ticks_this_step      = 0;      // how many ticks the current lamps have been on
    int steps_seen           = 0;      // how many different lamp patterns we have seen (the first one is the start-up all-red)
    int step_to_check        = 0;      // 0 to 5

    initial begin
        Finished    = 0;
        Error_Count = 0;
    end

    always @(posedge Clock) begin
        if ($time > 0) begin

            // Safety rule, checked on every single tick: never two greens.
            if (ns_green == 1 && ew_green == 1) begin
                Error_Count = Error_Count + 1;
                $display("FAIL: both roads green at the same time");
            end

            if (lamps_now == lamps_in_previous_tick) begin
                // Same lamps as the last tick: keep counting how long they stay on.
                ticks_this_step = ticks_this_step + 1;
            end
            else begin
                // The lamps just changed: check the step that has just ended.
                if (steps_seen > 0) begin
                    if (lamps_in_previous_tick !== expected_lamps(step_to_check)
                        || ticks_this_step != expected_seconds(step_to_check) * Ticks_Per_Second) begin
                        Error_Count = Error_Count + 1;
                        $display("FAIL: step %0d (NS busy=%0d, EW busy=%0d): lamps %b on for %0d ticks, expected %b for %0d ticks",
                                 step_to_check, NS_Busy_Value, EW_Busy_Value, lamps_in_previous_tick, ticks_this_step,
                                 expected_lamps(step_to_check), expected_seconds(step_to_check) * Ticks_Per_Second);
                    end
                    step_to_check = step_to_check + 1;
                    if (step_to_check == 6) step_to_check = 0;
                end
                steps_seen              = steps_seen + 1;
                lamps_in_previous_tick  = lamps_now;
                ticks_this_step         = 1;
                if (steps_seen > 14) Finished = 1;
            end
        end
    end
endmodule


module tb_traffic_fsm;

    logic Clock = 0;
    always #5 Clock = ~Clock;       // a clock that toggles every 5 ns

    logic [3:0] finished;
    int errors_ns_idle_ew_idle, errors_ns_busy_ew_idle, errors_ns_idle_ew_busy, errors_both_busy;

    light_checker #(0, 0) checker_neither_busy (Clock, finished[0], errors_ns_idle_ew_idle);
    light_checker #(1, 0) checker_ns_busy      (Clock, finished[1], errors_ns_busy_ew_idle);
    light_checker #(0, 1) checker_ew_busy      (Clock, finished[2], errors_ns_idle_ew_busy);
    light_checker #(1, 1) checker_both_busy    (Clock, finished[3], errors_both_busy);

    initial begin
        wait (finished == 4'b1111);      // wait until all four checkers are done
        if (errors_ns_idle_ew_idle + errors_ns_busy_ew_idle + errors_ns_idle_ew_busy + errors_both_busy == 0)
            $display("PASS: tb_traffic_fsm");
        else
            $display("FAIL: tb_traffic_fsm");
        $finish;
    end

    initial begin                        // safety net: stop if something hangs
        #100_000_000;
        $display("FAIL: tb_traffic_fsm timeout");
        $finish;
    end
endmodule
