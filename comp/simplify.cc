// rivr - algebraic simplification and value numbering keys, shared by IR
// construction and the optimizer
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "simplify.h"

static bool isC(Inst* i) { return i->op == Op::Const; }
static bool isK(Inst* i, i64 v) { return isC(i) && !isFloatTy(i->ty) && i->imm == v; }

static u32 trailingOnes(u64 m) { return ~m ? (u32)__builtin_ctzll(~m) : 64; }

// conservative mask of bits known to be zero in integer value i, within
// a depth and a budget of the operations looked at (the nodes of a binary
// tree of that depth: a phi of many operands would make it exponential)
const u32 ZERO_DEPTH = 6, ZERO_NODES = 1u << ZERO_DEPTH;

static u64 zeroBits(Inst* i, u32 wordBits, u32 depth, u32& left, bool widths);
static u64 zeroBitsOf(Inst* i, u32 wordBits, u32 depth, u32& left, bool widths) {
  u64 wmask = lowMask(wordBits);
  switch (i->op) {
  case Op::Const:
    return ~(u64)i->imm & wmask;
  case Op::And: {
    u64 z = zeroBits(i->args[0], wordBits, depth + 1, left, widths);
    return (z | zeroBits(i->args[1], wordBits, depth + 1, left, widths)) & wmask;
  }
  case Op::Or:
  case Op::Xor: {
    u64 z = zeroBits(i->args[0], wordBits, depth + 1, left, widths);
    return z & zeroBits(i->args[1], wordBits, depth + 1, left, widths);
  }
  case Op::Shl:
    if (isC(i->args[1]) && (u64)i->args[1]->imm < wordBits) {
      u32 c = (u32)i->args[1]->imm;
      u64 lo = c ? (1ull << c) - 1 : 0;
      return ((zeroBits(i->args[0], wordBits, depth + 1, left, widths) << c) | lo) & wmask;
    }
    return 0;
  case Op::ShrL:
    if (isC(i->args[1]) && (u64)i->args[1]->imm < wordBits) {
      u32 c = (u32)i->args[1]->imm;
      u64 hi = c ? (~0ull << (wordBits - c)) & wmask : 0;
      return ((zeroBits(i->args[0], wordBits, depth + 1, left, widths) >> c) | hi) & wmask;
    }
    return 0;
  case Op::ZExt: {
    u64 hi = (u64)i->imm < wordBits ? (~0ull << (u32)i->imm) & wmask : 0;
    return (zeroBits(i->args[0], wordBits, depth + 1, left, widths) | hi) & wmask;
  }
  case Op::Load:
    return i->ty == IT_W && !i->sign && i->size && i->size * 8u < wordBits ? (~0ull << (i->size * 8u)) & wmask : 0;
  case Op::Eq:
  case Op::Ne:
  case Op::LtS:
  case Op::LeS:
  case Op::LtU:
  case Op::LeU:
    return ~1ull & wmask;
  case Op::Mul: {
    u32 z = trailingOnes(zeroBits(i->args[0], wordBits, depth + 1, left, widths));
    z += trailingOnes(zeroBits(i->args[1], wordBits, depth + 1, left, widths));
    return z >= wordBits ? wmask : z ? (1ull << z) - 1
                                     : 0;
  }
  case Op::Sub: {
    Inst *a = i->args[0], *b = i->args[1];
    // a - (a & (k - 1)) or a - (a % k) clears the low log2(k) bits
    if (b->op == Op::And && b->args.n == 2) {
      Inst* mc = b->args[0] == a ? b->args[1] : b->args[1] == a ? b->args[0]
                                                                : nullptr;
      if (mc && isC(mc)) {
        u64 m = (u64)mc->imm & wmask;
        if (m && (m & (m + 1)) == 0)
          return m;
      }
    }
    if ((b->op == Op::RemU || b->op == Op::RemS) && b->args[0] == a && isC(b->args[1]) && b->args[1]->imm > 0) {
      u64 k = (u64)b->args[1]->imm;
      if ((k & (k - 1)) == 0)
        return (k - 1) & wmask;
    }
    u64 za = zeroBits(a, wordBits, depth + 1, left, widths);
    u32 z = trailingOnes(za & zeroBits(b, wordBits, depth + 1, left, widths));
    return z >= wordBits ? wmask : z ? (1ull << z) - 1
                                     : 0;
  }
  case Op::Add: {
    u64 za = zeroBits(i->args[0], wordBits, depth + 1, left, widths);
    u32 z = trailingOnes(za & zeroBits(i->args[1], wordBits, depth + 1, left, widths));
    return z >= wordBits ? wmask : z ? (1ull << z) - 1
                                     : 0;
  }
  case Op::Select: {
    u64 z = zeroBits(i->args[1], wordBits, depth + 1, left, widths);
    return z & zeroBits(i->args[2], wordBits, depth + 1, left, widths);
  }
  case Op::Phi: {
    if (!i->args.n)
      return 0;
    u64 z = wmask;
    for (Inst* a : i->args)
      if (!(z &= zeroBits(a, wordBits, depth + 1, left, widths)))
        break;
    return z;
  }
  default: return 0;
  }
}

static u64 zeroBits(Inst* i, u32 wordBits, u32 depth, u32& left, bool widths) {
  if (!i)
    return 0;
  u64 z = widths && i->zeroAbove ? ~lowMask(i->zeroAbove) & lowMask(wordBits) : 0;
  if (depth >= ZERO_DEPTH || !left)
    return z;
  left--;
  return z | zeroBitsOf(i, wordBits, depth, left, widths);
}

RIVR_NOINLINE u64 knownZeroBits(Inst* i, u32 wordBits, bool widths) {
  u32 left = ZERO_NODES;
  return zeroBits(i, wordBits, 0, left, widths);
}

bool simplifyBinary(Op op, Inst* a, Inst* b, u32 wordBits, Simplified& s, u32 imm) {
  if (op == Op::RotL || op == Op::RotR) {
    if (isC(a) && isC(b)) {
      s.k = foldRot(op, a->ty, a->imm, b->imm, imm, wordBits);
      s.known = true;
      return true;
    }
    // a full-width rotate by a multiple of the width keeps the value
    if (isC(b) && !(b->imm & (imm - 1)) && imm == intBits(a->ty, wordBits)) {
      s.value = a;
      return true;
    }
    return false;
  }
  if (isC(a) && isC(b) && foldBinary(op, a->ty, a->imm, b->imm, wordBits, s.k, imm)) {
    s.known = true;
    return true;
  }
  // float identities do not hold for NaN and signed zeros; vector ops do not
  // fold to scalar constants
  if (a->ty != IT_W && a->ty != IT_I64 && a->ty != IT_I32)
    return false;
  u32 W = intBits(a->ty, wordBits);
  Inst* v = nullptr;
  switch (op) {
  case Op::Add:
  case Op::Or:
  case Op::Xor:
    if (isK(b, 0))
      v = a;
    else if (isK(a, 0))
      v = b;
    break;
  case Op::Sub:
  case Op::Shl:
  case Op::ShrL:
  case Op::ShrA:
    if (isK(b, 0))
      v = a;
    break;
  case Op::Mul:
    if (isK(b, 1))
      v = a;
    else if (isK(a, 1))
      v = b;
    break;
  // (not of 32-bit divisions: their operands may not be extended)
  case Op::DivS:
  case Op::DivU:
    if (isK(b, 1) && !imm)
      v = a;
    break;
  case Op::And:
    if (isK(b, -1) || a == b)
      v = a;
    else if (isK(a, -1))
      v = b;
    break;
  case Op::UAddSat:
    if (imm == intBits(a->ty, wordBits)) {
      if (isK(b, 0))
        v = a;
      else if (isK(a, 0))
        v = b;
    }
    break;
  case Op::SMin:
  case Op::SMax:
  case Op::UMin:
  case Op::UMax: {
    if (a == b) {
      v = a;
      break;
    }
    i64 wmin = W >= 64 ? INT64_MIN : -(1ll << (W - 1));
    i64 wmax = W >= 64 ? INT64_MAX : (1ll << (W - 1)) - 1;
    i64 id = op == Op::SMin ? wmax : op == Op::SMax ? wmin
                                 : op == Op::UMin   ? -1
                                                    : 0;
    if (isK(b, id))
      v = a;
    else if (isK(a, id))
      v = b;
    break;
  }
  default: break;
  }
  if (op == Op::SMin || op == Op::SMax || op == Op::UMin || op == Op::UMax) {
    i64 wmin = W >= 64 ? INT64_MIN : -(1ll << (W - 1));
    i64 wmax = W >= 64 ? INT64_MAX : (1ll << (W - 1)) - 1;
    i64 ab = op == Op::SMin ? wmin : op == Op::SMax ? wmax
                                 : op == Op::UMin   ? 0
                                                    : -1;
    if (isK(a, ab) || isK(b, ab)) {
      s.known = true;
      s.k = ab;
      return true;
    }
  }
  if (op == Op::UAddSat) {
    u64 m = lowMask(imm);
    if ((isC(a) && ((u64)a->imm & m) == m) || (isC(b) && ((u64)b->imm & m) == m)) {
      s.known = true;
      s.k = canonTy((i64)m, a->ty, wordBits);
      return true;
    }
  }
  if (op == Op::Xor) {
    if (a->op == Op::Xor && a->args.n == 2) {
      if (a->args[0] == b)
        v = a->args[1];
      else if (a->args[1] == b)
        v = a->args[0];
    } else if (b->op == Op::Xor && b->args.n == 2) {
      if (b->args[0] == a)
        v = b->args[1];
      else if (b->args[1] == a)
        v = b->args[0];
    }
  }
  if (op == Op::Or && a == b)
    v = a;
  // (x & c1) | (x & c2) -> x when (c1 | c2) covers the word (Add/Xor when c1 & c2 == 0)
  if (!v && (op == Op::Or || op == Op::Add || op == Op::Xor) &&
      a->op == Op::And && b->op == Op::And && a->args.n == 2 && b->args.n == 2 &&
      a->args[0] == b->args[0] && isC(a->args[1]) && isC(b->args[1])) {
    u64 wm = lowMask(W), c1 = (u64)a->args[1]->imm & wm, c2 = (u64)b->args[1]->imm & wm;
    if ((c1 | c2) == wm && (op == Op::Or || !(c1 & c2)))
      v = a->args[0];
  }
  // ((x - 1) | (k - 1)) + 1 -> x when k is a power of two and x is a multiple of k
  if (op == Op::Add && !v) {
    Inst* o = isK(b, 1) ? a : isK(a, 1) ? b
                                        : nullptr;
    if (o && o->op == Op::Or && o->args.n == 2) {
      Inst* d = isC(o->args[1]) ? o->args[0] : isC(o->args[0]) ? o->args[1]
                                                               : nullptr;
      Inst* mc = d ? (d == o->args[0] ? o->args[1] : o->args[0]) : nullptr;
      u64 m = mc ? (u64)mc->imm : 0;
      if (d && m > 0 && (m & (m + 1)) == 0) {
        Inst* x = nullptr;
        if (d->op == Op::Sub && isK(d->args[1], 1))
          x = d->args[0];
        else if (d->op == Op::Add && isK(d->args[1], -1))
          x = d->args[0];
        else if (d->op == Op::Add && isK(d->args[0], -1))
          x = d->args[1];
        if (x && (knownZeroBits(x, W) & m) == m)
          v = x;
      }
    }
  }
  if (v) {
    s.value = v;
    return true;
  }
  // results that do not depend on the operands
  if ((op == Op::Mul || op == Op::And) && (isK(a, 0) || isK(b, 0))) {
    s.known = true;
    s.k = 0;
    return true;
  }
  if ((op == Op::Sub || op == Op::Xor) && a == b) {
    s.known = true;
    s.k = 0;
    return true;
  }
  if ((op == Op::Shl || op == Op::ShrL) && isC(b) && (u64)b->imm > 0 && (u64)b->imm < W) {
    u32 c = (u32)b->imm;
    u64 wmask = lowMask(W);
    u64 m = op == Op::Shl ? (1ull << (W - c)) - 1 : (~0ull << c) & wmask;
    if ((knownZeroBits(a, W) & m) == m) {
      s.known = true;
      s.k = 0;
      return true;
    }
  }
  if (isCmp(op) && a == b) {
    s.known = true;
    s.k = op == Op::Eq || op == Op::LeS || op == Op::LeU;
    return true;
  }
  return false;
}

i32 oppositeCounts(Inst* c, Inst* d, u32 w, bool& exact) {
  auto strip = [w](Inst* x, bool masks) {
    while (((x->op == Op::SExt || x->op == Op::ZExt) && x->imm >= 8) ||
           (masks && x->op == Op::And && isC(x->args[1]) && !(~x->args[1]->imm & (w - 1))))
      x = x->args[0];
    return x;
  };
  for (u32 masks = 0; masks < 2; masks++)
    for (i32 way = 1; way >= -1; way -= 2) {
      Inst *n = strip(way > 0 ? c : d, masks), *m = strip(way > 0 ? d : c, masks);
      bool sub = m->op == Op::Sub && isC(m->args[0]) && !(m->args[0]->imm & (w - 1));
      if ((!sub && m->op != Op::Neg) || strip(m->args[sub], masks) != n)
        continue;
      exact = sub && !masks && m->args[0]->imm == w;
      return way;
    }
  return 0;
}

bool associative(Op o) {
  return o == Op::Add || o == Op::Mul || o == Op::And || o == Op::Or || o == Op::Xor ||
         o == Op::SMin || o == Op::SMax || o == Op::UMin || o == Op::UMax;
}

bool distributes(Op in, Op out) {
  return (in == Op::And && (out == Op::Xor || out == Op::Or)) || (in == Op::Or && out == Op::And) || (in == Op::Mul && out == Op::Add);
}

// (x op c1) op c2 is x op (c1 op c2) for an associative and commutative op
bool reassociate(Op op, Inst* a, Inst* b, u32 wordBits, Inst*& x, i64& k) {
  if (!associative(op))
    return false;
  if (isC(a))
    std::swap(a, b);
  if (!isC(b) || isC(a) || a->op != op || a->ty != IT_W)
    return false;
  Inst *y = a->args[0], *c = a->args[1];
  if (isC(y))
    std::swap(y, c);
  if (!isC(c) || isC(y))
    return false;
  x = y;
  if (!foldBinary(op, IT_W, c->imm, b->imm, wordBits, k))
    return false;
  // Preserve (y + large64Base) + disp32 so 64-bit base pointers stay in one register and disp32 folds into addressing modes.
  if (wordBits == 64 && op == Op::Add && (i64)(i32)c->imm != c->imm && (i64)(i32)b->imm == b->imm &&
      b->imm != 0 && (i64)(i32)k != k)
    return false;
  return true;
}

bool commutative(Op o) {
  switch (o) {
  case Op::Add:
  case Op::Mul:
  case Op::And:
  case Op::Or:
  case Op::Xor:
  case Op::Eq:
  case Op::Ne:
  case Op::UAddSat:
  case Op::SMin:
  case Op::SMax:
  case Op::UMin:
  case Op::UMax:
  case Op::MulHU:
  case Op::MulHS:
  case Op::MulHRS:
  case Op::Clmul:
  case Op::ClmulH:
  case Op::FAdd:
  case Op::FMul:
  case Op::FEq:
  case Op::FNe:
    return true;
  default: return false;
  }
}

// constant operands compare by value, others by identity
static bool sameArg(Inst* a, Inst* b) {
  if (a == b)
    return true;
  return isC(a) && isC(b) && a->ty == b->ty && a->imm == b->imm;
}
bool valueEqual(Inst* x, Inst* y) {
  if (x->op != y->op || x->ty != y->ty || x->imm != y->imm || x->size != y->size || x->sign != y->sign ||
      (x->noOvf != y->noOvf && x->op >= Op::Shl && x->op <= Op::ShrA) ||
      valuePtr(x) != valuePtr(y) || valueEffAux(x) != valueEffAux(y) || x->args.n != y->args.n)
    return false;
  if (!x->args.n)
    return true;
  if (x->args.n == 1)
    return sameArg(x->args[0], y->args[0]);
  if (x->args.n > 2) {
    for (u32 k = 0; k < x->args.n; k++)
      if (!sameArg(x->args[k], y->args[k]))
        return false;
    return true;
  }
  if (sameArg(x->args[0], y->args[0]) && sameArg(x->args[1], y->args[1]))
    return true;
  return commutative(x->op) && sameArg(x->args[0], y->args[1]) && sameArg(x->args[1], y->args[0]);
}
