`timescale 1ns / 1ps  // Simulation time units: "#5" means 5 ns.

// =====================================================================================
// End-to-end testbench for traffic_top (Phase 3). Simulation only.
//
// A "fake PC" sends real serial bytes into the Uart_Rx pin (start bit, 8 bits, stop bit).
// The monitor only looks at the LAMPS and measures how long each green lasts, then checks
// the measured lengths against what the bytes said. Nothing inside the design is peeked at,
// so this tests the whole chain: uart_rx -> watchdog -> traffic_fsm -> pins.
//
// Time line (1 "second" = TB_FREQ clock ticks, baud rate scaled to match):
//     0 -  40 s  no bytes at all             -> fallback: every green 6 s
//    40 - 100 s  NS=3, EW=0  (byte 0x0C)     -> NS green 10 s, EW green 4 s
//                (every other byte is garbage 0x7F, which would give EW=3 if it were wrongly accepted;
//                 garbage = bit 6 set while bit 7 is clear)
//   100 - 140 s  NS=0, EW=2  (byte 0x02)     -> NS green 4 s,  EW green 8 s  (garbage 0x52 mixed in)
//   140 - 200 s  silence                     -> after 3 s the watchdog falls back: every green 6 s
//   200 - 260 s  NS=1, EW=3  (byte 0x07)     -> NS green 6 s,  EW green 10 s (camera comes back)
// A green that STARTS near a phase change is skipped (it may legitimately use either set of
// levels); every other green must be exactly right.
//
// Then two BOUNDARY tests pin down the 3-second timeout at the lamps. The test sends NS=0, EW=3
// (byte 0x03) until an NS green starts (it lasts exactly 4 s because NS=0), stops, and sends one
// last good byte at a chosen moment. The EW green starts exactly 7 s after the NS green did
// (4 s green + 2 s yellow + 1 s all-red), so whether that EW green is 10 s (levels still trusted)
// or 6 s (fallback) shows on which side of the 3 s limit the EW green started:
//   case A: last byte accepted ~3.8 s after the NS green start -> timeout ends ~6.8 s -> EW green at 7.0 s is on FALLBACK (6 s)
//   case B: last byte accepted ~4.1 s after the NS green start -> timeout ends ~7.1 s -> EW green at 7.0 s still TRUSTS the byte (10 s)
//
// Then the SPECIAL MODES through the same serial chain (byte bits: 7 emergency, 6 emergency road EW,
// 5 night, 4 pedestrian button): one press gives exactly one 6 s walk phase with both roads red;
// night mode flashes (and goes away when the camera is lost, because the watchdog drops every
// flag); an emergency vehicle gets its road's green and keeps it, and loses it when the camera is lost.
//
// Also checked on every tick:
//   - a green never shares the junction with a non-red lamp of the other road; outside night mode
//     each road shows exactly one lamp, and the Walk output only comes with both roads red
//   - a second copy of the design built with active-low lamps shows exactly the inverse
// =====================================================================================
module tb_traffic_top;

    parameter int unsigned TB_FREQ = 2000;                // Ticks per "second".
    localparam int unsigned BIT_TICKS = 20;               // Clock ticks per serial bit.
    localparam int unsigned BAUD      = TB_FREQ / BIT_TICKS;

    logic Clock = 1'b0;
    logic Uart_Rx = 1'b1;                                 // Line idles high.
    always #5 Clock = ~Clock;

    // Copy A: lamps active-high (1 = lit), easy to read. Copy B: active-low, like the real board.
    logic NS_R, NS_Y, NS_G, EW_R, EW_Y, EW_G, Walk;
    logic nNS_R, nNS_Y, nNS_G, nEW_R, nEW_Y, nEW_G, nWalk;

    traffic_top #(.Clock_Frequency(TB_FREQ), .Baud_Rate(BAUD), .Watchdog_Sec(3), .Lamps_Active_Low(1'b0)) dut (
        .Clock(Clock), .Uart_Rx(Uart_Rx),
        .NS_R(NS_R), .NS_Y(NS_Y), .NS_G(NS_G), .EW_R(EW_R), .EW_Y(EW_Y), .EW_G(EW_G), .Walk(Walk)
    );
    traffic_top #(.Clock_Frequency(TB_FREQ), .Baud_Rate(BAUD), .Watchdog_Sec(3), .Lamps_Active_Low(1'b1)) dut_n (
        .Clock(Clock), .Uart_Rx(Uart_Rx),
        .NS_R(nNS_R), .NS_Y(nNS_Y), .NS_G(nNS_G), .EW_R(nEW_R), .EW_Y(nEW_Y), .EW_G(nEW_G), .Walk(nWalk)
    );

    /********** FAKE PC **********/
    task automatic send_byte(input logic [7:0] d);        // Takes 10 bit-times.
        @(negedge Clock);
        Uart_Rx = 1'b0;  repeat (BIT_TICKS) @(negedge Clock);          // start bit
        for (int i = 0; i < 8; i++) begin
            Uart_Rx = d[i];  repeat (BIT_TICKS) @(negedge Clock);      // data bits, LSB first
        end
        Uart_Rx = 1'b1;  repeat (BIT_TICKS) @(negedge Clock);          // stop bit
    endtask

    task automatic wait_ticks(input int unsigned n);
        repeat (n) @(negedge Clock);
    endtask

    /********** MONITOR **********/
    int unsigned n = 0;                                   // Rising edges so far.
    always @(posedge Clock) n <= n + 1;

    int unsigned safety_errors = 0, polarity_errors = 0;
    int unsigned g_start_ns = 0, g_start_ew = 0;
    logic        prev_ns_g = 1'b0, prev_ew_g = 1'b0;
    bit          night_allowed = 1'b0;                    // The test sets this while it is testing night mode.
    logic        night_dark = 1'b0, prev_dark = 1'b0, prev_walk = 1'b0;
    int unsigned dark_count = 0, walk_rises = 0;

    // Log of every completed green: which road, when it started (in ticks), how long it lasted.
    int unsigned gl_road [0:511];                         // 0 = NS, 1 = EW
    int unsigned gl_start[0:511];
    int unsigned gl_len  [0:511];
    int unsigned gl_n = 0;

    always @(negedge Clock) begin
        if ($time > 0) begin
            // safety on copy A
            if (!(NS_R === 1'b1 || EW_R === 1'b1) && !(night_allowed && !NS_Y && !NS_G && !EW_Y && !EW_G)) begin   // (night's dark pause has no red lamp, by design)
                safety_errors++;
                if (safety_errors <= 5) $error("tick %0d: CONFLICT, neither road is red", n);
            end
            if ((NS_G && !(EW_R && !EW_Y)) || (EW_G && !(NS_R && !NS_Y)) || (NS_Y && !EW_R) || (EW_Y && !NS_R)) begin
                safety_errors++;
                if (safety_errors <= 5) $error("tick %0d: a green or yellow shares the junction with a non-red lamp", n);
            end
            if (Walk && !(NS_R && EW_R && !NS_Y && !EW_Y)) begin
                safety_errors++;
                if (safety_errors <= 5) $error("tick %0d: Walk while a road is not red", n);
            end
            if ((NS_R + NS_Y + NS_G) != 1 || (EW_R + EW_Y + EW_G) != 1) begin
                // Only night mode may do this: NS yellow and EW red flash together, everything else dark.
                if (!(night_allowed && !NS_R && !NS_G && !EW_Y && !EW_G && NS_Y === EW_R)) begin
                    safety_errors++;
                    if (safety_errors <= 5) $error("tick %0d: a road does not show exactly one lamp", n);
                end
            end
            if (nWalk !== Walk) begin
                polarity_errors++;
                if (polarity_errors <= 5) $error("tick %0d: Walk differs between the two copies (it is active-high in both)", n);
            end
            night_dark = (!NS_R && !NS_Y && !NS_G && !EW_R && !EW_Y && !EW_G);
            if (night_dark && !prev_dark) dark_count++;
            prev_dark = night_dark;
            if (Walk && !prev_walk) walk_rises++;
            prev_walk = Walk;
            // copy B must be the exact inverse of copy A
            if ({nNS_R, nNS_Y, nNS_G, nEW_R, nEW_Y, nEW_G} !== ~{NS_R, NS_Y, NS_G, EW_R, EW_Y, EW_G}) begin
                polarity_errors++;
                if (polarity_errors <= 5) $error("tick %0d: active-low copy is not the inverse of the active-high copy", n);
            end
            // green lengths
            if (NS_G && !prev_ns_g) g_start_ns = n;
            if (!NS_G && prev_ns_g) begin gl_road[gl_n] = 0; gl_start[gl_n] = g_start_ns; gl_len[gl_n] = n - g_start_ns; gl_n++; end
            if (EW_G && !prev_ew_g) g_start_ew = n;
            if (!EW_G && prev_ew_g) begin gl_road[gl_n] = 1; gl_start[gl_n] = g_start_ew; gl_len[gl_n] = n - g_start_ew; gl_n++; end
            prev_ns_g = NS_G;
            prev_ew_g = EW_G;
        end
    end

    /********** STIMULUS **********/
    task automatic phase(input int unsigned from_s, input int unsigned to_s, input logic [7:0] good, input logic [7:0] garbage);
        // Bytes every 0.5 s: good, garbage, good, garbage, ...  (so a good byte arrives every 1 s).
        // Each byte takes 10 bit-times; the rest of the 0.5 s slot is idle.
        int unsigned slots;
        slots = (to_s - from_s) * 2;
        for (int i = 0; i < slots; i++) begin
            send_byte((i % 2 == 0) ? good : garbage);
            wait_ticks(TB_FREQ / 2 - 10 * BIT_TICKS);
        end
    endtask

    /********** BACKGROUND FEEDER (used by the boundary tests): one good byte every 0.5 s while "feeding" is 1 **********/
    logic       feeding   = 1'b0;
    logic [7:0] feed_byte = 8'h00;
    initial begin : feeder
        forever begin
            if (feeding) begin
                send_byte(feed_byte);                                  // A byte already started always finishes.
                wait_ticks(TB_FREQ / 2 - 10 * BIT_TICKS);
            end else begin
                @(negedge Clock);
            end
        end
    end

    int unsigned boundary_errors = 0, boundary_checked = 0;

    // Look in the green log for the EW green that started about 7 s after tick "ts" and check its length.
    task automatic check_ew_green(input int unsigned ts, input int unsigned want_s, input string what);
        bit found;
        found = 1'b0;
        for (int i = 0; i < gl_n; i++) begin
            if (gl_road[i] == 1 && gl_start[i] >= ts + (68 * TB_FREQ) / 10 && gl_start[i] <= ts + (72 * TB_FREQ) / 10) begin
                found = 1'b1;
                boundary_checked++;
                if (gl_len[i] != want_s * TB_FREQ) begin
                    boundary_errors++;
                    $error("boundary %s: EW green lasted %0d ticks, expected %0d s = %0d ticks", what, gl_len[i], want_s, want_s * TB_FREQ);
                end
            end
        end
        if (!found) begin
            boundary_errors++;
            $error("boundary %s: no EW green found about 7 s after the NS green start", what);
        end
    endtask

    task automatic boundary_case(input int unsigned last_byte_after_ticks, input int unsigned want_ew_s, input string what);
        int unsigned ts;
        feed_byte = 8'h03;  feeding = 1'b1;                            // NS=0, EW=3, every 0.5 s.
        wait_ticks(TB_FREQ);                                           // Make sure at least one byte has been accepted.
        @(posedge NS_G);                                               // An NS green starts now (4 s long, since NS=0).
        ts = n;
        feeding = 1'b0;                                                // No more automatic bytes.
        wait_ticks(last_byte_after_ticks);
        send_byte(8'h03);                                              // The one last good byte, at the chosen moment.
        @(posedge EW_Y);                                               // Wait for the EW green to finish...
        wait_ticks(3);                                                 // ...and for the monitor to log it.
        check_ew_green(ts, want_ew_s, what);
    endtask

    /********** SPECIAL MODES, THROUGH THE SERIAL CHAIN **********/
    int unsigned mode_errors = 0, mode_checks = 0;

    function automatic bit sig(input int sel);            // 0 NS green, 1 EW green, 2 NS yellow, 3 Walk, 4 night "dark" (every lamp off)
        case (sel)
            0: return NS_G;
            1: return EW_G;
            2: return NS_Y;
            3: return Walk;
            default: return night_dark;
        endcase
    endfunction

    task automatic mfail(input string msg);
        mode_errors++;
        $error("tick %0d: %s", n, msg);
    endtask

    task automatic wait_sig(input int sel, input int unsigned limit_ticks, input string what);
        int unsigned i;
        i = 0;
        while (!sig(sel) && i < limit_ticks) begin @(negedge Clock); i++; end
        mode_checks++;
        if (!sig(sel)) mfail({"timeout waiting for ", what});
    endtask

    task automatic hold_sig(input int sel, input int unsigned ticks_n, input string what);
        bit ok;
        ok = 1'b1;
        for (int unsigned i = 0; i < ticks_n && ok; i++) begin
            @(negedge Clock);
            if (!sig(sel)) begin mfail({"signal dropped too early: ", what}); ok = 1'b0; end
        end
        mode_checks++;
    endtask

    task automatic mode_tests();
        int unsigned len, w0, d0;
        // --- Pedestrian button: pressed for 1.5 s (3 bytes, the level stays), then released ---
        feed_byte = 8'h00;  feeding = 1'b1;
        wait_ticks(TB_FREQ);
        @(posedge NS_G);
        wait_ticks(TB_FREQ);
        w0 = walk_rises;
        feed_byte = 8'h10;  wait_ticks(3 * TB_FREQ / 2);  feed_byte = 8'h00;
        wait_sig(3, 16 * TB_FREQ, "the walk phase after the button press");
        len = 0;
        while (Walk) begin @(negedge Clock); len++; end
        mode_checks++;
        if (len != 6 * TB_FREQ) mfail($sformatf("walk phase lasted %0d ticks, expected %0d", len, 6 * TB_FREQ));
        wait_ticks(35 * TB_FREQ);                         // Another two rounds: no second walk phase from one press.
        mode_checks++;
        if (walk_rises - w0 != 1) mfail($sformatf("%0d walk phases from one press", walk_rises - w0));

        // --- Night mode ---
        night_allowed = 1'b1;
        d0 = dark_count;
        feed_byte = 8'h20;
        wait_sig(4, 30 * TB_FREQ, "night mode (all lamps dark in the flashing pause)");
        wait_ticks(6 * TB_FREQ);
        mode_checks++;
        if (dark_count - d0 < 5) mfail($sformatf("only %0d dark pauses in night mode", dark_count - d0));
        feeding = 1'b0;                                   // The camera program dies while night mode is on...
        wait_ticks(4 * TB_FREQ);                          // ...3 s later the watchdog drops the night flag.
        wait_sig(0, 4 * TB_FREQ, "a normal NS green after the camera was lost in night mode");
        night_allowed = 1'b0;

        // --- Emergency vehicle on NS ---
        feed_byte = 8'h80;  feeding = 1'b1;               // Emergency, NS, levels 0/0.
        wait_ticks(TB_FREQ);
        wait_sig(0, 14 * TB_FREQ, "NS green for the NS emergency");
        hold_sig(0, 14 * TB_FREQ, "NS green held during the NS emergency");
        feeding = 1'b0;                                   // Camera lost: the emergency must end.
        wait_sig(2, 20 * TB_FREQ, "the emergency green ending (NS yellow) after the camera was lost");

        // --- Emergency vehicle on EW (bit 6), with the camera feeding normally ---
        feed_byte = 8'hC0;  feeding = 1'b1;
        wait_sig(1, 20 * TB_FREQ, "EW green for the EW emergency");
        hold_sig(1, 14 * TB_FREQ, "EW green held during the EW emergency");
        feed_byte = 8'h00;                                // Emergency over: the green is released.
        wait_ticks(11 * TB_FREQ);
        mode_checks++;
        if (EW_G) mfail("EW green still lit 11 s after the emergency ended");
        feeding = 1'b0;
        wait_ticks(TB_FREQ);
    endtask

    /********** EXPECTED GREEN LENGTH PER WINDOW **********/
    // Windows are in whole seconds: start_from <= green start < start_to. Lengths in seconds for NS and EW.
    // (Four parallel arrays, because Icarus Verilog cannot do unpacked structs.) Times are in tenths of a second.
    int unsigned win_from [5];
    int unsigned win_to   [5];
    int unsigned win_ns   [5];                            // Expected NS green length, seconds.
    int unsigned win_ew   [5];                            // Expected EW green length, seconds.
    int unsigned checked_ns [5], checked_ew [5];
    int unsigned wrong = 0;

    initial begin
        win_from[0] =    0;  win_to[0] =  390;  win_ns[0] =  6;  win_ew[0] =  6;   // no data: fallback
        win_from[1] =  415;  win_to[1] =  990;  win_ns[1] = 10;  win_ew[1] =  4;   // NS=3, EW=0
        win_from[2] = 1015;  win_to[2] = 1390;  win_ns[2] =  4;  win_ew[2] =  8;   // NS=0, EW=2
        win_from[3] = 1435;  win_to[3] = 1990;  win_ns[3] =  6;  win_ew[3] =  6;   // silence: fallback again
        win_from[4] = 2015;  win_to[4] = 2590;  win_ns[4] =  6;  win_ew[4] = 10;   // NS=1, EW=3
        for (int w = 0; w < 5; w++) begin checked_ns[w] = 0; checked_ew[w] = 0; end
    end

    initial begin
        wait_ticks(40 * TB_FREQ);                         // 0-40 s: silence
        phase(40, 100, 8'h0C, 8'h7F);                     // 40-100 s
        phase(100, 140, 8'h02, 8'h52);                    // 100-140 s
        wait_ticks(60 * TB_FREQ);                         // 140-200 s: silence
        phase(200, 260, 8'h07, 8'h74);                    // 200-260 s
        wait_ticks(2 * TB_FREQ);

        boundary_case(37 * TB_FREQ / 10, 6,  "A (last byte 3.7 s after NS green start: expect fallback)");
        boundary_case(40 * TB_FREQ / 10, 10, "B (last byte 4.0 s after NS green start: expect byte still trusted)");
        feeding = 1'b0;
        wait_ticks(TB_FREQ);

        mode_tests();

        for (int i = 0; i < gl_n; i++) begin
            for (int w = 0; w < 5; w++) begin
                if (gl_start[i] * 10 >= win_from[w] * TB_FREQ && gl_start[i] * 10 < win_to[w] * TB_FREQ) begin
                    int unsigned want;
                    want = (gl_road[i] == 0) ? win_ns[w] : win_ew[w];
                    if (gl_road[i] == 0) checked_ns[w]++; else checked_ew[w]++;
                    if (gl_len[i] != want * TB_FREQ) begin
                        wrong++;
                        if (wrong <= 8) $error("window %0d: %s green starting at %0d.%0d s lasted %0d ticks, expected %0d s = %0d ticks",
                                               w, gl_road[i] == 0 ? "NS" : "EW", gl_start[i] / TB_FREQ, (gl_start[i] % TB_FREQ) * 10 / TB_FREQ,
                                               gl_len[i], want, want * TB_FREQ);
                    end
                end
            end
        end

        begin : verdict
            bit enough;
            enough = 1'b1;
            for (int w = 0; w < 5; w++) if (checked_ns[w] < 2 || checked_ew[w] < 2) enough = 1'b0;   // Every window must really have been tested.
            if (wrong == 0 && safety_errors == 0 && polarity_errors == 0 && boundary_errors == 0 && boundary_checked == 2 && enough && mode_errors == 0 && mode_checks >= 12)
                $display("PASS: traffic_top correct end to end: %0d greens logged, fallback / 10-4 / 4-8 / fallback / 6-10 windows all right, 3 s timeout boundary ok, polarity ok, pedestrian / night / emergency modes ok (TB_FREQ=%0d, BAUD=%0d)", gl_n, TB_FREQ, BAUD);
            else
                $display("FAIL: mode errors=%0d (checks %0d); wrong greens=%0d, safety=%0d, polarity=%0d, boundary errors=%0d (checked %0d/2), enough coverage=%b; checked NS/EW per window: %0d/%0d %0d/%0d %0d/%0d %0d/%0d %0d/%0d (TB_FREQ=%0d)",
                         mode_errors, mode_checks, wrong, safety_errors, polarity_errors, boundary_errors, boundary_checked, enough,
                         checked_ns[0], checked_ew[0], checked_ns[1], checked_ew[1], checked_ns[2], checked_ew[2],
                         checked_ns[3], checked_ew[3], checked_ns[4], checked_ew[4], TB_FREQ);
        end
        $finish;
    end

endmodule
