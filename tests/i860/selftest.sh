#!/bin/bash
# Test of the i860 batch runner with nolibc programs of the i860 tree's GCC:
# output, exit codes, signals, the time limit and N (150) programs of 20 to
# 200 KB; compares every result byte for byte. Exit 77: skipped.
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
source /etc/profile
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
I860=${I860:-$HOME/src/i860}
gcc=$I860/objs/install/bin/i860-unknown-linux-gnu-gcc
sysroot=$I860/objs/linux-i860/sysroot/include
out=$root/tmp/i860/selftest
N=${N:-150}
[ -x $gcc ] && [ -f $sysroot/nolibc.h ] || { echo "i860 selftest: skipped: no i860 toolchain" >&2; exit 77; }
# bytes, not UTF-8 characters, from awk's printf %c
export LC_ALL=C

rm -rf $out
mkdir -p $out/exp
cc() { $gcc -Os -static -nostdlib -fno-use-linker-plugin -fno-asynchronous-unwind-tables -Wall \
	-include nolibc.h -isystem $sysroot -o $out/$1 $here/selftest.c -lgcc -DPAD=$2 || exit 1; }
cc base 1
for k in 20 100 200; do cc pad$k $k; done

names="hello stderr segv loop binary big abort orphan stdin"
for n in $names; do cp $out/base $out/$n; done
e=$out/exp
printf 'hello world\n' > $e/hello.out
printf 'to stdout\n' > $e/stderr.out; printf 'to stderr\n' > $e/stderr.err
printf 'before the fault\n' > $e/segv.out
awk 'BEGIN { for (i = 255; i >= 0; i--) printf "%c", i }' > $e/binary.out
awk 'BEGIN { printf "%c%c%c", 255, 254, 253 }' > $e/binary.err
awk 'BEGIN { for (i = 0; i < 4000; i++) printf "line %d of the big output\n", i }' > $e/big.out
printf 'parent exits\n' > $e/orphan.out
printf 'read 0\n' > $e/stdin.out
for n in $names; do echo 0 > $e/$n.code; done
echo 3 > $e/stderr.code; echo 139 > $e/segv.code; echo 137 > $e/loop.code; echo 134 > $e/abort.code
sizes=(20 100 200)
for i in $(seq 1 $N); do
	n=p$i k=${sizes[$((i % 3))]}
	cp $out/pad$k $out/$n
	echo "$n $k $((k * 32896))" > $e/$n.out
	echo $((i & 255)) > $e/$n.code
	names="$names $n"
done
for n in $names; do touch $e/$n.out $e/$n.err; done
du -sh --apparent-size $out | sed 's/^/i860 selftest: programs /' >&2

I860_TIME_LIMIT=${I860_TIME_LIMIT:-5} $here/batch.sh $out $names
rc=$?
[ $rc = 0 ] || exit $rc
fail=0
for n in $names; do
	for x in out err code; do
		cmp -s $e/$n.$x $out/$n.$x || { echo "FAIL $n.$x"; fail=$((fail + 1)); }
	done
done
echo "i860 selftest: $(echo $names | wc -w) programs, $fail mismatches"
[ $fail = 0 ]
