#!/bin/sh
# rivr - the cases of tests/tools/sha256sum.rv (PROG=sha256sum tests/tools/sha256sum.sh DIR > tests/tools/sha256sum.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

: > $d/empty
printf 'hello\n' > $d/a
printf 'The quick brown fox jumps over the lazy dog' > $d/b

cat << EOF > $d/sums.ok
e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855  $d/empty
5891b5b522d5df086d0ff0b110fbd9d21bb4fc7163af34d08286a2e846f6be03  $d/a
d7a8fbb307d7809469ca9abcb0082e4f8d5651e46d3cdb762d02d0bf37c9e592 *$d/b
EOF

cat << EOF > $d/sums.bad
5891b5b522d5df086d0ff0b110fbd9d21bb4fc7163af34d08286a2e846f6be03  $d/a
0000000000000000000000000000000000000000000000000000000000000000  $d/b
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
run a
run empty @empty @a @b
run empty -b @a
run a - @b
run empty -c @sums.ok
run empty -c --quiet @sums.ok
run empty -c --status @sums.ok
run empty -c @sums.bad
run empty -c --status @sums.bad
run empty @missing @a
rm -rf $d
