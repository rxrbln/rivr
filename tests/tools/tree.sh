#!/bin/sh
# rivr - the cases of tests/tools/tree.rv (PROG=tree tests/tools/tree.sh DIR > tests/tools/tree.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d/root/alpha/deep $d/root/beta $d/root/.hidden_dir $d/flat || exit 1
export LC_ALL=C

printf 'hello\n' > $d/root/a.txt
printf '0123456789\n' > $d/root/z.txt
printf 'secret\n' > $d/root/.dotfile
printf 'inside\n' > $d/root/.hidden_dir/h.txt
printf 'x\n' > $d/root/alpha/one.txt
printf 'xy\n' > $d/root/alpha/deep/two.txt
ln -s ../a.txt $d/root/beta/link_to_a
ln -s ../alpha $d/root/beta/link_to_dir

printf '12345' > $d/flat/five.bin
printf '' > $d/flat/empty.bin
printf 'abcdefghij' > $d/flat/ten.bin

run() {
	printf '== %s\n' "$*"
	n=$#
	for a; do
		case $a in @*) a=$d/${a#@} ;; esac
		set -- "$@" "$a"
	done
	shift $n
	$PROG "$@" > $d/out 2> $d/err
	echo "-- exit $?"
	sed "s|$d/||g" $d/out
	sed "s|$d/||g; s/^/E: /" $d/err
}

run @root
run --ascii @root
run -a @root
run -d @root
run -L 1 @root
run -L 2 @root
run -f --noreport @root
run --dirsfirst @root
run -s @flat
run @missing
run -L 0 @root
rm -rf $d
