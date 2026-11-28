#!/bin/bash
# rivr - make bench on $REMOTE (user@host): rivr's code is built here for
# that machine's target, the C side and the runs happen there (on CPU
# $PIN when set, taskset), C by $CC (default gcc)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
RIVR=${RIVR:-build/rivr}
OPT=${BENCH_OPT:--O1}
RUNS=${RUNS:-100000000}
CC=${CC:-gcc}
case $(tests/remote.sh -m) in
aarch64) T=arm64 ;; x86_64) T=x64 ;; riscv64) T=rv64 ;; ppc64le) T=ppc64 ;; ppc64) T=ppc64be ;; ppc) T=ppc ;;
*) echo "remote.sh: unknown machine of $REMOTE" >&2; exit 1 ;;
esac
D=build/bench/remote
rm -rf $D
mkdir -p $D/tests/bench
$RIVR --target $T -c $OPT tests/lib/sha256.rv -o $D/sha256-rv.o || exit 1
sed "s/^const i64 RUNS = .*/const i64 RUNS = $RUNS;/" tests/dhrystone.rv > $D/dhrystone.rv
$RIVR --target $T $OPT tests/lib/sys/$T.rv tests/lib/std.rv $D/dhrystone.rv -o $D/dhry-rivr || exit 1
cp tests/bench/sha256.c tests/bench/dhrystone.c tests/bench/dhrystone.sh $D/tests/bench/
cp tests/dhrystone.expect $D/tests/
echo "$T on $REMOTE${PIN:+, CPU $PIN}"
tar cf - -C $D . | ssh -o BatchMode=yes "$REMOTE" "d=\$(mktemp -d ~/.rivr-XXXXXX) || exit 1; cd \$d && tar xf - &&
	$CC -O2 -Wall -o sha256 tests/bench/sha256.c sha256-rv.o -lcrypto && ${PIN:+taskset -c $PIN} ./sha256 &&
	CC=$CC RIVR_EXE=dhry-rivr RUNS=$RUNS BENCH_OPT='$OPT' PIN='$PIN' tests/bench/dhrystone.sh; r=\$?; cd; rm -rf \$d; exit \$r"
