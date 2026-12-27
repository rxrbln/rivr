#!/bin/sh
# rivr - the cases of tests/tools/mount.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d/mnt || exit 1
export LC_ALL=C

printf '== list\n'
$PROG > $d/out 2> $d/err
echo "-- exit $?"
awk -F'[ ]' '{ print $1 " on " $2 " type " $3 " (" $4 ")" }' /proc/mounts > $d/ref
if cmp -s $d/ref $d/out; then
	echo "match"
else
	diff -u $d/ref $d/out | head -n 10
fi
sed 's/^/E: /' $d/err

printf '== --help\n'
$PROG --help > $d/out 2> $d/err
echo "-- exit $?"
head -n 1 $d/out
sed 's/^/E: /' $d/err

printf '== one arg\n'
$PROG /dev/null > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err

printf '== unpriv mount\n'
$PROG -t tmpfs -o ro,noexec,nosuid,nodev,size=1m none $d/mnt > $d/out 2> $d/err
echo "-- exit $?"
grep -q '^mount: mounting none on .* failed: ' $d/err && echo "err_ok"

printf '== -x\n'
$PROG -x > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err
rm -rf $d
