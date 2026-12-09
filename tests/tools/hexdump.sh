#!/bin/sh
# rivr - the cases of tests/tools/hexdump.rv: runs the program (the command
# words in $PROG) on inputs written into the directory $1 and prints each
# case's output, messages and exit status; tests/tools/hexdump.expect is this
# output of util-linux hexdump
# (PROG=hexdump tests/tools/hexdump.sh DIR > tests/tools/hexdump.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

printf 'Hello, World!\n\000\001\007\010\011\012\013\014\015\177\200\377' > $d/bin
printf '0123456789abcdef0123456789abcdef0123456789abcdefXYZ' > $d/rep
printf '0123456789abcdef0123456789abcdef' > $d/rep2
printf 'A' > $d/one
printf 'abc' > $d/a
printf 'def' > $d/b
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
	: > $d/out
	$PROG "$@" < $d/$in > ${to:-$d/out} 2> $d/err
	echo "-- exit $?"
}
show() { cat $d/out; sed "s|$d/||g; s/^/E: /" $d/err; }
case_() { run "$@"; show; }

case_ bin
case_ bin -C
case_ bin -b
case_ bin -c
case_ bin -x
case_ rep -C
case_ rep -C -v
case_ rep2 -C
case_ rep2 -C -v
case_ one
case_ one -C
case_ one -b
case_ one -c
case_ one -x
case_ empty
case_ empty -C
case_ bin -C -s 5 -n 10
case_ bin -C -s 0x10 -n 0x08
case_ empty -C -s 100 @bin
case_ bin -C -n 0
case_ empty -C @a @b
case_ empty @a @b
case_ empty @missing
case_ empty @missing @a
rm -rf $d
