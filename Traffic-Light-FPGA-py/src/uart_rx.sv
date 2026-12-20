`timescale 1ns / 1ps

// =====================================================================================
// SERIAL RECEIVER (UART): turns the wire coming from the PC into bytes.
//
// How one byte travels on the wire (called "8N1"):
//   - The wire is HIGH when nothing is being sent.
//   - START bit: the wire goes LOW for one bit time.   (this wakes the receiver up)
//   - 8 DATA bits, the smallest bit (bit 0) first, one bit time each.
//   - STOP bit: the wire goes HIGH for one bit time.   (this ends the byte)
//   One bit time = 1 / Baud_Rate seconds. 115200 baud on the board = 234 clock ticks per bit.
//
// There is no clock wire, so the receiver counts its own clock ticks and reads each bit
// in the MIDDLE of the bit time, where the signal is most stable.
//
// When a complete, correct byte has arrived, Received_Byte_Is_New is 1 for exactly one tick
// and Received_Byte holds the value.
// =====================================================================================
module uart_rx #(
    parameter int unsigned Clock_Frequency = 27_000_000,   // clock ticks per second
    parameter int unsigned Baud_Rate       = 115_200       // bits per second on the wire
) (
    input  logic       Clock,
    input  logic       Serial_Line,            // the wire from the PC
    output logic [7:0] Received_Byte,          // the last byte that arrived
    output logic       Received_Byte_Is_New    // 1 for one tick when Received_Byte is a new byte
);

    localparam int unsigned Ticks_Per_Bit = Clock_Frequency / Baud_Rate;

    // After the start bit begins, we wait 1.5 bit times: 1 for the start bit itself
    // plus half a bit to land in the middle of data bit 0.
    localparam int unsigned Ticks_To_Middle_Of_First_Data_Bit = Ticks_Per_Bit + Ticks_Per_Bit / 2;

    // ---------------------------------------------------------------------------------
    // Step 1: make the wire safe to read.
    // The wire changes at random moments compared to our clock. Reading it directly can
    // give a wrong value for a moment. Passing it through two flip-flops in a row fixes that.
    // This is always done for any signal that comes from outside the FPGA.
    // ---------------------------------------------------------------------------------
    logic wire_after_first_flip_flop  = 1;
    logic wire_after_second_flip_flop = 1;

    always_ff @(posedge Clock) begin
        wire_after_first_flip_flop  <= Serial_Line;
        wire_after_second_flip_flop <= wire_after_first_flip_flop;
    end

    logic wire_is_high;
    logic wire_is_low;
    assign wire_is_high = wire_after_second_flip_flop;
    assign wire_is_low  = ~wire_after_second_flip_flop;

    // ---------------------------------------------------------------------------------
    // Step 2: what the receiver remembers while it is reading a byte.
    // ---------------------------------------------------------------------------------
    logic        is_receiving             = 0;   // 1 while a byte is being read, 0 while waiting for a start bit
    logic [31:0] ticks_until_next_sample  = 0;   // counts down to 1, then we read the wire
    logic [3:0]  data_bits_read_so_far    = 0;   // 0 to 8
    logic [7:0]  bits_collected           = 0;   // the data bits read so far

    // ---------------------------------------------------------------------------------
    // Step 3: the receiver itself. Runs once on every clock tick.
    // ---------------------------------------------------------------------------------
    always_ff @(posedge Clock) begin

        Received_Byte_Is_New <= 0;   // normally no new byte; one case below sets it to 1

        if (is_receiving == 0) begin
            // ---- Waiting. When the wire goes LOW, a start bit has begun.
            if (wire_is_low) begin
                is_receiving            <= 1;
                ticks_until_next_sample <= Ticks_To_Middle_Of_First_Data_Bit;
                data_bits_read_so_far   <= 0;
            end
        end
        else begin
            // ---- Reading a byte.
            if (ticks_until_next_sample == 1) begin
                // Time to read the wire. After this, the next bit is exactly one bit time away.
                ticks_until_next_sample <= Ticks_Per_Bit;

                if (data_bits_read_so_far < 8) begin
                    // A data bit. Put it in at the top and slide the older bits down one place.
                    // After 8 bits, the first bit that arrived is at position 0.
                    bits_collected        <= {wire_after_second_flip_flop, bits_collected[7:1]};
                    data_bits_read_so_far <= data_bits_read_so_far + 1;
                end
                else begin
                    // This was the stop bit. The byte is finished.
                    is_receiving <= 0;
                    if (wire_is_high) begin
                        // Correct stop bit: the byte is good, hand it over.
                        Received_Byte        <= bits_collected;
                        Received_Byte_Is_New <= 1;
                    end
                    // If the stop bit was not high, the byte is thrown away.
                end
            end
            else begin
                // Not time to read yet: count down.
                ticks_until_next_sample <= ticks_until_next_sample - 1;
            end
        end
    end

endmodule
