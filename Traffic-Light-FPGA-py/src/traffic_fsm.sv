`timescale 1ns / 1ps  // Simulation-only directive: "#1" in a testbench means 1 ns. Ignored when building for the FPGA.

// =====================================================================================
// Two-direction traffic light: green time depends on the "busy level" of each road, plus three special modes.
//
//   NS = North-South road, EW = East-West road. Each road has its own R / Y / G lamp
//   (1 = lamp lit), so the module has 6 lamp outputs, plus a Walk output for pedestrians.
//
//   NORMAL SEQUENCE, repeating forever (a "finite state machine" = a variable that holds the
//   current state, plus rules for which state comes next):
//
//     RED_BEFORE_NS -> NS_GREEN -> NS_YELLOW -> RED_BEFORE_EW -> EW_GREEN -> EW_YELLOW -> (back to start)
//          1 s        4..10 s        2 s            1 s          4..10 s        2 s
//
//   Green time = Base_Green_Sec + Green_Step_Sec * level, where "level" (0..3) is the busy level
//   of the road that is ABOUT TO GET the green:  level 0 -> 4 s,  1 -> 6 s,  2 -> 8 s,  3 -> 10 s.
//   The level is read ONCE, at the instant the green starts. Changing it during a green has no
//   effect until the next green, so a lamp never gets cut short or stretched in the middle.
//
//   Yellow and all-red never depend on the levels. Lamps depend only on the state, so two greens
//   at once is impossible whatever the inputs do. Both roads always get a green every round.
//   In RED_BEFORE_* both roads are red, so cars already in the junction can clear out.
//   The module powers up in RED_BEFORE_NS (everything red), then NS gets the first green.
//
//   THREE SPECIAL MODES (the inputs come from the watchdog, which sets them all to 0 when the camera
//   program is lost, so a dead sender can never leave a mode switched on):
//
//   PEDESTRIAN BUTTON (Ped_Request). A press (the rising edge of the input) is remembered. After the
//     next yellow, instead of going straight on, both roads stay red for Walk_Sec seconds and the Walk
//     output is 1 (WALK_AFTER_NS / WALK_AFTER_EW), then the sequence goes on as usual. One press gives
//     exactly one walk phase. Presses are ignored in night mode.
//
//   EMERGENCY VEHICLE (Emergency, Emergency_EW = which road). That road gets green as fast as it is safe:
//     if the other road is green it goes to yellow at once (the yellow is never skipped), then all-red,
//     then the emergency road's green, which is HELD for as long as Emergency stays 1. Greens are only ever
//     entered from an all-red state. To protect against a stuck input, the hold ends after
//     Emergency_Max_Sec seconds; the normal sequence resumes and the input is ignored until it has been 0 once.
//     Emergency beats night mode and a running walk phase.
//
//   NIGHT MODE (Night). The light is not shut down in the middle of a green: the sequence runs on to the
//     next all-red, and then NIGHT starts: NS shows a flashing yellow, EW a flashing red (1 Hz, both
//     lit at the same moment), no green anywhere. When Night goes back to 0, the light goes through all-red
//     and then the normal sequence starts again.
//
//   The numbers above are only the defaults: they are parameters you can change.
// =====================================================================================
module traffic_fsm #(
    parameter int unsigned Clock_Frequency = 27_000_000,  // Ticks per second (the Nano 20K clock is 27 MHz). Compile-time setting like a template argument.
    parameter int unsigned Base_Green_Sec  = 4,           // Green length at level 0, in seconds (the minimum green).
    parameter int unsigned Green_Step_Sec  = 2,           // Extra seconds of green for each level step.
    parameter int unsigned Yellow_Sec      = 2,           // Length of each yellow.
    parameter int unsigned All_Red_Sec     = 1,           // Length of each "everything red" pause.
    parameter int unsigned Walk_Sec        = 6,           // Length of the pedestrian walk phase.
    parameter int unsigned Emergency_Max_Sec = 30         // Longest time an emergency vehicle can hold its green.
) (
    input  logic       Clock,                             // The clock tick signal (a wire that toggles 27 million times per second).
    input  logic [1:0] NS_Level,                          // How busy NS is: 0 (empty) .. 3 (very busy). 2-bit unsigned number.
    input  logic [1:0] EW_Level,                          // How busy EW is, same scale.
    input  logic       Night,                             // 1 = night mode requested.
    input  logic       Ped_Request,                       // Pedestrian button (level; a rising edge is one press).
    input  logic       Emergency,                         // 1 = an emergency vehicle needs a road.
    input  logic       Emergency_EW,                      // Which road: 0 = NS, 1 = EW (only looked at while Emergency = 1).
    output logic NS_R, NS_Y, NS_G,                        // North-South lamps (1 = lit).
    output logic EW_R, EW_Y, EW_G,                        // East-West lamps (1 = lit).
    output logic Walk                                     // 1 during the pedestrian walk phase (both roads red).
);

    /********** CONSTANTS **********/
    localparam int unsigned Green_Cycles_0 = (Base_Green_Sec + 0 * Green_Step_Sec) * Clock_Frequency;  // Green length in clock ticks for level 0..3. Seconds -> ticks is build-time arithmetic, like constexpr.
    localparam int unsigned Green_Cycles_1 = (Base_Green_Sec + 1 * Green_Step_Sec) * Clock_Frequency;  // Four fixed constants (not a multiplier circuit): the level just picks one.
    localparam int unsigned Green_Cycles_2 = (Base_Green_Sec + 2 * Green_Step_Sec) * Clock_Frequency;
    localparam int unsigned Green_Cycles_3 = (Base_Green_Sec + 3 * Green_Step_Sec) * Clock_Frequency;  // The longest green (step is never negative).
    localparam int unsigned Yellow_Cycles  = Yellow_Sec  * Clock_Frequency;
    localparam int unsigned All_Red_Cycles = All_Red_Sec * Clock_Frequency;
    localparam int unsigned Walk_Cycles    = Walk_Sec    * Clock_Frequency;
    localparam int unsigned Blink_Cycles   = Clock_Frequency / 2;                  // Night mode flashes at 1 Hz: lit for half a second, dark for half a second.
    localparam int unsigned Emergency_Max_Cycles = Emergency_Max_Sec * Clock_Frequency;

    // Longest timed state, so the counter below is wide enough for any of them.
    localparam int unsigned Max_Green_Or_Yellow = (Green_Cycles_3 >= Yellow_Cycles) ? Green_Cycles_3 : Yellow_Cycles;
    localparam int unsigned Max_Red_Or_Walk     = (Walk_Cycles >= All_Red_Cycles)   ? Walk_Cycles    : All_Red_Cycles;
    localparam int unsigned Max_Cycles          = (Max_Green_Or_Yellow >= Max_Red_Or_Walk) ? Max_Green_Or_Yellow : Max_Red_Or_Walk;
    localparam int unsigned Count_W = $clog2(Max_Cycles);  // Bits needed to count up to Max_Cycles (ceil(log2(x))).
    localparam int unsigned Blink_W = $clog2(Blink_Cycles + 1);
    localparam int unsigned Emergency_W = $clog2(Emergency_Max_Cycles + 1);

    /********** TYPES **********/
    typedef enum logic [3:0] {                            // Like a C/Java enum, but each name is a real 4-bit pattern.
        S_RED_BEFORE_NS = 4'd0,                           // Everything red, NS goes next.
        S_NS_GREEN      = 4'd1,
        S_NS_YELLOW     = 4'd2,
        S_RED_BEFORE_EW = 4'd3,                           // Everything red, EW goes next.
        S_EW_GREEN      = 4'd4,
        S_EW_YELLOW     = 4'd5,
        S_WALK_AFTER_NS = 4'd6,                           // Pedestrian phase after the NS yellow (everything red, Walk = 1).
        S_WALK_AFTER_EW = 4'd7,                           // Pedestrian phase after the EW yellow.
        S_NIGHT         = 4'd8                            // Flashing night mode. Values 9..15 are unused on purpose.
    } state_t;

    /********** STATE (the module's only memory) **********/
    // Power-up values come from initializers (honored by FPGA synthesis), same as traffic_light.sv, so no reset pin yet.
    state_t             state = S_RED_BEFORE_NS;                       // Current state. Starts all-red.
    logic [Count_W-1:0] count = Count_W'(All_Red_Cycles - 1);          // Ticks left in this state, counting down to 0.
    logic               ped_pending = 1'b0;                            // A pedestrian pressed the button and has not had a walk phase yet.
    logic               em_ew_before = 1'b0;                           // Emergency_EW one tick ago, to see the road change.
    logic               ped_before  = 1'b0;                            // Ped_Request one tick ago, to see its rising edge.
    logic [Blink_W-1:0] blink_count = Blink_W'(Blink_Cycles - 1);      // Counts down the half seconds of night-mode flashing.
    logic               blink       = 1'b0;                            // 1 = flashing lamps lit.
    logic [Emergency_W-1:0] emergency_time = '0;                       // Ticks the Emergency input has been 1 in a row (stops at the maximum).

    /********** EMERGENCY, AFTER THE TIME LIMIT **********/
    // Emergency_Max_Sec after it started, an emergency input that is still 1 is ignored until it has been 0 once.
    logic emergency_allowed;
    logic emergency_ns, emergency_ew;
    assign emergency_allowed = (emergency_time != Emergency_W'(Emergency_Max_Cycles));
    assign emergency_ns = Emergency && emergency_allowed && !Emergency_EW;   // An emergency vehicle needs NS.
    assign emergency_ew = Emergency && emergency_allowed &&  Emergency_EW;   // An emergency vehicle needs EW.

    /********** LENGTH OF A STATE **********/
    // Returns the value to load into "count" when entering a state: its length in ticks minus 1,
    // because the counter counts down to 0 inclusive. A pure function: same input -> same output, no memory.
    // For a green state the length comes from the busy level of the road that is getting the green.
    function automatic logic [Count_W-1:0] green_reload(input logic [1:0] level);
        case (level)
            2'd0:    green_reload = Count_W'(Green_Cycles_0 - 1);
            2'd1:    green_reload = Count_W'(Green_Cycles_1 - 1);
            2'd2:    green_reload = Count_W'(Green_Cycles_2 - 1);
            default: green_reload = Count_W'(Green_Cycles_3 - 1);   // Level 3 (the only value left).
        endcase
    endfunction

    function automatic logic [Count_W-1:0] reload_value(input state_t s, input logic [1:0] ns_level, input logic [1:0] ew_level);
        case (s)
            S_NS_GREEN:               reload_value = green_reload(ns_level);   // NS is about to get green: use NS's level.
            S_EW_GREEN:               reload_value = green_reload(ew_level);   // EW is about to get green: use EW's level.
            S_NS_YELLOW, S_EW_YELLOW: reload_value = Count_W'(Yellow_Cycles  - 1);   // Fixed, camera never matters.
            S_WALK_AFTER_NS, S_WALK_AFTER_EW: reload_value = Count_W'(Walk_Cycles - 1);
            default:                  reload_value = Count_W'(All_Red_Cycles - 1);   // Both "everything red" states (and night: its counter is not used).
        endcase
    endfunction

    /********** NEXT STATE **********/
    // Which state follows the current one when its time is up. Special modes only ever change WHERE the sequence goes
    // next; a green is always entered from an all-red state, and the lamps depend only on the state.
    state_t next_state;                                   // Not memory: just "the state that follows the current one", recomputed whenever something changes.
    logic   walk_next;                                    // After this yellow, give the pedestrians their walk phase.
    assign walk_next = ped_pending && !emergency_ns && !emergency_ew && !Night;

    always_comb begin                                     // Combinational block: like a formula that is always up to date, not a step in a program.
        case (state)
            S_RED_BEFORE_NS: begin
                if (emergency_ew)      next_state = S_EW_GREEN;    // Already all red: EW can go at once.
                else if (emergency_ns) next_state = S_NS_GREEN;
                else if (Night)        next_state = S_NIGHT;
                else                   next_state = S_NS_GREEN;
            end
            S_NS_GREEN:  next_state = S_NS_YELLOW;
            S_NS_YELLOW: begin
                if (emergency_ns)      next_state = S_RED_BEFORE_NS;   // NS needs another green: through all-red, back to NS.
                else if (walk_next)    next_state = S_WALK_AFTER_NS;
                else                   next_state = S_RED_BEFORE_EW;
            end
            S_RED_BEFORE_EW: begin
                if (emergency_ns)      next_state = S_NS_GREEN;
                else if (emergency_ew) next_state = S_EW_GREEN;
                else if (Night)        next_state = S_NIGHT;
                else                   next_state = S_EW_GREEN;
            end
            S_EW_GREEN:  next_state = S_EW_YELLOW;
            S_EW_YELLOW: begin
                if (emergency_ew)      next_state = S_RED_BEFORE_EW;
                else if (walk_next)    next_state = S_WALK_AFTER_EW;
                else                   next_state = S_RED_BEFORE_NS;
            end
            S_WALK_AFTER_NS: next_state = S_RED_BEFORE_EW;
            S_WALK_AFTER_EW: next_state = S_RED_BEFORE_NS;
            default:         next_state = S_RED_BEFORE_NS; // S_NIGHT (handled separately in the sequencer) and unused codes (e.g. after a glitch): recover into the all-red state.
        endcase
    end

    /********** EARLY LEAVE AND HOLD **********/
    // The emergency vehicle's road is waiting for a road that is green or in a walk phase: end that state now
    // (a green still goes through its full yellow). And the emergency vehicle's own green is held.
    logic leave_early, hold_green;
    assign leave_early = (state == S_NS_GREEN && emergency_ew) || (state == S_EW_GREEN && emergency_ns)
                      || ((state == S_WALK_AFTER_NS || state == S_WALK_AFTER_EW) && (emergency_ns || emergency_ew));
    assign hold_green  = (state == S_NS_GREEN && emergency_ns) || (state == S_EW_GREEN && emergency_ew);

    /********** SEQUENCER **********/
    always_ff @(posedge Clock) begin                      // Runs on every rising clock tick, like an interrupt fired 27 million times a second.
        // Pedestrian button: the rising edge of the input is one press. (Set last in this block, so a press is never lost.)
        ped_before <= Ped_Request;
        em_ew_before <= Emergency_EW;
        if (state == S_NIGHT) ped_pending <= 1'b0;        // Presses are ignored in night mode.

        // Night-mode flashing: toggles twice a second. Always running; only night mode shows it.
        if (blink_count == '0) begin
            blink_count <= Blink_W'(Blink_Cycles - 1);
            blink       <= !blink;
        end else begin
            blink_count <= blink_count - 1'b1;
        end

        // How long the Emergency input has been 1 (a 0 resets it, and so does a change of road: that is a different vehicle).
        if (!Emergency || Emergency_EW != em_ew_before)       emergency_time <= '0;
        else if (emergency_time != Emergency_W'(Emergency_Max_Cycles)) emergency_time <= emergency_time + 1'b1;

        if (state == S_NIGHT) begin                       // Night has no timer: leave when it is over, or an emergency vehicle comes.
            if (!Night || emergency_ns || emergency_ew) begin
                state <= S_RED_BEFORE_NS;                 // Always through all-red.
                count <= Count_W'(All_Red_Cycles - 1);
            end
        end else if (count == '0 && hold_green) begin
            count <= reload_value(state, NS_Level, EW_Level);   // Emergency vehicle: stay green, start the green timer again.
        end else if (count == '0 || leave_early) begin    // Time is up in this state (or the emergency vehicle cannot wait)...
            state <= next_state;                          // ...move on. "<=" schedules the update for the end of this tick (all updates in a tick happen together).
            count <= reload_value(next_state, NS_Level, EW_Level);  // ...and start the new state's timer. The levels are read only here, at this one tick, so a level change mid-state is ignored.
            if (next_state == S_WALK_AFTER_NS || next_state == S_WALK_AFTER_EW) ped_pending <= 1'b0;   // This walk phase serves the press.
            if (next_state == S_NIGHT) begin              // Night starts: the flashing begins lit and its first half second is a whole one (the blink counter runs freely otherwise).
                blink       <= 1'b1;
                blink_count <= Blink_W'(Blink_Cycles - 1);
            end
        end else begin
            count <= count - 1'b1;                        // Otherwise just count down (like count-- in C).
        end

        if (Ped_Request && !ped_before && state != S_NIGHT) ped_pending <= 1'b1;   // A new press.
    end

    /********** OUTPUT DECODE **********/
    // The lamps depend ONLY on the current state. Everything defaults to RED, and each state then
    // turns on exactly one lamp for one road. Safety comes from this shape: there is no state in
    // which both roads are non-red (night mode excepted: flashing yellow for NS, flashing red for EW,
    // never a green), and the unused state codes fall through to "all red".
    always_comb begin
        NS_R = 1'b1;  NS_Y = 1'b0;  NS_G = 1'b0;          // Default: NS red.
        EW_R = 1'b1;  EW_Y = 1'b0;  EW_G = 1'b0;          // Default: EW red.
        Walk = 1'b0;
        case (state)
            S_NS_GREEN:  begin NS_R = 1'b0; NS_G = 1'b1; end   // NS leaves red, shows green (EW stays red).
            S_NS_YELLOW: begin NS_R = 1'b0; NS_Y = 1'b1; end
            S_EW_GREEN:  begin EW_R = 1'b0; EW_G = 1'b1; end
            S_EW_YELLOW: begin EW_R = 1'b0; EW_Y = 1'b1; end
            S_WALK_AFTER_NS, S_WALK_AFTER_EW: Walk = 1'b1;     // Both roads stay red.
            S_NIGHT: begin
                NS_R = 1'b0; NS_Y = blink;                     // NS: flashing yellow.
                EW_R = blink;                                  // EW: flashing red.
            end
            default:     ;                                     // Both RED_BEFORE states (and unused codes): keep the all-red defaults.
        endcase
    end

endmodule
