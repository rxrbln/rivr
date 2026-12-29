// rivr - constant evaluation shared by lowering and the optimizer
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "fold.h"
#include <cmath>

i64 extConst(i64 v, u32 bits, bool sign) {
  u32 sh = 64 - bits;
  return sign ? (i64)((u64)v << sh) >> sh : (i64)(((u64)v << sh) >> sh);
}

i64 foldRot(Op op, u8 ty, i64 a, i64 n, u32 w, u32 wordBits) {
  u64 m = lowMask(w), x = (u64)a & m;
  u32 s = (u32)n & (w - 1);
  if (op == Op::RotR)
    s = (w - s) & (w - 1);
  return canonTy(s ? (i64)(((x << s) | (x >> (w - s))) & m) : (i64)x, ty, wordBits);
}

bool foldOverflows(Op op, i64 a, i64 b, u32 bits) {
  a = extConst(a, bits, true);
  b = extConst(b, bits, true);
  i64 r;
  switch (op) {
  case Op::Add: return __builtin_add_overflow(a, b, &r) || extConst(r, bits, true) != r;
  case Op::Sub: return __builtin_sub_overflow(a, b, &r) || extConst(r, bits, true) != r;
  case Op::Mul: return __builtin_mul_overflow(a, b, &r) || extConst(r, bits, true) != r;
  case Op::DivS:
  case Op::RemS: return b == -1 && a == (i64)(~0ull << (bits - 1));
  default: return false;
  }
}

u32 foldCrc32(u32 crc, u64 val, u32 bytes, bool castagnoli) {
  u32 poly = castagnoli ? 0x82f63b78u : 0xedb88320u;
  for (u32 j = 0; j < bytes; j++) {
    crc ^= (u32)(val >> (8 * j)) & 0xffu;
    for (u32 b = 0; b < 8; b++)
      crc = (crc >> 1) ^ ((crc & 1) ? poly : 0u);
  }
  return crc;
}

// IEEE 754-2019 binary16: v rounded once to nearest even (11 bits,
// subnormals from 2^-24, from 65520 on infinity), NaN payloads kept
static u64 toHalf(double v) {
  u64 b;
  memcpy(&b, &v, 8);
  u64 s = b >> 48 & 0x8000;
  double a = fabs(v);
  if (a != a)
    return s | 0x7e00 | (b >> 42 & 0x3ff);
  if (a >= 65520.0)
    return s | 0x7c00;
  if (a == 0)
    return s;
  int e;
  frexp(a, &e);
  int q = e - 11 < -24 ? -24 : e - 11;
  // the significand in units of the last place q; a carry to 2^11 moves into the exponent
  return s | (((u64)(q + 24) << 10) + (u64)nearbyint(ldexp(a, -q)));
}
static double fromHalf(u64 h) {
  u64 e = h >> 10 & 31, m = h & 0x3ff;
  if (e == 31) {
    u64 b = (h & 0x8000) << 48 | 0x7ff0000000000000ull | m << 42;
    double d;
    memcpy(&d, &b, 8);
    return d;
  }
  double v = e ? ldexp((double)(m | 0x400), (int)e - 25) : ldexp((double)m, -24);
  return h & 0x8000 ? -v : v;
}

double decodeFloat(u8 ty, i64 bits) {
  if (ty == IT_F16)
    return fromHalf((u64)bits);
  if (ty == IT_F32) {
    float f;
    u32 u = (u32)bits;
    memcpy(&f, &u, 4);
    return f;
  }
  double d;
  memcpy(&d, &bits, 8);
  return d;
}

i64 encodeFloat(u8 ty, double v) {
  if (ty == IT_F16)
    return (i64)toHalf(v);
  if (ty == IT_F32) {
    float f = (float)v;
    u32 u;
    memcpy(&u, &f, 4);
    return u;
  }
  i64 b;
  memcpy(&b, &v, 8);
  return b;
}

// the high word of a 64-bit product from 32-bit halves (no 128-bit type on
// 32-bit hosts)
static u64 mulHi64(u64 a, u64 b) {
  u64 al = (u32)a, ah = a >> 32, bl = (u32)b, bh = b >> 32;
  u64 lh = al * bh, hl = ah * bl;
  u64 mid = (al * bl >> 32) + (u32)lh + (u32)hl;
  return ah * bh + (lh >> 32) + (hl >> 32) + (mid >> 32);
}

// integers of n <= 64 bits: unsigned operands below 2^n, signed ones in range,
// shift counts modulo n; the result sign extended from n bits
static bool foldN(Op op, i64 a, i64 b, u32 n, i64& r) {
  u64 m = n < 64 ? (1ull << n) - 1 : ~0ull, ua = (u64)a & m, ub = (u64)b & m, v;
  i64 sa = extConst(a, n, true), sb = extConst(b, n, true), min = (i64)(~0ull << (n - 1));
  switch (op) {
  case Op::Add: v = ua + ub; break;
  case Op::Sub: v = ua - ub; break;
  case Op::Mul: v = ua * ub; break;
  case Op::DivS:
    if (!sb)
      return false;
    v = (sa == min && sb == -1) ? ua : (u64)(sa / sb);
    break;
  case Op::RemS:
    if (!sb)
      return false;
    v = (sa == min && sb == -1) ? 0 : (u64)(sa % sb);
    break;
  case Op::DivU:
    if (!ub)
      return false;
    v = ua / ub;
    break;
  case Op::RemU:
    if (!ub)
      return false;
    v = ua % ub;
    break;
  case Op::And: v = ua & ub; break;
  case Op::Or: v = ua | ub; break;
  case Op::Xor: v = ua ^ ub; break;
  case Op::Shl: v = ua << (ub & (n - 1)); break;
  case Op::ShrL: v = ua >> (ub & (n - 1)); break;
  case Op::ShrA: v = (u64)(sa >> (ub & (n - 1))); break;
  case Op::Eq: v = ua == ub; break;
  case Op::Ne: v = ua != ub; break;
  case Op::LtS: v = sa < sb; break;
  case Op::LeS: v = sa <= sb; break;
  case Op::LtU: v = ua < ub; break;
  case Op::LeU: v = ua <= ub; break;
  case Op::SMin: v = sa < sb ? ua : ub; break;
  case Op::SMax: v = sa > sb ? ua : ub; break;
  case Op::UMin: v = ua < ub ? ua : ub; break;
  case Op::UMax: v = ua > ub ? ua : ub; break;
  case Op::MulHU: v = n < 64 ? (ua * ub) >> n : mulHi64(ua, ub); break;
  case Op::MulHS: v = n < 64 ? (u64)((sa * sb) >> n) : mulHi64(ua, ub) - (sa < 0 ? ub : 0) - (sb < 0 ? ua : 0); break;
  default: return false;
  }
  r = extConst((i64)v, n, true);
  return true;
}

// at the precision of the operands, f32 arithmetic is done in float; f16
// too, rounded once more: exact for + - * / as float has at least 2p + 2
// bits (Figueroa 1995, Roux 2014: double rounding is innocuous)
template <class F>
static bool foldF(Op op, F x, F y, u8 ty, i64& r, u32 mode) {
  switch (op) {
  case Op::FAdd: r = encodeFloat(ty, x + y); return true;
  case Op::FSub: r = encodeFloat(ty, x - y); return true;
  case Op::FMul: r = encodeFloat(ty, x * y); return true;
  case Op::FDiv: r = encodeFloat(ty, x / y); return true;
  case Op::FEq: r = x == y; return true;
  case Op::FNe: r = x != y; return true;
  case Op::FLt: r = x < y; return true;
  case Op::FLe: r = x <= y; return true;
  case Op::FMin:
  case Op::FMax: {
    bool isMin = op == Op::FMin;
    bool nx = std::isnan(x), ny = std::isnan(y);
    if (nx || ny) {
      if (mode == FMM_NUM && nx != ny) {
        r = encodeFloat(ty, nx ? y : x);
        return true;
      }
      return false;
    }
    if (x == 0 && y == 0 && std::signbit(x) != std::signbit(y)) {
      if (mode == FMM_ORD)
        return false;
      bool neg = isMin;
      r = encodeFloat(ty, neg ? (F)-0.0 : (F)0.0);
      return true;
    }
    r = encodeFloat(ty, (isMin ? x < y : x > y) ? x : y);
    return true;
  }
  default: return false;
  }
}

// A NaN result as x86's SSE unit gives it, whatever the host's unit does:
// the first NaN operand made quiet, else the default NaN with the sign set
static i64 nanResult(u8 ty, i64 a, i64 b, i64 r) {
  u32 n = floatBits(ty), m = n == 64 ? 52 : n == 32 ? 23
                                                    : 10;
  u64 frac = lowMask(m), exp = lowMask(n - 1) & ~frac, quiet = 1ull << (m - 1);
  auto nan = [&](i64 v) { return ((u64)v & exp) == exp && ((u64)v & frac); };
  if (!nan(r))
    return r;
  u64 v = nan(a) ? (u64)a | quiet : nan(b) ? (u64)b | quiet
                                           : exp | quiet | 1ull << (n - 1);
  return (i64)(v & lowMask(n));
}

bool foldBinary(Op op, u8 ty, i64 a, i64 b, u32 wordBits, i64& r, u32 cmpBits) {
  if (ty == IT_F32 || ty == IT_F16 || ty == IT_F64) {
    if (!(ty == IT_F64 ? foldF<double>(op, decodeFloat(ty, a), decodeFloat(ty, b), ty, r, cmpBits)
                       : foldF<float>(op, (float)decodeFloat(ty, a), (float)decodeFloat(ty, b), ty, r, cmpBits)))
      return false;
    if (op == Op::FAdd || op == Op::FSub || op == Op::FMul || op == Op::FDiv)
      r = nanResult(ty, a, b, r);
    return true;
  }
  if (isFloatTy(ty))
    return false;
  if (op == Op::UAddSat) {
    u32 w = cmpBits ? cmpBits : intBits(ty, wordBits);
    u64 m = lowMask(w);
    u64 ua = (u64)a & m, ub = (u64)b & m, s = ua + ub;
    u64 v = (w < 64 ? s > m : s < ua) ? m : s;
    r = canonTy((i64)v, ty, wordBits);
    return true;
  }
  if (op == Op::Clmul || op == Op::ClmulH) {
    u32 w = cmpBits ? cmpBits : intBits(ty, wordBits);
    u64 m = lowMask(w);
    u64 ua = (u64)a & m, ub = (u64)b & m, lo = 0, hi = 0;
    for (u32 k = 0; k < w; k++)
      if (ub >> k & 1) {
        lo ^= ua << k;
        if (k)
          hi ^= ua >> (w - k);
      }
    u64 v = (op == Op::Clmul ? lo : hi) & m;
    r = canonTy((i64)v, ty, wordBits);
    return true;
  }
  bool cmp = op == Op::Eq || op == Op::Ne || op == Op::LtS || op == Op::LeS || op == Op::LtU || op == Op::LeU;
  bool div = op >= Op::DivS && op <= Op::RemU;
  u32 n = (cmp || div) && cmpBits == 32 ? 32 : intBits(ty, wordBits);
  if (!foldN(op, a, b, n, r))
    return false;
  // an unsigned 32-bit division's result is zero extended
  if (div && cmpBits == 32 && (op == Op::DivU || op == Op::RemU))
    r = extConst(r, 32, false);
  return true;
}

bool foldUnary(Op op, u8 ty, u8 srcTy, i64 a, i64 imm, bool sign, u32 wordBits, i64& r) {
  u32 sb = intBits(srcTy, wordBits);
  switch (op) {
  case Op::Neg: r = canonTy((i64)(0 - (u64)a), srcTy, wordBits); return true;
  case Op::Not: r = canonTy(~a, srcTy, wordBits); return true;
  case Op::Abs: {
    i64 sa = extConst(a, sb, true);
    r = canonTy(sa < 0 ? (i64)(0 - (u64)sa) : sa, srcTy, wordBits);
    return true;
  }
  case Op::SExt:
  case Op::ZExt: r = canonW(extConst(a, (u32)imm, op == Op::SExt), wordBits); return true;
  case Op::Ext64: r = canonTy(sign ? a : extConst(a, sb, false), ty, wordBits); return true;
  case Op::Trunc64: r = canonTy(a, ty, wordBits); return true;
  case Op::Bswap: {
    u64 v = 0;
    for (u32 k = 0; k < (u32)imm / 8; k++)
      v = v << 8 | ((u64)a >> (8 * k) & 0xff);
    r = canonTy((i64)v, srcTy, wordBits);
    return true;
  }
  case Op::Clz: {
    u32 n = (u32)imm, c = 0;
    while (c < n && !((u64)a >> (n - 1 - c) & 1))
      c++;
    r = c;
    return true;
  }
  case Op::Ctz: {
    u32 n = (u32)imm, c = 0;
    while (c < n && !((u64)a >> c & 1))
      c++;
    r = c;
    return true;
  }
  case Op::Popcnt: {
    u32 n = (u32)imm;
    u64 v = n >= 64 ? (u64)a : (u64)a & ((1ull << n) - 1);
    r = __builtin_popcountll(v);
    return true;
  }
  case Op::ZBytes: {
    u64 v = 0;
    for (u32 k = 0; k < wordBits / 8; k++)
      v |= (u64) !((u64)a >> 8 * k & 0xff) << k;
    r = (i64)v;
    return true;
  }
  case Op::BitRev: {
    u32 n = (u32)imm;
    u64 v = 0;
    for (u32 k = 0; k < n; k++)
      if ((u64)a >> k & 1)
        v |= 1ull << (n - 1 - k);
    r = canonTy((i64)v, srcTy, wordBits);
    return true;
  }
  case Op::FNeg:
    if (!isFloatTy(ty) || ty == IT_F128)
      return false;
    r = a ^ (i64)(1ull << (floatBits(ty) - 1));
    return true;
  // floats keep their bits in the constant, words their canonical form
  case Op::Bitcast:
    if (isFloatTy(ty))
      r = ty == IT_F32 ? (i64)(u32)a : ty == IT_F16 ? (i64)(u16)a
                                                    : a;
    else
      r = srcTy == IT_F32   ? canonTy((i64)(u32)a, ty, wordBits)
          : srcTy == IT_F16 ? canonTy((i64)(u16)a, ty, wordBits)
                            : a;
    return true;
  case Op::FConv:
    if (!isFloatTy(ty) || ty == IT_F128 || !isFloatTy(srcTy) || srcTy == IT_F128)
      return false;
    r = encodeFloat(ty, decodeFloat(srcTy, a));
    return true;
  case Op::IToF: {
    if (!isFloatTy(ty) || ty == IT_F128)
      return false;
    // the word holds an unsigned value of its own width
    u64 u = (u64)extConst(a, sb, false);
    if (ty == IT_F32) {
      float f = sign ? (float)a : (float)u;
      u32 b;
      memcpy(&b, &f, 4);
      r = b;
    } else {
      // f16: exact through double below 2^53, larger ones are infinite
      r = encodeFloat(ty, sign ? (double)a : (double)u);
    }
    return true;
  }
  case Op::FToI: {
    if (!isFloatTy(srcTy) || srcTy == IT_F128)
      return false;
    double v = decodeFloat(srcTy, a);
    // imm 1 and 2: the low and high word of an integer of two words
    u32 bits = imm ? 2 * wordBits : intBits(ty, wordBits);
    double lim = ldexp(1.0, (int)bits);
    if (sign ? !(v >= -lim / 2 && v < lim / 2) : !(v > -1.0 && v < lim))
      return false;
    i64 x = sign ? (i64)v : (i64)(u64)v;
    r = imm ? canonW(x >> (imm == 2 ? wordBits : 0), wordBits) : canonW(x, bits);
    return true;
  }
  default: return false;
  }
}
