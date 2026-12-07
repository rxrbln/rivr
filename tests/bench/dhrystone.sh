#!/bin/bash
# rivr - Dhrystone 2.1: the rivr port against gcc and tcc (where installed),
# best of BENCH_RUNS (2) runs;
# RIVR_EXE is a port built already (for another machine), PIN a CPU to run on
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
RUNS=${RUNS:-100000000}
RIVR=${RIVR:-build/rivr}
ulimit -d ${RIVR_MEMLIMIT:-2097152}
OPT=${BENCH_OPT:--O2}
CC=${CC:-gcc}
D=build/bench
mkdir -p $D
PIN_CMD=${PIN:+taskset -c $PIN}
if [ -n "$RIVR_EXE" ]; then
	cp $RIVR_EXE $D/dhry-rivr || exit 1
else
	sed "s/^const isize RUNS = .*/const isize RUNS = $RUNS;/" tests/dhrystone.rv > $D/dhrystone.rv
	$RIVR $OPT lib/sys/$($RIVR --host-target).rv lib/std.rv $D/dhrystone.rv -o $D/dhry-rivr || exit 1
fi
$CC -O2 -w -DRUNS=$RUNS tests/bench/dhrystone.c -o $D/dhry-cc || exit 1
$CC -O2 -fno-inline -w -DRUNS=$RUNS tests/bench/dhrystone.c -o $D/dhry-cc-noinline || exit 1
$CC -O2 -fno-inline -w -DRUNS=$RUNS -DBYTE_STR tests/bench/dhrystone.c -o $D/dhry-cc-bytestr || exit 1
TCC=${TCC-$(command -v tcc)}
tcc=
[ -n "$TCC" ] && { $TCC -w -DRUNS=$RUNS tests/bench/dhrystone.c -o $D/dhry-tcc || exit 1; tcc=tcc:dhry-tcc; }

best() {
	local b=0
	for ((i = 0; i < ${BENCH_RUNS:-2}; i++)); do
		local t0=$(date +%s%N)
		$PIN_CMD $1 > $D/out || { echo "$1 failed" >&2; exit 1; }
		local t=$(( $(date +%s%N) - t0 ))
		[ $b = 0 -o $t -lt $b ] && b=$t
	done
	# Arr_2_Glob[8][7] counts the runs (RUNS + 10)
	cmp -s <(sed "s/^\(Arr_2_Glob\[8\]\[7\]: \)$((RUNS + 10))$/\12010/" $D/out) tests/dhrystone.expect \
		|| { echo "$1: wrong final values" >&2; exit 1; }
	echo $b
}

# RIVR_ONLY: rivr's port only, no reference run (no ratio)
ref=0
[ -z "$RIVR_ONLY" ] && { ref=$(best $D/dhry-cc) || exit 1; }
printf "%-22s %10s %12s %8s %8s\n" "" "ms" "Dhry/s" "DMIPS" "vs $CC"
for p in "rivr $OPT:dhry-rivr" "$CC -O2:dhry-cc" "$CC -O2 -fno-inline:dhry-cc-noinline" \
	"  + byte string loops:dhry-cc-bytestr" $tcc; do
	[ -n "$RIVR_ONLY" ] && [ "${p#*:}" != dhry-rivr ] && continue
	t=$(best $D/${p#*:}) || exit 1
	awk -v n="${p%%:*}" -v t=$t -v r=$RUNS -v ref=$ref 'BEGIN {
		d = r / (t / 1e9); printf "%-22s %10.1f %12.0f %8.0f %8s\n", n, t / 1e6, d, d / 1757, ref ? sprintf("%.2fx", ref / t) : "-" }'
done
rm -f $D/out
