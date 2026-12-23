#!/bin/bash
# rivr - executed instructions of the benchmark tests under qemu user mode
# (tests/bench/insns.cc), per test and, with PROFILE=1, per function in
# build/bench/insns-TARGET/TEST.prof: compares builds of one target, not
# clocks. On x86 the padding nops among them are counted apart: they move
# with the code's size, insns less nops is the work. TARGET as for
# --target; QEMU_CPU picks the CPU model, RIVR_FLAGS
# adds options (-mieee, --cpu +EXT ...), NOFLAGS (a sed pattern) drops some
# of a test's own (-ffp-contract=off, to measure contraction). The qemu is
# tests/targets.sh's (objs/ builds of qemu-ia64, qemu-sparc64 and qemu-sh4
# where present), QEMU any other (qemu-sparc32plus for 32-bit SPARC V8+);
# QEMU_INC the plugin header of a qemu that is not the system's.
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
T=${1:?usage: qemu-insns.sh TARGET}
RIVR=${RIVR:-build/rivr}
OPT=${BENCH_OPT:--O2}
TESTS=${TESTS:-sha256 dhrystone coremark richards linpack scimark image utf8 adler32 vector mul32}
. tests/targets.sh
case $T in avr | bfin | bpf* | i860 | hppa64 | *-windows | *-krnl | *-macos) echo "qemu-insns.sh: no qemu for $T" >&2; exit 1 ;; esac
Q=$(qemu_of $T)
[ -n "$QEMU" ] && Q=$QEMU
D=build/bench/insns-$T
mkdir -p $D
${CXX:-g++} -O2 -std=c++17 -shared -fPIC -fno-exceptions -fno-rtti $(pkg-config --cflags glib-2.0) ${QEMU_INC:+-I"$QEMU_INC"} \
	-o $D/insns.so tests/bench/insns.cc || exit 1
printf "%-10s %14s %10s\n" test insns nops
for t in $TESTS; do
	f="$(sed -n 's,^// flags: *,,p' tests/$t.rv) $(sed -n "s,^// flags-$T: *,,p" tests/$t.rv)"
	[ -z "$NOFLAGS" ] || f=$(printf "%s\n" "$f" | sed "s,$NOFLAGS,,g")
	src="-I . -I lib lib/sys/$T.rv lib/std.rv $f tests/$t.rv"
	$RIVR --target $T $OPT $RIVR_FLAGS $src -o $D/$t || exit 1
	$Q -plugin $D/insns.so${PROFILE:+,profile=$D/$t.raw} -d plugin -D $D/$t.log $D/$t > $D/$t.out
	rc=$?
	want=$(sed -n 's,^// exit: *,,p' tests/$t.rv)
	[ "$rc" = "${want:-0}" ] || { echo "$t: exit $rc" >&2; exit 1; }
	[ ! -f tests/$t.expect ] || cmp -s $D/$t.out tests/$t.expect || { echo "$t: wrong output" >&2; exit 1; }
	printf "%-10s %14s %10s\n" $t "$(sed -n 's/^insns: //p' $D/$t.log)" "$(sed -n 's/^nops: //p' $D/$t.log)"
	if [ -n "$PROFILE" ]; then
		llvm-nm -n $D/$t | awk 'NR == FNR { if ($2 ~ /^[tT]$/) { a[++n] = sprintf("%16s", $1); gsub(/ /, "0", a[n]); a[n] = "x" a[n]; s[n] = $3 } next }
			{ x = "x" $1; lo = 1; hi = n; while (lo < hi) { m = int((lo + hi + 1) / 2); if (a[m] <= x) lo = m; else hi = m - 1 }
			  c[s[lo]] += $2; t += $2 }
			END { for (f in c) printf "%14d %5.1f%% %s\n", c[f], 100 * c[f] / t, f }' - $D/$t.raw | sort -rn | head -15 > $D/$t.prof
		rm -f $D/$t.raw
	fi
done
