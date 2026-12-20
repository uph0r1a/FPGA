`timescale 1ns / 1ps

// =====================================================================================
// TOP LEVEL: the module that goes on the board. It only connects the other two modules.
//
//   Uart_Rx pin --> uart_rx --> remember the busy bits --> traffic_fsm --> 6 LED pins
//
// What the PC sends: ONE byte, every half second.
//     bit 1 of the byte = 1 means "North-South is busy"
//     bit 0 of the byte = 1 means "East-West is busy"
//     (so the byte is 0, 1, 2 or 3)
//
// The pin names (Clock, Uart_Rx, NS_R ... EW_G) must match constraints/tang_nano_20k.cst.
// =====================================================================================
module traffic_top #(
    parameter int unsigned Clock_Frequency = 27_000_000,   // the board clock: 27 million ticks per second
    parameter int unsigned Baud_Rate       = 115_200       // must match the PC program
) (
    input  logic Clock,
    input  logic Uart_Rx,                    // wire from the PC (through the board's USB cable)
    output logic NS_R, NS_Y, NS_G,           // North-South LEDs
    output logic EW_R, EW_Y, EW_G            // East-West LEDs
);

    // ---- Signals (wires and memory) inside this module ----
    /* verilator lint_off UNUSEDSIGNAL */
    logic [7:0] received_byte;               // only the lowest 2 bits are used; the checker is told that is on purpose
    /* verilator lint_on UNUSEDSIGNAL */
    logic       received_byte_is_new;        // 1 for one tick each time a byte arrives

    logic ns_is_busy = 0;                    // remembered from the last byte (starts as "not busy")
    logic ew_is_busy = 0;

    logic ns_red_on, ns_yellow_on, ns_green_on;   // what the light wants: 1 = lamp should be lit
    logic ew_red_on, ew_yellow_on, ew_green_on;

    // ---- Part 1: the serial receiver ----
    uart_rx #(.Clock_Frequency(Clock_Frequency), .Baud_Rate(Baud_Rate)) serial_receiver (
        .Clock(Clock),
        .Serial_Line(Uart_Rx),
        .Received_Byte(received_byte),
        .Received_Byte_Is_New(received_byte_is_new)
    );

    // ---- Part 2: remember the busy bits from the newest byte ----
    always_ff @(posedge Clock) begin
        if (received_byte_is_new) begin
            ns_is_busy <= received_byte[1];
            ew_is_busy <= received_byte[0];
        end
    end

    // ---- Part 3: the traffic light ----
    traffic_fsm #(.Clock_Frequency(Clock_Frequency)) traffic_light (
        .Clock(Clock),
        .NS_Is_Busy(ns_is_busy),
        .EW_Is_Busy(ew_is_busy),
        .NS_R(ns_red_on), .NS_Y(ns_yellow_on), .NS_G(ns_green_on),
        .EW_R(ew_red_on), .EW_Y(ew_yellow_on), .EW_G(ew_green_on)
    );

    // ---- Part 4: the LEDs on the Tang Nano 20K light up when the pin is 0 ("active-low"),
    // so every lamp signal is flipped (~ means NOT) on its way to the pin.
    assign NS_R = ~ns_red_on;
    assign NS_Y = ~ns_yellow_on;
    assign NS_G = ~ns_green_on;
    assign EW_R = ~ew_red_on;
    assign EW_Y = ~ew_yellow_on;
    assign EW_G = ~ew_green_on;

endmodule
