#!/bin/sh
# rivr - the cases of tests/tools/head.rv (PROG=head tests/tools/head.sh DIR > tests/tools/head.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. "$(dirname "$0")/driver.sh"

awk 'BEGIN { for (i = 1; i <= 15; i++) printf "line %d\n", i }' > $d/f1
printf 'alpha\nbeta\ngamma\n' > $d/f2
printf 'one\ntwo\nthree' > $d/nonl
printf 'a\0b\0c\0d\0' > $d/nul
: > $d/empty

run() {
	case_run "$@"
	show
}

run_z() {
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
	tr '\0' '@' < $d/out
	echo
	sed "s|$d/||g; s/^/E: /" $d/err
}

run f1
run f1 -n 3 @f1
run f1 -n 0 @f1
run f1 -n -12 @f1
run f1 -n -1 @nonl
run f1 -n -5 @f2
run f1 -n -0 @f2
run f1 -c 10 @f1
run f1 -c -6 @f2
run f1 -c 0 @f1
run f1 -n 2 @f1 @f2
run f1 -q -n 2 @f1 @f2
run f1 -v -n 2 @f2
run f2 -n 2 - @f2
run empty -n 5
run_z nul -z -n 2 @nul
run_z nul -z -n -1 @nul
run f1 -n 2 @missing @f2
rm -rf $d
