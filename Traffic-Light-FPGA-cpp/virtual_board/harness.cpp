// Virtual Tang Nano 20K: runs the REAL traffic_top design (compiled by Verilator from src/*.sv) in real time.
//
//   stdin  : raw bytes. Each one is sent into the Uart_Rx pin as a real serial frame (start bit, 8 data
//            bits LSB first, stop bit), exactly as the board's USB-serial chip would.
//   stdout : text lines, flushed at once:
//              H <clock_hz> <baud>                       once at start
//              P <ms> <hex>                              the 6 pins changed. hex bit5..bit0 = NS_R NS_Y NS_G EW_R EW_Y EW_G
//                                                        (the pins as the board sees them: 0 = LED lit, active-low)
//              S <ms> <ns_level> <ew_level> <lost> <state> <modes> <walk> <pending>
//                                                        internal state changed (levels the light uses, 1 = watchdog
//                                                        fallback active, FSM state number, the mode flags as a 4-bit number
//                                                        emergency<<3 | emergency_EW<<2 | night<<1 | pedestrian button,
//                                                        the Walk output, 1 = a pedestrian press is waiting for its walk phase)
//              R <ms> <hex>                              uart_rx accepted a byte
//            <ms> is simulated time. The design is paced against the wall clock, so simulated time = real time
//            as long as the computer keeps up; if it falls behind, a line "W <ms> lag" is printed, and "W <ms> ok" once it has caught up.
//
// CLOCK_HZ and BAUD are set when it is built (virtual_board.cpp does that), and must match the -G parameters
// given to Verilator, because the design divides its clock by them.
#include <fcntl.h>
#include <unistd.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <thread>

#include "Vtraffic_top.h"
#include "Vtraffic_top___024root.h"
#include "verilated.h"

#ifndef CLOCK_HZ
#define CLOCK_HZ 27000000
#endif
#ifndef BAUD
#define BAUD 115200
#endif

int main(int argc, char **argv)
{
    Verilated::commandArgs(argc, argv);
    Vtraffic_top top;
    auto *r = top.rootp;

    setvbuf(stdout, nullptr, _IOLBF, 0);
    fcntl(0, F_SETFL, fcntl(0, F_GETFL) | O_NONBLOCK);

    const uint64_t F = CLOCK_HZ;
    const uint64_t bit_ticks = (F + BAUD / 2) / BAUD; // same rounding as uart_rx uses
    std::deque<uint8_t> queue;
    uint16_t frame = 0x3FF; // 10 bits being sent, LSB first. Idle = all ones.
    int bits_left = 0;
    uint64_t bit_count = 0;

    top.Clock = 0;
    top.Uart_Rx = 1;
    top.eval();

    uint64_t ticks = 0;
    int last_pins = -1, last_state = -1;
    bool last_rx_valid = false;
    auto t0 = std::chrono::steady_clock::now();
    bool eof = false;
    bool lagging = false;

    printf("H %llu %d\n", (unsigned long long)F, BAUD);

    while (!eof)
    {
        // ---- read any bytes that arrived
        uint8_t buf[256];
        ssize_t n = read(0, buf, sizeof buf);
        if (n > 0)
            for (ssize_t i = 0; i < n; i++)
                queue.push_back(buf[i]);
        else if (n == 0)
            eof = true;

        // ---- how many clock cycles should have happened by now?
        double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        uint64_t target = (uint64_t)(secs * (double)F);
        if (target > ticks + F / 4 && !lagging)
        { // more than 250 ms behind
            printf("W %llu lag\n", (unsigned long long)(ticks * 1000 / F));
            lagging = true;
        }
        else if (lagging && target <= ticks + F / 20)
        { // back within 50 ms
            printf("W %llu ok\n", (unsigned long long)(ticks * 1000 / F));
            lagging = false;
        }
        uint64_t burst = 0;
        while (ticks < target && burst < 400000)
        {
            // serial transmitter: one step per clock cycle
            if (bits_left == 0 && !queue.empty())
            {
                frame = (uint16_t)((1u << 9) | ((uint16_t)queue.front() << 1)); // stop bit(1) | data | start bit(0)
                queue.pop_front();
                bits_left = 10;
                bit_count = 0;
            }
            if (bits_left > 0)
            {
                top.Uart_Rx = frame & 1;
                if (++bit_count == bit_ticks)
                {
                    bit_count = 0;
                    frame >>= 1;
                    bits_left--;
                }
            }
            else
            {
                top.Uart_Rx = 1;
            }

            top.Clock = 0;
            top.eval();
            top.Clock = 1;
            top.eval();
            ticks++;
            burst++;

            int pins = (top.NS_R << 5) | (top.NS_Y << 4) | (top.NS_G << 3) | (top.EW_R << 2) | (top.EW_Y << 1) | top.EW_G;
            uint64_t ms = ticks * 1000 / F;
            if (pins != last_pins)
            {
                printf("P %llu %02x\n", (unsigned long long)ms, pins);
                last_pins = pins;
            }

            int ns = r->traffic_top__DOT__ns_level, ew = r->traffic_top__DOT__ew_level;
            int lost = r->traffic_top__DOT__camera_lost, st = r->traffic_top__DOT__u_fsm__DOT__state;
            int modes = (r->traffic_top__DOT__emergency << 3) | (r->traffic_top__DOT__emergency_ew << 2) | (r->traffic_top__DOT__night << 1) |
                        r->traffic_top__DOT__ped_request;
            int walk = top.Walk, pending = r->traffic_top__DOT__u_fsm__DOT__ped_pending;
            int packed = (ns << 13) | (ew << 11) | (lost << 10) | (pending << 9) | (modes << 5) | (walk << 4) | st; // every field in its own bits
            if (packed != last_state)
            {
                printf("S %llu %d %d %d %d %d %d %d\n", (unsigned long long)ms, ns, ew, lost, st, modes, walk, pending);
                last_state = packed;
            }

            bool rv = r->traffic_top__DOT__rx_valid;
            if (rv && !last_rx_valid)
                printf("R %llu %02x\n", (unsigned long long)ms, (unsigned)r->traffic_top__DOT__rx_data);
            last_rx_valid = rv;
        }
        if (ticks >= target)
            std::this_thread::sleep_for(std::chrono::microseconds(500));
    }
    return 0;
}
