// rivr - constant evaluation shared by lowering and the optimizer
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "fold.h"
#include <cmath>

i64 extConst(i64 v, u32 bits, bool sign) {
  u32 sh = 64 - bits;
  return sign ? (i64)((u64)v << sh) >> sh : (i64)(((u64)v << sh) >> sh);
}

i64 foldRot(Op op, i64 a, i64 n, u32 w) {
  u64 m = w == 64 ? ~0ull : (1ull << w) - 1, x = (u64)a & m;
  u32 s = (u32)n & (w - 1);
  if (op == Op::RotR)
    s = (w - s) & (w - 1);
  return s ? (i64)(((x << s) | (x >> (w - s))) & m) : (i64)x;
}

double decodeFloat(u8 ty, i64 bits) {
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

// integers of n < 64 bits: unsigned operands below 2^n, signed ones in range,
// shift counts modulo n; the result sign extended from n bits
static bool foldN(Op op, i64 a, i64 b, u32 n, i64& r) {
  u64 m = (1ull << n) - 1, ua = (u64)a & m, ub = (u64)b & m, v;
  i64 sa = extConst(a, n, true), sb = extConst(b, n, true), min = -(i64)(1ull << (n - 1));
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
  case Op::MulHU: v = n < 64 ? (ua * ub) >> n : mulHi64(ua, ub); break;
  default: return false;
  }
  r = extConst((i64)v, n, true);
  return true;
}

static bool fold64(Op op, i64 a, i64 b, i64& r) {
  u64 ua = (u64)a, ub = (u64)b;
  switch (op) {
  case Op::Add: r = (i64)(ua + ub); return true;
  case Op::Sub: r = (i64)(ua - ub); return true;
  case Op::Mul: r = (i64)(ua * ub); return true;
  case Op::DivS:
    if (!b)
      return false;
    r = (a == INT64_MIN && b == -1) ? a : a / b;
    return true;
  case Op::RemS:
    if (!b)
      return false;
    r = (a == INT64_MIN && b == -1) ? 0 : a % b;
    return true;
  case Op::DivU:
    if (!b)
      return false;
    r = (i64)(ua / ub);
    return true;
  case Op::RemU:
    if (!b)
      return false;
    r = (i64)(ua % ub);
    return true;
  case Op::And: r = a & b; return true;
  case Op::Or: r = a | b; return true;
  case Op::Xor: r = a ^ b; return true;
  case Op::Shl: r = (i64)(ua << (b & 63)); return true;
  case Op::ShrL: r = (i64)(ua >> (b & 63)); return true;
  case Op::ShrA: r = a >> (b & 63); return true;
  case Op::Eq: r = a == b; return true;
  case Op::Ne: r = a != b; return true;
  case Op::LtS: r = a < b; return true;
  case Op::LeS: r = a <= b; return true;
  case Op::LtU: r = ua < ub; return true;
  case Op::LeU: r = ua <= ub; return true;
  default: return false;
  }
}

// at the precision of the operands, f32 arithmetic is done in float
template <class F>
static bool foldF(Op op, F x, F y, u8 ty, i64& r) {
  switch (op) {
  case Op::FAdd: r = encodeFloat(ty, x + y); return true;
  case Op::FSub: r = encodeFloat(ty, x - y); return true;
  case Op::FMul: r = encodeFloat(ty, x * y); return true;
  case Op::FDiv: r = encodeFloat(ty, x / y); return true;
  case Op::FEq: r = x == y; return true;
  case Op::FNe: r = x != y; return true;
  case Op::FLt: r = x < y; return true;
  case Op::FLe: r = x <= y; return true;
  default: return false;
  }
}

bool foldBinary(Op op, u8 ty, i64 a, i64 b, u32 wordBits, i64& r, u32 cmpBits) {
  if (ty == IT_F32)
    return foldF<float>(op, (float)decodeFloat(ty, a), (float)decodeFloat(ty, b), ty, r);
  if (ty == IT_F64)
    return foldF<double>(op, decodeFloat(ty, a), decodeFloat(ty, b), ty, r);
  if (isFloatTy(ty))
    return false;
  bool cmp = op == Op::Eq || op == Op::Ne || op == Op::LtS || op == Op::LeS || op == Op::LtU || op == Op::LeU;
  bool div = op >= Op::DivS && op <= Op::RemU;
  u32 n = (cmp || div) && cmpBits == 32 ? 32 : intBits(ty, wordBits);
  if (!(n < 64 ? foldN(op, a, b, n, r) : fold64(op, a, b, r)))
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
  case Op::FNeg:
    if (ty != IT_F32 && ty != IT_F64)
      return false;
    r = a ^ (ty == IT_F32 ? 0x80000000ll : INT64_MIN);
    return true;
  // floats keep their bits in the constant, words their canonical form
  case Op::Bitcast:
    if (isFloatTy(ty))
      r = ty == IT_F32 ? (i64)(u32)a : a;
    else
      r = srcTy == IT_F32 ? canonTy((i64)(u32)a, ty, wordBits) : a;
    return true;
  case Op::FConv:
    if ((ty != IT_F32 && ty != IT_F64) || (srcTy != IT_F32 && srcTy != IT_F64))
      return false;
    r = encodeFloat(ty, decodeFloat(srcTy, a));
    return true;
  case Op::IToF: {
    if (ty != IT_F32 && ty != IT_F64)
      return false;
    // the word holds an unsigned value of its own width
    u64 u = (u64)extConst(a, sb, false);
    if (ty == IT_F32) {
      float f = sign ? (float)a : (float)u;
      u32 b;
      memcpy(&b, &f, 4);
      r = b;
    } else {
      r = encodeFloat(ty, sign ? (double)a : (double)u);
    }
    return true;
  }
  case Op::FToI: {
    if (srcTy != IT_F32 && srcTy != IT_F64)
      return false;
    double v = decodeFloat(srcTy, a);
    u32 bits = intBits(ty, wordBits);
    double lim = ldexp(1.0, (int)bits);
    if (sign) {
      if (!(v >= -lim / 2 && v < lim / 2))
        return false;
      r = canonW((i64)v, bits);
    } else {
      if (!(v > -1.0 && v < lim))
        return false;
      r = canonW((i64)(u64)v, bits);
    }
    return true;
  }
  default: return false;
  }
}
