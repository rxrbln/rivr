#!/bin/sh
# rivr - the cases of tests/tools/test.rv (PROG=/usr/bin/test tests/tools/test.sh DIR > tests/tools/test.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d/dir || exit 1
export LC_ALL=C

printf 'hello\n' > $d/file
: > $d/empty
ln -s file $d/link
ln -s nonexistent $d/dangling
printf '#!/bin/sh\n' > $d/exec
chmod 755 $d/exec
printf 'ro\n' > $d/ro
chmod 444 $d/ro
mkfifo $d/fifo
printf 'none\n' > $d/none
chmod 000 $d/none

run() {
	printf '== %s\n' "$*"
	n=$#
	for a; do
		case $a in @*) a=$d/${a#@} ;; esac
		set -- "$@" "$a"
	done
	shift $n
	$PROG "$@" > /dev/null 2> /dev/null
	echo "-- exit $?"
}

run
run ''
run hello
run -z ''
run -z hello
run -n ''
run -n hello
run abc = abc
run abc = def
run abc != def
run abc != abc
run 42 -eq 42
run 42 -eq 43
run 42 -ne 43
run -5 -lt 3
run 3 -lt 3
run 3 -le 3
run 4 -gt 3
run 3 -ge 3
run 2 -ge 3
run -e @file
run -e @missing
run -f @file
run -f @dir
run -d @dir
run -d @file
run -L @link
run -h @link
run -L @dangling
run -e @dangling
run -L @file
run -s @file
run -s @empty
run -r @ro
run -w @ro
run -x @ro
run -r @exec
run -w @exec
run -x @exec
run -r @none
run -w @none
run -x @none
run '!' -f @missing
run '!' -f @file
run '!'
run '!' = '!'
run -f = -f
run -f @file -a -d @dir
run -f @file -a -d @file
run -f @missing -o -d @dir
run -f @missing -o -d @file
run '(' -f @file -o -d @file ')' -a -s @file
run '(' -f @missing -o -d @file ')' -a -s @file
run '!' '(' -f @missing -o -d @file ')'

chmod 644 $d/none
rm -rf $d
run -c /dev/null
run -b /dev/null
run -f /dev/null
run -c @file
run -p @fifo
run -p @file
run -S @fifo
