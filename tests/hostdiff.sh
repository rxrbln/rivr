#!/bin/sh
# rivr - host independence: the compiler writes the same code whatever C++
# compiler built it. The programs of the test suite (tests/*.rv, tests/opt,
# tests/c, tests/cxx) are compiled at OPT (default -O2) for each TARGET by two
# builds, RIVR (default build/rivr) and RIVR2 (one built by another C++
# compiler: make BUILD=objs/clang CXX=clang++), and their images compared.
# Reported are
#   HOST DIFF  an image the two builds write differently (both stay in
#              tmp/hostdiff/TARGET, NAME.1 and NAME.2)
#   HOST FAIL  a program only one of them compiles
# usage: RIVR2=objs/clang/rivr tests/hostdiff.sh [TARGET...]  (default: x86-64 ppc)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only

cd "$(dirname "$0")/.." || exit 1
RIVR=${RIVR:-build/rivr}
: ${OPT:=-O2}
[ -x "$RIVR" ] && [ -x "$RIVR2" ] || { echo "hostdiff: RIVR ($RIVR) and RIVR2 ($RIVR2) must be two builds of the compiler" >&2; exit 1; }

if [ "$1" != --one ]; then
	[ $# = 0 ] && set -- x86-64 ppc
	st=0
	for T; do
		O=tmp/hostdiff/$T
		rm -rf $O; mkdir -p $O
		ls tests/*.rv tests/opt/*.rv tests/c/*.c tests/cxx/*.cc |
			RIVR="$RIVR" RIVR2="$RIVR2" OPT="$OPT" xargs -P ${JOBS:-$(nproc)} -n 1 "$0" --one $T > $O/log
		same=$(grep -c '^same ' $O/log) diff=$(grep -c '^HOST ' $O/log)
		grep '^HOST ' $O/log | sort
		echo "$T $OPT: $same programs the same, $diff differ"
		[ "$diff" = 0 ] && [ "$same" != 0 ] || st=1
	done
	exit $st
fi

T=$2 t=$3 O=tmp/hostdiff/$2
n=$(basename ${t%.*})
case $t in tests/opt/*) n=opt-$n ;; tests/c/*) n=c-$n ;; tests/cxx/*) n=cxx-$n ;; esac
only=$(sed -n 's,^// only: *,,p' $t)
[ -n "$only" ] && case " $only " in *" $T "*) ;; *) exit 0 ;; esac
case " $(sed -n 's,^// not-on: *,,p' $t) " in *" $T "*) exit 0 ;; esac
# -I lib: the library by one name in both builds' debug information
flags="$(sed -n 's,^// flags: *,,p' $t) $(sed -n "s,^// flags-$T: *,,p" $t) -I . -I lib"
case $T in alpha|m68k) flags="$flags -mieee" ;; esac
srcs="lib/sys/$T.rv lib/std.rv $t"
case $t in *.c|*.cc) srcs="$srcs tests/c/rt.rv $(sed -n 's,^// with: *,,p' $t)" ;; esac
grep -qx "// ir-standalone" $t && srcs=$t && flags="$flags -c"
ulimit -c 0; ulimit -d ${RIVR_MEMLIMIT:-2097152}
timeout ${RIVR_TIMEOUT:-300} $RIVR --target $T $OPT -w $flags $srcs -o $O/$n.1 2> /dev/null; r1=$?
timeout ${RIVR_TIMEOUT:-300} $RIVR2 --target $T $OPT -w $flags $srcs -o $O/$n.2 2> /dev/null; r2=$?
# a program not for this target fails in both builds alike
if [ $r1 != 0 ] && [ $r2 != 0 ]; then
	rm -f $O/$n.1 $O/$n.2
elif [ $r1 != 0 ] || [ $r2 != 0 ]; then
	echo "HOST FAIL $T $n (exit $r1 and $r2)"
elif cmp -s $O/$n.1 $O/$n.2; then
	echo "same $n"; rm -f $O/$n.1 $O/$n.2
else
	echo "HOST DIFF $T $n"
fi
