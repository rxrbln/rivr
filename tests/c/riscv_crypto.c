// only: rv64 rv32
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* __builtin_riscv_ functions of the scalar cryptography extensions with a constant: the instruction is in the function, which is not run */
#include <stdint.h>
#include "rt.h"

typedef unsigned long word;

#define FN(n, call) \
  static __attribute__((noinline)) word n(word a, word b) { return call; }
FN(ed0, __builtin_riscv_sm4ed(a, b, 0))
FN(ed3, __builtin_riscv_sm4ed(a, b, 3))
FN(ks1, __builtin_riscv_sm4ks(a, b, 1))
#if __riscv_xlen == 64
FN(k1i, __builtin_riscv_aes64ks1i(a + b, 10))
FN(k2, __builtin_riscv_aes64ks2(a, b))
#else
FN(esi, __builtin_riscv_aes32esi(a, b, 2))
FN(esmi, __builtin_riscv_aes32esmi(a, b, 1))
FN(dsi, __builtin_riscv_aes32dsi(a, b, 3))
FN(dsmi, __builtin_riscv_aes32dsmi(a, b, 2))
#endif

// whether op with registers of any number is among f's first instructions
static int has(word (*f)(word, word), uint32_t op, uint32_t mask) {
  const uint16_t *p = (const uint16_t *)(uintptr_t)f;
  for (int i = 0; i < 12; i++)
    if (((p[i] | (uint32_t)p[i + 1] << 16) & mask) == op)
      return 1;
  return 0;
}

int main(void) {
  const uint32_t two = 0xFE00707F, one = 0xFFF0707F;
  I(has(ed0, 0x30000033, two)), I(has(ed3, 0xF0000033, two)), I(has(ks1, 0x74000033, two));
#if __riscv_xlen == 64
  I(has(k1i, 0x31A01013, one)), I(has(k2, 0x7E000033, two)), I(1), I(1), NL;
#else
  I(has(esi, 0xA2000033, two)), I(has(esmi, 0x66000033, two)), I(has(dsi, 0xEA000033, two)), I(has(dsmi, 0xAE000033, two)), NL;
#endif
  return 0;
}
