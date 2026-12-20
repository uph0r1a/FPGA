`timescale 1ns / 1ps  // Simulation only: 1 time unit = 1 ns. The FPGA build ignores this line.

// =====================================================================================
// THE TRAFFIC LIGHT
//
// The light is a "state machine": at any moment it is in exactly ONE state, and when the
// time for that state is over it moves to the next state. There are 6 states, in a loop:
//
//   1. ALL_RED_THEN_NS   both roads red                         1 second
//   2. NS_GREEN          North-South green, East-West red       4 seconds (8 if NS is busy)
//   3. NS_YELLOW         North-South yellow, East-West red      2 seconds
//   4. ALL_RED_THEN_EW   both roads red                         1 second
//   5. EW_GREEN          East-West green, North-South red       4 seconds (8 if EW is busy)
//   6. EW_YELLOW         East-West yellow, North-South red      2 seconds
//   (then back to 1)
//
// NS = North-South road, EW = East-West road.
// The camera only says "busy" or "not busy". The light looks at that ONE time, at the moment
// a green starts. A green that is already on is never made longer or shorter.
// =====================================================================================
module traffic_fsm #(
    parameter int unsigned Clock_Frequency = 27_000_000   // clock ticks per second (the board has a 27 MHz clock)
) (
    input  logic Clock,
    input  logic NS_Is_Busy,                 // 1 = a lot of traffic on the North-South road
    input  logic EW_Is_Busy,                 // 1 = a lot of traffic on the East-West road
    output logic NS_R, NS_Y, NS_G,           // North-South lamps: Red, Yellow, Green (1 = lamp is on)
    output logic EW_R, EW_Y, EW_G            // East-West lamps:   Red, Yellow, Green (1 = lamp is on)
);

    // ---------------------------------------------------------------------------------
    // How long each state lasts, in SECONDS. Change these numbers to change the timing.
    // ---------------------------------------------------------------------------------
    localparam int unsigned Normal_Green_Seconds = 4;
    localparam int unsigned Busy_Green_Seconds   = 8;
    localparam int unsigned Yellow_Seconds       = 2;
    localparam int unsigned All_Red_Seconds      = 1;

    // The same lengths in clock ticks (seconds x ticks per second).
    localparam int unsigned Normal_Green_Ticks = Normal_Green_Seconds * Clock_Frequency;
    localparam int unsigned Busy_Green_Ticks   = Busy_Green_Seconds   * Clock_Frequency;
    localparam int unsigned Yellow_Ticks       = Yellow_Seconds       * Clock_Frequency;
    localparam int unsigned All_Red_Ticks      = All_Red_Seconds      * Clock_Frequency;

    // ---------------------------------------------------------------------------------
    // The 6 states. Each name is a number (0 to 5) stored in 3 bits.
    // ---------------------------------------------------------------------------------
    typedef enum logic [2:0] {
        STATE_ALL_RED_THEN_NS,   // 0
        STATE_NS_GREEN,          // 1
        STATE_NS_YELLOW,         // 2
        STATE_ALL_RED_THEN_EW,   // 3
        STATE_EW_GREEN,          // 4
        STATE_EW_YELLOW          // 5
    } light_state_t;

    // ---------------------------------------------------------------------------------
    // The only two things this module remembers.
    // ---------------------------------------------------------------------------------
    light_state_t current_state       = STATE_ALL_RED_THEN_NS;  // the light starts with everything red
    logic [31:0]  ticks_left_in_state = All_Red_Ticks;          // counts down to 1, then the state changes

    // ---------------------------------------------------------------------------------
    // Function 1: which state comes after a given state?
    // ---------------------------------------------------------------------------------
    function light_state_t state_after(input light_state_t this_state);
        if      (this_state == STATE_ALL_RED_THEN_NS) state_after = STATE_NS_GREEN;
        else if (this_state == STATE_NS_GREEN)        state_after = STATE_NS_YELLOW;
        else if (this_state == STATE_NS_YELLOW)       state_after = STATE_ALL_RED_THEN_EW;
        else if (this_state == STATE_ALL_RED_THEN_EW) state_after = STATE_EW_GREEN;
        else if (this_state == STATE_EW_GREEN)        state_after = STATE_EW_YELLOW;
        else                                          state_after = STATE_ALL_RED_THEN_NS;   // after EW_YELLOW, start over
    endfunction

    // ---------------------------------------------------------------------------------
    // Function 2: how many ticks does a given state last?
    // Only the two green states depend on the camera. Yellow and all-red never do.
    // ---------------------------------------------------------------------------------
    function logic [31:0] ticks_to_stay_in(input light_state_t this_state);
        if (this_state == STATE_NS_GREEN) begin
            if (NS_Is_Busy) ticks_to_stay_in = Busy_Green_Ticks;
            else            ticks_to_stay_in = Normal_Green_Ticks;
        end
        else if (this_state == STATE_EW_GREEN) begin
            if (EW_Is_Busy) ticks_to_stay_in = Busy_Green_Ticks;
            else            ticks_to_stay_in = Normal_Green_Ticks;
        end
        else if (this_state == STATE_NS_YELLOW || this_state == STATE_EW_YELLOW) begin
            ticks_to_stay_in = Yellow_Ticks;
        end
        else begin
            ticks_to_stay_in = All_Red_Ticks;      // both all-red states
        end
    endfunction

    // ---------------------------------------------------------------------------------
    // The clock. On EVERY clock tick (27 million times per second) this block runs once.
    // ("<=" means: change the value at the end of this tick.)
    // ---------------------------------------------------------------------------------
    always_ff @(posedge Clock) begin
        if (ticks_left_in_state == 1) begin
            // This was the last tick of the state: go to the next state and start its timer.
            // This is the ONLY place where the busy inputs are looked at.
            current_state       <= state_after(current_state);
            ticks_left_in_state <= ticks_to_stay_in(state_after(current_state));
        end
        else begin
            // Time is not over yet: count down by one.
            ticks_left_in_state <= ticks_left_in_state - 1;
        end
    end

    // ---------------------------------------------------------------------------------
    // The lamps. They depend ONLY on the current state (never on the camera directly).
    // First every lamp is set to "red on, yellow off, green off" for both roads,
    // then each state changes only the road that is allowed to go.
    // So there is no way for both roads to be green at the same time.
    // ---------------------------------------------------------------------------------
    always_comb begin
        NS_R = 1;  NS_Y = 0;  NS_G = 0;
        EW_R = 1;  EW_Y = 0;  EW_G = 0;

        if (current_state == STATE_NS_GREEN) begin
            NS_R = 0;  NS_G = 1;
        end
        if (current_state == STATE_NS_YELLOW) begin
            NS_R = 0;  NS_Y = 1;
        end
        if (current_state == STATE_EW_GREEN) begin
            EW_R = 0;  EW_G = 1;
        end
        if (current_state == STATE_EW_YELLOW) begin
            EW_R = 0;  EW_Y = 1;
        end
        // In the two ALL_RED states nothing changes: everything stays red.
    end

endmodule
