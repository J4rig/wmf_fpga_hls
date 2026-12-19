#!/bin/bash
# Vivado xsim simulation of the wmf_cube_swir50 RTL with the lightweight testbench.
#   ./run_sim.sh [cube.bin]     (default ../wmf_cube_swir50_vivado2.bin, a 2-column cube)
# Steps: collect RTL -> memory image -> xvlog/xvhdl -> xelab -> xsim -> compare with Python references.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
CUBE="$(realpath "${1:-$HERE/../wmf_cube_swir50_vivado2.bin}")"
HLS="$HERE/../WMF_CUBE_SWIR50/hls"
source /tools/Xilinx/2025.2/Vivado/settings64.sh >/dev/null 2>&1 || true

# 1. RTL from HLS synthesis + floating-point IP simulation wrappers.
#    The wrappers come from a Vitis cosim run of this component if there is one; otherwise they are taken from
#    ../../WMF_CUBE (same floating-point IP configurations, checked against the *_ip.tcl files) with the
#    wmf_cube_ entity prefix renamed to wmf_cube_swir50_.
mkdir -p "$HERE/rtl/ip"
cp "$HLS"/syn/verilog/*.v "$HERE/rtl/"
cp "$HLS"/syn/verilog/*.dat "$HERE/rtl/" 2>/dev/null || true
if compgen -G "$HLS/sim/verilog/ip/xil_defaultlib/*.vhd" >/dev/null; then
    cp "$HLS"/sim/verilog/ip/xil_defaultlib/*.vhd "$HERE/rtl/ip/"
else
    REF="$HERE/../../WMF_CUBE/WMF_CUBE/hls"
    for tcl in "$HLS"/syn/verilog/*_ip.tcl; do
        name="$(basename "$tcl" .tcl)"                       # wmf_cube_swir50_<core>_ip
        ref_name="wmf_cube_${name#wmf_cube_swir50_}"
        sed 's/wmf_cube_swir50_/wmf_cube_/g' "$tcl" | diff -q - "$REF/syn/verilog/$ref_name.tcl" >/dev/null \
            || { echo "IP configuration differs from WMF_CUBE: $name" >&2; exit 1; }
        sed 's/wmf_cube_/wmf_cube_swir50_/g' "$REF/sim/verilog/ip/xil_defaultlib/$ref_name.vhd" > "$HERE/rtl/ip/$name.vhd"
    done
fi

# 2. Memory image + parameters
mkdir -p "$HERE/run"
cd "$HERE/run"
python3 "$HERE/make_sim_data.py" "$CUBE" --out-dir "$HERE/run"
cp "$HERE"/rtl/*.dat . 2>/dev/null || true

# 3. Compile and elaborate
xvhdl --work xil_defaultlib "$HERE"/rtl/ip/*.vhd > xvhdl.log
xvlog --work xil_defaultlib "$HERE"/rtl/*.v "$XILINX_VIVADO/data/verilog/src/glbl.v" > xvlog_rtl.log
xvlog -sv --work xil_defaultlib -i "$HERE/run" "$HERE/axi_mem_slave.sv" "$HERE/tb_wmf_cube_swir50.sv" > xvlog_tb.log
xelab xil_defaultlib.tb_wmf_cube_swir50 xil_defaultlib.glbl -relax -O3 \
    -L xil_defaultlib -L floating_point_v7_1_21 -L unisims_ver -L xpm \
    -s tb_wmf_cube_swir50_sim > xelab.log

# 4. Simulate
/usr/bin/time -v xsim tb_wmf_cube_swir50_sim -R 2>time.log | tee xsim_run.log
grep -E "Elapsed|Maximum resident" time.log || true

# 5. Compare with the Python references stored in the cube file
python3 "$HERE/compare_sim.py" "$CUBE" --scores "$HERE/run/scores_rtl.hex"
