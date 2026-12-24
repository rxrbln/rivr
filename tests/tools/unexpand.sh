#!/bin/sh
# rivr - the cases of tests/tools/unexpand.rv (PROG=unexpand tests/tools/unexpand.sh DIR > tests/tools/unexpand.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. "$(dirname "$0")/driver.sh"

printf '        a        b\n    c    d\n1234567 a\n123456  a\n' > $d/a
printf '   a     b   c\n' > $d/b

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
	sed "s|$d/||g; s/\t/<TAB>/g" $d/out
	sed "s|$d/||g; s/^/E: /" $d/err
}

run a
run a -a
run a -t 4
run a -t 4 --first-only
run b -t 3,9,13
run a @missing
printf 'Köln    x\n日本    y\n' > $d/utf8
run utf8 -a
rm -rf $d
