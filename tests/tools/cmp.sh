#!/bin/sh
# rivr - the cases of tests/tools/cmp.rv (PROG=cmp tests/tools/cmp.sh DIR > tests/tools/cmp.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

printf 'abc\ndef\nghi\n' > $d/a
printf 'abc\ndef\nghi\n' > $d/a2
printf 'abc\ndXf\nghi\n' > $d/b
printf 'abc\n' > $d/short
printf 'abc\ndef' > $d/nonl
: > $d/empty
printf '0123456789abcdef\n' > $d/long1
printf '0123456789AbcdeF\n' > $d/long2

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

run a @a @a2
run a @a @b
run a -s @a @a2
run a -s @a @b
run a -l @a @b
run a -l @long1 @long2
run a -n 5 @a @b
run a -n 6 @a @b
run a -l -n 12 @long1 @long2
run a @a @short
run a -l @a @short
run a @a @nonl
run a @a @empty
run a @empty @empty
run a @a -
run b @a -
run a - -
run a @missing @a
run a -s @missing @a
rm -rf $d
