#!/bin/bash
# rivr - run times of the benchmark tests in Linux/i860 on MAME, all in one
# boot (tests/i860/batch.sh): emulated microseconds from fork to exit. MAME
# charges every instruction and every dual-mode pair the same two clocks,
# so this counts issued instructions (with the kernel's share), not the
# real machine's clocks; for comparing builds. Also the static .text bytes
# and nops of each program.
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
cd "$(dirname "$0")/../.." || exit 1
RIVR=${RIVR:-build/rivr}
OPT=${BENCH_OPT:--O2}
TESTS=${TESTS:-sha256 dhrystone coremark richards linpack scimark image utf8 adler32 vector mul32}
D=${D:-tmp/bench/i860$OPT}
rm -rf $D
mkdir -p $D
for t in $TESTS; do
	src="tests/lib/sys/i860.rv tests/lib/std.rv $(sed -n 's,^// flags: *,,p' tests/$t.rv) tests/$t.rv"
	$RIVR --target i860 $OPT $RIVR_FLAGS $src -o $D/$t || exit 1
done
tests/i860/batch.sh $D $TESTS > $D/batch.log 2>&1 || { tail -5 $D/batch.log >&2; exit 1; }
printf "%-10s %12s %8s %6s\n" test us text nops
for t in $TESTS; do
	want=$(sed -n 's,^// exit: *,,p' tests/$t.rv)
	[ "$(cat $D/$t.code)" = "${want:-0}" ] || { echo "$t: exit $(cat $D/$t.code)" >&2; exit 1; }
	[ ! -f tests/$t.expect ] || cmp -s $D/$t.out tests/$t.expect || { echo "$t: wrong output" >&2; exit 1; }
	llvm-objcopy -O binary -j .text $D/$t $D/$t.text
	words=$(od -An -v -tx4 $D/$t.text | tr -s ' ' '\n' | grep -c .)
	nops=$(od -An -v -tx4 $D/$t.text | tr -s ' ' '\n' | grep -c '^a0000000$')
	printf "%-10s %12s %8s %6s\n" $t "$(awk -v t=$t '$1 == t { print $3 }' $D/i860-results.txt)" $((words * 4)) $nops
done
