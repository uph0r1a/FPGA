`timescale 1ns / 1ps  // Simulation time units: "#5" means 5 ns.

// =====================================================================================
// Self-checking testbench for watchdog (Phase 3). Simulation only.
//
// The testbench plays the part of uart_rx: it pulses Rx_Valid with a byte. A separate
// REFERENCE MODEL (written as an "age" counter that counts UP, while the module counts
// DOWN) predicts the outputs on every single tick, so the 3-second boundary is checked
// to the exact tick:
//    - the last good byte arrived at edge T  ->  levels still held after edge T+timeout-1,
//      fallback from edge T+timeout on
//
// Byte format v2: bit7 emergency, bit6 emergency road (EW), bit5 night, bit4 pedestrian button,
// [3:2] NS level, [1:0] EW level. "Garbage" = bit6 set while bit7 is clear. The four flags must
// read 0 while the camera is lost (fail-safe) and follow the last good byte otherwise.
//
// Scripted cases: power-up with no byte, steady bytes, silence, garbage-only bytes,
// a refresh one tick before the timeout, a garbage byte that must NOT refresh the timer,
// recovery after a timeout, then 600 random events. The end of the test also checks that
// all of these really happened (it counts them), so a PASS cannot come from a test that
// never tried the hard cases.
// =====================================================================================
module tb_watchdog;

    parameter int unsigned TB_FREQ = 100;                 // Ticks that count as "1 second".
    localparam int unsigned TIMEOUT_SEC    = 3;
    localparam int unsigned TIMEOUT_CYCLES = TIMEOUT_SEC * TB_FREQ;

    logic       Clock = 1'b0;
    logic [7:0] Rx_Data  = 8'd0;
    logic       Rx_Valid = 1'b0;
    logic [1:0] NS_Level, EW_Level;
    logic       Camera_Lost, Night, Ped_Request, Emergency, Emergency_EW;

    always #5 Clock = ~Clock;

    watchdog #(.Clock_Frequency(TB_FREQ), .Timeout_Sec(TIMEOUT_SEC), .Fallback_Level(2'd1)) uut (
        .Clock(Clock), .Rx_Data(Rx_Data), .Rx_Valid(Rx_Valid),
        .NS_Level(NS_Level), .EW_Level(EW_Level), .Camera_Lost(Camera_Lost),
        .Night(Night), .Ped_Request(Ped_Request), .Emergency(Emergency), .Emergency_EW(Emergency_EW)
    );

    function automatic bit is_good(input logic [7:0] b);   // Garbage = road bit without the emergency bit.
        return !(!b[7] && b[6]);
    endfunction

    /********** REFERENCE MODEL (independent: counts age UP since the last good byte) **********/
    logic [1:0]  m_ns = 2'd1, m_ew = 2'd1;                // Levels of the last good byte.
    bit          m_seen = 1'b0;                           // Has any good byte arrived yet?
    logic        m_night = 1'b0, m_ped = 1'b0, m_em = 1'b0, m_eew = 1'b0;
    int unsigned m_age  = 0;                              // Edges since the last good byte was accepted.

    always @(posedge Clock) begin                         // Watches the same inputs as the module, at the same edges.
        if (Rx_Valid && is_good(Rx_Data)) begin
            m_night <= Rx_Data[5];  m_ped <= Rx_Data[4];  m_em <= Rx_Data[7];  m_eew <= Rx_Data[6];
            m_ns   <= Rx_Data[3:2];
            m_ew   <= Rx_Data[1:0];
            m_seen <= 1'b1;
            m_age  <= 0;
        end else if (m_age < 1_000_000) begin
            m_age  <= m_age + 1;
        end
    end

    logic       exp_lost;
    logic [1:0] exp_ns, exp_ew;
    logic       exp_night, exp_ped, exp_em;
    always_comb begin
        exp_lost = !m_seen || (m_age >= TIMEOUT_CYCLES);
        exp_night = !exp_lost && m_night;
        exp_ped   = !exp_lost && m_ped;
        exp_em    = !exp_lost && m_em;
        exp_ns   = exp_lost ? 2'd1 : m_ns;
        exp_ew   = exp_lost ? 2'd1 : m_ew;
    end

    /********** CHECKER + COVERAGE **********/
    int unsigned errors = 0, ticks_checked = 0;
    int unsigned lost_to_alive = 0, alive_to_lost = 0, garbage_seen = 0, good_seen = 0, lost_ticks = 0, alive_ticks = 0;
    bit          combo_seen [16];
    int unsigned night_ticks = 0, ped_ticks = 0, em_ns_ticks = 0, em_ew_ticks = 0, flags_dropped = 0;
    logic        prev_lost = 1'b1;
    initial for (int i = 0; i < 16; i++) combo_seen[i] = 1'b0;

    always @(negedge Clock) begin
        if ($time > 0) begin
            ticks_checked++;
            if (Camera_Lost !== exp_lost || NS_Level !== exp_ns || EW_Level !== exp_ew
                || Night !== exp_night || Ped_Request !== exp_ped || Emergency !== exp_em || Emergency_EW !== m_eew) begin
                errors++;
                if (errors <= 8) $error("tick %0d: lost=%b NS=%0d EW=%0d night=%b ped=%b em=%b eew=%b, expected lost=%b NS=%0d EW=%0d night=%b ped=%b em=%b eew=%b (age %0d)",
                                        ticks_checked, Camera_Lost, NS_Level, EW_Level, Night, Ped_Request, Emergency, Emergency_EW,
                                        exp_lost, exp_ns, exp_ew, exp_night, exp_ped, exp_em, m_eew, m_age);
            end
            if (prev_lost && !Camera_Lost) lost_to_alive++;
            if (!prev_lost && Camera_Lost) alive_to_lost++;
            if (Camera_Lost) lost_ticks++; else begin alive_ticks++; combo_seen[{NS_Level, EW_Level}] = 1'b1; end
            if (Night) night_ticks++;
            if (Ped_Request) ped_ticks++;
            if (Emergency && !Emergency_EW) em_ns_ticks++;
            if (Emergency && Emergency_EW)  em_ew_ticks++;
            if (!prev_lost && Camera_Lost && (m_night || m_ped || m_em)) flags_dropped++;
            prev_lost = Camera_Lost;
        end
    end

    /********** STIMULUS **********/
    task automatic wait_ticks(input int unsigned n);
        repeat (n) @(negedge Clock);
    endtask

    task automatic pulse(input logic [7:0] b);            // One "byte arrived" pulse, exactly one clock tick wide.
        @(negedge Clock);
        Rx_Data = b;  Rx_Valid = 1'b1;
        if (is_good(b)) good_seen++; else garbage_seen++;
        @(negedge Clock);
        Rx_Valid = 1'b0;
    endtask

    logic [15:0] lfsr = 16'h1D2B;
    function automatic logic [15:0] next_rand(input logic [15:0] x);
        next_rand = {x[14:0], x[15] ^ x[13] ^ x[12] ^ x[10]};
    endfunction

    initial begin
        $dumpfile("sim/watchdog.vcd");
        $dumpvars(0, tb_watchdog);

        wait_ticks(50);                                   // Power-up, nothing received: must be on fallback.

        pulse(8'h0D);  wait_ticks(100);                   // NS=3 EW=1
        pulse(8'h04);  wait_ticks(100);                   // NS=1 EW=0
        pulse(8'h0E);  wait_ticks(100);                   // NS=3 EW=2

        for (int i = 0; i < 20; i++) begin                // Steady camera, a byte every 0.5 s: must never fall back.
            pulse(8'(i % 16));
            wait_ticks(TB_FREQ / 2);
        end

        wait_ticks(TIMEOUT_CYCLES + 50);                  // Silence: falls back at exactly 3 s.

        for (int i = 0; i < 10; i++) begin                // Only garbage bytes (upper nibble not 0): must STAY on fallback.
            pulse(8'h40 | 8'(i));  wait_ticks(40);      // bit6 without bit7 = garbage (also 0x70, 0x7F...)
            pulse(8'h7F);          wait_ticks(40);
        end

        pulse(8'hFF);  wait_ticks(20);                    // Emergency byte with all flags set is good (bit7 set): EW emergency + night + ped.
        pulse(8'hBF);  wait_ticks(20);                    // NS emergency + night + ped.
        pulse(8'h2A);  wait_ticks(20);                    // night only.
        pulse(8'h13);  wait_ticks(20);                    // ped only.
        pulse(8'hC5);  wait_ticks(TIMEOUT_CYCLES + 40);   // Flags set, then silence: every flag must drop to 0 with the timeout.

        pulse(8'h0F);  wait_ticks(TIMEOUT_CYCLES - 4);    // Good byte: alive again (NS=3 EW=3). Wait until just before expiry...
        pulse(8'h08);  wait_ticks(TIMEOUT_CYCLES - 4);    // ...refresh just in time (NS=2 EW=0): must never have fallen back...
        pulse(8'h01);  wait_ticks(TIMEOUT_CYCLES + 20);   // ...and again, then let it expire.

        pulse(8'h0C);  wait_ticks(150);                   // Good byte (NS=3 EW=0), then a garbage byte halfway:
        pulse(8'h4C);  wait_ticks(TIMEOUT_CYCLES + 20);   //   the garbage must neither change the levels nor restart the timer.

        for (int i = 0; i < 600; i++) begin               // Random bytes (good and garbage) with random gaps, 1..~4 s.
            lfsr = next_rand(lfsr);
            pulse(lfsr[7:0]);
            wait_ticks(1 + (lfsr[15:8] * 3 + lfsr[3:0]));
        end
        wait_ticks(TIMEOUT_CYCLES + 50);

        begin : verdict
            int unsigned combos;
            combos = 0;
            for (int i = 0; i < 16; i++) combos += combo_seen[i];
            if (errors == 0 && lost_to_alive >= 5 && alive_to_lost >= 5 && garbage_seen >= 30 && lost_ticks > 500 && alive_ticks > 500 && combos == 16
                && night_ticks > 200 && ped_ticks > 200 && em_ns_ticks > 100 && em_ew_ticks > 100 && flags_dropped >= 1)
                $display("PASS: watchdog correct on all %0d ticks: %0d fallbacks, %0d recoveries, %0d garbage bytes ignored, all 16 level pairs seen, flags follow/drop (TB_FREQ=%0d)",
                         ticks_checked, alive_to_lost, lost_to_alive, garbage_seen, TB_FREQ);
            else begin
                $display("FAIL: night/ped/emNS/emEW ticks=%0d/%0d/%0d/%0d, flags dropped on loss=%0d", night_ticks, ped_ticks, em_ns_ticks, em_ew_ticks, flags_dropped);
                $display("FAIL: errors=%0d, fallbacks=%0d, recoveries=%0d, garbage=%0d, lost ticks=%0d, alive ticks=%0d, level pairs seen=%0d/16 (TB_FREQ=%0d)",
                         errors, alive_to_lost, lost_to_alive, garbage_seen, lost_ticks, alive_ticks, combos, TB_FREQ);
            end
        end
        $finish;
    end

endmodule
