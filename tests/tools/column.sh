#!/bin/sh
# rivr - the cases of tests/tools/column.rv (PROG=column tests/tools/column.sh DIR > tests/tools/column.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

printf 'alpha\nbeta\ngamma\ndelta\nepsilon\nzeta\neta\n' > $d/list
printf 'name age city\nalice 30 berlin\nbob 7 new-york\ncharlie 100 tokyo\n' > $d/tbl
printf 'root:x:0:0::/root:/bin/sh\nbin:x:1:1:bin:/bin:\n' > $d/passwd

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

run list -c 25
run list -c 18
run tbl -t
run tbl -t -o ' | '
run passwd -t -s :
run passwd -t -s : -n
run passwd -t -s : -n -o '|'
run list @missing
rm -rf $d
