#!/bin/sh
# rivr - how compile time and memory grow with the size of a program, one
# axis at a time: each step's program is four times the last one's size, so
# a step that costs much more than four times shows a pass that is not
# linear. The axes: funcs (many functions), fn (one function's statements),
# expr (an expression's depth) and nest (nested blocks), both within
# MAX_NEST, switch (cases), array (a constant array's elements). Each line:
# source size, CPU seconds, peak memory, image size and whether the program ran.
# usage: tests/fuzz/scale.sh AXIS [STEPS [TARGET [OPTION...]]]   (default: 4 steps, the host, -O2)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only

cd "$(dirname "$0")/../.." || exit 1
RIVR_BIN=${RIVR:-build/rivr}
. tests/fuzz/common.sh
case $1 in
funcs) n=250 gen="--funcs" ;;
fn) n=500 gen="--funcs 2 --isolate 0 --budget 100000000 --stmts" ;;
expr) n=3 gen="--funcs 4 --deep-expr" ;;
nest) n=3 gen="--funcs 4 --deep-nest" ;;
switch) n=1000 gen="--funcs 4 --big-switch" ;;
array) n=100000 gen="--funcs 4 --big-array" ;;
*) sed -n 's/^# usage: /usage: /p' "$0"; exit 2 ;;
esac
axis=$1 steps=${2:-4} t=${3:-$($RIVR_BIN --host-target)}
[ $# -gt 3 ] && shift 3 || set -- -O2
build_tool rvgen
build_tool rvtime
OUT=tmp/fuzz/scale
mkdir -p $OUT
# a compile may take the memory limit of tests/run.sh many times over
RIVR_MEMLIMIT=${RIVR_MEMLIMIT:-unlimited}
limits
st=0
while [ $steps -gt 0 ]; do
	bad=0
	f=$OUT/$axis$n
	build/rvgen --seed 1 $gen $n > $f.rv
	rm -f $f.bin $f.out $f.time
	build/rvtime $f.time timeout ${RIVR_TIMEOUT:-600} $RIVR_BIN --target $t "$@" -w $f.rv -o $f.bin 2> $f.err; rc=$?
	if [ $rc = 0 ]; then
		if timeout ${RUN_TIMEOUT:-600} $(runner $t "$*") $f.bin > $f.out 2>&1; then
			res=ran
		else
			res="RUN FAILED ($?)"; st=1; bad=1
		fi
	else
		res="COMPILE FAILED ($rc): $(head -n 1 $f.err)"; st=1; bad=1
	fi
	read cpu rss < $f.time
	awk -v a="$axis $n" -v b=$(wc -c < $f.rv) -v c=$cpu -v r=$rss -v i=$(wc -c < $f.bin 2> /dev/null || echo 0) -v s="$res" \
		'BEGIN { printf "%-14s source %7.2f MB  cpu %8.2f s  memory %6d MB  image %7d KB  %s\n", a, b / 1048576, c, r / 1024, i / 1024, s }'
	if [ $bad = 0 ]; then
		rm -f $f.rv $f.bin $f.out $f.err $f.time
	else
		echo "scale: preserving $f.*" >&2
	fi
	n=$((n * 4)) steps=$((steps - 1))
done
exit $st
