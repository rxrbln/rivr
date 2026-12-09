#!/bin/sh
# rivr - the cases of tests/tools/cat.rv (PROG=cat tests/tools/cat.sh DIR > tests/tools/cat.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

printf 'one\ntwo\nthree\n' > $d/a
printf 'alpha\tbeta\n\n\n\ngamma\n' > $d/b
printf 'no-newline' > $d/nonl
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

run a
run a @a @b
run a @nonl @a
run a -n @b
run a -b @b
run a -bn @b
run a -s @b
run a -ns @b
run a -bs @b
run a -E @b
run a -T @b
run a -nETs @b
run a -n @nonl @a
run a - @a
run empty
run a @missing @a
rm -rf $d
