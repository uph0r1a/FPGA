// =====================================================================================
// THE SIMULATED CHIP
//
// Verilator turns the SystemVerilog design (src/*.sv) into a C++ class called Vtraffic_top.
// This file is the "world around the chip". It does three jobs, over and over:
//   1. Take bytes that arrive on standard input and send them to the chip's Uart_Rx pin
//      as real serial signals (start bit, 8 data bits, stop bit).
//   2. Give the chip clock ticks, at the speed of a real clock (it waits so that
//      the simulated time matches the real time).
//   3. Report to standard output when something happens:
//        "P <time_ms> <pins>"   the 6 LED pins changed   (bit 5 = NS_R ... bit 0 = EW_G, 0 = lamp lit)
//        "R <time_ms> <byte>"   the chip received a byte
//        "W"                    this computer is too slow to keep up with real time
//
// CLOCK_HZ (clock ticks per second) and BAUD (bits per second on the serial wire) are given
// by virtual_board.py when it builds this program.
// =====================================================================================
#include <fcntl.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <deque>
#include <thread>

#include "Vtraffic_top.h"
#include "Vtraffic_top___024root.h"
#include "verilated.h"

const unsigned long long TICKS_PER_BIT = CLOCK_HZ / BAUD;

Vtraffic_top chip;                              // the simulated chip

// ---- Sending bytes into the chip's Uart_Rx pin --------------------------------------
std::deque<unsigned char> bytes_waiting_to_be_sent;
unsigned int bits_of_current_byte = 0;          // start bit + 8 data bits + stop bit, lowest bit goes out first
int bits_still_to_send = 0;                     // 0 means: nothing is being sent right now
unsigned long long ticks_into_current_bit = 0;

void read_new_bytes_from_standard_input() {
    unsigned char buffer[64];
    ssize_t how_many = read(0, buffer, sizeof buffer);   // does not wait (see main)
    if (how_many == 0) {
        exit(0);                                // standard input was closed: stop the program
    }
    for (ssize_t i = 0; i < how_many; i++) {    // (when nothing arrived, how_many is -1 and this loop does nothing)
        bytes_waiting_to_be_sent.push_back(buffer[i]);
    }
}

void start_sending_next_byte_if_idle() {
    if (bits_still_to_send == 0 && !bytes_waiting_to_be_sent.empty()) {
        unsigned char next_byte = bytes_waiting_to_be_sent.front();
        bytes_waiting_to_be_sent.pop_front();
        // Bit 0 is the start bit (0). Bits 1 to 8 are the data bits. Bit 9 is the stop bit (1).
        bits_of_current_byte = (1u << 9) | ((unsigned int)next_byte << 1);
        bits_still_to_send = 10;
        ticks_into_current_bit = 0;
    }
}

void set_the_uart_rx_pin_for_this_tick() {
    if (bits_still_to_send == 0) {
        chip.Uart_Rx = 1;                       // wire is idle: high
        return;
    }
    chip.Uart_Rx = bits_of_current_byte & 1;    // the bit being sent now
    ticks_into_current_bit++;
    if (ticks_into_current_bit == TICKS_PER_BIT) {   // this bit has lasted long enough: go to the next bit
        ticks_into_current_bit = 0;
        bits_of_current_byte = bits_of_current_byte >> 1;
        bits_still_to_send--;
    }
}

// ---- Giving the chip one clock tick -------------------------------------------------
void give_the_chip_one_clock_tick() {
    chip.Clock = 0;
    chip.eval();
    chip.Clock = 1;
    chip.eval();
}

// ---- Reporting what the chip does ----------------------------------------------------
int pins_at_last_report = -1;

int read_the_six_lamp_pins() {
    return (chip.NS_R << 5) | (chip.NS_Y << 4) | (chip.NS_G << 3)
         | (chip.EW_R << 2) | (chip.EW_Y << 1) |  chip.EW_G;
}

void report_if_something_happened(unsigned long long tick_number) {
    unsigned long long time_ms = tick_number * 1000 / CLOCK_HZ;

    int pins_now = read_the_six_lamp_pins();
    if (pins_now != pins_at_last_report) {
        printf("P %llu %02x\n", time_ms, pins_now);
        pins_at_last_report = pins_now;
    }

    bool byte_just_arrived = chip.rootp->traffic_top__DOT__received_byte_is_new;
    if (byte_just_arrived) {
        printf("R %llu %02x\n", time_ms, (unsigned int)chip.rootp->traffic_top__DOT__received_byte);
    }
}

// ---- The main loop -------------------------------------------------------------------
int main(int argc, char** argv) {
    Verilated::commandArgs(argc, argv);
    setvbuf(stdout, nullptr, _IOLBF, 0);                          // print every line at once
    fcntl(0, F_SETFL, fcntl(0, F_GETFL) | O_NONBLOCK);            // reading standard input must not wait

    auto start_time = std::chrono::steady_clock::now();
    unsigned long long ticks_done = 0;
    bool already_warned_about_slowness = false;
    chip.Uart_Rx = 1;

    while (true) {
        read_new_bytes_from_standard_input();

        // How many clock ticks SHOULD have happened since we started? (real seconds x ticks per second)
        double seconds_passed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start_time).count();
        unsigned long long ticks_wanted = (unsigned long long)(seconds_passed * CLOCK_HZ);

        // More than a quarter second behind: warn once.
        if (ticks_wanted > ticks_done + CLOCK_HZ / 4 && !already_warned_about_slowness) {
            printf("W\n");
            already_warned_about_slowness = true;
        }

        // Catch up: give the chip the ticks it is owed (at most 400000 at a time, so we keep reading input).
        int ticks_this_round = 0;
        while (ticks_done < ticks_wanted && ticks_this_round < 400000) {
            start_sending_next_byte_if_idle();
            set_the_uart_rx_pin_for_this_tick();
            give_the_chip_one_clock_tick();
            report_if_something_happened(ticks_done);
            ticks_done++;
            ticks_this_round++;
        }

        if (ticks_done >= ticks_wanted) {
            std::this_thread::sleep_for(std::chrono::microseconds(500));   // nothing to do: rest a moment
        }
    }
}
