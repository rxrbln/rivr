#!/bin/bash
# rivr - approximate IA-64 performance without the machine: the benchmark
# tests run under qemu-ia64 with the ia64cycles plugin (in-order issue of
# the executed groups with register latencies, no caches or prediction);
# compare builds, not clocks
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
RIVR=${RIVR:-build/rivr}
OPT=${BENCH_OPT:--O2}
QEMU=${QEMU_IA64:-/srv/qemu-system-ia64/build/qemu-ia64}
QINC=${QEMU_INC:-$(dirname "$(dirname "$QEMU")")/include/plugins}
TESTS=${TESTS:-sha256 dhrystone coremark richards linpack scimark image utf8 adler32 vector mul32}
D=build/bench/qemu-ia64
mkdir -p $D
${CXX:-g++} -O2 -std=c++17 -shared -fPIC -fno-exceptions -fno-rtti $(pkg-config --cflags glib-2.0) -I"$QINC" \
	-o $D/ia64cycles.so tests/bench/ia64cycles.cc || exit 1
printf "%-10s %12s %12s %12s %12s %11s\n" test cycles stalls bundles slots slots/cycle
for t in $TESTS; do
	src="tests/lib/sys/ia64.rv tests/lib/std.rv $(sed -n 's,^// flags: *,,p' tests/$t.rv) tests/$t.rv"
	$RIVR --target ia64 $OPT $src -o $D/$t || exit 1
	# PROFILE=1: modeled cycles per function, the top ones in $D/$t.prof
	$QEMU -plugin $D/ia64cycles.so${PROFILE:+,profile=$D/$t.raw} -d plugin -D $D/$t.log $D/$t >$D/$t.out
	rc=$?
	want=$(sed -n 's,^// exit: *,,p' tests/$t.rv)
	[ "$rc" = "${want:-0}" ] || { echo "$t: exit $rc" >&2; exit 1; }
	[ ! -f tests/$t.expect ] || cmp -s $D/$t.out tests/$t.expect || { echo "$t: wrong output" >&2; exit 1; }
	r=$(grep '^ia64cycles:' $D/$t.log)
	set -- $r
	printf "%-10s %12s %12s %12s %12s %11s\n" $t $3 $5 $7 $9 ${11}
	if [ -n "$PROFILE" ]; then
		# addresses as 16 hex digits, compared as strings (awk's numbers are doubles)
		nm -n $D/$t | awk 'NR == FNR { if ($2 ~ /^[tT]$/) { a[++n] = "x" $1; s[n] = $3 } next }
			{ x = "x" $1; lo = 1; hi = n; while (lo < hi) { m = int((lo + hi + 1) / 2); if (a[m] <= x) lo = m; else hi = m - 1 }
			  c[s[lo]] += $2; t += $2 }
			END { for (f in c) printf "%12d %5.1f%% %s\n", c[f], 100 * c[f] / t, f }' - $D/$t.raw | sort -rn | head -12 > $D/$t.prof
		rm -f $D/$t.raw
	fi
done
