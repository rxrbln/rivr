// only: rv64 rv32
// modes: ext
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* __builtin_riscv_ functions of Zbb and Zbc: of the registers' width and of 32 bits, whatever the upper halves are */
#include <stdint.h>
#include "rt.h"

#if !__has_builtin(__builtin_riscv_clz_32) || !__has_builtin(__builtin_riscv_clmul_32) || __has_builtin(__builtin_riscv_nonsense)
#error __has_builtin must use the RISC-V builtin recognizer
#endif
#if __riscv_xlen == 32 && __has_builtin(__builtin_riscv_clz_64)
#error a 64-bit RISC-V builtin is unavailable on rv32
#endif
#if __riscv_xlen == 64 && !__has_builtin(__builtin_riscv_clz_64)
#error a 64-bit RISC-V builtin is available on rv64
#endif

#if defined(__riscv_zbb) && defined(__riscv_zbc)
typedef unsigned long word;

static volatile word seed = (word)0x5A5AFF0100300080;

int main(void) {
  word a = seed, b = seed * 5 + 3;
  I(__builtin_riscv_clz_32(a)), I(__builtin_riscv_ctz_32(a));
  I(__builtin_riscv_orc_b_32(a)), I(__builtin_riscv_clmul_32(a, b)), I(__builtin_riscv_clmulh_32(a, b)), NL;
  uint32_t low = 0, high = 0;
  for (int i = 0; i < 32; i++)
    if ((uint32_t)b >> i & 1)
      low ^= (uint32_t)a << i, high ^= i ? (uint32_t)a >> (32 - i) : 0;
  I(low == __builtin_riscv_clmul_32(a, b)), I(high == __builtin_riscv_clmulh_32(a, b));
#if __riscv_xlen == 64
  I(__builtin_riscv_clz_64(a) == __builtin_clzl(a)), I(__builtin_riscv_ctz_64(a) == __builtin_ctzl(a));
  I(__builtin_riscv_orc_b_64(a) == 0xFFFFFFFF00FF00FF), I((uint32_t)__builtin_riscv_clmul_64(a, b) == low);
#else
  I(__builtin_riscv_clz_32(a) == __builtin_clzl(a)), I(__builtin_riscv_ctz_32(a) == __builtin_ctzl(a)), I(1), I(1);
#endif
  asm("ror %0, %1, 8" : "=r"(b) : "r"(a));
  I(b == (a >> 8 | a << (__riscv_xlen - 8))), NL;
  return 0;
}
#else
int main(void) {
  putstr("10 7 16711935 5325184 4352 \n1 1 1 1 1 1 1 \n");
  return 0;
}
#endif
