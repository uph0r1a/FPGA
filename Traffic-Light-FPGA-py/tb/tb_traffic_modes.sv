`timescale 1ns / 1ps

// =====================================================================================
// Self-checking testbench for the three special modes of traffic_fsm: pedestrian button, emergency
// vehicle, night mode. Simulation only.
//
// Two layers:
//   1. A MONITOR runs on every tick of every test (also the random stress test at the end). It knows the
//      rules from the spec, not from the module's code:
//        - lamps: a green never shares the junction with a non-red lamp of the other road; Walk only
//          with both roads red; outside night exactly one lamp per road; night = NS yellow and EW red
//          flash together, nothing else lit
//        - transitions: only the ones in the table below; so a green is entered ONLY from an all-red
//          state, a green always ends with its yellow, night is entered only from an all-red state
//        - lengths: every yellow is exactly Yellow_Sec, every all-red exactly All_Red_Sec, a walk phase
//          Walk_Sec (shorter only if an emergency vehicle cut it)
//   2. DIRECTED tests with exact expectations: one press gives one walk phase (also when the button is
//      held down), the emergency road gets its green quickly and keeps it, the 30 s limit works and
//      re-arms, night waits for the all-red and flashes, presses in night are ignored, and so on.
// =====================================================================================
module tb_traffic_modes;

    parameter int unsigned F = 100;                       // Ticks that count as "1 second".

    logic Clock = 1'b0;
    always #5 Clock = ~Clock;

    logic [1:0] ns_level = 2'd0, ew_level = 2'd0;
    logic night = 1'b0, ped = 1'b0, em = 1'b0, em_ew = 1'b0;
    logic NS_R, NS_Y, NS_G, EW_R, EW_Y, EW_G, Walk;

    traffic_fsm #(.Clock_Frequency(F), .Base_Green_Sec(4), .Green_Step_Sec(2), .Yellow_Sec(2), .All_Red_Sec(1),
                  .Walk_Sec(6), .Emergency_Max_Sec(30)) uut (
        .Clock(Clock), .NS_Level(ns_level), .EW_Level(ew_level),
        .Night(night), .Ped_Request(ped), .Emergency(em), .Emergency_EW(em_ew),
        .NS_R(NS_R), .NS_Y(NS_Y), .NS_G(NS_G), .EW_R(EW_R), .EW_Y(EW_Y), .EW_G(EW_G), .Walk(Walk)
    );

    // State numbers (written out on purpose, as in the spec).
    localparam int RBN = 0, NSG = 1, NSY = 2, RBE = 3, EWG = 4, EWY = 5, WKN = 6, WKE = 7, NGT = 8;

    /********** MONITOR **********/
    int unsigned errors = 0;
    int unsigned walks = 0, short_walks = 0, nights = 0, night_blinks = 0, em_ns_greens = 0, em_ew_greens = 0;
    int unsigned checked = 0;
    int prev = RBN;
    int unsigned run = 0;
    bit first_run = 1'b1;
    logic prev_ns_y = 1'b0;

    task automatic fail(input string msg);
        errors++;
        if (errors <= 10) $error("t=%0d ticks: %s (state %0d)", checked, msg, int'(uut.state));
    endtask

    function automatic bit legal(input int a, input int b);
        case (a)
            RBN: return b == NSG || b == EWG || b == NGT;
            NSG: return b == NSY;
            NSY: return b == RBE || b == WKN || b == RBN;
            RBE: return b == EWG || b == NSG || b == NGT;
            EWG: return b == EWY;
            EWY: return b == RBN || b == WKE || b == RBE;
            WKN: return b == RBE;
            WKE: return b == RBN;
            NGT: return b == RBN;
            default: return 1'b0;
        endcase
    endfunction

    always @(negedge Clock) if ($time > 0) begin
        int s;
        s = int'(uut.state);
        checked++;
        // lamps
        if (NS_G && !(EW_R && !EW_Y && !EW_G)) fail("NS green while EW is not plain red");
        if (EW_G && !(NS_R && !NS_Y && !NS_G)) fail("EW green while NS is not plain red");
        if (NS_Y && !EW_R) fail("NS yellow while EW is not red");
        if (EW_Y && !NS_R) fail("EW yellow while NS is not red");
        if (Walk != (s == WKN || s == WKE)) fail("Walk output does not match the walk states");
        if (Walk && !(NS_R && EW_R && !NS_Y && !EW_Y && !NS_G && !EW_G)) fail("Walk lit but not both roads plain red");
        if (s != NGT) begin
            if ((NS_R + NS_Y + NS_G) != 1 || (EW_R + EW_Y + EW_G) != 1) fail("outside night a road does not show exactly one lamp");
        end else begin
            if (NS_R || NS_G || EW_Y || EW_G || NS_Y !== EW_R) fail("night lamps wrong (want NS yellow and EW red flashing together, rest dark)");
            if (NS_Y && !prev_ns_y) night_blinks++;
        end
        prev_ns_y = NS_Y;
        // transitions and lengths
        if (s == prev) run++;
        else begin
            if (!legal(prev, s)) fail($sformatf("illegal transition %0d -> %0d", prev, s));
            if (!first_run) begin
                if ((prev == NSY || prev == EWY) && run != 2 * F) fail($sformatf("yellow lasted %0d ticks, expected %0d", run, 2 * F));
                if ((prev == RBN || prev == RBE) && run != 1 * F) fail($sformatf("all-red lasted %0d ticks, expected %0d", run, 1 * F));
                if (prev == WKN || prev == WKE) begin
                    if (run > 6 * F) fail("walk phase longer than Walk_Sec");
                    if (run < 6 * F) short_walks++;
                end
            end
            first_run = 1'b0;
            if (s == WKN || s == WKE) walks++;
            if (s == NGT) nights++;
            run = 1;
            prev = s;
        end
    end

    /********** HELPERS **********/
    task automatic ticks(input int unsigned n);
        repeat (n) @(negedge Clock);
    endtask

    task automatic wait_state(input int target, input int unsigned limit, input string what);   // Wait until the state is "target" (within "limit" ticks).
        int unsigned i;
        i = 0;
        while (int'(uut.state) != target && i < limit) begin @(negedge Clock); i++; end
        if (int'(uut.state) != target) fail($sformatf("timeout waiting for %s (state %0d)", what, target));
    endtask

    task automatic hold_state(input int target, input int unsigned n, input string what);   // The state must not change for n ticks.
        bit ok;
        ok = 1'b1;
        for (int unsigned i = 0; i < n && ok; i++) begin
            @(negedge Clock);
            if (int'(uut.state) != target) begin fail($sformatf("left state %0d too early: %s", target, what)); ok = 1'b0; end
        end
    endtask

    task automatic press(input int unsigned len);       // Button down for len ticks.
        @(negedge Clock); ped = 1'b1;
        ticks(len);
        ped = 1'b0;
    endtask

    task automatic sync(input int target);               // Just line the test up with the light: wait for the next time it enters "target".
        wait_state((target == NSG) ? ((int'(uut.state) == NSG) ? NSY : NSG) : ((int'(uut.state) == EWG) ? EWY : EWG), 40 * F, "sync");
        wait_state(target, 40 * F, "sync");
    endtask

    task automatic expect_count(input string what, input int unsigned got, input int unsigned want);
        #1;                                               // The monitor updates its counters at this same instant.
        if (got !== want) fail($sformatf("%s: %0d, expected %0d", what, got, want));
    endtask

    /********** DIRECTED TESTS + STRESS **********/
    logic [15:0] lfsr = 16'hACE1;
    function automatic logic [15:0] next_rand(input logic [15:0] x);
        next_rand = {x[14:0], x[15] ^ x[13] ^ x[12] ^ x[10]};
    endfunction

    int unsigned w0, g0, t0;

    initial begin
        $dumpfile("sim/traffic_modes.vcd");
        $dumpvars(0, tb_traffic_modes);

        /* ---- PEDESTRIAN ---- */
        sync(NSG);
        ticks(50);
        w0 = walks;
        press(20);                                        // One short press during NS green.
        wait_state(NSY, 12 * F, "NS yellow");
        wait_state(WKN, 3 * F, "walk after NS");          // Straight after the yellow, not after the all-red.
        hold_state(WKN, 6 * F - 3, "walk lasts Walk_Sec");
        wait_state(RBE, 5, "all-red after walk");
        sync(NSG);                                        // A full round later: still only one walk phase.
        expect_count("walk phases after 1 press and a full round", walks - w0, 1);

        w0 = walks;                                       // Press during the EW green: walk after the EW yellow.
        sync(EWG);
        ticks(30);  press(5);
        wait_state(EWY, 12 * F, "EW yellow");
        wait_state(WKE, 3 * F, "walk after EW");
        wait_state(RBN, 6 * F + 5, "all-red after walk EW");
        expect_count("walk phases (EW press)", walks - w0, 1);

        w0 = walks;                                       // Button held down for 40 s: still one walk phase (rising edge).
        sync(NSG);
        ticks(10);  press(40 * F);
        sync(NSG);
        expect_count("walk phases with the button held 40 s", walks - w0, 1);

        w0 = walks;                                       // A second press during the walk phase = one more walk phase later.
        sync(EWG);  ticks(10);  press(5);
        wait_state(WKE, 14 * F, "walk after EW");
        ticks(100);  press(5);
        wait_state(RBN, 6 * F, "all-red after walk EW");
        wait_state(NSG, 2 * F, "NS green");
        wait_state(WKN, 14 * F, "second walk after NS yellow");
        wait_state(RBE, 7 * F, "all-red");
        expect_count("two presses, two walk phases", walks - w0, 2);

        /* ---- EMERGENCY ---- */
        sync(EWG);
        ticks(100);
        @(negedge Clock); em = 1'b1; em_ew = 1'b0;        // NS emergency while EW is green: EW goes to yellow at once...
        ticks(3);
        if (int'(uut.state) != EWY) fail("EW green did not go to yellow at once for an NS emergency");
        wait_state(NSG, 3 * F + 5, "NS green for the emergency");   // ...2 s yellow + 1 s all-red, then NS green.
        hold_state(NSG, 15 * F, "NS green held while Emergency = 1");
        em = 1'b0;
        wait_state(NSY, 11 * F, "NS yellow after the emergency");
        sync(EWG);

        ticks(200);
        @(negedge Clock); em = 1'b1; em_ew = 1'b1;        // EW emergency while EW is green: just hold the green.
        hold_state(EWG, 20 * F, "EW green held for an EW emergency");
        em = 1'b0;
        wait_state(EWY, 11 * F, "EW yellow");
        sync(NSG);
        ticks(100);
        @(negedge Clock); em = 1'b1; em_ew = 1'b1;        // EW emergency while NS is green.
        ticks(3);
        if (int'(uut.state) != NSY) fail("NS green did not go to yellow at once for an EW emergency");
        wait_state(EWG, 3 * F + 5, "EW green for the emergency");
        hold_state(EWG, 12 * F, "EW green held");
        em = 1'b0;
        wait_state(EWY, 11 * F, "EW yellow");
        wait_state(RBN, 3 * F, "all red");
        ticks(F / 2);                                     // Emergency in the middle of an all-red: green right after it.
        @(negedge Clock); em = 1'b1; em_ew = 1'b0;
        wait_state(NSG, F, "NS green straight after the all-red");
        em = 1'b0;
        wait_state(NSY, 11 * F, "NS yellow");

        // Emergency during a walk phase: the walk is cut short and the emergency road gets its green.
        sync(NSG);  ticks(40);  press(5);
        wait_state(NSY, 12 * F, "NS yellow");
        wait_state(WKN, 3 * F, "walk");
        ticks(100);
        @(negedge Clock); em = 1'b1; em_ew = 1'b0;
        wait_state(NSG, F + 5, "NS green for the emergency during a walk");
        em = 1'b0;
        expect_count("walk phases cut short by an emergency", short_walks, 1);
        wait_state(NSY, 11 * F, "NS yellow");
        sync(EWG);

        // 30 s limit: a stuck Emergency input is ignored after Emergency_Max_Sec, until it has been 0 once.
        ticks(100);
        t0 = checked;
        @(negedge Clock); em = 1'b1; em_ew = 1'b0;
        wait_state(NSG, 3 * F + 5, "NS green for the emergency");
        wait_state(NSY, 45 * F, "the 30 s limit ends the held green");
        if (checked - t0 < 30 * F || checked - t0 > 41 * F) fail($sformatf("held green ended after %0d ticks, expected 30 s .. 40 s", checked - t0));
        wait_state(EWG, 5 * F, "EW green although the stuck input is still 1");
        ticks(F);
        em = 1'b0;  ticks(5);                             // Input goes to 0 once: it works again.
        @(negedge Clock); em = 1'b1; em_ew = 1'b0;
        wait_state(NSG, 14 * F, "NS green for the second emergency");
        hold_state(NSG, 12 * F, "second emergency is held again");
        em = 1'b0;
        sync(EWG);

        // The vehicle changes road while the input stays 1: a different vehicle, so the 30 s start again.
        sync(NSG);  ticks(50);
        @(negedge Clock); em = 1'b1; em_ew = 1'b0;
        wait_state(NSY, 45 * F, "the 30 s limit ends the NS emergency");
        wait_state(EWG, 5 * F, "EW green while the stuck NS input is ignored");
        @(negedge Clock); em_ew = 1'b1;                   // Input still 1, but now for EW (here EW is already green)...
        hold_state(EWG, 15 * F, "EW emergency held after the road changed");
        @(negedge Clock); em_ew = 1'b0;                   // ...and back to NS: it gets its own 30 s as well.
        wait_state(NSG, 5 * F, "NS green for the vehicle that changed back");
        hold_state(NSG, 12 * F, "NS emergency held again after a road change");
        em = 1'b0;
        wait_state(NSY, 11 * F, "NS yellow");
        sync(EWG);

        /* ---- NIGHT ---- */
        sync(NSG);
        ticks(50);
        t0 = nights;  g0 = night_blinks;
        @(negedge Clock); night = 1'b1;
        ticks(5);
        if (int'(uut.state) != NSG && int'(uut.state) != NSY) fail("night mode cut the running green short");
        wait_state(NGT, 12 * F + 6 * F, "night");
        ticks(F / 2 - 10);                                // The flashing starts lit and its first half second is a whole one...
        if (!NS_Y || !EW_R) fail("night mode did not start with the flashing lamps lit for a full half second");
        ticks(20);                                        // ...then the lamps go dark.
        if (NS_Y || EW_R) fail("the first night flash lasted longer than a half second");
        ticks(5 * F - (F / 2 + 10));                                     // 5 s of flashing = 5 blinks.
        expect_count("night entries", nights - t0, 1);
        if (night_blinks - g0 < 4) fail($sformatf("only %0d blinks in 5 s of night", night_blinks - g0));
        hold_state(NGT, 3 * F, "night stays on while Night = 1");
        press(10);                                        // A press in night is ignored...
        w0 = walks;
        @(negedge Clock); night = 1'b0;                   // ...night ends: through all-red, then the normal sequence.
        ticks(3);
        if (int'(uut.state) != RBN) fail("night did not end through all-red");
        wait_state(NSG, F + 5, "NS green after night");
        sync(EWG);  sync(NSG);
        expect_count("walk phases caused by a press during night", walks - w0, 0);

        // Emergency beats night; afterwards night comes back while Night is still 1.
        @(negedge Clock); night = 1'b1;
        wait_state(NGT, 20 * F, "night again");
        ticks(100);
        @(negedge Clock); em = 1'b1; em_ew = 1'b1;
        wait_state(EWG, F + 5, "EW green for an emergency in night");
        hold_state(EWG, 5 * F, "emergency green held in night mode");
        em = 1'b0;
        wait_state(NGT, 20 * F, "night comes back");
        night = 1'b0;
        wait_state(NSG, 2 * F, "normal again");

        // A press shortly before night starts is dropped (night ignores presses; it does not queue one).
        w0 = walks;
        ticks(10);  press(5);
        @(negedge Clock); night = 1'b1;
        wait_state(NGT, 20 * F, "night");
        expect_count("walk phases between a press and night starting", walks - w0, 0);   // Night is asked for: no walk phase before it.
        ticks(2 * F);  night = 1'b0;
        w0 = walks;
        sync(NSG); sync(EWG); sync(NSG);
        expect_count("walk phases for a press made before night", walks - w0, 0);

        /* ---- RANDOM STRESS: random flags and levels, the monitor checks every tick ---- */
        w0 = walks;  t0 = nights;  g0 = em_ns_greens;
        for (int i = 0; i < 1500; i++) begin
            lfsr = next_rand(lfsr);
            @(negedge Clock);
            ns_level = lfsr[1:0];  ew_level = lfsr[3:2];
            if (lfsr[7:4] == 4'd0) ped   = !ped;
            if (lfsr[11:8] == 4'd1) night = !night;
            if (lfsr[11:8] == 4'd2) em    = !em;
            if (lfsr[11:8] == 4'd3) em_ew = !em_ew;
            ticks(lfsr[15:12] * 8 + lfsr[3:0] * 3);
        end
        ped = 1'b0; night = 1'b0; em = 1'b0;
        ticks(60 * F);
        if (walks - w0 < 10 || nights - t0 < 5) fail($sformatf("stress test too tame: %0d walks, %0d nights", walks - w0, nights - t0));

        if (errors == 0)
            $display("PASS: traffic modes correct: %0d ticks monitored, %0d walk phases (%0d cut short), %0d night entries, %0d blinks (F=%0d)",
                     checked, walks, short_walks, nights, night_blinks, F);
        else
            $display("FAIL: %0d errors (F=%0d)", errors, F);
        $finish;
    end

endmodule
