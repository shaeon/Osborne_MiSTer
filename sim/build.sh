#!/bin/bash
# Verilator simulation of the core (macOS and Linux). The CPU is rtl/t80sv, the same as the FPGA build.
# Usage: cd sim && ./build.sh && ./obj/vsim -a disk.img -w "Insert" "\n" -until "A>" -expect "A>"
set -e
cd "$(dirname "$0")"
R=../rtl
JOBS=${JOBS:-4}
CPU_SRC=$R/t80sv/t80sv_all.sv
# The ROMs are not in the repo: put boot0.rom and boot1.rom (osborne.zip) in sim/roms, or set
# OSB_ROMS / use -roms. The default folder is compiled in by absolute path.
ROMDIR=$(pwd)/roms
verilator --savable --cc --exe --build -O3 --x-assign fast --x-initial fast -j $JOBS --top-module osborne1 +1364-2005ext+v \
  -Wno-fatal -Wno-lint -Wno-style -CFLAGS -O2 -CFLAGS -DROMDIR='\"'$ROMDIR'\"' -LDFLAGS -lz -Mdir obj pub.vlt $CPU_SRC \
  $R/pia6821.sv $R/acia6850.sv $R/osb_keyboard.sv $R/wd1793.sv $R/osborne1.sv tb.cpp -o vsim
