#!/bin/bash
# rivr - the benchmark tests in Linux/i860 on MAME, all in one boot
# (tests/i860/batch.sh), each linked at its own address: executed
# instructions from MAME's per-address profile (tests/i860/insns.cc adds
# the delay slots MAME does not count), of them in delay slots and nops,
# and the emulated run time in microseconds (fork to exit, the kernel's
# share included, which varies by a few percent with the position in the
# batch). Also the static .text bytes and nops of each program. MAME
# charges every instruction and dual-mode pair the same, so these compare
# builds, not the real machine's clocks.
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
cd "$(dirname "$0")/../.." || exit 1
RIVR=${RIVR:-build/rivr}
OPT=${BENCH_OPT:--O2}
TESTS=${TESTS:-sha256 dhrystone coremark richards linpack scimark image utf8 adler32 vector mul32}
D=${D:-tmp/bench/i860$OPT}
tool=objs/i860/insns
mkdir -p objs/i860
if [ ! -x $tool ] || [ tests/i860/insns.cc -nt $tool ]; then
	${CXX:-c++} -O2 -std=c++17 -Wall -fno-exceptions -fno-rtti -o $tool tests/i860/insns.cc || exit 1
fi
rm -rf $D
mkdir -p $D
base=$((0x20000000))
for t in $TESTS; do
	src="tests/lib/sys/i860.rv tests/lib/std.rv $(sed -n 's,^// flags: *,,p' tests/$t.rv) tests/$t.rv"
	$RIVR --target i860 $OPT $RIVR_FLAGS --image-base $(printf 0x%x $base) $src -o $D/$t || exit 1
	base=$((base + 0x1000000))
done
I860_PROFILE=$PWD/$D/profile tests/i860/batch.sh $D $TESTS > $D/batch.log 2>&1 || { tail -5 $D/batch.log >&2; exit 1; }
printf "%-10s %12s %7s %10s %10s %8s %6s\n" test insns slots nops us text snops
for t in $TESTS; do
	want=$(sed -n 's,^// exit: *,,p' tests/$t.rv)
	[ "$(cat $D/$t.code)" = "${want:-0}" ] || { echo "$t: exit $(cat $D/$t.code)" >&2; exit 1; }
	[ ! -f tests/$t.expect ] || cmp -s $D/$t.out tests/$t.expect || { echo "$t: wrong output" >&2; exit 1; }
	read insns slots nops < <($tool $D/$t $D/profile)
	llvm-objcopy -O binary -j .text $D/$t $D/$t.text
	words=$(od -An -v -tx4 $D/$t.text | tr -s ' ' '\n' | grep -c .)
	snops=$(od -An -v -tx4 $D/$t.text | tr -s ' ' '\n' | grep -c '^a0000000$')
	printf "%-10s %12s %6.1f%% %10s %10s %8s %6s\n" $t $insns $(awk "BEGIN { print 100 * $slots / $insns }") $nops \
		"$(awk -v t=$t '$1 == t { print $3 }' $D/i860-results.txt)" $((words * 4)) $snops
done
