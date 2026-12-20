`timescale 1ns / 1ps

// =====================================================================================
// TEST 3: the whole chip (serial receiver + traffic light together).
// The test sends bytes into the Uart_Rx pin like the PC would, and measures with a stopwatch
// how long each green lamp stays on:   not busy = 4 s,   busy = 8 s.
// A slow 100 kHz clock and 1000 baud are used so the test is fast; seconds are the same.
// =====================================================================================
module tb_traffic_top;

    localparam int Clock_Frequency = 100_000;
    localparam int Baud_Rate       = 1000;
    localparam int Ticks_Per_Bit   = Clock_Frequency / Baud_Rate;

    logic Clock = 0;
    logic wire_to_chip = 1;
    always #5 Clock = ~Clock;

    // The pins are active-low: a lamp is ON when its pin is 0.
    logic pin_ns_red, pin_ns_yellow, pin_ns_green, pin_ew_red, pin_ew_yellow, pin_ew_green;

    traffic_top #(.Clock_Frequency(Clock_Frequency), .Baud_Rate(Baud_Rate)) chip_under_test (
        .Clock(Clock), .Uart_Rx(wire_to_chip),
        .NS_R(pin_ns_red), .NS_Y(pin_ns_yellow), .NS_G(pin_ns_green),
        .EW_R(pin_ew_red), .EW_Y(pin_ew_yellow), .EW_G(pin_ew_green)
    );

    // Send one byte on the wire: start bit, 8 data bits (bit 0 first), stop bit.
    task send_byte(input logic [7:0] byte_to_send);
        wire_to_chip = 0;
        repeat (Ticks_Per_Bit) @(posedge Clock);
        for (int bit_number = 0; bit_number < 8; bit_number = bit_number + 1) begin
            wire_to_chip = byte_to_send[bit_number];
            repeat (Ticks_Per_Bit) @(posedge Clock);
        end
        wire_to_chip = 1;
        repeat (Ticks_Per_Bit) @(posedge Clock);
    endtask

    // Wait for the next North-South green and measure how many seconds it stays on.
    task measure_ns_green(output real seconds);
        int ticks;
        ticks = 0;                                    // start counting from zero each time
        wait (pin_ns_green == 0);                     // green just turned on
        while (pin_ns_green == 0) begin
            @(posedge Clock);
            ticks = ticks + 1;
        end
        seconds = real'(ticks) / Clock_Frequency;
    endtask

    // Same for East-West.
    task measure_ew_green(output real seconds);
        int ticks;
        ticks = 0;
        wait (pin_ew_green == 0);
        while (pin_ew_green == 0) begin
            @(posedge Clock);
            ticks = ticks + 1;
        end
        seconds = real'(ticks) / Clock_Frequency;
    endtask

    int errors = 0;

    task check_seconds(input string which_green, input real measured, input real wanted);
        if (measured < wanted - 0.01 || measured > wanted + 0.01) begin
            errors = errors + 1;
            $display("FAIL: %s green lasted %f s, expected %f s", which_green, measured, wanted);
        end
    endtask

    // Safety rule, checked on every tick: the two greens are never on together.
    always @(posedge Clock) begin
        if (pin_ns_green == 0 && pin_ew_green == 0) begin
            errors = errors + 1;
            $display("FAIL: both greens are on");
        end
    end

    real ns_seconds, ew_seconds;

    initial begin
        // 1. No byte sent yet: nobody is busy, both greens 4 s.
        measure_ns_green(ns_seconds);   measure_ew_green(ew_seconds);
        check_seconds("NS (no byte yet)", ns_seconds, 4);
        check_seconds("EW (no byte yet)", ew_seconds, 4);

        // 2. Byte 2 = binary 10 = NS busy. NS green 8 s, EW green 4 s.
        send_byte(8'h02);
        measure_ns_green(ns_seconds);   measure_ew_green(ew_seconds);
        check_seconds("NS (NS busy)", ns_seconds, 8);
        check_seconds("EW (NS busy)", ew_seconds, 4);

        // 3. Byte 1 = binary 01 = EW busy. NS green 4 s, EW green 8 s.
        send_byte(8'h01);
        measure_ns_green(ns_seconds);   measure_ew_green(ew_seconds);
        check_seconds("NS (EW busy)", ns_seconds, 4);
        check_seconds("EW (EW busy)", ew_seconds, 8);

        // 4. Byte 3 = binary 11 = both busy. Both greens 8 s.
        send_byte(8'h03);
        measure_ns_green(ns_seconds);   measure_ew_green(ew_seconds);
        check_seconds("NS (both busy)", ns_seconds, 8);
        check_seconds("EW (both busy)", ew_seconds, 8);

        if (errors == 0) $display("PASS: tb_traffic_top");
        else             $display("FAIL: tb_traffic_top (%0d errors)", errors);
        $finish;
    end

    initial begin                      // safety net: stop if something hangs
        #300_000_000_000;
        $display("FAIL: tb_traffic_top timeout");
        $finish;
    end
endmodule
