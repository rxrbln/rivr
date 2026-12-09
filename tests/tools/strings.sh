#!/bin/sh
# rivr - the cases of tests/tools/strings.rv (PROG=strings tests/tools/strings.sh DIR > tests/tools/strings.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

printf '\000\001ab\000hello world\000\002\003foo\000bar\tbaz\000\377test1234' > $d/bin
printf 'abc\000defg\000hi\n' > $d/small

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

run bin
run bin -n 3
run bin -t d @bin
run bin -t o @bin
run bin -t x @bin
run bin -f @bin @small
run bin -f
run bin @missing
rm -rf $d
