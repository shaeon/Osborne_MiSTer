#!/bin/bash
# Verilator simulation of the core (macOS and Linux).
#   ./build.sh            CPU = t80sv (SystemVerilog T80, sim/t80sv/; the default)
#   CPU=ghdl ./build.sh   CPU = rtl/T80 VHDL converted with GHDL --synth (needs GHDL with synthesis).
#                         Note: GHDL 5.1.1 produces a T80 that does not run (wrong operands from the
#                         first instruction), so this path is kept only for GHDL versions known to work.
# Usage: cd sim && ./build.sh && ./obj/vsim -a disk.img -w "Insert" "\n" -until "A>" -expect "A>"
set -e
cd "$(dirname "$0")"
R=../rtl
CPU=${CPU:-t80sv}
JOBS=${JOBS:-4}
ln -sfn ../rom rom
if [ "$CPU" = ghdl ]; then
	ghdl -a --std=08 -fsynopsys $R/T80/T80_Pack.vhd $R/T80/T80_ALU.vhd $R/T80/T80_MCode.vhd $R/T80/T80_Reg.vhd $R/T80/T80.vhd $R/T80/T80s.vhd
	ghdl --synth --std=08 -fsynopsys --out=verilog T80s > t80s.v 2>/dev/null
	# GHDL output fixes: escaped identifiers, and (older GHDL) a name clash in the ALU
	perl -pi -e 's/\\([A-Za-z_][A-Za-z0-9_]*) /$1_esc /g' t80s.v
	L=$(grep -n '^  wire \[7:0\] alu_q;' t80s.v | sed -n 2p | cut -d: -f1)
	if [ -n "$L" ]; then
		perl -pi -e "s/alu_q;/alu_q_inst;/ if \$.==$L; s/assign alu_n371 = alu_q;/assign alu_n371 = alu_q_inst;/; s/\.q\(alu_q\)/.q(alu_q_inst)/" t80s.v
	fi
	CPU_SRC="t80s.v"
	TOP_SRC=$R/osborne1.sv
else
	# same ports as T80s, so only the module name changes
	sed 's/^T80s cpu/t80sv_T80s cpu/' $R/osborne1.sv > osborne1_sim.sv
	CPU_SRC="t80sv/t80sv_all.sv"
	TOP_SRC=osborne1_sim.sv
fi
# ROMs by absolute path, so vsim runs from any directory
ROMDIR=$(cd ../rom && pwd)
[ "$CPU" = ghdl ] && sed "s|\"rom/|\"$ROMDIR/|" $R/osborne1.sv > osborne1_sim.sv && TOP_SRC=osborne1_sim.sv
sed -i.bak "s|\"rom/|\"$ROMDIR/|" osborne1_sim.sv && rm -f osborne1_sim.sv.bak
verilator --savable --cc --exe --build -O3 --x-assign fast --x-initial fast -j $JOBS --top-module osborne1 +1364-2005ext+v \
  -Wno-fatal -Wno-lint -Wno-style -CFLAGS -O2 -LDFLAGS -lz -Mdir obj pub.vlt $CPU_SRC \
  $R/pia6821.sv $R/acia6850.sv $R/osb_keyboard.sv $R/wd1793.sv $TOP_SRC tb.cpp -o vsim
