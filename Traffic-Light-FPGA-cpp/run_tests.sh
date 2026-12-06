#!/bin/bash
# Runs every simulation testbench, the C++ camera tests and the lint checks. Run it from the project folder:
#     ./run_tests.sh          quick (about 45 s)
#     ./run_tests.sh --quick-e2e   also the keyboard end-to-end test on the virtual board (about 1 minute more)
#     ./run_tests.sh --full   also replays two recorded sender sessions and runs the real-time virtual-board test (about 5 min more; with the open-source FPGA tools installed it also builds the bitstream and checks 27 MHz timing)
# Needs: iverilog (Icarus Verilog). The camera tests also need g++, cmake and OpenCV (see build_cpp.sh).
# Optional: verilator (lint) and yosys (latch check); skipped if missing.
cd "$(dirname "$0")" || exit 1
case "${1:-}" in
    ""|--full|--quick-e2e) ;;
    -h|--help) sed -n '2,6p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "Unknown option: $1 (use --full, --quick-e2e or no option; --help shows more)"; exit 2 ;;
esac
mkdir -p sim
fail=0

run_tb() {   # run_tb <name> <top testbench module> <source files...>
    name="$1"; top="$2"; shift 2
    if ! iverilog -g2012 -s "$top" -o "sim/$name.vvp" "$@" 2> "sim/$name.err"; then
        echo "FAIL (compile): $name"; cat "sim/$name.err"; fail=1; return
    fi
    out=$(vvp "sim/$name.vvp" 2>&1)
    line=$(echo "$out" | grep -E "^(PASS|FAIL)" | head -1)
    echo "${line:-FAIL (no result line): $name}"
    echo "$line" | grep -q "^PASS" || { echo "$out" | head -20; fail=1; }
}

echo "== simulation =="
run_tb light     tb_traffic_light src/traffic_light.sv tb/tb_traffic_light.sv
run_tb fsm       tb_traffic_fsm   src/traffic_fsm.sv   tb/tb_traffic_fsm.sv
run_tb modes     tb_traffic_modes src/traffic_fsm.sv   tb/tb_traffic_modes.sv
run_tb uart_rx   tb_uart_rx       src/uart_rx.sv       tb/tb_uart_rx.sv
run_tb watchdog  tb_watchdog      src/watchdog.sv      tb/tb_watchdog.sv
run_tb top       tb_traffic_top   src/traffic_top.sv src/uart_rx.sv src/watchdog.sv src/traffic_fsm.sv tb/tb_traffic_top.sv

CAMERA_BUILT=0
echo "== camera programs (C++, camera/sender.cpp) =="
if command -v cmake >/dev/null && command -v g++ >/dev/null; then
    if ./build_cpp.sh > sim/build_cpp.out 2>&1; then
        CAMERA_BUILT=1
        if out=$(camera/bin/test_sender 2>&1); then echo "PASS: camera/test_sender ($(echo "$out" | grep -E '^Ran'))"
        else echo "FAIL: camera/test_sender"; echo "$out" | tail -20; fail=1; fi
    else
        echo "FAIL: the camera programs did not build (is OpenCV installed?)"; tail -5 sim/build_cpp.out; fail=1
    fi
else
    echo "skipped: needs g++ and cmake (and the OpenCV development files)"
fi

if [ "$1" = "--full" ]; then
    echo "== replay of real sender sessions (slow) =="
    SRC="src/traffic_top.sv src/uart_rx.sv src/watchdog.sv src/traffic_fsm.sv"
    if iverilog -g2012 -s tb_sender_replay -o sim/replay.vvp $SRC tb/tb_sender_replay.sv 2> sim/replay.err; then
        for t in tb/traces/sender_fake.txt tb/traces/sender_video.txt; do
            line=$(vvp sim/replay.vvp +trace=$t 2>&1 | grep -E "^(PASS|FAIL)" | head -1)
            echo "${line:-FAIL (no result line): $t}"
            echo "$line" | grep -q "^PASS" || fail=1
        done
    else echo "FAIL (compile): replay"; cat sim/replay.err; fail=1; fi
fi

if [ "$1" = "--full" ] || [ "$1" = "--quick-e2e" ]; then
    echo "== virtual board end to end: real sender -> simulated FPGA, in real time (slow) =="
    only=""
    [ "$1" = "--quick-e2e" ] && only="--only keyboard"
    if command -v verilator >/dev/null && [ $CAMERA_BUILT = 1 ]; then
        if virtual_board/bin/test_e2e $only; then :; else fail=1; fi
    else
        echo "skipped: needs verilator 5 and the built C++ programs"
    fi
fi

if [ "$1" = "--full" ] && command -v nextpnr-himbaechel >/dev/null && command -v gowin_pack >/dev/null && command -v yosys >/dev/null; then
    echo "== bitstream for the Nano 20K: fit and timing at 27 MHz =="
    if out=$(./build_oss.sh 2>&1) && echo "$out" | grep -q "PASS at 27.00 MHz"; then
        echo "PASS: bitstream builds and meets 27 MHz timing ($(echo "$out" | grep -E 'LUT4' | tr -s ' '))"
    else
        echo "FAIL: bitstream build or timing"; echo "$out" | tail -8; fail=1
    fi
fi

echo "== preview window: X button =="
out=$(camera/test_preview_close.sh 2>&1); echo "$out" | head -3
echo "$out" | grep -q "^FAIL" && fail=1

if command -v x86_64-w64-mingw32-g++-posix >/dev/null; then
    echo "== Windows port: cross-compile check (compiles and links, does not run) =="
    if out=$(./check_windows_port.sh 2>&1); then echo "PASS: camera programs compile and link for Windows"
    else echo "FAIL: Windows cross-compile"; echo "$out" | grep FAIL | head -5; fail=1; fi
fi

if command -v verilator >/dev/null; then
    echo "== lint (verilator) =="
    verilator --lint-only -Wall --top-module traffic_top src/traffic_top.sv src/uart_rx.sv src/watchdog.sv src/traffic_fsm.sv \
        && echo "PASS: lint traffic_top" || { echo "FAIL: lint traffic_top"; fail=1; }
    verilator --lint-only -Wall --top-module traffic_top_nano20k src/traffic_top_nano20k.sv src/traffic_top.sv src/uart_rx.sv src/watchdog.sv src/traffic_fsm.sv \
        && echo "PASS: lint traffic_top_nano20k" || { echo "FAIL: lint traffic_top_nano20k"; fail=1; }
    verilator --lint-only -Wall --top-module traffic_light src/traffic_light.sv \
        && echo "PASS: lint traffic_light" || { echo "FAIL: lint traffic_light"; fail=1; }
fi

if command -v yosys >/dev/null; then
    echo "== synthesis check (yosys) =="
    ys=$(yosys -p "read_verilog -sv src/traffic_top.sv src/uart_rx.sv src/watchdog.sv src/traffic_fsm.sv; hierarchy -top traffic_top; proc; opt; stat" 2>&1)
    rc=$?
    if [ $rc -ne 0 ] || echo "$ys" | grep -q "Latch inferred"; then
        echo "FAIL: yosys reported an error or an inferred latch"; echo "$ys" | grep -E "ERROR|Latch inferred" | head -5; fail=1
    else
        echo "PASS: no latches inferred in traffic_top"
    fi
fi

[ $fail -eq 0 ] && echo "ALL OK" || echo "SOMETHING FAILED"
exit $fail
