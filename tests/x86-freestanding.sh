#!/bin/sh
# rivr - x86-64 freestanding code generation
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/.."
ulimit -d "${RIVR_MEMLIMIT:-2097152}"
for tool in objdump nm readelf; do
	command -v "$tool" >/dev/null || { echo "x86-freestanding: skipped, no $tool"; exit 0; }
done
mkdir -p tmp
d=$(mktemp -d tmp/x86-freestanding.XXXXXX)
trap 'rm -rf "$d"' EXIT

compile() {
	timeout "${RIVR_TIMEOUT:-300}" "${RIVR:-build/rivr}" -ffreestanding -O2 -c "$@"
}

cat >"$d/kernel.cc" <<'CPP'
#if defined(__SSE__) || defined(__SSE2__) || defined(__MMX__)
#error unexpected vector ISA
#endif
struct Device { const char* name; int id; };
extern const Device device{"agp", 3};
extern void use(void*);
void frame(int n) {
  char data[20000];
  use(data);
  use(__builtin_alloca(n));
  use(__builtin_frame_address(0));
}
void clear(void* dst) { __builtin_memset(dst, 0, 96); }
int first(int count, ...) {
  __builtin_va_list ap;
  __builtin_va_start(ap, count);
  int n = __builtin_va_arg(ap, int);
  __builtin_va_end(ap);
  return n;
}
CPP
compile --target x86-64-windows -mno-red-zone -mno-stack-arg-probe -mno-mmx -mno-sse -mno-sse2 -msoft-float "$d/kernel.cc" -o "$d/pe.o"
compile --target x86-64-krnl -mgeneral-regs-only "$d/kernel.cc" -o "$d/elf.o"
nm -g "$d/pe.o" | grep -Eq ' R .*device'
objdump -d "$d/pe.o" "$d/elf.o" >"$d/asm"
if grep -E '%([xyz]?mm[0-9]|st\()|\$0x1000,|chkstk' "$d/asm"; then
	echo "unexpected floating-point register or stack probe"
	exit 1
fi

# The first double must use the second integer register after the count.
if [ "$(uname -s)-$(uname -m)" = Linux-x86_64 ]; then
	cat >"$d/args.c" <<'C'
__attribute__((noinline)) double first(int count, ...) {
  __builtin_va_list ap;
  __builtin_va_start(ap, count);
  double value = __builtin_va_arg(ap, double);
  __builtin_va_end(ap);
  return value;
}
int main(void) {
  union { double d; unsigned long long bits; } x;
  x.d = first(1, 3.125);
  return x.bits != 0x4009000000000000ULL;
}
C
	timeout "${RIVR_TIMEOUT:-300}" "${RIVR:-build/rivr}" --target x86-64 -mgeneral-regs-only -O2 "$d/args.c" -o "$d/args"
	timeout "${RIVR_TIMEOUT:-300}" "$d/args"
fi

cat >"$d/leaf.c" <<'C'
int leaf(int n) { volatile int a[12]; a[n] = n; return a[n]; }
C
compile --target x86-64 -mno-red-zone "$d/leaf.c" -o "$d/leaf.o"
objdump -d "$d/leaf.o" | grep -Eq 'sub.*,%rsp'

cat >"$d/tls.cc" <<'CPP'
thread_local int value = 7;
int get() { return value; }
CPP
compile --target x86-64-krnl -mtls-local-exec "$d/tls.cc" -o "$d/tls.o"
readelf -Wr "$d/tls.o" | grep -q R_X86_64_TPOFF32
compile --target x86-64-krnl "$d/tls.cc" -o "$d/tls.o"
readelf -Wr "$d/tls.o" | grep -q R_X86_64_GOTTPOFF
echo "x86-freestanding: ok"
