#!/bin/sh
# rivr - the cases of tests/tools/xxd.rv (PROG=xxd tests/tools/xxd.sh DIR > tests/tools/xxd.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

printf 'Hello, world!\n\000\001\002\003\177\200\376\377ABCDE' > $d/bin
printf '0123456789abcdefghijklmnopqrstuvwxyz' > $d/alpha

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

run bin @bin
run bin -u @bin
run bin -c 8 -g 4 @bin
run bin -c 8 -g 1 @bin
run bin -s 6 -l 10 @bin
run bin -s 0x10 -l 6 @bin
run bin -s -5 @bin
run bin -s 7 -l 6
run alpha -p @alpha
run alpha -p -c 10 -u @alpha
run bin -b @bin
run bin -b -c 4 @bin
case $PROG in
/*) ABS_PROG=$PROG ;;
*/*) ABS_PROG=$(pwd)/$PROG ;;
*) ABS_PROG=$PROG ;;
esac

(cd $d && $ABS_PROG -i bin) > $d/inc.out
echo "== -i bin"
cat $d/inc.out
run bin -i -l 8

echo "== roundtrip canonical"
$PROG $d/bin > $d/canon.hex
$PROG -r $d/canon.hex $d/canon.out
cmp -s $d/bin $d/canon.out && echo "ok" || echo "MISMATCH"

echo "== roundtrip plain"
$PROG -p $d/bin > $d/plain.hex
$PROG -r -p $d/plain.hex > $d/plain.out
cmp -s $d/bin $d/plain.out && echo "ok" || echo "MISMATCH"

echo "== reverse with offset jump"
printf '00000000: 4142\n00000004: 4344\n' | $PROG -r | $PROG -p

run bin @missing
rm -rf $d
