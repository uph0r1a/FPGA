`timescale 1ns / 1ps  // Simulation-only directive.

// =====================================================================================
// Watchdog + level decoder, PHASE 3.
//
//   Takes the bytes from uart_rx, keeps the latest busy levels, and gives them to traffic_fsm.
//   If no GOOD byte arrives for Timeout_Sec seconds (camera program stopped, cable pulled, ...)
//   it stops trusting the old levels and reports Fallback_Level (1) for both roads instead,
//   which makes the light run plain fixed timing (every green 6 s) until bytes come back.
//
//   Byte format (must match protocol.py in the project folder):
//       bit 7 = emergency vehicle        bit 6 = which road it is on (0 = NS, 1 = EW; only with bit 7)
//       bit 5 = night mode               bit 4 = pedestrian button pressed
//       bits [3:2] = NS level (0..3)     bits [1:0] = EW level (0..3)
//   A byte with bit 6 set but bit 7 clear is garbage: it is ignored completely. It does NOT
//   change anything and does NOT count as "the camera is alive".
//   The four flags are "levels", not events: they stay as the last good byte said, and the sender repeats
//   them twice a second. When the camera is lost they all fall back to 0 (normal timing, no override):
//   a dead sender can never leave an emergency or night mode switched on.
//
//   At power-up no byte has been seen, so the fallback is active until the first good byte.
// =====================================================================================
module watchdog #(
    parameter int unsigned Clock_Frequency = 27_000_000,  // Ticks per second.
    parameter int unsigned Timeout_Sec     = 3,           // Silence longer than this = camera lost.
    parameter logic [1:0]  Fallback_Level  = 2'd1         // Level used for both roads while the camera is lost.
) (
    input  logic       Clock,
    input  logic [7:0] Rx_Data,                           // From uart_rx.
    input  logic       Rx_Valid,                          // From uart_rx: 1 for one tick per received byte.
    output logic [1:0] NS_Level,                          // To traffic_fsm.
    output logic [1:0] EW_Level,                          // To traffic_fsm.
    output logic       Camera_Lost,                       // 1 while the fallback is in use.
    output logic       Night,                             // Byte bit 5 (0 while the camera is lost).
    output logic       Ped_Request,                       // Byte bit 4: the pedestrian button is held down (0 while lost). traffic_fsm reacts to its rising edge.
    output logic       Emergency,                         // Byte bit 7 (0 while lost).
    output logic       Emergency_EW                       // Byte bit 6: 1 = the emergency vehicle is on the EW road, 0 = NS.
);

    localparam int unsigned Timeout_Cycles = Timeout_Sec * Clock_Frequency;
    localparam int unsigned Count_W        = $clog2(Timeout_Cycles + 1);   // +1 so the counter can hold Timeout_Cycles itself.

    logic [Count_W-1:0] remaining = '0;                   // Ticks left before we give up. 0 = already given up (also the power-up value).
    logic [1:0]         ns_q      = Fallback_Level;       // Latest levels from the camera.
    logic [1:0]         ew_q      = Fallback_Level;
    logic               night_q = 1'b0, ped_q = 1'b0, emergency_q = 1'b0, emergency_ew_q = 1'b0;   // Flags of the latest good byte.

    logic good;                                           // A byte arrived AND it is not "road bit set without the emergency bit".
    assign good = Rx_Valid && !(!Rx_Data[7] && Rx_Data[6]);

    always_ff @(posedge Clock) begin
        if (good) begin
            ns_q      <= Rx_Data[3:2];                    // Take the new levels...
            ew_q      <= Rx_Data[1:0];
            night_q        <= Rx_Data[5];
            ped_q          <= Rx_Data[4];
            emergency_q    <= Rx_Data[7];
            emergency_ew_q <= Rx_Data[6];
            remaining <= Count_W'(Timeout_Cycles);        // ...and restart the countdown.
        end else if (remaining != '0) begin
            remaining <= remaining - 1'b1;                // Silence: count down toward giving up.
        end
    end

    assign Camera_Lost = (remaining == '0);
    assign NS_Level    = Camera_Lost ? Fallback_Level : ns_q;   // "cond ? a : b" works as in C.
    assign EW_Level    = Camera_Lost ? Fallback_Level : ew_q;
    assign Night        = !Camera_Lost && night_q;        // Without a living camera there are no special modes.
    assign Ped_Request  = !Camera_Lost && ped_q;
    assign Emergency    = !Camera_Lost && emergency_q;
    assign Emergency_EW = emergency_ew_q;                 // Only looked at while Emergency is 1.

endmodule
