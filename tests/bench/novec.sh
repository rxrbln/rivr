#!/bin/sh
# rivr - whether a target has no vector unit: lib/utf8.rv's loops compile to
# the same code with and without the vec feature, at the baseline and with
# each extension of EXTS; the benchmarks then leave out their vector rows
# usage: novec.sh "RIVR --target T OPT" "EXTS"; exit 0: no vector unit
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
C=$1
d=$(mktemp -d build/novec-XXXXXX) || exit 2
r=0
for e in "" $2; do
	cpu=${e:+--cpu +$e}
	$C $cpu --no-feature vec -c lib/utf8.rv -o $d/s.o && $C $cpu -c lib/utf8.rv -o $d/v.o || { r=2; break; }
	cmp -s $d/s.o $d/v.o || { r=1; break; }
done
rm -rf $d
exit $r
