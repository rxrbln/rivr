#!/bin/bash
# rivr - CRC-32 and raw DEFLATE (lib/std/deflate.rv) against portable C
# slicing-by-8 CRC-32 ($CC -O2) and system zlib (-lz); PIN selects a CPU
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
RIVR=${RIVR:-build/rivr}
ulimit -d ${RIVR_MEMLIMIT:-2097152}
OPT=${BENCH_OPT:--O2}
CC=${CC:-gcc}
OBJCOPY=${OBJCOPY:-llvm-objcopy}
D=build/bench
mkdir -p $D
if [ -n "$RIVR_OBJ" ]; then
	cp $RIVR_OBJ $D/deflate-rv.o || exit 1
else
	$RIVR -c $OPT tests/bench/deflatek.rv -o $D/deflate-rv.o || exit 1
fi
# keep only the benchmark entry points global so std.* symbols do not collide with libc/zlib
$OBJCOPY --keep-global-symbol=rv_crc32 --keep-global-symbol=rv_deflate --keep-global-symbol=rv_inflate $D/deflate-rv.o || exit 1
$CC -O2 -Wall ${BENCH_RUNS:+-DBENCH_RUNS=$BENCH_RUNS} -o $D/deflate tests/bench/deflate.c $D/deflate-rv.o -lz || exit 1
${PIN:+taskset -c $PIN} $D/deflate "$@"
