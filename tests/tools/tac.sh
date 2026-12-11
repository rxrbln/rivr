#!/bin/sh
# rivr - the cases of tests/tools/tac.rv (PROG=tac tests/tools/tac.sh DIR > tests/tools/tac.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

printf 'one\ntwo\nthree\n' > $d/a
printf 'first\nsecond' > $d/nonl
printf 'alpha::beta::gamma::' > $d/sep
printf ':a:b:c' > $d/bef
: > $d/empty

run() {
	in=$1
	shift
	printf '== %s <%s\n' "$*" "$in"
	n=$#
	for a; do
		case $a in @*) a=$d/${a#@} ;; esac
		set -- "$@" "$a"
	done
	shift $n
	$PROG "$@" < $d/$in > $d/out 2> $d/err
	echo "-- exit $?"
	sed "s|$d/||g" $d/out
	printf '\n'
	sed "s|$d/||g; s/^/E: /" $d/err
}

run a
run empty
run nonl
run a @a @nonl
run sep -s '::'
run bef -b -s ':'
run a @missing
echo "== pseudo-file"
if [ -r /sys/devices/system/cpu/online ]; then
	$PROG /sys/devices/system/cpu/online > $d/sys.out 2> $d/sys.err
	echo "-- exit $?"
	cat /sys/devices/system/cpu/online > $d/sys.ref
	cmp -s $d/sys.out $d/sys.ref && echo "match" || echo "MISMATCH"
	sed "s/^/E: /" $d/sys.err
else
	echo "-- exit 0"
	echo "match"
fi
rm -rf $d
