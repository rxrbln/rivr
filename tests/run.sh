#!/bin/sh
# rivr - test runner: compiles tests/*.rv for each target and optimization
# level and runs them natively or under qemu user mode emulation
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only

cd "$(dirname "$0")/.." || exit 1
RIVR=build/rivr
TARGETS=${TARGETS:-"rv64 arm64 x64 ppc64 ppc64be ppc"}
OPTS=${OPTS:-"-O0 -O1"}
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

# "// ir: text" must appear in the optimized IR, "// ir-not: text" must not,
# "// ir-count: N text" exactly N times
expect_ir() {
	sed -n 's,^// ir: *,,p' $1 | while IFS= read -r w; do
		grep -qF -- "$w" $2 || { echo "  missing: $w"; return 1; }
	done || return 1
	sed -n 's,^// ir-not: *,,p' $1 | while IFS= read -r w; do
		! grep -qF -- "$w" $2 || { echo "  present: $w"; return 1; }
	done || return 1
	sed -n 's,^// ir-count: *,,p' $1 | while read -r c w; do
		g=$(grep -cF -- "$w" $2)
		[ "$g" = "$c" ] || { echo "  $g times, expected $c: $w"; return 1; }
	done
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

# compile, run and compare one program; returns non-zero on failure
run_test() {
	t=$1 n=$2 exe=$OUT/$2
	flags=$(sed -n 's,^// flags: *,,p' $t)
	if ! $RIVR --target $TARGET $OPT $flags tests/lib/sys/$TARGET.rv tests/lib/std.rv $t -o $exe 2> $OUT/$n.cerr; then
		echo "FAIL $TARGET $OPT $n (compile)"; sed 's/^/  /' $OUT/$n.cerr; return 1
	fi
	if [ -s $OUT/$n.cerr ]; then
		echo "FAIL $TARGET $OPT $n (unexpected diagnostics)"; sed 's/^/  /' $OUT/$n.cerr; return 1
	fi
	$RUN $exe > $OUT/$n.out 2> $OUT/$n.err
	code=$?
	want=$(sed -n 's,^// exit: *\([0-9]*\).*,\1,p' $t)
	[ -z "$want" ] && want=0
	if [ "$code" != "$want" ]; then
		echo "FAIL $TARGET $OPT $n (exit $code, expected $want)"; return 1
	fi
	exp=${t%.rv}.expect
	if [ -f $exp ] && ! cmp -s $OUT/$n.out $exp; then
		echo "FAIL $TARGET $OPT $n (output)"; diff $exp $OUT/$n.out | head -20 | sed 's/^/  /'
		return 1
	fi
	return 0
}

for TARGET in $TARGETS; do
	RUN=$(runner $TARGET)
	for OPT in $OPTS; do
		OUT=tmp/tests/$TARGET$OPT
		rm -rf $OUT
		mkdir -p $OUT
		pass=0 fail=0

		for t in tests/*.rv tests/opt/*.rv; do
			[ -e "$t" ] || continue
			n=$(basename $t .rv)
			case $t in tests/opt/*) n=opt-$n ;; esac
			if run_test $t $n; then pass=$((pass+1)); else fail=$((fail+1)); fi
		done

		for t in tests/err/*.rv; do
			[ -e "$t" ] || continue
			n=err-$(basename $t .rv)
			flags=$(sed -n 's,^// flags: *,,p' $t)
			if $RIVR --target $TARGET $OPT $flags $t -o $OUT/$n 2> $OUT/$n.cerr; then
				echo "FAIL $TARGET $OPT $n (compiled, expected error)"; fail=$((fail+1)); continue
			fi
			if ! expect_diags $t error $OUT/$n.cerr; then
				echo "FAIL $TARGET $OPT $n (diagnostics)"; sed 's/^/  /' $OUT/$n.cerr; fail=$((fail+1)); continue
			fi
			pass=$((pass+1))
		done

		for t in tests/warn/*.rv; do
			[ -e "$t" ] || continue
			n=warn-$(basename $t .rv)
			flags=$(sed -n 's,^// flags: *,,p' $t)
			if ! $RIVR --target $TARGET $OPT $flags $t -o $OUT/$n 2> $OUT/$n.cerr; then
				echo "FAIL $TARGET $OPT $n (compile)"; sed 's/^/  /' $OUT/$n.cerr; fail=$((fail+1)); continue
			fi
			if ! expect_diags $t warning $OUT/$n.cerr; then
				echo "FAIL $TARGET $OPT $n (diagnostics)"; sed 's/^/  /' $OUT/$n.cerr; fail=$((fail+1)); continue
			fi
			pass=$((pass+1))
		done

		# debug info: valid DWARF everywhere, the same code as without -g,
		# a source level backtrace with variables natively
		if [ -x $OUT/debug ] && command -v llvm-dwarfdump > /dev/null; then
			if llvm-dwarfdump --verify $OUT/debug > $OUT/debug.verify 2>&1; then pass=$((pass+1)); else
				echo "FAIL $TARGET $OPT debug (dwarf)"; tail -5 $OUT/debug.verify | sed 's/^/  /'; fail=$((fail+1))
			fi
		fi
		if [ -x $OUT/debug ] && command -v llvm-objcopy > /dev/null; then
			$RIVR --target $TARGET $OPT tests/lib/sys/$TARGET.rv tests/lib/std.rv tests/debug.rv -o $OUT/nodebug
			llvm-objcopy -O binary -j .text $OUT/debug $OUT/debug.text
			llvm-objcopy -O binary -j .text $OUT/nodebug $OUT/nodebug.text
			if cmp -s $OUT/debug.text $OUT/nodebug.text; then pass=$((pass+1)); else
				echo "FAIL $TARGET $OPT debug (-g changes the code)"; fail=$((fail+1))
			fi
		fi
		if [ -x $OUT/debug ] && [ -z "$RUN" ] && command -v gdb > /dev/null; then
			gdb -batch -ex "break debug.rv:5" -ex run -ex bt -ex "info locals" -ex "ptype y" $OUT/debug > $OUT/debug.gdb 2>&1
			# outer's x was in a caller saved register, it must not show inner's value
			if grep -q "#0  inner (x=3) .*debug.rv:5" $OUT/debug.gdb && grep -q "#1 .* outer .*debug.rv:8" $OUT/debug.gdb \
				&& grep -q "#2 .* main .*debug.rv:11" $OUT/debug.gdb && ! grep -q "outer (x=6)" $OUT/debug.gdb \
				&& grep -q "^y = 6$" $OUT/debug.gdb && grep -q "^type = i64$" $OUT/debug.gdb; then pass=$((pass+1)); else
				echo "FAIL $TARGET $OPT debug (gdb)"; grep "^#\|^y\|^type" $OUT/debug.gdb | sed 's/^/  /'; fail=$((fail+1))
			fi
		fi

		echo "$TARGET $OPT: $pass passed, $fail failed"
		total_fail=$((total_fail+fail))
	done
done

# the optimized IR of tests/opt is target independent for 64-bit words
OUT=tmp/tests/ir
rm -rf $OUT
mkdir -p $OUT
pass=0 fail=0
for t in tests/opt/*.rv; do
	[ -e "$t" ] || continue
	n=$(basename $t .rv)
	$RIVR --target rv64 -O1 --dump-ir tests/lib/sys/rv64.rv tests/lib/std.rv $t > $OUT/$n.ir 2> $OUT/$n.cerr
	# only the test's own functions, the runtime is not checked
	awk -v src="$t" 'BEGIN { while ((getline l < src) > 0) if (l ~ /^fn /) { sub(/^fn ([a-z0-9_*\[\]; ]+ )?/, "", l); sub(/\(.*/, "", l); keep[l] = 1 } }
		/^fn / { name = $2; sub(/\(.*/, "", name); on = (name in keep) } on' $OUT/$n.ir > $OUT/$n.own
	if expect_ir $t $OUT/$n.own > $OUT/$n.why; then pass=$((pass+1)); else
		echo "FAIL ir $n"; sed 's/^/  /' $OUT/$n.why; fail=$((fail+1))
	fi
done
echo "ir -O1: $pass passed, $fail failed"
total_fail=$((total_fail+fail))
[ $total_fail = 0 ]
