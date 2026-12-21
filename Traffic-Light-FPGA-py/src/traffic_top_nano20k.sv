`timescale 1ns / 1ps  // Simulation-only directive.

// =====================================================================================
// What is built for the Tang Nano 20K (build_oss.sh, or the Gowin IDE with this file as the top module).
//
// It is traffic_top with the Walk output left unconnected. The pedestrian "walk" signal needs a pin for an external
// LED, and no free pin has been confirmed for the Nano 20K yet (the pins in the constraints file come from Sipeed's
// official examples, and none of those examples is an output for this). The place-and-route tool refuses an output that
// has no pin, so this wrapper drops it. Everything else is unchanged, and the pedestrian button still works: both roads
// stay red for the walk time (it just looks like a long all-red on the six LEDs).
//
// When you have a pin: add   IO_LOC "Walk" <pin>;  to constraints/tang_nano_20k.cst, and use traffic_top as the
// top module instead of this file (build_oss.sh: change -top and drop this file from the list).
// =====================================================================================
module traffic_top_nano20k (
    input  logic Clock,
    input  logic Uart_Rx,
    output logic NS_R, NS_Y, NS_G,
    output logic EW_R, EW_Y, EW_G
);

    /* verilator lint_off UNUSEDSIGNAL */
    logic walk_unused;                                    // Walk has no pin yet.
    /* verilator lint_on UNUSEDSIGNAL */

    traffic_top u_top (
        .Clock(Clock), .Uart_Rx(Uart_Rx),
        .NS_R(NS_R), .NS_Y(NS_Y), .NS_G(NS_G),
        .EW_R(EW_R), .EW_Y(EW_Y), .EW_G(EW_G),
        .Walk(walk_unused)
    );

endmodule
