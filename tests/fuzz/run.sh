#!/bin/sh
# rivr - differential tests with random programs: tests/fuzz/rvgen.cc writes
# programs that print checksums of what they compute, the same on every
# target and at every optimization level. Each program is compiled for the
# configurations CFGS (TARGET/OPTION[/OPTION...] each, as ppc/-O2/--cpu/7400,
# the first the reference; --jit runs in the compiler's memory, -c through
# ld.lld) and run natively or under qemu, also with the further inputs
# INPUTS (numbers, arguments of the program). Reported are
#   COMPILE FAIL  a compile that fails, also by --verify-ir (VERIFY=0: without)
#   RUN FAIL      a run that fails
#   DIFF          output that differs from the reference's
#   EMULATOR      the same, where the host's own CPU runs the program right, or
#                 qemu does with one instruction per translated block
#   G DIFF        code that -g changes (GCHECK=0: not compared)
#   DWARF         debug information llvm-dwarfdump --verify refuses (DWARF=1)
#   BUILD DIFF    an image that a second build of the compiler, RIVR2, writes
#                 differently (one built by another C++ compiler, at another
#                 level or with a sanitizer; with --jit the output of its
#                 run), BUILD FAIL where it fails
#   EMI DIFF      output that blocks no run reaches change (EMI=PERCENT of the
#                 statements get one, rvgen --dead; configurations matching the
#                 pattern EMICFG, default all), or with EMIKIND=opaque output
#                 that EMI percent of the integer expressions XORed with
#                 volatile zeros change (rvgen --opaque: no folding through them),
#                 with EMIKIND=wrap that EMI percent of the statements in a
#                 branch always taken change (rvgen --wrap), with EMIKIND=asm
#                 that EMI percent of the statements followed by the target's
#                 no-op in asm with variables through registers and clobbers
#                 change (rvgen --asm, a program per target, e.TARGET.rv)
# and the program stays in tmp/fuzz/SEED (p.rv, per configuration the image,
# the messages and the output; fN.rv is the program calling only the first
# function whose result differs). tests/fuzz/reduce.sh makes such a program
# small. GEN: further rvgen options for every program (--profile narrow).
# usage: tests/fuzz/run.sh [FIRST-SEED [COUNT [rvgen options]]]
#        (without rvgen options the programs' sizes vary with the seed)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only

cd "$(dirname "$0")/../.." || exit 1
RIVR_BIN=${RIVR:-build/rivr}
: ${CFGS:=x86-64/-O0 x86-64/-O1 x86-64/-O2 x86-64/-O3 ppc/-O0 ppc/-O2}
: ${INPUTS=1 2}
OUT=tmp/fuzz
. tests/fuzz/common.sh

if [ "$1" != --one ]; then
	first=${1:-1} count=${2:-100}
	[ "$count" -gt 0 ] || { echo "COUNT must be positive" >&2; exit 1; }
	[ $# -gt 2 ] && shift 2 || shift $#
	build_tool rvgen
	build_sims "$CFGS"
	# REMOTE=user@host runs its machine's programs there (tests/remote.sh)
	[ -n "$REMOTE" ] && { REMOTE_M=$(tests/remote.sh -m) || exit 1; export REMOTE REMOTE_M; }
	mkdir -p $OUT
	seq $first $((first + count - 1)) | CFGS="$CFGS" INPUTS="$INPUTS" RIVR="$RIVR_BIN" xargs -P ${JOBS:-$(nproc)} -I{} "$0" --one {} "$@" > $OUT/log.$$
	st=$?
	awk -v first="$first" -v count="$count" '
		/^seed [0-9]+: ok$/ && $2+0 >= first && $2+0 < first+count && !seen[$2]++ { n++; next }
		{ print; failed = 1 }
		END { print n+0, "of", count, "programs passed"; exit (failed || n != count) }' $OUT/log.$$ || st=1
	rm -f $OUT/log.$$
	exit $st
fi

seed=$2; shift 2
[ $# = 0 ] && set -- --funcs $((4 + seed % 45)) --stmts $((6 + seed / 7 % 30)) --depth $((2 + seed % 4))
d=$OUT/$seed
rm -rf $d; mkdir -p $d
build/rvgen --seed $seed "$@" $GEN > $d/p.rv || exit 1
[ -n "$EMI" ] && [ "$EMIKIND" != asm ] && { build/rvgen --seed $seed "$@" $GEN --${EMIKIND:-dead} $EMI > $d/e.rv || exit 1; }
vflag=--verify-ir; [ "$VERIFY" = 0 ] && vflag=

# the image $2 of source $1 for the configuration (t, o), by the compiler $3;
# --jit: no image, -c: the object linked by ld.lld
build() {
	case "$k" in
	*" --jit "*) return 0 ;;
	*" -c "*)
		timeout ${RIVR_TIMEOUT:-300} $3 --target $t $o -w $vflag $FUZZ_FLAGS $1 -o $2.o 2> $2.err &&
			ld.lld -static -o $2 $2.o 2>> $2.err ;;
	*) timeout ${RIVR_TIMEOUT:-300} $3 --target $t $o -w $vflag $FUZZ_FLAGS $1 -o $2 2> $2.err ;;
	esac
}
# runs the image $2 of source $1 with the arguments $3: output on stdout
run() {
	case "$k" in
	*" --jit "*) timeout ${RUN_TIMEOUT:-120} $RIVR_BIN --target $t $o -w $FUZZ_FLAGS $1 -- $3 ;;
	*) timeout ${RUN_TIMEOUT:-120} $(runner $t "$o") $2 $3 ;;
	esac
}
text() { llvm-objcopy -O binary -j .text $1 $2 2> /dev/null; }
# the target t, the options o (k: without --cpu and its argument, to tell -c
# from --cpu -c) and the files' names n of the configuration cfg
names() {
	t=${cfg%%/*} o=$(echo "${cfg#*/}" | tr / " ")
	k=$(echo " $o " | sed 's/ --cpu [^ ]*//') n=$d/$(echo "$cfg" | tr / .)
}

# the second compiler's images (--jit: its run's output), with a limit of their
# own: one built with a sanitizer needs its address space (RIVR2_MEMLIMIT=unlimited)
if [ -n "$RIVR2" ]; then
	for cfg in $CFGS; do
		names
		(
			ulimit -c 0; ulimit -d ${RIVR2_MEMLIMIT:-${RIVR_MEMLIMIT:-2097152}}
			case "$k" in
			*" --jit "*) timeout ${RUN_TIMEOUT:-120} $RIVR2 --target $t $o -w $FUZZ_FLAGS $d/p.rv -- > $n.b2 2> $n.b2.err ;;
			*) build $d/p.rv $n.b2 $RIVR2 ;;
			esac
		) || : > $n.b2.fail
	done
fi
limits

ref= reft= refo= st=ok
for cfg in $CFGS; do
	names
	# warnings off: the programs are full of unused variables
	if ! build $d/p.rv $n.bin $RIVR_BIN; then
		echo "seed $seed: COMPILE FAIL $cfg: $(head -n 1 $n.bin.err)"
		st=fail; continue
	fi
	jit=; case "$k" in *" --jit "*) jit=1 ;; esac
	# -g never changes the code; its tables are well formed
	if [ -z "$jit" ] && [ "$GCHECK" != 0 ]; then
		og=$o; o="$o -g"
		if build $d/p.rv $n.g $RIVR_BIN && text $n.bin $n.text && text $n.g $n.gtext; then
			cmp -s $n.text $n.gtext || { echo "seed $seed: G DIFF $cfg"; st=fail; }
			[ "$DWARF" = 1 ] && ! llvm-dwarfdump --verify $n.g > $n.dwarf 2>&1 &&
				{ echo "seed $seed: DWARF $cfg: $(grep -m 1 -i error $n.dwarf)"; st=fail; }
		else
			echo "seed $seed: COMPILE FAIL $cfg -g: $(head -n 1 $n.g.err)"; st=fail
		fi
		o=$og
		rm -f $n.g $n.g.o $n.text $n.gtext
	fi
	run $d/p.rv $n.bin > $n.out 2> $n.runerr; rc=$?
	if [ $rc != 0 ]; then echo "seed $seed: RUN FAIL $cfg (exit $rc)"; st=fail; continue; fi
	# the same image (--jit: output) from a compiler built another way
	if [ -n "$RIVR2" ]; then
		b=$n.bin; [ -n "$jit" ] && b=$n.out
		if [ -e $n.b2.fail ]; then
			echo "seed $seed: BUILD FAIL $cfg: $(grep -m 1 -e ERROR -e 'runtime error' $n.b2.err | cut -c 1-160)"; st=fail
		elif ! cmp -s $b $n.b2; then
			echo "seed $seed: BUILD DIFF $cfg"; st=fail
		fi
		rm -f $n.b2 $n.b2.o
	fi
	for i in $INPUTS; do
		run $d/p.rv $n.bin $i > $n.out.$i 2> /dev/null ||
			{ echo "seed $seed: RUN FAIL $cfg (input $i, exit $?)"; st=fail; continue 2; }
	done
	if [ -z "$ref" ]; then ref=$n reft=$t refo=$o refcfg=$cfg
	elif ! cmp -s $ref.out $n.out; then
		# right on the host's own CPU: the emulator's result, not the compiler's
		if [ -z "$jit" ] && host_runs $t && timeout ${RUN_TIMEOUT:-120} $n.bin > $n.host 2> /dev/null && cmp -s $ref.out $n.host; then
			echo "seed $seed: EMULATOR $cfg: $(runner $t "$o") differs, the host does not"
			st=emu; continue
		fi
		# right without qemu's optimization across instructions (TCG): its result as well
		if [ -z "$jit" ] && QEMU_ONE_INSN_PER_TB=1 run $d/p.rv $n.bin > $n.host 2> /dev/null && cmp -s $ref.out $n.host; then
			echo "seed $seed: EMULATOR $cfg: $(runner $t "$o") differs, one instruction at a time it does not"
			st=emu; continue
		fi
		# with an argument the programs print each function's result
		ot=$t oo=$o; t=$reft o=$refo; run $d/p.rv $ref.bin v > $ref.v 2> /dev/null; t=$ot o=$oo
		run $d/p.rv $n.bin v > $n.v 2> /dev/null
		id=$(diff $ref.v $n.v | sed -n 's/^< f\([0-9]*\) .*/\1/p' | head -n 1)
		# the same program calling that function alone is quicker to reduce,
		# where it still differs (its callers gone, it may compile another way)
		src=$d/p.rv a=$d/alone
		if [ -n "$id" ] && [ -z "$jit" ]; then
			build/rvgen --seed $seed "$@" $GEN --only $id > $d/f$id.rv
			if timeout ${RIVR_TIMEOUT:-300} $RIVR_BIN --target $reft $refo -w $d/f$id.rv -o $a.ref 2> /dev/null &&
				build $d/f$id.rv $a.bin $RIVR_BIN &&
				$(runner $reft "$refo") $a.ref > $a.refout 2> /dev/null && $(runner $t "$o") $a.bin > $a.out 2> /dev/null &&
				! cmp -s $a.refout $a.out; then
				src=$d/f$id.rv
			else
				rm -f $d/f$id.rv
			fi
			rm -f $a.ref $a.bin $a.bin.o $a.bin.err $a.refout $a.out
		fi
		echo "seed $seed: DIFF $cfg${id:+: first in f$id}: tests/fuzz/reduce.sh $src $cfg"
		st=fail; continue
	else
		for i in $INPUTS; do
			cmp -s $ref.out.$i $n.out.$i || { echo "seed $seed: DIFF $cfg (input $i): INPUT=$i tests/fuzz/reduce.sh $d/p.rv $cfg"; st=fail; break; }
		done
	fi
	# the program with blocks that no run reaches prints the same
	if [ -n "$EMI" ] && echo "$cfg" | grep -q -e "${EMICFG:-.}"; then
		e=$d/e.rv
		# asm: the target's program (rvgen exit status 3: none for the target)
		if [ "$EMIKIND" = asm ]; then
			e=$d/e.$t.rv
			[ -e $e ] || build/rvgen --seed $seed "$@" $GEN --asm $EMI --asm-target $t > $e 2> /dev/null || { [ $? = 3 ] || exit 1; rm $e; continue; }
		fi
		if ! build $e $n.e $RIVR_BIN; then
			echo "seed $seed: COMPILE FAIL $cfg ($(basename $e)): $(head -n 1 $n.e.err)"; st=fail
		else
			for i in "" $INPUTS; do
				run $e $n.e $i > $n.e.out 2> /dev/null &&
					cmp -s $n.e.out $n.out${i:+.$i} || { echo "seed $seed: EMI DIFF $cfg${i:+ (input $i)}"; st=fail; break; }
			done
		fi
	fi
done
[ $st = ok ] && rm -rf $d && echo "seed $seed: ok"
exit 0
