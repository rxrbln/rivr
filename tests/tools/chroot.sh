#!/bin/sh
# rivr - the cases of tests/tools/chroot.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

printf '== --help\n'
$PROG --help > $d/out 2> $d/err
echo "-- exit $?"
head -1 $d/out
sed 's/^/E: /' $d/err

printf '== missing\n'
$PROG > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err

printf '== enoent\n'
$PROG $d/no_such_dir /bin/true > $d/out 2> $d/err
echo "-- exit $?"
grep -q '^chroot: cannot change root directory to ' $d/err && echo "err_ok"

printf '== eperm\n'
$PROG / /bin/true > $d/out 2> $d/err
echo "-- exit $?"
grep -q '^chroot: cannot change root directory to ' $d/err && echo "err_ok"

printf '== -x\n'
$PROG -x > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err
rm -rf $d
