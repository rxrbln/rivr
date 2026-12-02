#!/bin/sh
# rivr - a suite's libraries (its "// needs:" files) stay local to its rivr
# objects, so their C names (sin, cos, ...) do not take the C side's libc ones
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
# usage: libsyms.sh SUITE OBJECT...
S=$1; shift
libs=$(sed -n 's,^// needs: *,,p' tests/lib/$S.rv)
[ -n "$libs" ] || exit 0
args=$(sed -n 's/^pub fn\([^(]*[ \t]\)\([A-Za-z_][A-Za-z0-9_]*\) *(.*/--localize-symbol=\2/p' $libs)
for o in "$@"; do ${OBJCOPY:-llvm-objcopy} $args $o || exit 1; done
