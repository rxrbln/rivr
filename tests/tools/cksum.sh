#!/bin/sh
# rivr - the cases of tests/tools/cksum.rv (PROG=cksum tests/tools/cksum.sh DIR > tests/tools/cksum.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

: > $d/empty
printf 'hello\n' > $d/a
printf '123456789' > $d/digits
printf 'The quick brown fox jumps over the lazy dog\n' > $d/fox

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
	sed "s|$d/||g; s/^/E: /" $d/err
}

run empty
run a
run digits
run empty @empty @a @digits @fox
run a - @digits
run empty @missing @a
rm -rf $d
