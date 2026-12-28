// asm at file scope: functions, called, by address, one falling into the next
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// only: x86-64 x32 arm64 rv64 rv32 ppc ppc64 ppc64be
// with: tests/c/asm_file2.c
#include "rt.h"
asm("");
#ifdef __x86_64__
asm(".text\n.globl addTwice\n.type addTwice, @function\n"
    "addTwice:\n\tlea (%rdi,%rsi), %edi\n"
    "add:\t.cfi_startproc\n\tlea (%rdi,%rsi), %eax\n\tret\n\t.cfi_endproc\n.size add, .-add\n");
asm("max: mov %edi, %eax; cmp %esi, %edi; jge .L1; mov %esi, %eax\n.L1: ret");
#elif defined __aarch64__
asm(".globl addTwice; addTwice: .inst 0x0b010000; add: .inst 0x0b010000; ret");
asm("max: .inst 0x6b01001f; b.ge 1f; .inst 0x2a0103e0; 1: ret");
#elif defined __riscv
asm(".globl addTwice; addTwice: .long 0x00b50533; add: .long 0x00b50533; ret");
asm("max: bge a0, a1, 1f; .long 0x00058513; 1: ret");
#else
asm(".globl addTwice; addTwice: .long 0x7c632214; add: .long 0x7c632214, 0x4e800020");
asm("max: .long 0x7c032000, 0x40800008, 0x7c832378, 0x4e800020");
#endif
int addTwice(int, int), add(int, int);
extern int max(int a, int b);
int elsewhere(int);

int main() {
  int (*volatile f)(int, int) = add;
  I(add(3, 4)), I(addTwice(3, 4)), I(f(40, 2)), NL;
  I(max(3, 9)), I(max(-3, -9)), I(elsewhere(5)), NL;
  return 0;
}
