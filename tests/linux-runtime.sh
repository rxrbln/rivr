#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/.."
[ "$(uname -sm)" = "Linux x86_64" ] || exit 0
mkdir -p tmp
d=$(mktemp -d tmp/linux-runtime.XXXXXX)
trap 'rm -rf "$d"' EXIT
"${RIVR:-build/rivr}" --target x86-64 -c -O2 lib/math.rv -o "$d/math.o"
for file in lib/selfhost/linux.cc lib/selfhost/libc.cc tests/selfhost-runtime.cc; do
    "${RIVR:-build/rivr}" -c -O2 -fno-pic -std=c++17 -fno-exceptions -fno-rtti \
        -fno-threadsafe-statics -Ilib/selfhost -Ilib/c -DRIVR_SELFHOST_LINUX \
        "$file" -o "$d/${file##*/}.o"
done
as lib/selfhost/linux.S -o "$d/start.o"
# GNU ld needs an explicit image base and normally overlaps .tbss
# with .bss. This runtime uses the loaded TLS image in place.
sed -e '/^SECTIONS {/a\
  . = 0x400000;' -e '/^  .bss :/i\
  . = ADDR(.tbss) + SIZEOF(.tbss);' lib/selfhost/linux.ld >"$d/runtime.ld"
ld.bfd -T "$d/runtime.ld" "$d"/*.o -o "$d/check"
RIVR_TEST=linux "$d/check" check >"$d/result"
grep -qx 'selfhost: OK' "$d/result"
