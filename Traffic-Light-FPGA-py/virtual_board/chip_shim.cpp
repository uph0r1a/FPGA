// THE ONLY C++ LEFT: a thin shim around the simulated chip.
//
// Verilator turns the SystemVerilog design (src/*.sv) into a C++ class called Vtraffic_top. Python cannot call a C++ class,
// so this file wraps it in three plain C functions. virtual_board.py builds it into a shared library (build/libchip.so)
// and chip.py loads it with ctypes. THERE IS NO LOGIC HERE: the serial framing, the real-time pacing and the reporting
// all live in chip.py. This file only offers "set the Uart_Rx wire", "run the clock" and "look inside".
//
//   chip_init()                      create the chip (the wire starts idle = 1)
//   chip_set_uart_rx(level)          put 0 or 1 on the chip's Uart_Rx input
//   chip_run(max_ticks, &status)     run up to max_ticks clock ticks. Returns EARLY (after the tick in which it happened)
//                                    as soon as anything the page shows has changed, or a byte was received, so Python
//                                    can note the exact moment. Returns how many ticks were run. `status` always holds
//                                    the chip's state after the last tick.
#include "Vtraffic_top.h"
#include "Vtraffic_top___024root.h"   // gives access to signals INSIDE the chip (possible because of --public-flat-rw)
#include "verilated.h"

extern "C"
{
    // Everything we can see of the chip. chip.py declares the same fields in the same order.
    struct ChipStatus
    {
        int lamps;       // the six lamp outputs: bit 5 NS_R, 4 NS_Y, 3 NS_G, 2 EW_R, 1 EW_Y, 0 EW_G (1 = lit)
        int ns_level;    // the levels the light is using (inside the chip)
        int ew_level;
        int lost;        // 1 = the watchdog is on fallback (no data)
        int state;       // the light's state number (traffic_fsm.sv)
        int modes;       // emergency<<3 | emergency_EW<<2 | night<<1 | pedestrian button
        int walk;        // the Walk output
        int pending;     // 1 = a pedestrian press waits for its walk phase
        int rx_pulse;    // 1 only in the tick where the serial receiver accepted a byte ...
        int rx_data;     // ... and that byte
    };

    static Vtraffic_top *chip = nullptr;
    static bool rx_valid_before = false;
    static bool have_previous = false;
    static ChipStatus previous;

    static ChipStatus read_status()
    {
        auto *inside = chip->rootp;                            // the chip's internal signals, by their full Verilator names
        ChipStatus status;
        status.lamps = (chip->NS_R << 5) | (chip->NS_Y << 4) | (chip->NS_G << 3) | (chip->EW_R << 2) | (chip->EW_Y << 1) | chip->EW_G;
        status.ns_level = inside->traffic_top__DOT__ns_level;
        status.ew_level = inside->traffic_top__DOT__ew_level;
        status.lost = inside->traffic_top__DOT__camera_lost;
        status.state = inside->traffic_top__DOT__u_fsm__DOT__state;
        status.modes = (inside->traffic_top__DOT__emergency << 3) | (inside->traffic_top__DOT__emergency_ew << 2) |
                       (inside->traffic_top__DOT__night << 1) | inside->traffic_top__DOT__ped_request;
        status.walk = chip->Walk;
        status.pending = inside->traffic_top__DOT__u_fsm__DOT__ped_pending;
        bool rx_valid_now = inside->traffic_top__DOT__rx_valid;
        status.rx_pulse = rx_valid_now && !rx_valid_before;    // the rising edge of uart_rx's Valid signal
        status.rx_data = inside->traffic_top__DOT__rx_data;
        rx_valid_before = rx_valid_now;
        return status;
    }

    void chip_init()
    {
        chip = new Vtraffic_top;
        chip->Clock = 0;
        chip->Uart_Rx = 1;                                     // the idle level of a serial line is 1
        chip->eval();
    }

    void chip_set_uart_rx(int level) { chip->Uart_Rx = level; }

    int chip_run(int max_ticks, ChipStatus *out)
    {
        int ticks = 0;
        while (ticks < max_ticks)
        {
            chip->Clock = 0;                                   // one clock tick: falling edge ...
            chip->eval();
            chip->Clock = 1;                                   // ... then rising edge (the chip does its work here)
            chip->eval();
            ticks++;

            ChipStatus now = read_status();
            bool changed = !have_previous || now.lamps != previous.lamps || now.ns_level != previous.ns_level ||
                           now.ew_level != previous.ew_level || now.lost != previous.lost || now.state != previous.state ||
                           now.modes != previous.modes || now.walk != previous.walk || now.pending != previous.pending ||
                           now.rx_pulse;
            previous = now;
            have_previous = true;
            *out = now;
            if (changed)
                return ticks;                                  // let Python see this moment
        }
        return ticks;
    }
}
