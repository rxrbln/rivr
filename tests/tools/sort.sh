#!/bin/sh
# rivr - the cases of tests/tools/sort.rv: runs the program (the command words in
# $PROG) on inputs written into the directory $1 and prints each case's
# output, messages and exit status; tests/tools/sort.expect is this output of GNU
# sort (PROG=sort tests/tools/sort.sh DIR > tests/tools/sort.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

printf 'pear\napple\nBanana\n10\n9\n-3\napple\n\nzebra\n' > $d/words
printf '3.5\n-2\n10\n007\n3.50\n-0\n0\nabc\n-10.25\n 4\n1e3\n.5\n' > $d/nums
printf 'b:2:x\na:10:y\nc:2:z\na:1:w\nb:10:v\n' > $d/colon
printf 'bob  42  red\nann 7 blue\n  carl 42 green\ndave\t7\tred\n' > $d/blanks
printf 'last\nline\nwithout\nnewline' > $d/nonl
printf 'b\0a\0c\0' > $d/nul
printf '\377\n\001\nA\na\n\200\n' > $d/bytes
printf 'x\ny\nx\n' > $d/dups
printf '1K\n2M\n500\n1.5K\n-2K\n0\n1G\n100k\n1T\n2P\n3E\n' > $d/human
printf 'v1.10\nv1.2\nv1.2a\nv1.2.1\nv1.02\nv2.0\nfoo10\nfoo2\n' > $d/vers
printf 'a\nb\nc\n' > $d/inorder
printf 'a\nc\nb\n' > $d/outorder
: > $d/empty
# many lines and a long one, as size and checksum
awk 'BEGIN { for (i = 3000; i > 0; i--) print (i * 7919) % 10007 }' > $d/many
awk 'BEGIN { for (i = 1; i <= 15000; i++) printf "%d,", i; print "end"; print "short" }' > $d/long

# the input file, then the arguments (@name: the file name in $d)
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
	$PROG "$@" < $d/$in > $d/out 2> $d/err
	echo "-- exit $?"
}
show() { cat $d/out; sed "s|$d/||; s/^/E: /" $d/err; }
case_() { run "$@"; show; }
case_od() { run "$@"; od -An -c $d/out; sed 's/^/E: /' $d/err; }
case_sum() { run "$@"; cksum < $d/out; sed 's/^/E: /' $d/err; }

case_ words
case_ words -r
case_ words -f
case_ words -u
case_ words -fu
case_ words -fs
case_ words -n
case_ nums -n
case_ nums -nr
case_ nums -nu
case_ nums
case_ colon -t: -k2
case_ colon -t: -k2 -n
case_ colon -t: -k2,2 -n
case_ colon -t: -k2,2n
case_ colon -t: -k1,1 -u
case_ colon -t: -k1,1 -s
case_ colon -t: -k1,1 -r
case_ colon -t: -k3
case_ colon -t: -k9
case_ colon --field-separator=: --key=2,2 --numeric-sort --reverse
case_ blanks -k2
case_ blanks -k2 -n
case_ blanks -k3,3
case_ blanks -k2,2 -n -s
case_ nonl
case_ nonl -r
case_ empty
case_ empty -n
case_od nul -z
case_od nul -zr
case_od bytes
case_ dups -u
case_ words @dups @nonl
case_ words - @dups
case_ words @missing
case_ words -t
case_ words -t ab
case_ words -k0
case_ words -k2,1
case_ words -k x
case_ words -o @sorted
cat $d/sorted
case_sum many -n
case_sum many
case_sum long -t, -k3 -n
case_ human -h
case_ human -hr
case_ vers -V
case_ vers -Vr
case_ inorder -c
case_ outorder -c
case_ inorder -c @inorder
case_ outorder -c @outorder
case_ dups -c -u
