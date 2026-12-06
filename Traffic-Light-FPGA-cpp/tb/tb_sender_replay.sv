`timescale 1ns / 1ps  // Simulation time units: "#5" means 5 ns.

// =====================================================================================
// Replays bytes that the REAL camera/bin/sender (C++) wrote (recorded by camera/bin/capture_trace) into the
// simulated board, and checks the lamps. Simulation only.
//
//   camera/bin/capture_trace fake sim/trace_fake.txt
//   iverilog -g2012 -s tb_sender_replay -o sim/replay.vvp src/*.sv tb/tb_sender_replay.sv   (without traffic_light.sv)
//   vvp sim/replay.vvp +trace=sim/trace_fake.txt
//
// The trace file has one line per byte:  <milliseconds since the sender started> <hex byte>
// Time is scaled: 1 "second" = F clock ticks (F = 135000 instead of 27 million) and the baud rate is
// scaled by the same factor (576 instead of 115200). That keeps ALL ratios of the real system: 234
// clock ticks per serial bit, a byte every 0.5 s, a 3 s watchdog, 4-10 s greens. Only the simulation
// is 200x shorter.
//
// Check: like tb_traffic_top, only the LAMPS are watched. For every green, a model that knows the
// trace works out which level was in force when that green started and so how long it must last
// (4 s + 2 s * level, or the level-1 fallback = 6 s when the last byte is older than 3 s). A green that
// starts within 0.25 s of a change of that level is skipped, because either answer is fine there.
// Also checked on every tick: never two non-red roads, exactly one lamp per road.
// At the end the sender is silent for TAIL_S seconds so the watchdog fallback shows too.
// =====================================================================================
module tb_sender_replay;

    parameter int unsigned F      = 135_000;              // Ticks per "second".
    parameter int unsigned TAIL_S = 24;                   // Seconds of silence after the last byte (3 s timeout + one full round of the lights).
    localparam int unsigned BAUD      = 576;              // 115200 / 200.
    localparam int unsigned BIT_TICKS = 234;              // F / BAUD rounded down, same as uart_rx does for the real 27 MHz / 115200.
    localparam int unsigned MAXB      = 4096;

    logic Clock = 1'b0;
    logic Uart_Rx = 1'b1;
    always #5 Clock = ~Clock;

    logic NS_R, NS_Y, NS_G, EW_R, EW_Y, EW_G;

    traffic_top #(.Clock_Frequency(F), .Baud_Rate(BAUD), .Watchdog_Sec(3), .Lamps_Active_Low(1'b0)) dut (
        .Clock(Clock), .Uart_Rx(Uart_Rx),
        .NS_R(NS_R), .NS_Y(NS_Y), .NS_G(NS_G), .EW_R(EW_R), .EW_Y(EW_Y), .EW_G(EW_G)
    );

    /********** LOAD THE TRACE **********/
    int unsigned t_ms [MAXB];
    logic [7:0]  val  [MAXB];
    int unsigned nb = 0;
    string       trace_path;

    initial begin : load
        int fd, ms, rc;
        logic [7:0] b;
        if (!$value$plusargs("trace=%s", trace_path)) begin
            $display("FAIL: give the trace file with +trace=<file>");
            $finish;
        end
        fd = $fopen(trace_path, "r");
        if (fd == 0) begin
            $display("FAIL: cannot open %s", trace_path);
            $finish;
        end
        while (!$feof(fd) && nb < MAXB) begin
            rc = $fscanf(fd, "%d %h\n", ms, b);
            if (rc == 2) begin t_ms[nb] = ms; val[nb] = b; nb++; end
        end
        $fclose(fd);
    end

    /********** FAKE PC: play the bytes **********/
    int unsigned n = 0;                                   // Rising edges so far.
    always @(posedge Clock) n <= n + 1;

    task automatic send_byte(input logic [7:0] d);
        Uart_Rx = 1'b0;  repeat (BIT_TICKS) @(negedge Clock);
        for (int i = 0; i < 8; i++) begin
            Uart_Rx = d[i];  repeat (BIT_TICKS) @(negedge Clock);
        end
        Uart_Rx = 1'b1;  repeat (BIT_TICKS) @(negedge Clock);
    endtask

    int unsigned last_ms = 0;
    bit          done_sending = 1'b0;
    initial begin : player
        wait (nb > 0);
        for (int i = 0; i < nb; i++) begin
            while (n < (t_ms[i] * (F / 1000))) @(negedge Clock);   // Wait for this byte's moment.
            send_byte(val[i]);
        end
        last_ms = t_ms[nb - 1];
        done_sending = 1'b1;
    end

    /********** MODEL: which level was in force at time t? **********/
    function automatic int level_of(input int unsigned tms, input bit ns);
        int idx = -1;
        for (int i = 0; i < nb; i++) if (t_ms[i] <= tms) idx = i;     // Latest byte at or before t.
        if (idx < 0 || tms - t_ms[idx] >= 3000) return 1;             // Nothing yet, or older than 3 s: fallback level.
        if (val[idx][7:4] != 4'd0) return 1;                          // Not a valid byte (sender never does this).
        return ns ? int'(val[idx][3:2]) : int'(val[idx][1:0]);
    endfunction

    /********** MONITOR **********/
    int unsigned errors = 0, checked = 0, skipped = 0, fallback_after_stop = 0, safety_errors = 0;
    logic [10:0] lengths_seen = '0;                       // Bit k set = a green of k seconds was seen and was right.
    logic prev_ns_g = 1'b0, prev_ew_g = 1'b0;
    int unsigned ns_start = 0, ew_start = 0;

    task automatic check_green(input bit ns, input int unsigned start_tick, input int unsigned len_ticks);
        int unsigned s_ms = (start_tick / (F / 1000));    // Start of the green, in ms of sender time.
        int la = level_of(s_ms - 250, ns);
        int lb = level_of(s_ms + 250, ns);
        int unsigned want;
        if (la != lb) begin
            skipped++;
        end else begin
            want = (4 + 2 * la) * F;
            checked++;
            if (len_ticks == want) begin
                lengths_seen[4 + 2 * la] = 1'b1;
                if (done_sending && s_ms > last_ms + 3250 && la == 1) fallback_after_stop++;
            end else begin
                errors++;
                if (errors <= 8)
                    $error("%s green at %0d ms lasted %0.3f s, expected %0d s (level %0d)",
                           ns ? "NS" : "EW", s_ms, real'(len_ticks) / F, 4 + 2 * la, la);
            end
        end
    endtask

    always @(negedge Clock) if ($time > 0) begin
        if (NS_G && !prev_ns_g) ns_start = n;
        if (!NS_G && prev_ns_g) check_green(1'b1, ns_start, n - ns_start);
        if (EW_G && !prev_ew_g) ew_start = n;
        if (!EW_G && prev_ew_g) check_green(1'b0, ew_start, n - ew_start);
        prev_ns_g = NS_G;
        prev_ew_g = EW_G;

        if (!(NS_R === 1'b1 || EW_R === 1'b1) || (NS_R + NS_Y + NS_G) != 1 || (EW_R + EW_Y + EW_G) != 1) begin
            safety_errors++;
            if (safety_errors <= 5) $error("tick %0d: unsafe lamp pattern NS=%b%b%b EW=%b%b%b", n, NS_R, NS_Y, NS_G, EW_R, EW_Y, EW_G);
        end
    end

    /********** END **********/
    initial begin : finish
        wait (done_sending);
        repeat (TAIL_S * F) @(negedge Clock);
        if (errors == 0 && safety_errors == 0 && checked >= 4 && $countones(lengths_seen) >= 2 && fallback_after_stop >= 1)
            $display("PASS: sender trace '%s' (%0d bytes over %0.1f s) drove the board correctly: %0d greens checked, %0d near a change skipped, %0d fallback greens after the sender stopped, green lengths seen [%s%s%s%s] s",
                     trace_path, nb, real'(last_ms) / 1000.0, checked, skipped, fallback_after_stop,
                     lengths_seen[4] ? "4 " : "", lengths_seen[6] ? "6 " : "", lengths_seen[8] ? "8 " : "", lengths_seen[10] ? "10" : "");
        else
            $display("FAIL: %0d wrong greens, %0d safety errors, %0d checked (%0d skipped, %0d distinct lengths), %0d fallback greens after stop (need >= 4 checked, >= 2 distinct lengths, >= 1 fallback)", errors, safety_errors, checked, skipped, $countones(lengths_seen), fallback_after_stop);
        $finish;
    end

endmodule
