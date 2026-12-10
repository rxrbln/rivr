#!/bin/sh
# rivr - the cases of tests/tools/date.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

run() {
	printf '== %s\n' "$*"
	$PROG "$@" > $d/out 2> $d/err
	echo "-- exit $?"
	cat $d/out
	sed 's/^/E: /' $d/err
}

run -u -d @0
run -u -d @1700000000
run -u -d @-86400
run -u -d @951782400 '+%F %T %a %b %w %j'
run -u -d @1709164800 '+%F %T %a %b %w %j'
run -u -d @1700000000 '+%Y-%m-%d %H:%M:%S %F %T %a %b %w %j %s %%'
run -u -d @0 '+%Y %j %w'
run -u -d @31536000 '+%F %j'
run -u -d bad
run -u nope
run -u -x
run -u -I -d @1700000000
run -u -R -d @0
run -u -R -d @1700000000
touch -d @1700000000 "$d/ref"
printf '== -u -r ref -I\n'
$PROG -u -r "$d/ref" -I
echo "-- exit $?"
rm -rf $d
