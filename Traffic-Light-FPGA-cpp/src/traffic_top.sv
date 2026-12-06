`timescale 1ns / 1ps  // Simulation-only directive.

// =====================================================================================
// Top level, PHASE 3: the module that goes on the board. It only wires the pieces together:
//
//   Uart_Rx pin --> uart_rx --> watchdog --> traffic_fsm --> 6 lamp pins + Walk pin
//                    (bytes)   (levels and    (the light)
//                               mode flags, or
//                               fallback 1)
//
//   The 6 outputs drive the Tang Nano 20K's six onboard LEDs. Those LEDs are ACTIVE-LOW (a 0 on the
//   pin lights the LED; confirmed from Sipeed's flow_led example, which drives them with ~value).
//   That is what Lamps_Active_Low = 1 does: it flips every output on the way out, so the rest of the
//   design can think "1 = lamp lit". Pins: constraints/tang_nano_20k.cst.
// =====================================================================================
module traffic_top #(
    parameter int unsigned Clock_Frequency = 27_000_000,  // Board clock, ticks per second.
    parameter int unsigned Baud_Rate       = 115_200,     // Must match camera/sender.cpp (--baud).
    parameter int unsigned Watchdog_Sec    = 3,           // Seconds of silence before falling back to level 1.
    parameter bit          Lamps_Active_Low = 1'b1        // 1 = a 0 on the pin lights the LED.
) (
    input  logic Clock,
    input  logic Uart_Rx,                                 // Serial line from the PC (through the board's USB port).
    output logic NS_R, NS_Y, NS_G,                        // North-South lamps (pins).
    output logic EW_R, EW_Y, EW_G,                        // East-West lamps (pins).
    output logic Walk                                     // Pedestrian "walk" signal, ACTIVE-HIGH (1 = walk): for an external LED. Both roads are red while it is 1. Pin not assigned yet (see constraints file).
);

    /********** WIRES BETWEEN THE PIECES **********/
    logic [7:0] rx_data;                                  // Byte from the receiver.
    logic       rx_valid;                                 // Pulse: "rx_data is new".
    logic [1:0] ns_level, ew_level;                       // Levels handed to the light.
    /* verilator lint_off UNUSEDSIGNAL */
    logic       camera_lost;                              // 1 while on fallback timing. Not wired to any pin yet (all 6 LEDs show lamps), so the linter is told this is intentional.
    /* verilator lint_on UNUSEDSIGNAL */

    logic       night, ped_request, emergency, emergency_ew;   // Special-mode flags from the watchdog (all 0 while the camera is lost).

    logic ns_r, ns_y, ns_g, ew_r, ew_y, ew_g;             // Lamps as "1 = lit", before the polarity fix.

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
        .NS_R(ns_r), .NS_Y(ns_y), .NS_G(ns_g),
        .EW_R(ew_r), .EW_Y(ew_y), .EW_G(ew_g), .Walk(Walk)
    );

    /********** OUTPUT POLARITY **********/
    // XOR with 1 flips a bit, XOR with 0 leaves it alone: one line handles both LED types.
    assign {NS_R, NS_Y, NS_G, EW_R, EW_Y, EW_G} = {ns_r, ns_y, ns_g, ew_r, ew_y, ew_g} ^ {6{Lamps_Active_Low}};

endmodule
