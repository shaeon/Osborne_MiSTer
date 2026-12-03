# Osborne 1 simulation

Verilator testbench for `rtl/osborne1.sv`: it boots the real ROM and CP/M from raw disk images,
types on the keyboard, and saves the text screen and a PNG. It runs at about 1/5.5 of real
time on an Apple M-series Mac.

## Build

```
cd sim && ./build.sh            # Verilator 5, zlib; macOS or Linux
```

The CPU is **t80sv** (`sim/t80sv/`, a SystemVerilog translation of T80 that is cycle-identical
to the VHDL and passes SingleStepTests/z80 and ZEXALL). The FPGA build still uses `rtl/T80`
(VHDL); `build.sh` only swaps the module name in a copy of `osborne1.sv`.
`CPU=ghdl ./build.sh` converts `rtl/T80` with `ghdl --synth` instead, as the original script did,
but GHDL 5.1.1 produces a T80 that fetches wrong operands from the first instruction
(`OUT (3),A` goes to port 00 and the ROM restarts forever), so use it only with a GHDL known to work.

## Run

```
./obj/vsim -a OS1SYSD.img -t 30 -o out \
    -w "Insert" "\n"  -on "to run CP/M" "{ESC}"  -w "A>" "DIR\n"  -until "A>"  -expect "COM"
```

| Option | |
|---|---|
| `-a img` / `-b img` | drives A: and B: (raw 102400-byte SD or 204800-byte DD); writes go to `img.out` |
| `-t secs` | emulated seconds to run at most |
| `-k t "keys"` | type keys at time t |
| `-w "text" "keys"` | wait until the screen contains text, then type keys (steps run in order) |
| `-on "text" "keys"` | one-shot trigger: when text first appears, type keys (e.g. leave a HELP menu) |
| `-until "text"` | stop when all steps are done, the screen contains text and has been still for `-settle` secs (0.5) |
| `-wsettle secs` | `-w` steps also wait for the screen to be still this long |
| `-idle secs` | stop when the screen has not changed for secs |
| `-stopon "text"` | stop as soon as text appears (e.g. `BOOT ERROR`) |
| `-expect "text"` | the final screen must contain text; otherwise exit status 1 |
| `-shot t name` | save `name.png` at time t |
| `-o dir` | where `screen.txt`, `frame.png`, `frame.pgm` and `ram.bin` go |
| `-p` | SCREEN-PAC fitted |
| `-s t "text"` | serial input at time t; serial output is printed at the end |
| `-save f` / `-load f` | Verilator state |
| `-v n`, `-f t0 t1` | I/O trace, fetch-address trace |

Keys: ASCII (shift is added for capitals and symbols), `\n` or a real newline for RETURN, `\e`,
and `{ESC} {RET} {TAB} {BS} {UP} {DOWN} {LEFT} {RIGHT} {SP} {F10} {LOCK} {^C} {P 5}`
(ctrl+letter; pause in tenths of a second).
The last line is `RESULT PASS|FAIL ...`; exit status 0 = pass, 1 = an `-expect` failed,
2 = a `-w` step never matched, 3 = usage error.

## Sweep a disk library

```
python3 sweep.py --disks images/ --sysdisk images/OS1SYSD.img --out results/ -j 12
```

Boots every image (or mounts it as B: under the system disk when it has no boot tracks or gives
BOOT ERROR), runs DIR, and writes `results/results.tsv` (restartable) and a contact sheet
`results/index.html`. Status: OK (DIR listed files), EMPTY, AUTORUN (the disk started a program),
NOBOOT, BLANK, ERROR (BOOT ERROR, Bdos Err, ...).

## Check the same disks on a MiSTer

```
python3 hwrun.py --sweep results/ --out hw/ --host <mister-ip> --rbf _Computer/Osborne_YYYYMMDD
```

Replays each sweep run on a MiSTer (ssh as root plus the mrext remote for the keyboard), takes a
screenshot, reads it back to text with `shot2text.py` (the screenshot is 52 x 24 cells of 16 x 10;
each cell is matched against the character ROM) and compares it with the simulator's screen:
MATCH, CLOSE (>= 90 % similar) or DIFF. `hw/index.html` shows both side by side.
