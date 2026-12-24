// rivr - floating-point constants in the targets' formats, whatever the host's
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "ir.h"

// hi:lo 2^(e - 128) with the top bit set. A result of the arithmetic has 128
// bits, the last one set if any beyond it is: it rounds to every format once
struct Real {
  enum Kind : u8 { Zero,
                   Finite,
                   Inf,
                   NaN };
  u64 hi = 0, lo = 0;
  i32 e = 0;
  Kind kind = Zero;
  bool neg = false;

  static Real of(u64 v, bool neg = false);
  static Real of(double v);
  static Real special(Kind k) {
    Real r;
    r.kind = k;
    return r;
  }
  // a decimal or hexadecimal C literal
  static Real parse(const char* s);
  // the bits of a constant: the low 64 (IBM: the first double), those above
  static Real decode(RealFmt f, u64 bits, u64 high);
  u64 encode(RealFmt f, u64& high) const;

  Real operator-() const {
    Real r = *this;
    r.neg = !neg;
    return r;
  }
  Real operator+(const Real& b) const;
  Real operator-(const Real& b) const { return *this + -b; }
  Real operator*(const Real& b) const;
  Real operator/(const Real& b) const;
  // -1, 0, 1; 2 unordered
  int cmp(const Real& b) const;
  bool zero() const { return kind == Zero; }
  // the integer part, modulo 2^64
  u64 trunc() const;
};

// where byte j of the n that store a constant is in its 128 bits (Real::decode)
inline u32 realByte(u8 f, u32 n, u32 j, bool bigEndian) {
  const u32 b = bigEndian ? n - 1 - j : j;
  if (f == RF_IBM && bigEndian)
    return b ^ 8;  // the first double at the lower address
  if (f == RF_M68K && b > 7)
    return b < 10 ? 15 : b - 2;  // 16 zero bits below the exponent
  return b;
}
