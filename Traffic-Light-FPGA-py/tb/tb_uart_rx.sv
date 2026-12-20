`timescale 1ns / 1ps

// =====================================================================================
// TEST 2: the serial receiver.
// The test plays the part of the PC: it wiggles the wire exactly like a real serial line
// (start bit, 8 data bits, stop bit) and checks that the right byte comes out.
// Uses the real board numbers: 27 MHz clock, 115200 baud.
// =====================================================================================
module tb_uart_rx;

    localparam int Clock_Frequency      = 27_000_000;
    localparam int Baud_Rate            = 115_200;
    localparam int Normal_Ticks_Per_Bit = Clock_Frequency / Baud_Rate;

    logic       Clock = 0;
    logic       wire_to_receiver = 1;       // the serial wire; 1 = idle
    logic [7:0] received_byte;
    logic       received_byte_is_new;

    always #18.5 Clock = ~Clock;            // about 27 MHz

    uart_rx #(.Clock_Frequency(Clock_Frequency), .Baud_Rate(Baud_Rate)) receiver_under_test (
        .Clock(Clock),
        .Serial_Line(wire_to_receiver),
        .Received_Byte(received_byte),
        .Received_Byte_Is_New(received_byte_is_new)
    );

    // Count the bytes the receiver reports, and remember the last one.
    int         bytes_received  = 0;
    logic [7:0] last_byte_received;
    always @(posedge Clock) begin
        if (received_byte_is_new) begin
            bytes_received     = bytes_received + 1;
            last_byte_received = received_byte;
        end
    end

    // Wait for a number of clock ticks.
    task wait_ticks(input int number_of_ticks);
        repeat (number_of_ticks) @(posedge Clock);
    endtask

    // Send one byte on the wire. ticks_per_bit lets us test senders that are a bit fast or slow.
    task send_byte(input logic [7:0] byte_to_send, input logic stop_bit_value, input int ticks_per_bit);
        wire_to_receiver = 0;                       // start bit
        wait_ticks(ticks_per_bit);
        for (int bit_number = 0; bit_number < 8; bit_number = bit_number + 1) begin
            wire_to_receiver = byte_to_send[bit_number];     // data bits, bit 0 first
            wait_ticks(ticks_per_bit);
        end
        wire_to_receiver = stop_bit_value;          // stop bit (1 = correct, 0 = deliberately wrong)
        wait_ticks(ticks_per_bit);
        wire_to_receiver = 1;                       // idle for two bit times before the next byte
        wait_ticks(ticks_per_bit * 2);
    endtask

    int errors = 0;
    int bytes_before;

    // Send a byte normally and check that exactly one new byte arrived, with the same value.
    task send_and_check(input logic [7:0] byte_to_send);
        bytes_before = bytes_received;
        send_byte(byte_to_send, 1, Normal_Ticks_Per_Bit);
        if (bytes_received != bytes_before + 1 || last_byte_received !== byte_to_send) begin
            errors = errors + 1;
            $display("FAIL: sent %02x but the receiver gave %02x (%0d new bytes)", byte_to_send, last_byte_received, bytes_received - bytes_before);
        end
    endtask

    // Send two bytes with a sender whose bit time is wrong by a few percent.
    task send_with_wrong_speed_and_check(input int ticks_per_bit);
        bytes_before = bytes_received;
        send_byte(8'hA6, 1, ticks_per_bit);
        send_byte(8'h59, 1, ticks_per_bit);
        if (bytes_received != bytes_before + 2 || last_byte_received !== 8'h59) begin
            errors = errors + 1;
            $display("FAIL: sender with %0d ticks per bit: receiver got %0d of 2 bytes", ticks_per_bit, bytes_received - bytes_before);
        end
    endtask

    initial begin
        wait_ticks(100);

        // Seven normal bytes, including the four values the camera program really sends (0 to 3).
        send_and_check(8'h00);
        send_and_check(8'h01);
        send_and_check(8'h02);
        send_and_check(8'h03);
        send_and_check(8'hA5);
        send_and_check(8'hFF);
        send_and_check(8'h5A);

        // Real serial lines are never exact: a sender 3 % too fast, then 3 % too slow.
        send_with_wrong_speed_and_check(Normal_Ticks_Per_Bit * 97 / 100);
        send_with_wrong_speed_and_check(Normal_Ticks_Per_Bit * 103 / 100);

        // A byte whose stop bit is wrong (0 instead of 1) must be thrown away.
        bytes_before = bytes_received;
        send_byte(8'h77, 0, Normal_Ticks_Per_Bit);
        if (bytes_received != bytes_before) begin
            errors = errors + 1;
            $display("FAIL: a byte with a wrong stop bit was accepted");
        end

        if (errors == 0) $display("PASS: tb_uart_rx");
        else             $display("FAIL: tb_uart_rx (%0d errors)", errors);
        $finish;
    end
endmodule
