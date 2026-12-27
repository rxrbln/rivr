#!/bin/sh
# rivr - the cases of tests/tools/umount.rv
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

printf '== unpriv/enoent\n'
$PROG -f -l -n $d/no_mnt > $d/out 2> $d/err
echo "-- exit $?"
grep -q '^umount: .*no_mnt: ' $d/err && echo "err_ok"

printf '== -x\n'
$PROG -x > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err
rm -rf $d
