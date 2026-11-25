#!/bin/sh
# rivr - test runner: compiles tests/*.rv for each target and runs them
# natively or under qemu user mode emulation
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only

cd "$(dirname "$0")/.." || exit 1
RIVR=build/rivr
TARGETS=${TARGETS:-"rv64 arm64 x64 ppc64 ppc64be ppc"}
total_fail=0

# every "// KIND: text" line of a test must match one reported diagnostic
# of that kind, in order, and no other diagnostics of that kind may appear
expect_diags() {
	sed -n "s,^// $2: *,,p" $1 > $3.want
	grep -E ": $2: " $3 | sed "s,^.*: $2: ,," > $3.got
	[ $(wc -l < $3.want) = $(wc -l < $3.got) ] || return 1
	while IFS= read -r w <&3 && IFS= read -r g <&4; do
		case "$g" in *"$w"*) ;; *) return 1 ;; esac
	done 3< $3.want 4< $3.got
}

runner() {
	case $1 in
	rv64) m=riscv64 ;;
	arm64) m=aarch64 ;;
	x64) m=x86_64 ;;
	ppc64) m=ppc64le ;;
	ppc64be) m=ppc64 ;;
	ppc) m=ppc; export QEMU_CPU=g3 ;;  # classic FPU without fcfid or VSX
	esac
	if [ "$(uname -m)" = "$m" ]; then echo ""; else echo "qemu-$m"; fi
}

for TARGET in $TARGETS; do
	OUT=tmp/tests/$TARGET
	RUN=$(runner $TARGET)
	rm -rf $OUT
	mkdir -p $OUT
	pass=0 fail=0

	for t in tests/*.rv; do
		n=$(basename $t .rv)
		exe=$OUT/$n
		flags=$(sed -n 's,^// flags: *,,p' $t)
		if ! $RIVR --target $TARGET $flags tests/lib/sys/$TARGET.rv tests/lib/std.rv $t -o $exe 2> $OUT/$n.cerr; then
			echo "FAIL $TARGET $n (compile)"; sed 's/^/  /' $OUT/$n.cerr; fail=$((fail+1)); continue
		fi
		if [ -s $OUT/$n.cerr ]; then
			echo "FAIL $TARGET $n (unexpected diagnostics)"; sed 's/^/  /' $OUT/$n.cerr; fail=$((fail+1)); continue
		fi
		$RUN $exe > $OUT/$n.out 2> $OUT/$n.err
		code=$?
		want=$(sed -n 's,^// exit: *\([0-9]*\).*,\1,p' $t)
		[ -z "$want" ] && want=0
		if [ "$code" != "$want" ]; then
			echo "FAIL $TARGET $n (exit $code, expected $want)"; fail=$((fail+1)); continue
		fi
		if [ -f tests/$n.expect ] && ! cmp -s $OUT/$n.out tests/$n.expect; then
			echo "FAIL $TARGET $n (output)"; diff tests/$n.expect $OUT/$n.out | head -20 | sed 's/^/  /'
			fail=$((fail+1)); continue
		fi
		pass=$((pass+1))
	done

	for t in tests/err/*.rv; do
		[ -e "$t" ] || continue
		n=err-$(basename $t .rv)
		flags=$(sed -n 's,^// flags: *,,p' $t)
		if $RIVR --target $TARGET $flags $t -o $OUT/$n 2> $OUT/$n.cerr; then
			echo "FAIL $TARGET $n (compiled, expected error)"; fail=$((fail+1)); continue
		fi
		if ! expect_diags $t error $OUT/$n.cerr; then
			echo "FAIL $TARGET $n (diagnostics)"; sed 's/^/  /' $OUT/$n.cerr; fail=$((fail+1)); continue
		fi
		pass=$((pass+1))
	done

	for t in tests/warn/*.rv; do
		[ -e "$t" ] || continue
		n=warn-$(basename $t .rv)
		flags=$(sed -n 's,^// flags: *,,p' $t)
		if ! $RIVR --target $TARGET $flags $t -o $OUT/$n 2> $OUT/$n.cerr; then
			echo "FAIL $TARGET $n (compile)"; sed 's/^/  /' $OUT/$n.cerr; fail=$((fail+1)); continue
		fi
		if ! expect_diags $t warning $OUT/$n.cerr; then
			echo "FAIL $TARGET $n (diagnostics)"; sed 's/^/  /' $OUT/$n.cerr; fail=$((fail+1)); continue
		fi
		pass=$((pass+1))
	done

	echo "$TARGET: $pass passed, $fail failed"
	total_fail=$((total_fail+fail))
done
[ $total_fail = 0 ]
