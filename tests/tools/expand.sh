#!/bin/sh
# rivr - the cases of tests/tools/expand.rv (PROG=expand tests/tools/expand.sh DIR > tests/tools/expand.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

printf '\ta\tb\n  \tc\t\td\n1234567\tx\n' > $d/a
printf 'a\tb\tc\td\n' > $d/b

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

run a
run a -t 4
run a -i
run a -i -t 4
run b -t 3,8,12
run a @a @b
run a @missing
rm -rf $d
