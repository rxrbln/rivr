#!/bin/sh
# rivr - the math library's accuracy against the host's libm: tests/lib/math.rv
# as an object (OPT, default -O2, and FLAGS; its symbols prefixed rv_)
# linked with tests/libm/ulp.cc; TARGET=i386 for the x87 code (-m32); the
# argument is the number of random arguments per sweep
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
cd "$(dirname "$0")/../.." || exit 1
RIVR=${RIVR:-build/rivr}
TARGET=${TARGET:-$($RIVR --host-target)}
M=
# (the harness in SSE2 for the same arguments as on x86-64)
[ $TARGET = i386 ] && M="-m32 -msse2 -mfpmath=sse"
D=tmp/libm/$TARGET
mkdir -p $D
rm -f $D/math.o $D/mathp.o $D/ulp
$RIVR --target $TARGET ${OPT:--O2} $FLAGS -c tests/lib/math.rv -o $D/math.o || exit 1
llvm-objcopy --prefix-symbols=rv_ $D/math.o $D/mathp.o || exit 1
${CXX:-g++} $M -O2 -fno-builtin -o $D/ulp tests/libm/ulp.cc $D/mathp.o -lm || exit 1
$D/ulp "$@"
