// the overflow builtins compute as in infinite precision; ffs, parity
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"
#define NOINL __attribute__((noinline))
#define FN(n, A, B, R)                                 \
  NOINL void add##n(A a, B b) {                        \
    R r;                                               \
    I(__builtin_add_overflow(a, b, &r));               \
    I(r);                                              \
  }                                                    \
  NOINL void sub##n(A a, B b) {                        \
    R r;                                               \
    I(__builtin_sub_overflow(a, b, &r));               \
    I(r);                                              \
  }                                                    \
  NOINL void mul##n(A a, B b) {                        \
    R r;                                               \
    I(__builtin_mul_overflow(a, b, &r));               \
    I(r);                                              \
  }                                                    \
  void all##n(A a, B b) { add##n(a, b), sub##n(a, b), mul##n(a, b), NL; }
typedef unsigned u32;
typedef long long i64;
typedef unsigned long long u64;
FN(0, int, int, int)
FN(1, u32, u32, u32)
FN(2, i64, i64, i64)
FN(3, u64, u64, u64)
FN(4, u32, int, int)
FN(5, u32, int, u32)
FN(6, i64, int, int)
FN(7, u64, i64, i64)
FN(8, u64, i64, u64)
FN(9, i64, i64, u64)
FN(10, u64, u64, i64)
FN(11, int, int, u64)
FN(12, int, short, signed char)
FN(13, u32, u32, i64)
NOINL int bits(u64 x) { return __builtin_ffsll(x) * 100 + __builtin_ffs((int)x) * 2 + __builtin_parityll(x); }
int main(void) {
  all0(2147483647, 1), all0(-2147483647 - 1, -1), all0(65536, 32767);
  all1(4000000000u, 2), all1(3, 4), all1(65536, 65536);
  all2(9223372036854775807, 1), all2(-9223372036854775807 - 1, -1), all2(3037000500, 3037000500), all2(-3, 5);
  all3(~0ull, 1), all3(4294967296, 4294967295), all3(4294967296, 4294967296);
  all4(4000000000u, -1), all5(4000000000u, -1), all5(3, -4), all4(5, -6);
  all6(9223372036854775807, 1), all6(-2147483648, 0);
  all7(~0ull, -1), all7(9223372036854775808u, -1), all7(1, -9223372036854775807 - 1);
  all8(~0ull, -1), all8(5, -5), all8(5, 6);
  all9(-1, 1), all9(-3, -5), all9(-9223372036854775807 - 1, -9223372036854775807 - 1);
  all10(9223372036854775807, 1), all10(~0ull, ~0ull), all10(3, 5);
  all11(-1, 1), all11(-2147483647 - 1, -2147483647 - 1), all12(100, 28), all12(-100, 28), all13(~0u, ~0u);
  int r;
  I(__builtin_smul_overflow(1 << 20, 1 << 12, &r)), I(r), I(__builtin_add_overflow_p(1, 2, (signed char)0)), I(__builtin_mul_overflow_p(100, 2, (signed char)0)), NL;
  I(bits(0)), I(bits(1)), I(bits(0x8000000000000000)), I(bits(0x700000000)), I(bits(12)), NL;
  I(__builtin_choose_expr(1, 5, 1.5)), I(__builtin_types_compatible_p(long, long long)), I(__builtin_types_compatible_p(int[], int[3])), I(__builtin_types_compatible_p(const int, int)), NL;
}
