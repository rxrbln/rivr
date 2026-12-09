#!/bin/sh
# rivr - the cases of tests/tools/fold.rv (PROG=fold tests/tools/fold.sh DIR > tests/tools/fold.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

printf 'The quick brown fox jumps over the lazy dog.\n' > $d/a
printf '1234567890123456789012345\n' > $d/num
printf 'a\tb\tc\td\n' > $d/tab
printf 'short' > $d/nonl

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

run a -w 15
run a -s -w 15
run num -w 10
run tab -w 10
run tab -b -w 4
run nonl -w 3
run a -w 20 @a @num
run a @missing
rm -rf $d
