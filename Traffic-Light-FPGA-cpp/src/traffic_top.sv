`timescale 1ns / 1ps  // Simulation-only directive.

// =====================================================================================
// Top level: the whole chip, simulated by the virtual board. It only wires the pieces together:
//
//   Uart_Rx pin --> uart_rx --> watchdog --> traffic_fsm --> 6 lamp outputs + Walk output
//                    (bytes)   (levels and    (the light)
//                               mode flags, or
//                               fallback 1)
//
//   The six lamp outputs and Walk are plain "1 = lit" signals (active-high). The virtual board draws them
//   as the two traffic lights and as the board's six LEDs.
// =====================================================================================
module traffic_top #(
    parameter int unsigned Clock_Frequency = 27_000_000,  // Clock ticks per second (the virtual board runs it slower; times in seconds stay the same).
    parameter int unsigned Baud_Rate       = 115_200,     // Must match camera/sender.cpp (--baud).
    parameter int unsigned Watchdog_Sec    = 3            // Seconds of silence before falling back to level 1.
) (
    input  logic Clock,
    input  logic Uart_Rx,                                 // Serial line from the PC (the virtual board feeds it).
    output logic NS_R, NS_Y, NS_G,                        // North-South lamps, 1 = lit.
    output logic EW_R, EW_Y, EW_G,                        // East-West lamps, 1 = lit.
    output logic Walk                                     // Pedestrian "walk" signal, 1 = walk. Both roads are red while it is 1.
);

    /********** WIRES BETWEEN THE PIECES **********/
    logic [7:0] rx_data;                                  // Byte from the receiver.
    logic       rx_valid;                                 // Pulse: "rx_data is new".
    logic [1:0] ns_level, ew_level;                       // Levels handed to the light.
    /* verilator lint_off UNUSEDSIGNAL */
    logic       camera_lost;                              // 1 while on fallback timing. Only the virtual board reads it (to show the watchdog state), so the linter is told this is intentional.
    /* verilator lint_on UNUSEDSIGNAL */

    logic       night, ped_request, emergency, emergency_ew;   // Special-mode flags from the watchdog (all 0 while the camera is lost).

    /********** THE PIECES **********/
    uart_rx #(.Clock_Frequency(Clock_Frequency), .Baud_Rate(Baud_Rate)) u_rx (
        .Clock(Clock), .Rx(Uart_Rx), .Data(rx_data), .Valid(rx_valid)
    );

    watchdog #(.Clock_Frequency(Clock_Frequency), .Timeout_Sec(Watchdog_Sec), .Fallback_Level(2'd1)) u_wd (
        .Clock(Clock), .Rx_Data(rx_data), .Rx_Valid(rx_valid),
        .NS_Level(ns_level), .EW_Level(ew_level), .Camera_Lost(camera_lost),
        .Night(night), .Ped_Request(ped_request), .Emergency(emergency), .Emergency_EW(emergency_ew)
    );

    traffic_fsm #(.Clock_Frequency(Clock_Frequency)) u_fsm (
        .Clock(Clock), .NS_Level(ns_level), .EW_Level(ew_level),
        .Night(night), .Ped_Request(ped_request), .Emergency(emergency), .Emergency_EW(emergency_ew),
        .NS_R(NS_R), .NS_Y(NS_Y), .NS_G(NS_G),
        .EW_R(EW_R), .EW_Y(EW_Y), .EW_G(EW_G), .Walk(Walk)
    );

endmodule
