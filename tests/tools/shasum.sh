#!/bin/sh
# rivr - the cases of tests/tools/shasum.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

: > $d/empty
printf 'abc' > $d/abc
# 300 bytes: crosses both 64-byte (SHA-1/256) and 128-byte (SHA-512) block boundaries
s='0123456789'
s="$s$s$s$s$s$s$s$s$s$s"
printf '%s%s%s' "$s" "$s" "$s" > $d/long

cat << EOF > $d/sums.ok
da39a3ee5e6b4b0d3255bfef95601890afd80709  $d/empty
23097d223405d8228642a477bda255b32aadbce4bda0b3f7e36c9da7  $d/abc
ba6ab297dbb2bcbc66d54fb768e01920acb58b5552455834f4563807cbd46efb *$d/long
cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed8086072ba1e7cc2358baeca134c825a7  $d/abc
0e36f261671f447cf7bc4805250b447013406eeaf2c8ef49b5800c3ad45d28b7d14ebfff3849571784fa1027b4115602690dfd34e2f004cb23c08b16d4e66279  $d/long
EOF

cat << EOF > $d/sums.512224
4634270f707b6a54daae7530460842e20e37ed265ceee9a43e8924aa  $d/abc
EOF

cat << EOF > $d/sums.512256
53048e2681941ef99b2e29b76b4c7dabe4c2d0c634fc6d46e0e2f13107e7af23  $d/abc
EOF

cat << EOF > $d/sums.bad
a9993e364706816aba3e25717850c26c9cd0d89d  $d/abc
0000000000000000000000000000000000000000000000000000000000000000  $d/long
not a valid checksum line
a9993e364706816aba3e25717850c26c9cd0d89d  $d/missing
EOF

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

run empty
run abc
run empty @empty @abc @long
run empty -b @abc
run abc - @long
run empty -a 1 @empty @abc @long
run empty -a 224 @empty @abc @long
run empty -a 256 @empty @abc @long
run empty -a 384 @empty @abc @long
run empty -a 512 @empty @abc @long
run empty -a 512224 @empty @abc @long
run empty -a 512256 @empty @abc @long
run empty -a 512/224 @abc
run empty -a 512/256 @abc
run empty -c @sums.ok
run empty -c --quiet @sums.ok
run empty -c --status @sums.ok
run empty -a 512224 -c @sums.512224
run empty -a 512256 -c @sums.512256
run empty -c @sums.bad
run empty -c -w @sums.bad
run empty -c -s @sums.bad
run empty @missing @abc
run empty -a 999 @empty

# argv[0] basename auto-detection
case $PROG in /*) abs=$PROG ;; *) abs=$PWD/$PROG ;; esac
for name in sha1sum sha224sum sha256sum sha384sum sha512sum; do
	ln -sf "$abs" "$d/$name"
	printf '== %s @abc\n' "$name"
	"$d/$name" "$d/abc" | sed "s|$d/||g"
done
rm -rf $d
