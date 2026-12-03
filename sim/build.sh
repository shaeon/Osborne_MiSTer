#!/bin/bash
# Verilator simulation of the core (macOS and Linux). The CPU is rtl/t80sv, the same as the FPGA build.
# Usage: cd sim && ./build.sh && ./obj/vsim -a disk.img -w "Insert" "\n" -until "A>" -expect "A>"
set -e
cd "$(dirname "$0")"
R=../rtl
JOBS=${JOBS:-4}
ln -sfn ../rom rom
CPU_SRC=$R/t80sv/t80sv_all.sv
# ROMs by absolute path, so vsim runs from any directory
ROMDIR=$(cd ../rom && pwd)
sed "s|\"rom/|\"$ROMDIR/|" $R/osborne1.sv > osborne1_sim.sv
verilator --savable --cc --exe --build -O3 --x-assign fast --x-initial fast -j $JOBS --top-module osborne1 +1364-2005ext+v \
  -Wno-fatal -Wno-lint -Wno-style -CFLAGS -O2 -LDFLAGS -lz -Mdir obj pub.vlt $CPU_SRC \
  $R/pia6821.sv $R/acia6850.sv $R/osb_keyboard.sv $R/wd1793.sv osborne1_sim.sv tb.cpp -o vsim
