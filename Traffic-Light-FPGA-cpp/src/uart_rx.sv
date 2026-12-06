`timescale 1ns / 1ps  // Simulation-only directive: "#1" in a testbench means 1 ns. Ignored when building for the FPGA.

// =====================================================================================
// UART receiver, PHASE 3: turns the serial line from the PC into bytes.
//
//   Serial format "8N1": the line idles HIGH. One byte is sent as
//       start bit (low) | 8 data bits, least significant bit FIRST | stop bit (high)
//   each lasting 1/Baud_Rate seconds. There is no clock wire, so the receiver counts clock
//   ticks to know where each bit is, and reads every bit in its MIDDLE (the safest spot).
//
//   Output: when a whole byte arrived correctly, "Valid" is high for exactly ONE clock tick
//   and "Data" holds the byte (Data stays unchanged until the next byte).
//   A byte whose stop bit is not high (a "framing error") is thrown away, and the receiver
//   waits for the line to go high again before listening for the next start bit.
//   A short low blip (less than half a bit) is treated as noise, not as a start bit.
//
//   Needs at least ~8 clock ticks per bit (27 MHz / 115200 = 234, so plenty).
// =====================================================================================
module uart_rx #(
    parameter int unsigned Clock_Frequency = 27_000_000,  // Ticks per second.
    parameter int unsigned Baud_Rate       = 115_200      // Bits per second on the serial line.
) (
    input  logic       Clock,
    input  logic       Rx,                                // The serial line from the PC (asynchronous: it has no relation to our clock).
    output logic [7:0] Data,                              // The last received byte.
    output logic       Valid                              // 1 for one tick when Data holds a new byte.
);

    /********** CONSTANTS **********/
    localparam int unsigned Bit_Cycles  = (Clock_Frequency + Baud_Rate / 2) / Baud_Rate;  // Ticks per bit, rounded to nearest (27 MHz / 115200 = 234.4 -> 234, a 0.2% error that does not matter).
    localparam int unsigned Half_Cycles = Bit_Cycles / 2;                                 // Ticks to the middle of a bit.
    localparam int unsigned Count_W     = $clog2(Bit_Cycles);                             // Bits needed for the tick counter.

    /********** TYPES **********/
    typedef enum logic [2:0] {
        S_IDLE    = 3'd0,                                 // Line high, waiting for a start bit.
        S_START   = 3'd1,                                 // Waiting for the middle of the start bit, to check it is real.
        S_DATA    = 3'd2,                                 // Reading the 8 data bits.
        S_STOP    = 3'd3,                                 // Waiting for the middle of the stop bit.
        S_RECOVER = 3'd4                                  // Bad stop bit: wait for the line to return high.
    } state_t;

    /********** SYNCHRONIZER **********/
    // The pin changes at any moment relative to our clock. Reading it directly can catch it in
    // mid-change (a "metastable" flip-flop) and give garbage. Two flip-flops in a row make that
    // practically impossible. This is the standard way to bring ANY outside signal into the FPGA.
    logic [1:0] rx_sync = 2'b11;                          // Power-up: line idle (high).
    always_ff @(posedge Clock) rx_sync <= {rx_sync[0], Rx};
    logic line;                                           // The safe, clock-aligned copy of the line.
    assign line = rx_sync[1];

    /********** STATE (the module's memory) **********/
    state_t             state   = S_IDLE;
    logic [Count_W-1:0] count   = '0;                     // Ticks left until the next sampling point.
    logic [2:0]         bit_idx = 3'd0;                   // Which data bit (0..7) we are reading.
    logic [7:0]         shift   = 8'd0;                   // Bits collected so far.
    logic [7:0]         data_q  = 8'd0;
    logic               valid_q = 1'b0;

    assign Data  = data_q;
    assign Valid = valid_q;

    /********** RECEIVER **********/
    always_ff @(posedge Clock) begin
        valid_q <= 1'b0;                                  // Default: no new byte this tick. Only the one tick below overrides it.

        case (state)
            S_IDLE: begin
                if (!line) begin                          // Line went low: maybe a start bit.
                    state <= S_START;
                    count <= Count_W'(Half_Cycles - 1);   // Wait half a bit, to land in the middle of it.
                end
            end

            S_START: begin
                if (count == '0) begin
                    if (!line) begin                      // Still low in the middle: a real start bit.
                        state   <= S_DATA;
                        count   <= Count_W'(Bit_Cycles - 1);   // From now on, sample every full bit time.
                        bit_idx <= 3'd0;
                    end else begin
                        state <= S_IDLE;                  // Line already back high: it was just a noise blip.
                    end
                end else begin
                    count <= count - 1'b1;
                end
            end

            S_DATA: begin
                if (count == '0) begin
                    shift <= {line, shift[7:1]};          // Push the new bit in at the top and slide the rest down. After 8 bits the first (least significant) bit is back at position 0.
                    count <= Count_W'(Bit_Cycles - 1);
                    if (bit_idx == 3'd7) state   <= S_STOP;
                    else                 bit_idx <= bit_idx + 1'b1;
                end else begin
                    count <= count - 1'b1;
                end
            end

            S_STOP: begin
                if (count == '0) begin
                    if (line) begin                       // Stop bit is high, as it must be: the byte is good.
                        data_q  <= shift;
                        valid_q <= 1'b1;                  // One-tick "new byte" pulse.
                        state   <= S_IDLE;
                    end else begin
                        state <= S_RECOVER;               // Framing error: drop the byte.
                    end
                end else begin
                    count <= count - 1'b1;
                end
            end

            default: begin                                // S_RECOVER (and any unused code): listen again only once the line is high.
                if (line) state <= S_IDLE;
            end
        endcase
    end

endmodule
