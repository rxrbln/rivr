#!/bin/sh
# rivr - the cases of tests/tools/patch.rv: runs the program (the command words in
# $PROG) on inputs written into the directory $1 and prints each case's
# output, messages and exit status; tests/tools/patch.expect is this output of GNU
# patch (PROG=patch tests/tools/patch.sh DIR > tests/tools/patch.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d/sub || exit 1
export LC_ALL=C

printf 'one\ntwo\nthree\nfour\nfive\nsix\nseven\neight\nnine\nten\n' > $d/orig
printf 'one\nTWO\nthree\nfour\nfive\nsix\nseven\neight\nNINE\nten\neleven\n' > $d/mod
printf '0\n00\none\ntwo\nthree\nfour\nfive\nsix\nseven\neight\nnine\nten\n' > $d/shifted
printf 'alpha\nbeta' > $d/nonl1
printf 'alpha\nBETA\n' > $d/nonl2
printf 'x\ny\nz\n' > $d/bad
: > $d/empty

diff -u $d/orig $d/mod > $d/u.patch
diff $d/orig $d/mod > $d/n.patch
diff -u $d/nonl1 $d/nonl2 > $d/nonl.patch
diff -u $d/empty $d/bad > $d/add.patch
diff -u --label a/sub/target --label b/sub/target $d/orig $d/mod > $d/p1.patch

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
show() {
	sed "s|$d/||g" $d/out
	sed "s|$d/||g; s/^/E: /" $d/err
}
case_() { run "$@"; show; }

# unified and normal diffs to stdout (-o -) and via stdin/-i
case_ u.patch -s @orig -o -
case_ empty -s @orig -i @u.patch -o -
case_ n.patch -s @orig -o -
case_ empty -s @orig -i @n.patch -o -

# reverse (-R) round-trip
case_ u.patch -s -R @mod -o -
case_ n.patch -s -R @mod -o -

# shifted target lines (hunk offset search)
case_ u.patch -s @shifted -o -

# missing trailing newline handling
case_ nonl.patch -s @nonl1 -o -
case_ nonl.patch -s -R @nonl2 -o -

# pure insertion into empty file and pure deletion (-R)
case_ add.patch -s @empty -o -
case_ add.patch -s -R @bad -o -

# -o FILE (non-silent)
case_ u.patch @orig -o @out1
cat $d/out1

# -p 1 in-place patching via header filename
cp $d/orig $d/sub/target
case $PROG in /*) P=$PROG ;; */*) P=$(pwd)/$PROG ;; *) P=$PROG ;; esac
printf '== -s -p1 <p1.patch\n'
(cd $d && $P -s -p1 < p1.patch) > $d/out 2> $d/err
echo "-- exit $?"
show
cat $d/sub/target

# -N (already applied / reversed)
case_ u.patch -s -N -r - @mod -o @out2

# rejected hunk (exit 1)
case_ u.patch -s -r - @bad -o @out3

# missing patch file (exit 2)
case_ empty -s @orig -i @missing

rm -rf $d
