#!/bin/bash
# Runs the three testbenches, then lint and a latch check.   ./run_tests.sh   (about 1 minute)
# Needs iverilog. verilator and yosys are optional (skipped if missing).
cd "$(dirname "$0")" || exit 1
mkdir -p sim
fail=0
SRC="src/traffic_top.sv src/uart_rx.sv src/traffic_fsm.sv"

run_tb() {   # run_tb <name> <testbench module> <files...>
    name="$1"; top="$2"; shift 2
    iverilog -g2012 -s "$top" -o "sim/$name.vvp" "$@" || { echo "FAIL (compile): $name"; fail=1; return; }
    out=$(vvp "sim/$name.vvp")
    echo "$out" | grep -E "^(PASS|FAIL)" | head -3
    echo "$out" | grep -q "^PASS" || fail=1
}

echo "== simulation =="
run_tb fsm     tb_traffic_fsm src/traffic_fsm.sv tb/tb_traffic_fsm.sv
run_tb uart_rx tb_uart_rx     src/uart_rx.sv     tb/tb_uart_rx.sv
run_tb top     tb_traffic_top $SRC               tb/tb_traffic_top.sv

if command -v verilator >/dev/null; then
    echo "== lint (verilator) =="
    verilator --lint-only -Wall --top-module traffic_top $SRC && echo "PASS: lint" || { echo "FAIL: lint"; fail=1; }
fi
if command -v yosys >/dev/null; then
    echo "== latch check (yosys) =="
    if yosys -p "read_verilog -sv $SRC; synth_gowin -top traffic_top" 2>&1 | grep -q "Latch inferred"; then echo "FAIL: latch found"; fail=1
    else echo "PASS: no latches"; fi
fi
[ $fail = 0 ] && echo "ALL OK" || { echo "SOMETHING FAILED"; exit 1; }
