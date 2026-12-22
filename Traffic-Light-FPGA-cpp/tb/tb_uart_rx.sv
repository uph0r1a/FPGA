`timescale 1ns / 1ps  // Simulation time units: "#5" means 5 ns.

// =====================================================================================
// Self-checking testbench for uart_rx, at the full-speed settings (27 MHz clock, 115200 baud).
// Simulation only. A "fake PC" wiggles the Rx wire by hand, byte by byte, and the monitor
// records every byte the receiver reports. At the end the two lists must be identical.
//
// What it tries:
//   1. ordinary bytes, including the extremes 0x00 and 0xFF and alternating patterns
//   2. bytes sent back-to-back with NO gap between them
//   3. a bad stop bit (framing error): the byte must be dropped, and the next one still received;
//      also a long "break" (line held low for 25 bit-times) that must produce no bytes at all
//   4. a short noise blip on the line: must be ignored
//   5. a sender whose clock is off by up to +-3 %  (real PCs are never exactly on 115200)
//   6. bytes starting at many different moments relative to our clock (nothing is aligned)
//   Also: "Valid" must be high for exactly one clock tick per byte.
// =====================================================================================
module tb_uart_rx;

    parameter int unsigned CLK_HZ = 27_000_000;
    parameter int unsigned BAUD   = 115_200;

    localparam real CLK_PERIOD_NS = 1.0e9 / CLK_HZ;       // 37.037 ns
    localparam real BIT_NS        = 1.0e9 / BAUD;         // 8680.6 ns

    logic       Clock = 1'b0;
    logic       Rx    = 1'b1;                             // The line idles high.
    logic [7:0] Data;
    logic       Valid;

    always #(CLK_PERIOD_NS / 2.0) Clock = ~Clock;

    uart_rx #(.Clock_Frequency(CLK_HZ), .Baud_Rate(BAUD)) uut (
        .Clock(Clock), .Rx(Rx), .Data(Data), .Valid(Valid)
    );

    /********** "FAKE PC": sends one byte, the way a real serial port does **********/
    task automatic send_byte(input logic [7:0] d, input real bit_ns, input bit good_stop);
        Rx = 1'b0;            #(bit_ns);                  // start bit (low)
        for (int i = 0; i < 8; i++) begin
            Rx = d[i];        #(bit_ns);                  // data bits, least significant first
        end
        Rx = good_stop ? 1'b1 : 1'b0;  #(bit_ns);         // stop bit (high, unless we are testing a framing error)
        Rx = 1'b1;
    endtask

    /********** LISTS: what we sent vs what the receiver reported **********/
    logic [7:0]  exp_log [0:511];
    logic [7:0]  rx_log  [0:511];
    int unsigned exp_n = 0, rx_n = 0, wide_pulses = 0;
    logic        prev_valid = 1'b0;

    task automatic expect_and_send(input logic [7:0] d, input real bit_ns);   // Send a good byte and remember that we must see it.
        exp_log[exp_n] = d;
        exp_n++;
        send_byte(d, bit_ns, 1'b1);
    endtask

    always @(negedge Clock) begin                         // Monitor: runs half a tick after the receiver updated.
        if (Valid) begin
            if (prev_valid) wide_pulses++;                // Valid must never stay high for two ticks in a row.
            rx_log[rx_n] = Data;
            rx_n++;
        end
        prev_valid = Valid;
    end

    /********** TEST SCRIPT **********/
    int unsigned mismatches;
    logic [15:0] lfsr = 16'hBEEF;                         // Pseudo-random numbers (repeatable).

    initial begin
        $dumpfile("sim/uart_rx.vcd");
        $dumpvars(0, tb_uart_rx);

        #(20 * BIT_NS);                                   // Line idle for a while.

        // 1. ordinary bytes, each starting at a different moment relative to our clock
        expect_and_send(8'h00, BIT_NS);  #(3 * BIT_NS + 11.0);
        expect_and_send(8'hFF, BIT_NS);  #(2 * BIT_NS + 23.0);
        expect_and_send(8'h55, BIT_NS);  #(2 * BIT_NS + 5.0);
        expect_and_send(8'hAA, BIT_NS);  #(4 * BIT_NS + 17.0);
        expect_and_send(8'h0D, BIT_NS);  #(2 * BIT_NS + 29.0);     // = the byte for NS=3, EW=1
        expect_and_send(8'h01, BIT_NS);  #(3 * BIT_NS + 2.0);
        expect_and_send(8'hA5, BIT_NS);  #(5 * BIT_NS);

        // 2. back-to-back, no gap at all
        for (int i = 0; i < 8; i++) expect_and_send(8'(8'h30 + i * 17), BIT_NS);
        #(5 * BIT_NS);

        // 3. framing error (stop bit low): must NOT be reported; the next good byte must still work
        send_byte(8'h42, BIT_NS, 1'b0);
        #(4 * BIT_NS);
        expect_and_send(8'h3C, BIT_NS);
        #(3 * BIT_NS);
        send_byte(8'h00, BIT_NS, 1'b0);                   // Worst case: all-zero data AND a low stop bit (a "break").
        #(3 * BIT_NS);
        expect_and_send(8'hC3, BIT_NS);
        #(3 * BIT_NS);

        // 3b. long "break": line held low for 25 bit-times (cable unplugged / sender crashed). Nothing may be reported,
        //     even though the receiver keeps seeing a low line; and it must recover when the line returns high.
        Rx = 1'b0;  #(25 * BIT_NS);  Rx = 1'b1;  #(4 * BIT_NS);
        expect_and_send(8'h5C, BIT_NS);
        #(3 * BIT_NS);

        // 4. noise blips shorter than half a bit: must be ignored
        Rx = 1'b0;  #(0.3 * BIT_NS);  Rx = 1'b1;  #(3 * BIT_NS);
        Rx = 1'b0;  #(0.1 * BIT_NS);  Rx = 1'b1;  #(3 * BIT_NS);
        expect_and_send(8'h96, BIT_NS);                   // Still receives normally afterwards.
        #(3 * BIT_NS);

        // 5. sender clock off by -3 %, +3 %, -2 %, +2 %
        for (int i = 0; i < 6; i++) begin
            expect_and_send(8'(8'hE0 + i), BIT_NS * 1.03);  #(2 * BIT_NS);
            expect_and_send(8'(8'h1E - i), BIT_NS * 0.97);  #(2 * BIT_NS);
            expect_and_send(8'(8'h5A + i), BIT_NS * 1.02);  #(2 * BIT_NS);
            expect_and_send(8'(8'hA5 - i), BIT_NS * 0.98);  #(2 * BIT_NS);
        end

        // 6. 100 random bytes at random start moments
        for (int i = 0; i < 100; i++) begin
            lfsr = {lfsr[14:0], lfsr[15] ^ lfsr[13] ^ lfsr[12] ^ lfsr[10]};
            expect_and_send(lfsr[7:0], BIT_NS);
            #(BIT_NS + (lfsr[15:8] * 0.37));              // Gap of 1 bit + 0..94 ns: shifts the next start against our clock each time.
        end
        #(5 * BIT_NS);

        // ---- verdict ----
        mismatches = 0;
        for (int i = 0; i < exp_n && i < rx_n; i++) begin
            if (exp_log[i] !== rx_log[i]) begin
                mismatches++;
                if (mismatches <= 5) $error("byte %0d: sent %02h, received %02h", i, exp_log[i], rx_log[i]);
            end
        end
        if (rx_n != exp_n) $error("received %0d bytes, expected %0d", rx_n, exp_n);

        if (mismatches == 0 && rx_n == exp_n && wide_pulses == 0)
            $display("PASS: uart_rx received all %0d bytes correctly, ignored the bad stop bits and the noise (CLK=%0d Hz, BAUD=%0d)", exp_n, CLK_HZ, BAUD);
        else
            $display("FAIL: sent %0d bytes, received %0d, %0d wrong, %0d wide Valid pulses (CLK=%0d Hz, BAUD=%0d)", exp_n, rx_n, mismatches, wide_pulses, CLK_HZ, BAUD);
        $finish;
    end

endmodule
