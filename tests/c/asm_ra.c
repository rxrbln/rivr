// only: arm arm64 rv32 rv64 mips mipsel mips64 mips64el alpha hppa hppa64 avr32 i860 bfin
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* functions without calls whose assembler overwrites the return address */
#include "rt.h"

#ifdef __mips__
#define LOSE __asm__ volatile(".long 0x3c1f0000" : : : "$31") /* lui $31, 0 */
#elif defined(__alpha__)
#define LOSE __asm__ volatile(".long 0x275f0000" : : : "ra") /* ldah ra, 0 */
#elif defined(__hppa__)
#define LOSE __asm__ volatile(".long 0x34020000" : : : "r2") /* ldo 0(r0), r2 */
#elif defined(__avr32__)
#define LOSE __asm__ volatile(".long 0xe06e0000" : : : "lr") /* mov lr, 0 */
#elif defined(__i860__)
#define LOSE __asm__ volatile(".long 0xe4010000" : : : "r1") /* or 0, r0, r1 */
#elif defined(__bfin__)
#define LOSE __asm__ volatile("R3 = 0; RETS = R3;" : : : "R3", "RETS")
#elif defined(__riscv)
#define LOSE __asm__ volatile(".long 0x00000093" : : : "ra") /* li ra, 0 */
#elif defined(__aarch64__)
#define LOSE __asm__ volatile("mov x30, xzr" : : : "x30")
#else
#define LOSE __asm__ volatile(".long 0xe3a0e000" : : : "lr") /* mov lr, #0 */
#endif

__attribute__((noinline)) static int leaf(int x) {
  LOSE;
  return x * 3;
}
__attribute__((noinline)) static int framed(int x) {
  volatile int a[20];
  a[x] = x;
  LOSE;
  return a[x] + 1;
}

int main(void) {
  I(leaf(5)), I(framed(7)), NL;
  return 0;
}
