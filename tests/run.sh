#!/bin/sh
# rivr - test runner: compiles tests/*.rv for each target and runs them under qemu
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only

cd "$(dirname "$0")/.." || exit 1
RIVR=build/rivr
OUT=tmp/tests
TARGET=${TARGET:-rv64}
case $TARGET in
	rv64) RUN=${RUN:-qemu-riscv64} ;;
	*) echo "unknown target $TARGET"; exit 1 ;;
esac
rm -rf $OUT
mkdir -p $OUT
pass=0 fail=0

for t in tests/*.rv; do
	n=$(basename $t .rv)
	exe=$OUT/$n
	if ! $RIVR --target $TARGET tests/lib/std.rv $t -o $exe 2> $OUT/$n.cerr; then
		echo "FAIL $n (compile)"; sed 's/^/  /' $OUT/$n.cerr; fail=$((fail+1)); continue
	fi
	$RUN $exe > $OUT/$n.out 2> $OUT/$n.err
	code=$?
	want=$(sed -n 's,^// exit: *\([0-9]*\).*,\1,p' $t)
	[ -z "$want" ] && want=0
	if [ "$code" != "$want" ]; then
		echo "FAIL $n (exit $code, expected $want)"; fail=$((fail+1)); continue
	fi
	if [ -f tests/$n.expect ] && ! cmp -s $OUT/$n.out tests/$n.expect; then
		echo "FAIL $n (output)"; diff tests/$n.expect $OUT/$n.out | head -20 | sed 's/^/  /'
		fail=$((fail+1)); continue
	fi
	pass=$((pass+1))
done

for t in tests/err/*.rv; do
	n=err-$(basename $t .rv)
	want=$(sed -n 's,^// error: *,,p' $t)
	if $RIVR --target $TARGET $t -o $OUT/$n 2> $OUT/$n.cerr; then
		echo "FAIL $n (compiled, expected error)"; fail=$((fail+1)); continue
	fi
	if ! grep -qF "$want" $OUT/$n.cerr; then
		echo "FAIL $n (wrong error)"; sed 's/^/  /' $OUT/$n.cerr; fail=$((fail+1)); continue
	fi
	pass=$((pass+1))
done

echo "$TARGET: $pass passed, $fail failed"
[ $fail = 0 ]
