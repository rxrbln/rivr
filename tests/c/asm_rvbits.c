// only: rv64 rv32
// modes: obj
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* the encodings of the bit manipulation and scalar cryptography instructions (Zb*, Zk*), which are not run */
#include <stdint.h>
#include "rt.h"

#define BOTH \
    "ror a0, a1, 7\nrol a2, s3, t4\nandn t0, a5, s2\norn s4, a6, t1\nxnor a7, s5, t2\nclz a0, s6\nctz t3, a1\ncpop s7, a2\nmin a3, s8, t5\n" \
    "max t6, a4, s9\nminu s10, a5, a6\nmaxu a7, s11, t0\nsext.b a0, t1\nsext.h a1, t2\norc.b a3, t4\nbrev8 a5, t6\n" \
    "pack a6, s2, s3\npackh a7, s4, s5\nbclr a0, s6, s7\nbext a1, s8, s9\nbinv a2, s10, s11\nbset a3, t0, t1\nbclr a4, t2, 9\nbext a5, t3, 10\nbinv a6, t4, 11\n" \
    "bset a7, t5, 12\nbclri a0, t6, 13\nclmul a1, s2, s3\nclmulr a2, s4, s5\nclmulh a3, s6, s7\nxperm4 a4, s8, s9\nxperm8 a5, s10, s11\nsha256sum0 a6, t0\n" \
    "sha256sum1 a7, t1\nsha256sig0 a0, t2\nsha256sig1 a1, t3\nsm4ed a2, t4, t5, 1\nsm4ks a3, t6, s2, 2\nsm3p0 a4, s3\nsm3p1 a5, s4\n"
#if __riscv_xlen == 64
#define OWN \
    "rolw a0, a1, a2\nrorw a3, a4, 5\nclzw a5, a6\nctzw a7, s2\ncpopw s3, s4\npackw s5, s6, s7\naes64es a0, s8, s9\naes64esm a1, s10, s11\n" \
    "aes64ds a2, t0, t1\naes64dsm a3, t2, t3\naes64ks2 a4, t4, t5\naes64ks1i a5, t6, 9\naes64im a6, s2\nsha512sum0 a7, s3\nsha512sum1 a0, s4\n" \
    "sha512sig0 a1, s5\nsha512sig1 a2, s6\n" \
    "zext.h a2, t3\nrev8 a4, t5\n"
#else
#define OWN \
    "zip a0, a1\nunzip a2, a3\naes32esi a4, a5, a6, 1\naes32esmi a7, s2, s3, 2\naes32dsi s4, s5, s6, 3\naes32dsmi s7, s8, s9, 0\n" \
    "sha512sum0r s10, s11, t0\nsha512sum1r t1, t2, t3\nsha512sig0l t4, t5, t6\nsha512sig1l a0, s2, a1\nsha512sig0h a2, s3, a3\nsha512sig1h a4, s4, a5\n" \
    "zext.h a2, t3\nrev8 a4, t5\n"
#endif

static const uint32_t want[] = {
    0x6075d513, 0x61d99633, 0x4127f2b3, 0x40686a33, 0x407ac8b3, 0x600b1513, 0x60159e13, 0x60261b93, 0x0bec46b3, 0x0b976fb3,
    0x0b07dd33, 0x0a5df8b3, 0x60431513, 0x60539593, 0x287ed693, 0x687fd793, 0x09394833, 0x095a78b3, 0x497b1533, 0x499c55b3,
    0x69bd1633, 0x286296b3, 0x48939713, 0x48ae5793, 0x68be9813, 0x28cf1893, 0x48df9513, 0x0b3915b3, 0x0b5a2633, 0x0b7b36b3,
    0x299c2733, 0x29bd47b3, 0x10029813, 0x10131893, 0x10239513, 0x103e1593, 0x71ee8633, 0xb52f86b3, 0x10899713, 0x109a1793,
#if __riscv_xlen == 64
    0x60c5953b, 0x6057569b, 0x6008179b, 0x6019189b, 0x602a199b, 0x097b4abb, 0x339c0533, 0x37bd05b3, 0x3a628633, 0x3fc386b3,
    0x7fee8733, 0x319f9793, 0x30091813, 0x10499893, 0x105a1513, 0x106a9593, 0x107b1613, 0x080e463b, 0x6b8f5713,
#else
    0x08f59513, 0x08f6d613, 0x63078733, 0xa73908b3, 0xeb6a8a33, 0x2f9c0bb3, 0x505d8d33, 0x53c38333, 0x55ff0eb3, 0x56b90533,
    0x5cd98633, 0x5efa0733, 0x080e4633, 0x698f5713,
#endif
};

int main(void) {
  const uint32_t *code;
  asm volatile("jal %0, 1f\n" BOTH OWN "1:" : "=r"(code));
  int wrong = 0;
  for (unsigned i = 0; i < sizeof want / sizeof *want; i++)
    if (code[i] != want[i])
      I(i), wrong++;
  I(wrong), NL;
  return 0;
}
