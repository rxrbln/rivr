#!/bin/sh
# rivr - x86-64 freestanding driver, archive, high-address weak calls and strip
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/.."
mkdir -p tmp
d=$(mktemp -d tmp/krnl-tools.XXXXXX)
trap 'rm -rf "$d"' EXIT
run() {
	timeout "${RIVR_TIMEOUT:-300}" "${RIVR:-build/rivr}" "$@"
}
compile() {
	run krnl-cc --target=x86_64-unknown-none-elf -mno-red-zone -mcmodel=large -ffreestanding \
		-fno-pic -fno-pie -ftls-model=local-exec -O2 -MMD -MP -c "$@"
}
echo 'extern "C" int answer();' >"$d/test.h"
cat >"$d/main.cc" <<'CPP'
#include "test.h"
extern "C" int optional() __attribute__((weak));
extern "C" void _start() {
  int code = optional ? optional() : answer();
  asm volatile("syscall" : : "a"(60), "D"(code) : "rcx", "r11", "memory");
}
CPP
echo 'extern "C" int answer() { return 42; }' >"$d/lib.cc"
compile "$d/main.cc" -o "$d/main.o"
grep -q 'test.h' "$d/main.d"
compile "$d/lib.cc" -o "$d/long-archive-member-name.o"
run ar rcs "$d/lib.a" "$d/long-archive-member-name.o"
cat >"$d/test.ld" <<'SCRIPT'
ENTRY(_start)
SECTIONS {
  . = 0x1000000000;
  .text : { *(.text*) }
  .rodata : { *(.rodata*) }
  . = ALIGN(4096);
  .data : { *(.data*) *(.got*) }
  .bss : { *(.bss*) }
}
SCRIPT
run ld -T "$d/test.ld" -o "$d/app" "$d/main.o" "$d/lib.a"
run nm -A "$d/app" >"$d/list"
grep -q "^$d/app:.* T answer$" "$d/list"
run strip -o "$d/stripped" "$d/app"
run nm "$d/stripped" >"$d/list"
test ! -s "$d/list"
if [ "$(uname -sm)" = "Linux x86_64" ]; then
	rc=0
	timeout 5 "$d/stripped" || rc=$?
	test "$rc" = 42
fi
echo 'krnl tools: passed'
