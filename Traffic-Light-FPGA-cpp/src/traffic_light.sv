`timescale 1ns / 1ps  // Simulation-only directive (like a #pragma): says "#1" in the testbench means 1 ns. Ignored when building for the FPGA.

// =====================================================================================
// READING GUIDE for software people (C / C++ / Python / Java / C#)
//
//   * This file DESCRIBES A CIRCUIT. It is not a program that runs top to bottom.
//     Every "always" block below exists on the chip at the same time and runs in
//     parallel, like several threads that never stop. Order of blocks does NOT matter.
//   * A "module" is like a class, but each one becomes real physical hardware.
//   * "logic" is the basic variable type: think "a bit, or an array of bits".
//   * The clock is a wire that goes 0,1,0,1... 27 million times per second. Think of it
//     as a loop counter ticking: "always_ff @(posedge Clock)" = "run this on every tick".
// =====================================================================================

// Traffic light controller: red -> yellow -> green, repeating forever.
// Each LED is ON for 1 second, then all LEDs are OFF for 0.5 seconds.
module traffic_light #(                                      // "module" ~ a class/struct definition. "#(" opens its compile-time settings, like C++ template<...> or generics <T>.
    parameter int unsigned Clock_Frequency = 27_000_000      // A constructor/template argument with a default. "int unsigned" ~ uint32_t / C# uint. "_" in numbers is just a readable separator (like 1_000_000 in Python/Java).
) (                                                          // Second parentheses = the "public interface": the pins of the chip, like constructor/public fields.
    input  logic Clock,                                      // Input pin (read-only wire, like a const parameter). This is the 27 MHz tick signal. "logic" ~ a 1-bit bool.
    output logic R_LED,                                      // Output pin driving the red LED. Outputs are like a field this module writes and the outside world reads.
    output logic Y_LED,                                      // Output pin for the yellow LED (1 = lit, 0 = dark).
    output logic G_LED                                       // Output pin for the green LED. No trailing comma on the last port, same as the last argument of a function.
);                                                           // End of the interface; the body of the module follows.

    /********** CONSTANTS **********/
    localparam int unsigned On_Cycles  = Clock_Frequency;    // Compile-time constant ~ C++ constexpr / Java static final / C# const. Ticks in 1 second = ticks per second.
    localparam int unsigned Off_Cycles = Clock_Frequency / 2;  // Ticks in 0.5 s. "/" is integer division here, exactly like C/Java with ints.
    localparam int unsigned Count_W    = $clog2(On_Cycles);  // $clog2(x) = ceil(log2(x)) = bits needed to count up to x. Like math.ceil(math.log2(x)) in Python, evaluated at build time. 27,000,000 -> 25 bits.

    /********** TYPES **********/
    typedef enum logic {                                     // Like a C/C++/C#/Java enum, but each name is a real bit pattern. "logic" (1 bit) is the underlying type; "typedef" gives the type a name, same keyword as C.
        PH_ON  = 1'b0,                                       // Name = value. "1'b0" means: a 1-bit number, in binary, with value 0 (format is  width'base value ). Phase where the LED is lit.
        PH_OFF = 1'b1                                        // Value 1: phase where every LED is dark.
    } phase_t;                                               // The new type's name. "_t" suffix is a C habit for type names.

    typedef enum logic [1:0] {                               // Another enum, 2 bits wide ("[1:0]" = bit 1 down to bit 0), enough for 4 values.
        LED_RED    = 2'b00,                                  // 2-bit binary 00 = red.
        LED_YELLOW = 2'b01,                                  // 2-bit binary 01 = yellow.
        LED_GREEN  = 2'b10                                   // 2-bit binary 10 = green. (11 is unused.)
    } led_t;                                                 // Type name: "which LED".

    /********** STATE **********/
    // Power-up values are set with initializers (honored by FPGA synthesis),
    // so no reset pin is needed.
    logic [Count_W-1:0] count = Count_W'(On_Cycles - 1);     // A Count_W-bit unsigned integer, like uint32_t but with exactly the width we need. "= ..." is a field initializer (value at power-up). Count_W'(x) is a size cast like (uint32_t)x / static_cast. Starts at 1 s minus 1 tick.
    phase_t             phase = PH_ON;                       // A member variable of enum type, initialized like "Phase phase = Phase.ON;" in Java/C#. Starts in the lit phase.
    led_t               led   = LED_RED;                     // Which LED is current. Starts at red. These 3 variables become flip-flops = the module's only memory (its "fields").

    /********** NEXT LED **********/
    led_t next_led;                                          // A variable that will hold "the LED after the current one". No initializer: it is not memory, just a computed value (see the block below).

    always_comb begin                                        // "Combinational block": recomputed automatically whenever anything it reads changes. Closest analogy: a C# expression-bodied property (=>), a spreadsheet formula, or a pure function with no stored state. "begin" ~ "{".
        case (led)                                           // Same idea as switch (led) in C/C++/Java/C#, but there is NO fall-through, so no "break" is needed.
            LED_RED:    next_led = LED_YELLOW;               // If led is red, next is yellow. In always_comb we use "=" (plain assignment, takes effect immediately, like normal code).
            LED_YELLOW: next_led = LED_GREEN;                // Yellow -> green.
            default:    next_led = LED_RED;                  // Anything else (green, or the unused value 11 after a glitch) -> red. "default" works like in switch. Makes it wrap around.
        endcase                                              // Closing brace of the switch. SystemVerilog uses end-words (endcase, endmodule) instead of "}".
    end                                                      // Closing brace of always_comb. Output of this block feeds the sequencer below, like a function result used by another thread.

    /********** SEQUENCER **********/
    // Down-counter: each phase loads its length - 1 and counts to 0.
    always_ff @(posedge Clock) begin                         // "Flip-flop block": runs once on every rising clock edge (0 -> 1). Think: an interrupt handler fired 27 million times per second, or  while(true){ wait_for_tick(); ...body... }. Variables assigned here become real memory.
        if (count == '0) begin                               // Normal if. "'0" = all bits zero, whatever the width (like 0 or memset(...,0)). So: "has this phase run out of ticks?"
            if (phase == PH_ON) begin                        // Nested if, same as in C. We were in the lit phase...
                phase <= PH_OFF;                             // ...so go dark. "<=" here is NOT less-or-equal: it is a "scheduled assignment". The new value appears at the end of this tick (see the note below).
                count <= Count_W'(Off_Cycles - 1);           // Reload the counter with the dark phase's length (minus 1 because we count down to 0 inclusive).
            end else begin                                   // We were in the dark phase...
                phase <= PH_ON;                              // ...so light up again.
                led   <= next_led;                           // Advance to the next LED, using the value computed by the always_comb block above. Like  led = nextLed();
                count <= Count_W'(On_Cycles - 1);            // Reload the counter with the lit phase's length.
            end                                              // End of inner if/else.
        end else begin                                       // count has NOT reached 0 yet...
            count <= count - 1'b1;                           // ...so count down by one tick. "1'b1" is the 1-bit literal 1; same as count-- in C.
        end                                                  // End of outer if/else.
    end                                                      // End of the clocked block. Next tick it runs again from the top.
    // NOTE ON "<=": all assignments in a tick read the OLD values and are committed together at the end,
    // like Python's  a, b = b, a+1  (right side fully evaluated first). That is why the order of the
    // lines in this block never causes bugs, unlike ordinary software where each line sees the previous one's result.

    /********** OUTPUT DECODE **********/
    always_comb begin                                        // Another combinational block (no memory): LED pins are just a function of (phase, led), like a getter. Re-evaluated whenever phase or led changes.
        R_LED = 1'b0;                                        // Default: red off. Setting defaults first is like initializing a variable before an if/switch, so every path assigns something.
        Y_LED = 1'b0;                                        // Default: yellow off.
        G_LED = 1'b0;                                        // Default: green off. (Forgetting defaults would create unwanted memory called a "latch", a classic hardware bug.)
        if (phase == PH_ON) begin                            // Only light something during the lit phase; in the dark phase all three stay 0.
            case (led)                                       // switch on which LED is current.
                LED_RED:    R_LED = 1'b1;                    // Red's turn: drive the red pin high (LED on).
                LED_YELLOW: Y_LED = 1'b1;                    // Yellow's turn: drive the yellow pin high.
                LED_GREEN:  G_LED = 1'b1;                    // Green's turn: drive the green pin high.
                default:    ;                                // Unused encoding: do nothing (empty statement, like ";" in C), so all LEDs stay off.
            endcase                                          // End of switch.
        end                                                  // End of if.
    end                                                      // End of output block. R_LED/Y_LED/G_LED go out of the module to the physical pins (see constraints/traffic_light.cst).

endmodule                                                    // End of the module ("}" of the class).
