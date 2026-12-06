#!/bin/bash
# Open-source build of traffic_top_nano20k (traffic_top without the Walk pin, see src/traffic_top_nano20k.sv) for the Tang Nano 20K: Yosys -> nextpnr-himbaechel -> Apicula (gowin_pack).
# Produces build/traffic_top_nano20k.fs, which can be loaded with:
#     openFPGALoader -b tangnano20k build/traffic_top_nano20k.fs        (or with Gowin Programmer)
# It also prints whether the design fits and meets timing at 27 MHz.
# Needs: yosys, nextpnr-himbaechel (built with the gowin uarch and GW2A-18C), apycula (pip install apycula).
# Set NEXTPNR=/path/to/nextpnr-himbaechel if it is not on PATH.
cd "$(dirname "$0")" || exit 1
NEXTPNR="${NEXTPNR:-nextpnr-himbaechel}"
mkdir -p build
set -e
yosys -q -l build/yosys.log -p "read_verilog -sv src/traffic_top_nano20k.sv src/traffic_top.sv src/uart_rx.sv src/watchdog.sv src/traffic_fsm.sv; synth_gowin -top traffic_top_nano20k -json build/top.json"
"$NEXTPNR" --json build/top.json --write build/pnr.json --device GW2AR-LV18QN88C8/I7 \
    --vopt family=GW2A-18C --vopt cst=constraints/tang_nano_20k.cst --freq 27 > build/pnr.log 2>&1
grep -E "Device utilisation|IOB:|LUT4:|DFF:|Max frequency" build/pnr.log
gowin_pack -d GW2A-18C -o build/traffic_top_nano20k.fs build/pnr.json
echo "OK: build/traffic_top_nano20k.fs"
