#!/bin/bash
# rivr - UTF-8 kernels (tests/lib/utf8.rv) against the same loops in C:
# rivr scalar, with its baseline vector unit and with each extension of
# EXTS (default: x64 avx2 avx512, arm64 sve sve2, rv64 v), on the host or,
# with RIVR_OBJ_DIR, from objects built already (tests/bench/remote.sh)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
RIVR=${RIVR:-build/rivr}
OPT=${BENCH_OPT:--O1}
CC=${CC:-gcc}
D=build/bench/utf8
PIN_CMD=${PIN:+taskset -c $PIN}
mkdir -p $D
if [ -z "$RIVR_OBJ_DIR" ]; then
	T=$($RIVR --host-target)
	case $T in x64) EXTS=${EXTS-avx2 avx512} ;; arm64) EXTS=${EXTS-sve sve2} ;; rv64) EXTS=${EXTS-v} ;; esac
	$RIVR $OPT --no-feature vec -c tests/lib/utf8.rv -o $D/rivr-scalar.o || exit 1
	$RIVR $OPT -c tests/lib/utf8.rv -o $D/rivr-vec.o || exit 1
	for e in $EXTS; do $RIVR $OPT --target-ext $e -c tests/lib/utf8.rv -o $D/rivr-$e.o || exit 1; done
	RIVR_OBJ_DIR=$D
fi
$CC -O2 -DPFX=o2_ -c tests/bench/utf8k.c -o $D/c-o2.o || exit 1
$CC -O3 -march=native -DPFX=o3_ -c tests/bench/utf8k.c -o $D/c-o3.o || exit 1
first=c
for o in $RIVR_OBJ_DIR/rivr-*.o; do
	n=$(basename $o .o)
	$CC -O2 -o $D/$n tests/bench/utf8.c $o $D/c-o2.o $D/c-o3.o || exit 1
	$PIN_CMD $D/$n "${n/-/ $OPT }" $first || exit 1
	first=
done
