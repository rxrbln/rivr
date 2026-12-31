#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/.."
mkdir -p tmp
d=$(mktemp -d tmp/binutils.XXXXXX)
trap 'rm -rf "$d"' EXIT
rivr() {
	timeout "${RIVR_TIMEOUT:-300}" "${RIVR:-build/rivr}" "$@"
}
echo 'int long_function_name(void) { return 42; }' >"$d/lib.c"
echo 'extern int long_function_name(void); int start(void) { return long_function_name(); }' >"$d/main.c"
for target in x86-64 x86-64-windows; do
	rivr -ffreestanding --target "$target" -c "$d/main.c" -o "$d/start.o"
	rivr -ffreestanding --target "$target" -c "$d/lib.c" -o "$d/long-archive-member.o"
	rivr ar rcs "$d/$target.a" "$d/long-archive-member.o"
	if [ "$target" = x86-64 ]; then
		ld.lld -e start -o "$d/app" "$d/start.o" "$d/$target.a"
		rivr nm -A "$d/app" | grep -q ' T long_function_name$'
		rivr strip -o "$d/stripped" "$d/app"
		rivr nm "$d/stripped" >"$d/list"
		test ! -s "$d/list"
	else
		lld-link /entry:start /subsystem:native /nodefaultlib "/out:$d/app.exe" "$d/start.o" "$d/$target.a"
	fi
done
head -c 20 "$d/long-archive-member.o" >"$d/truncated.o"
if rivr ar rcs "$d/bad.a" "$d/truncated.o" 2>"$d/err"; then exit 1; fi
grep -q 'truncated' "$d/err"
