// only: rv32
// modes: obj cpu
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* RISC-V 32: predefined macros and type sizes, the counters' upper halves in inline assembly, and
   calls of '...' */
#ifdef __LP64__
#error ILP32
#endif
#include <stdint.h>
#include "rt.h"

static uint64_t time_now(void) {
  uint32_t lo, hi, again;
  do {
    asm volatile("rdtimeh %0\n\trdtime %1\n\tcsrr %2, timeh" : "=r"(hi), "=r"(lo), "=r"(again));
  } while (hi != again);
  return (uint64_t)hi << 32 | lo;
}

static long write_(long fd, const char* s, long n) {
  register long a0 asm("a0") = fd, a1 asm("a1") = (long)s, a2 asm("a2") = n, a7 asm("a7") = 64;
  asm volatile("ecall" : "+r"(a0) : "r"(a1), "r"(a2), "r"(a7) : "memory");
  return a0;
}

_Static_assert(__riscv_xlen == 32 && __ILP32__, "RV32");
_Static_assert(sizeof(long) == 4 && sizeof(void*) == 4 && sizeof(long long) == 8, "ILP32");
_Static_assert(_Alignof(long long) == 8 && _Alignof(double) == 8 && sizeof(long double) == 16, "psABI");
_Static_assert((char)-1 > 0 && (__WCHAR_TYPE__)-1 < 0, "signs");

int main(void) {
  uint64_t t1 = time_now(), t2 = time_now();
  I(t2 >= t1);
  I(write_(1, "ecall ", 6));
#ifdef __riscv_float_abi_double
  I(__riscv_flen == 64);
#elif defined __riscv_float_abi_single
  I(__riscv_flen == 32);
#elif defined __riscv_float_abi_soft
#ifdef __riscv_flen
#error no float registers
#endif
  I(1);
#endif
  NL;
  return 0;
}
