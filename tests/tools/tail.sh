#!/bin/sh
# rivr - the cases of tests/tools/tail.rv (PROG=tail tests/tools/tail.sh DIR > tests/tools/tail.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

awk 'BEGIN { for (i = 1; i <= 15; i++) printf "line %d\n", i }' > $d/f1
printf 'alpha\nbeta\ngamma\n' > $d/f2
printf 'one\ntwo\nthree' > $d/nonl
printf 'a\0b\0c\0d\0' > $d/nul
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
run f1 -n +13 @f1
run f1 -n +1 @f2
run f1 -n +0 @f2
run f1 -n 2 @nonl
run f1 -n 10 @f2
run f1 -c 10 @f1
run f1 -c +7 @f2
run f1 -c 0 @f1
run f1 -n 2 @f1 @f2
run f1 -q -n 2 @f1 @f2
run f1 -v -n 2 @f2
run f2 -n 2 - @f2
run empty -n 5
run_z nul -z -n 2 @nul
run_z nul -z -n +3 @nul
run f1 -n 2 @missing @f2
printf '== -f -n 2 @follow\n'
printf 'init1\ninit2\ninit3\n' > $d/follow
$PROG -f -n 2 $d/follow > $d/out 2> $d/err &
tpid=$!
sleep 0.2
printf 'appended1\n' >> $d/follow
sleep 0.2
printf 'appended2\n' >> $d/follow
sleep 0.2
kill $tpid 2>/dev/null
wait $tpid 2>/dev/null
cat $d/out
sed "s|$d/||g; s/^/E: /" $d/err
rm -rf $d
