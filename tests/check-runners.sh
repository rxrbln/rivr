#!/bin/sh
# rivr - exercise failed and empty producers in the IR and fuzz runners
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
# the checks run a stub compiler here, whatever machine the suite uses
unset REMOTE
cd "$(dirname "$0")/.."
mkdir -p tmp
d=$(mktemp -d "$PWD/tmp/runners.XXXXXXXX")
trap 'rm -rf "$d"' EXIT
mkdir -p "$d/build" "$d/tests/opt" "$d/tests/fuzz" "$d/tmp/tests/ir"
ln -s "$PWD/tests/run.sh" "$PWD/tests/targets.sh" "$d/tests/"
ln -s "$PWD/tests/fuzz/run.sh" "$PWD/tests/fuzz/common.sh" "$PWD/tests/fuzz/scale.sh" "$d/tests/fuzz/"
cd "$d"

# The compiler can fail after writing matching output, or give only runtime functions.
cat > build/rivr <<'EOF'
#!/bin/sh
case "$*" in
*scale*)
	[ "$FAIL" = scale-compile ] && { echo 'injected compile failure' >&2; exit 7; }
	for out; do :; done
	printf '%s\n' '#!/bin/sh' 'exit 42' > "$out"; chmod +x "$out" ;;
*struct_expr.rv*) for out; do :; done; echo object > "$out" ;;
*--dump-ir*)
	case "$*" in *empty-ir.rv*) echo 'fn other()' ;; *) echo 'fn k()' ;; esac
	case "$*" in *failed-ir.rv*) exit 1 ;; esac ;;
*--jit*)
	case "$FAIL:$*" in input:*" -- 1"|emi:*"/e.rv "*) exit 1 ;; esac ;;
*-S*)
	case "$*" in *empty-asm.rv*) echo 'other:' ;; *) echo 'k:' ;; esac
	case "$*" in *failed-asm.rv*) exit 1 ;; esac ;;
*) exit 1 ;;
esac
EOF
printf '%s\n' '#!/bin/sh' '[ "$FAIL" != generator ]' > build/rvgen
cat > build/rvtime <<'EOF'
#!/bin/sh
out=$1; shift
"$@"; rc=$?
printf '0 0\n' > "$out"
exit $rc
EOF
chmod +x build/rivr build/rvgen build/rvtime
for n in ok failed-ir empty-ir failed-asm empty-asm; do
	printf '%s\n' '// ir-not: bad' '// asm-not: bad' 'fn k() {}' > tests/opt/$n.rv
done
export RIVR=build/rivr
RIVR_JOB=-/:ir RIVR_RES=tmp/result tests/run.sh > tmp/log
[ "$(cat tmp/result)" = "4 4" ] && ! grep -q '^FAIL ir ok' tmp/log || { cat tmp/log; exit 1; }

export CFGS=x86-64/--jit INPUTS=1 EMI=10 JOBS=1
FAIL=none tests/fuzz/run.sh 1 1
for f in generator input emi; do
	if FAIL=$f tests/fuzz/run.sh 1 1 > tmp/log; then
		echo "FAIL fuzz accepted $f failure"; exit 1
	fi
done

# Scaling failures are fatal and keep the generated program and diagnostics.
for f in scale-compile scale-run; do
	if FAIL=$f tests/fuzz/scale.sh funcs 1 x86-64 -O2 > tmp/log 2>&1; then
		echo "FAIL scale accepted $f"; exit 1
	fi
	[ -f tmp/fuzz/scale/funcs250.rv ] && [ -f tmp/fuzz/scale/funcs250.time ] || { cat tmp/log; exit 1; }
done
[ -f tmp/fuzz/scale/funcs250.out ] || { echo 'FAIL scale removed run failure output'; exit 1; }
echo 'IR, fuzz and scale runner checks passed'
