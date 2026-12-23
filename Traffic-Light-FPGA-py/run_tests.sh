#!/bin/bash
# Runs every test of the project.
#
#     ./run_tests.sh          about 1 minute: the SystemVerilog testbenches, lint, latch check and the Python tests
#     ./run_tests.sh --full   also starts the virtual board and checks the whole chain with real bytes (about 1 more minute)
#
# Needs: iverilog and python3. Optional (skipped if missing): verilator (lint), yosys (latch check).
# The --full test also needs verilator 5, g++ and make (it builds the simulated chip once).
cd "$(dirname "$0")" || exit 1
mkdir -p sim
fail=0
SRC="src/traffic_top.sv src/uart_rx.sv src/watchdog.sv src/traffic_fsm.sv"   # the whole chip

run_tb() {   # run_tb <name> <testbench module> <files...>
    name="$1"; top="$2"; shift 2
    # Icarus 11 rejects "int unsigned" in parameter declarations. Only a temporary copy is adapted, never the source.
    sed -E 's/(parameter|localparam) int unsigned/\1 integer/g' "$@" > "sim/$name.sv"
    iverilog -g2012 -s "$top" -o "sim/$name.vvp" "sim/$name.sv" || { echo "FAIL (compile): $name"; fail=1; return; }
    out=$(vvp "sim/$name.vvp")
    echo "$out" | grep -E "^(PASS|FAIL)" | head -3
    echo "$out" | grep -q "^PASS" || fail=1
}

echo "== simulation (SystemVerilog testbenches) =="
run_tb fsm      tb_traffic_fsm   src/traffic_fsm.sv tb/tb_traffic_fsm.sv
run_tb modes    tb_traffic_modes src/traffic_fsm.sv tb/tb_traffic_modes.sv
run_tb watchdog tb_watchdog      src/watchdog.sv    tb/tb_watchdog.sv
run_tb uart_rx  tb_uart_rx       src/uart_rx.sv     tb/tb_uart_rx.sv
run_tb top      tb_traffic_top   $SRC               tb/tb_traffic_top.sv

if command -v verilator >/dev/null; then
    echo "== lint (verilator) =="
    # Newer Verilator (5.0xx from 2024 on) warns about "variable with an initial value that is also assigned in a process"
    # (PROCASSINIT). That is on purpose here: the design has no reset input, the initial values ARE its power-up state.
    # Older versions do not know this warning and would reject the switch, so try it on an empty module first.
    extra=""
    echo "module lint_probe; endmodule" > sim/lint_probe.sv
    verilator --lint-only -Wno-PROCASSINIT sim/lint_probe.sv >/dev/null 2>&1 && extra="-Wno-PROCASSINIT"
    verilator --lint-only -Wall $extra --top-module traffic_top $SRC && echo "PASS: lint" || { echo "FAIL: lint"; fail=1; }
fi
if command -v yosys >/dev/null; then
    echo "== latch check (yosys) =="
    if yosys -p "read_verilog -sv $SRC; hierarchy -top traffic_top; proc; opt; stat" 2>&1 | grep -q "Latch inferred"; then
        echo "FAIL: latch found"; fail=1
    else
        echo "PASS: no latches"
    fi
fi

echo "== Python tests (protocol, sender, dashboard model) =="
if python3 -m unittest tests.test_protocol tests.test_sender tests.test_board tests.test_chip 2>sim/python_tests.log; then
    echo "PASS: $(grep -E '^Ran ' sim/python_tests.log)"
else
    echo "FAIL: Python tests, see sim/python_tests.log"; tail -20 sim/python_tests.log; fail=1
fi

if [ "$1" = "--full" ]; then
    echo "== whole chain: virtual board + real bytes (slow) =="
    if python3 -m unittest tests.test_virtual_board_live 2>sim/live_test.log; then
        echo "PASS: virtual board, $(grep -E '^Ran ' sim/live_test.log)"
    else
        echo "FAIL: live test, see sim/live_test.log"; tail -25 sim/live_test.log; fail=1
    fi
fi

[ $fail = 0 ] && echo "ALL OK" || { echo "SOMETHING FAILED"; exit 1; }
