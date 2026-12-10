#!/bin/sh
# rivr - the cases of tests/tools/tsort.rv (PROG=tsort tests/tools/tsort.sh DIR > tests/tools/tsort.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

printf 'a b\nb c\nc d\n' > $d/chain
printf 'a b\na c\nb d\nc d\ne e\n' > $d/dag
printf 'a b\nb c\nc a\nc d\n' > $d/loop
printf 'a b c\n' > $d/odd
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
	sed "s|$d/||g; s/^/E: /" $d/err
}

run chain
run dag
run dag @dag
run loop
run odd
run empty
run empty @missing
rm -rf $d
