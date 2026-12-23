#!/bin/sh
# rivr - end-to-end PGO test (-fprofile-generate / -fprofile-use)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -e
RIVR=${RIVR:-build/rivr}
ulimit -d ${RIVR_MEMLIMIT:-2097152}
host=$($RIVR --host-target 2>/dev/null) || exit 0
case $host in
x86-64|arm64|rv64|ppc|ppc64|ppc64be|i386) ;;
*) echo "pgo: host $host not supported, skipping"; exit 0 ;;
esac
D=tmp/pgo-test
rm -rf $D
mkdir -p $D
$RIVR -O2 -fprofile-generate=$D/p.prof --verify-ir tests/pgo/prog.rv -o $D/gen
$D/gen
[ -s $D/p.prof ]
$RIVR -O2 -fprofile-use=$D/p.prof --verify-ir tests/pgo/prog.rv -o $D/use
$D/use
# Verify switch peeling, speculative devirtualization + inlining, and cold ordering
$RIVR -O2 -fprofile-use=$D/p.prof --dump-ir tests/pgo/prog.rv > $D/ir.txt
grep -q 'condbr .* p950' $D/ir.txt
# a branch whose other edge enters a join: 900 of 1000, not 900 of 1900
grep -qE 'condbr .* p(100|900)$' $D/ir.txt
# if-conversion by cost: no branch where it goes either way, one where it is rare
own() { awk -v n="$1" '/^fn / { on = index($2, n "(") == 1 } on' $D/ir.txt; }
[ "$(own half | grep -c condbr)" = 0 ]
own rare | grep -qE 'condbr .* p(10|990)$'
$RIVR -O2 -fprofile-use=$D/p.prof -S tests/pgo/prog.rv > $D/asm.txt
last_fn=$(grep -E '^[a-zA-Z_][a-zA-Z0-9_]*:' $D/asm.txt | tail -n 1 | cut -d: -f1)
[ "$last_fn" = cold_unused ]
rm -rf $D
echo "pgo: OK ($host)"
