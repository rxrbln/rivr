#!/bin/sh
# rivr - exercise incremental builds on a small backend registry
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/.."
mkdir -p tmp
d=$(mktemp -d "$PWD/tmp/build.XXXXXXXX")
trap 'rm -rf "$d"' EXIT
cp Makefile "$d"
cd "$d"
mkdir -p comp front codegen/ppc tests/libm
cat > comp/main.cc <<'EOF'
#include <cstdio>
int main() {
#ifdef RIVR_BACKEND_PPC
  extern void ppc();
  ppc();
#else
  puts("x86");
#endif
}
EOF
printf '%s\n' '#include <cstdio>' 'void ppc() { puts("ppc"); }' > codegen/ppc/emit.cc
printf '%s\n' '#!/bin/sh' 'test "$RIVR" = objs/check/rivr && "$RIVR" > result' > tests/libm/ulp.sh
chmod +x tests/libm/ulp.sh

check() {
	want=$1
	shift
	timeout "${RIVR_TIMEOUT:-60}" make -s BUILD=objs/check "$@" ulp
	[ "$(cat result)" = "$want" ] || { echo "FAIL build $want"; exit 1; }
}
check x86 BACKENDS=x86
check ppc BACKENDS="x86 ppc"
check x86 BACKENDS=x86
ln objs/check/rivr previous
check x86 BACKENDS=x86
[ previous -ef objs/check/rivr ] || { echo "FAIL unchanged build relinked"; exit 1; }
check x86 BACKENDS=x86 CXXFLAGS=-DREBUILD
[ ! previous -ef objs/check/rivr ] || { echo "FAIL changed flags ignored"; exit 1; }

mkdir -p build tmp/worktree tmp/fuzz
touch build/rivr
echo edit > tmp/worktree/source.rv
echo input > tmp/fuzz/failing.rv
timeout "${RIVR_TIMEOUT:-60}" make -s clean
[ ! -e build ] || { echo 'FAIL clean left build/'; exit 1; }
[ "$(cat tmp/worktree/source.rv)" = edit ] && [ "$(cat tmp/fuzz/failing.rv)" = input ] ||
	{ echo 'FAIL clean removed saved work'; exit 1; }
echo 'build configuration and cleanup checks passed'
