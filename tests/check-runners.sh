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
ln -s "$PWD/tests/fuzz/run.sh" "$PWD/tests/fuzz/common.sh" "$d/tests/fuzz/"
cd "$d"

# The compiler can fail after writing matching output, or give only runtime functions.
cat > build/rivr <<'EOF'
#!/bin/sh
case "$*" in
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
chmod +x build/rivr build/rvgen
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
echo 'IR and fuzz runner checks passed'
