#!/bin/sh
# rivr - the cases of tests/tools/chroot.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. "$(dirname "$0")/driver.sh"

printf '== --help\n'
$PROG --help > $d/out 2> $d/err
echo "-- exit $?"
head -n 1 $d/out
sed 's/^/E: /' $d/err

printf '== missing\n'
$PROG > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err

printf '== enoent\n'
$PROG $d/no_such_dir /bin/true > $d/out 2> $d/err
echo "-- exit $?"
grep -q '^chroot: cannot change root directory to ' $d/err && echo "err_ok"

printf '== enotdir\n'
: > $d/file
$PROG $d/file /bin/true > $d/out 2> $d/err
echo "-- exit $?"
grep -q '^chroot: cannot change root directory to ' $d/err && echo "err_ok"

printf '== root runs, others eperm\n'
if [ "$(id -u)" = 0 ]; then
	$PROG / /bin/echo ok
elif ! $PROG / /bin/true 2> $d/err; then
	grep -q '^chroot: cannot change root directory to ' $d/err && echo ok
fi

printf '== -x\n'
$PROG -x > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err
rm -rf $d
