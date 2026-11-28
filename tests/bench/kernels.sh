#!/bin/bash
# rivr - kernel suites (tests/lib/SUITE.rv: utf8 adler32 image linpack, or those
# named) against the same loops in C (tests/bench/SUITEk.c at -O2 without
# vectorization, -O2 and -O3 -march=native): rivr scalar, with its
# baseline vector unit and each extension of EXTS (default: x64 avx2
# avx512, arm64 sve sve2, rv64 v); on the host or, with RIVR_OBJ_DIR,
# from objects built already (RIVR_OBJ_DIR/SUITE/rivr-*.o, tests/bench/remote.sh)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
RIVR=${RIVR:-build/rivr}
OPT=${BENCH_OPT:--O1}
CC=${CC:-gcc}
SUITES=${*:-utf8 adler32 image linpack}
D=build/bench/kernels
PIN_CMD=${PIN:+taskset -c $PIN}
for S in $SUITES; do
	mkdir -p $D/$S
	if [ -z "$RIVR_OBJ_DIR" ]; then
		T=$($RIVR --host-target)
		case $T in x64) X=${EXTS-avx2 avx512} ;; arm64) X=${EXTS-sve sve2} ;; rv64) X=${EXTS-v} ;; *) X=${EXTS-} ;; esac
		$RIVR $OPT --no-feature vec -c tests/lib/$S.rv -o $D/$S/rivr-scalar.o || exit 1
		$RIVR $OPT -c tests/lib/$S.rv -o $D/$S/rivr-vec.o || exit 1
		for e in $X; do $RIVR $OPT --target-ext $e -c tests/lib/$S.rv -o $D/$S/rivr-$e.o || exit 1; done
		objs=$D/$S
	else
		objs=$RIVR_OBJ_DIR/$S
	fi
	$CC -O2 -fno-tree-vectorize -fno-tree-slp-vectorize -DPFX=s_ -c tests/bench/${S}k.c -o $D/$S/c-s.o || exit 1
	$CC -O2 -DPFX=o2_ -c tests/bench/${S}k.c -o $D/$S/c-o2.o || exit 1
	$CC -O3 -march=native -DPFX=o3_ -c tests/bench/${S}k.c -o $D/$S/c-o3.o || exit 1
	libs=
	[ $S = adler32 ] && libs=-lz
	[ $S = linpack ] && libs=-lm
	first=c
	for o in $objs/rivr-*.o; do
		n=$(basename $o .o)
		$CC -O2 -Itests/bench -o $D/$S/$n tests/bench/$S.c $o $D/$S/c-s.o $D/$S/c-o2.o $D/$S/c-o3.o $libs || exit 1
		$PIN_CMD $D/$S/$n "${n/-/ $OPT }" $first || exit 1
		first=
	done
done
