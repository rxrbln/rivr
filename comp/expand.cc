// rivr - generic expansion of operations a target lacks
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Runs on every function after optimization, so the front end and the
// optimizer use rotates, byte swaps, leading zero counts, wide accesses,
// multiplication and division freely. What the target's Feature bits do not
// cover becomes shifts and masks, byte accesses, shift-add sequences or calls to the
// runtime helpers of the builtin soft prelude (libgcc names).
#include "simplify.h"

// the bits of x as an unsigned value: its known zero high bits
static u32 unsignedBits(Inst* x, u32 W) {
  u32 b = x->zeroAbove ? x->zeroAbove : W;
  if (x->op == Op::ZExt && x->imm < b)
    b = (u32)x->imm;
  if ((x->op == Op::Load || x->op == Op::Arg) && !x->sign && x->size && x->size * 8u < b)
    b = x->size * 8u;
  if (x->op == Op::Const)
    b = 64 - (u32)__builtin_clzll(((u64)x->imm & lowMask(W)) | 1);
  return b;
}

// FT_MULSTEP: a product inline by multiply steps, by a constant or a
// multiplier of at most 16 bits, shorter than the helper's call
static bool fewSteps(Inst* x, Inst* y, u32 W) {
  return x->op == Op::Const || y->op == Op::Const || unsignedBits(x, W) <= 16 || unsignedBits(y, W) <= 16;
}

// floor((hi * 2^N + lo) / d) for d < 2^N, the quotient at most N + 1 bits
static Wide divWide(u64 hi, u64 lo, u64 d, u32 N) {
  u64 r = 0, q = 0;
  bool top = false;
  for (u32 j = 2 * N; j-- > 0;) {
    bool carry = r >> (N - 1) & 1;
    r = ((r << 1) | (j >= N ? hi >> (j - N) & 1 : lo >> j & 1)) & lowMask(N);
    top = top || (q >> (N - 1) & 1);
    q = q << 1 & lowMask(N);
    if (carry || r >= d) {
      r = (r - d) & lowMask(N);
      q |= 1;
    }
  }
  return {top, q};
}
RIVR_NOINLINE u32 ceilLog2(u64 d) {
  u32 l = 0;
  while (l < 64 && (1ull << l) < d)
    l++;
  return l;
}
static Wide half(Wide v, u32 N) { return Wide{false, v.lo >> 1 | (u64)v.top << (N - 1)}; }
RIVR_NOINLINE Wide chooseMultiplier(u64 d, u32 N, u32 prec, u32& sh, Wide* low) {
  u32 l = ceilLog2(d), x = N + l - prec;
  sh = l;
  Wide lo = divWide(1ull << l, 0, d, N);
  Wide hi = divWide((1ull << l) + (x >= N ? 1ull << (x - N) : 0), x >= N ? 0 : 1ull << x, d, N);
  while (sh > 0 && half(lo, N).lo < half(hi, N).lo) {
    lo = half(lo, N);
    hi = half(hi, N);
    sh--;
  }
  if (low)
    *low = lo;
  return hi;
}

namespace {

using DivHelpers = const char* const[4];  // div, udiv, mod, umod

struct Expander : Rewriter {
  Vec<Inst*> orig;  // original instructions of the current block before splits
  u32 curIdx = 0;
  u32 W;

  Expander(IRModule& m, IRFunc* fn) : Rewriter(m, fn), W(m.wordBits) {}

  bool has(u64 ft) const { return (M.features & ft) != 0; }
  // the target's own helper of the word or the double word product: its
  // word products are the target's sequences
  bool ownProduct() const {
    std::string_view n = S(f->name);
    return M.ownHelpers && (n == (W == 64 ? "__muldi3" : W == 32 ? "__mulsi3"
                                                                 : "__mulhi3") ||
                            (W < 64 && n == "__muldi3"));
  }

  Inst* raw(Op op, Inst* a, Inst* b) { return mk(op, IT_W, a, b); }
  Inst* k(i64 v) { return konst(IT_W, v); }
  // word operation, folded when its operands allow
  [[gnu::noinline]] Inst* w(Op op, Inst* a, Inst* b = nullptr) {
    if (b) {
      Simplified s;
      if (simplifyBinary(op, a, b, W, s))
        return s.value ? s.value : k(s.k);
    } else if (a->op == Op::Const) {
      i64 r;
      if (foldUnary(op, IT_W, IT_W, a->imm, 0, false, W, r))
        return k(r);
    }
    return raw(op, a, b);
  }
  [[gnu::noinline]] Inst* at(Inst* addr, u32 off) { return off ? w(Op::Add, addr, k(off)) : addr; }

  // x << s | x >> (-s mod w) on the low w bits, counts stay below w. A
  // value rotated twice or more in the block on a word of twice its width
  // or more: the doubled value d = x << w | x once, each rotation the low
  // w bits of d >> s (a rotation is a funnel shift of x with itself;
  // Hacker's Delight, 2nd ed., "Rotate Shifts")
  struct Doubled {
    Inst *x, *d;
    u32 wb;
  };
  Vec<Doubled> doubled;  // of the block
  RIVR_NOINLINE Inst* rotate(Inst* i) {
    u32 wb = (u32)i->imm, n = 0;
    Inst* x0 = i->args[0];
    Inst* s = w(Op::And, i->args[1], k(wb - 1));
    Inst* _h0 = k(wb - 1);
    Inst* r = w(Op::And, w(Op::Neg, s), _h0);
    if (i->op == Op::RotR)
      std::swap(s, r);
    for (Inst* u : x0->users)
      n += !u->dead && u->bb == cur && (u->op == Op::RotL || u->op == Op::RotR) && u->args[0] == x0 && u->imm == wb;
    Inst* d = nullptr;
    for (Doubled& e : doubled)
      d = e.x == x0 && e.wb == wb ? e.d : d;
    if (d || (2 * wb <= W && n >= 2)) {
      if (!d) {
        Inst* hi = w(Op::Shl, x0, k(wb));
        Inst* lo = (x0->zeroAbove && x0->zeroAbove <= wb) ? x0
                   : 2 * wb == W                          ? w(Op::ShrL, hi, k(wb))
                                                          : w(Op::And, x0, k((i64)lowMask(wb)));
        d = w(Op::Or, hi, lo);
        doubled.push(Doubled{x0, d, wb});
      }
      Inst* _h1 = k((i64)lowMask(wb));
      return w(Op::And, w(Op::ShrL, d, r), _h1);
    }
    Inst* x = wb < W ? w(Op::And, x0, k((i64)lowMask(wb))) : x0;
    Inst* _h2 = w(Op::ShrL, x, r);
    Inst* v = w(Op::Or, w(Op::Shl, x, s), _h2);
    return wb < W ? w(Op::And, v, k((i64)lowMask(wb))) : v;
  }

  // lanes of imm bits by a constant
  RIVR_NOINLINE Inst* rotateLanes(Inst* i) {
    u32 bits = (u32)i->imm, l = (u32)(i->op == Op::RotL ? i->args[1]->imm : -i->args[1]->imm) & (bits - 1);
    if (!l)
      return i->args[0];
    Inst *up = k(l), *down = k(bits - l);
    Inst* hi = mk(Op::Shl, i->ty, i->args[0], up);
    return mk(Op::Or, i->ty, hi, mk(Op::ShrL, i->ty, i->args[0], down));
  }

  Inst* splat(u8 ty, i64 v) { return mk(Op::VSplat, ty, k(v)); }
  // the larger of x and -x (unsigned: the smaller), or (x ^ s) - s with the lanes' signs s
  RIVR_NOINLINE Inst* absLanes(Inst* x, u8 ty) {
    u32 c = M.vec.caps[ty - IT_V8];
    if (c & (VC_SMIN | VC_UMIN)) {
      Inst* n = mk(Op::Neg, ty, x);
      return mk(c & VC_SMIN ? Op::SMax : Op::UMin, ty, x, n);
    }
    Inst* s = c & VC_SHRA ? mk(Op::ShrA, ty, x, k(laneBytes(ty) * 8 - 1)) : mk(Op::LtS, ty, x, splat(ty, 0));
    return mk(Op::Sub, ty, mk(Op::Xor, ty, x, s), s);
  }
  // minima and maxima by a compare, unsigned ones without theirs with the
  // sign bits flipped: e ^ ((v ^ e) & mask)
  RIVR_NOINLINE Inst* extremeLanes(Inst* i) {
    u8 ty = i->ty;
    Inst *v = i->args[0], *e = i->args[1], *p = v, *q = e;
    bool uns = i->op == Op::UMin || i->op == Op::UMax, ltu = uns && (M.vec.caps[ty - IT_V8] & VC_LTU);
    if (uns && !ltu) {
      Inst* h = splat(ty, (i64)(1ull << (laneBytes(ty) * 8 - 1)));
      p = mk(Op::Xor, ty, v, h);
      q = mk(Op::Xor, ty, e, h);
    }
    Inst *m = mk(ltu ? Op::LtU : Op::LtS, ty, p, q), *d = mk(Op::Xor, ty, v, e);
    d = mk(Op::And, ty, d, m);
    return mk(Op::Xor, ty, i->op == Op::SMin || i->op == Op::UMin ? e : v, d);
  }

  RIVR_NOINLINE Inst* bswap(Inst* x, u32 bytes) {
    Inst* v = nullptr;
    for (u32 j = 0; j < bytes; j++) {
      Inst* b = w(Op::ShrL, x, k(8 * j));
      if (!(j + 1 == bytes && 8 * bytes == W))
        b = w(Op::And, b, k(0xff));
      b = w(Op::Shl, b, k(8 * (bytes - 1 - j)));
      v = v ? w(Op::Or, v, b) : b;
    }
    return v;
  }

  // a wide access as bytes, in target order or reversed
  bool firstHigh(bool reversed) const { return M.bigEndian != reversed; }
  // sign: the top byte extends its sign
  RIVR_NOINLINE Inst* loadBytes(Inst* addr, u32 bytes, bool reversed, bool sign = false, bool vol = false) {
    Inst* v = nullptr;
    for (u32 j = 0; j < bytes; j++) {
      Inst* b = raw(Op::Load, at(addr, j), nullptr);
      b->size = 1;
      b->vol = vol;
      u32 sh = 8 * (firstHigh(reversed) ? bytes - 1 - j : j);
      b->sign = sign && sh == 8 * (bytes - 1);
      b = w(Op::Shl, b, k(sh));
      v = v ? w(Op::Or, v, b) : b;
    }
    return v;
  }
  RIVR_NOINLINE void storeBytes(Inst* addr, Inst* val, u32 bytes, bool reversed, bool vol = false) {
    for (u32 j = 0; j < bytes; j++) {
      u32 sh = 8 * (firstHigh(reversed) ? bytes - 1 - j : j);
      Inst* _h0 = w(Op::ShrL, val, k(sh));
      Inst* s = raw(Op::Store, at(addr, j), _h0);
      s->ty = IT_VOID;
      s->size = 1;
      s->vol = vol;
    }
  }

  static bool misaligned(Inst* m) { return (m->op == Op::Load || m->op == Op::Store) && m->aux == 1; }
  // the known low bits of x: x mod 2^n == v, n returned
  RIVR_NOINLINE u32 knownLow(Inst* x, u64& v, u32 depth = 6) {
    auto tz = [](u64 a) { return a ? (u32)__builtin_ctzll(a) : 64u; };
    v = 0;
    if (x->op == Op::Const)
      v = (u64)x->imm;
    if (x->op == Op::Const || x->op == Op::Slot || x->op == Op::Global)
      return x->op == Op::Const ? 64 : tz(x->op == Op::Slot ? f->slots[(u32)x->imm].align : M.globals[(u32)x->imm].align) & 63;
    Inst* c = x->args.n == 2 && x->args[1]->op == Op::Const ? x->args[1] : nullptr;
    bool add = x->op == Op::Add || x->op == Op::Sub;
    if (!depth || !(add || (c && (x->op == Op::Mul || x->op == Op::And || (x->op == Op::Shl && (u64)c->imm < W)))))
      return 0;
    u64 a, b;
    u32 n = knownLow(x->args[0], a, depth - 1), m;
    if (add) {
      m = knownLow(x->args[1], b, depth - 1);
      v = x->op == Op::Add ? a + b : a - b;
      return n < m ? n : m;
    }
    u64 k = x->op == Op::Shl ? 1ull << c->imm : (u64)c->imm;
    if (x->op == Op::And) {
      v = a & k;
      return n > tz(k) ? n : tz(k);
    }
    v = a * k;
    return n + tz(k) < 64 ? n + tz(k) : 64;
  }
  // an integer access whose known address bits are not a multiple of its size
  bool provablyMisaligned(Inst* m) {
    u64 v;
    u32 n = knownLow(m->args[0], v);
    bool w = (m->op == Op::Load ? m->ty : m->args[1]->ty) == IT_W;
    return w && !m->vol && m->size > 1 && (v & (M.accessAlign(m->size) - 1u) & lowMask(n));
  }
  // of a size no access has (the three bytes of a struct's image; but an f128 in 12)
  static bool oddSize(Inst* m) { return (m->size & (m->size - 1)) && (m->op == Op::Load ? m->ty : m->args[1]->ty) != IT_F128; }
  // a misaligned load that its byte swap reads in reversed order
  bool swappedLoad(Inst* ld, Inst* next) {
    if (ld->vol)
      return false;
    Inst* u = irSoleUser(ld);
    return u && u == next && u->op == Op::Bswap && u->imm == ld->size * 8u;
  }
  RIVR_NOINLINE bool canSinkLoad(Inst* ld, Inst* use) {
    if (ld->bb != use->bb || ld->vol)
      return false;
    bool after = false;
    for (Inst* x : ld->bb->insts) {
      if (x == ld) {
        after = true;
        continue;
      }
      if (x == use)
        return after;
      if (!after || x->dead || x->op == Op::DbgValue)
        continue;
      if (x->op == Op::Store) {
        if (mayAlias(M, x->args[0], x->size, ld->args[0], ld->size, [](Inst*) { return false; }))
          return false;
      } else if (x->op == Op::VStore || isMemBarrier(x->op) || x->op == Op::Bsp || x->vol) {
        return false;
      }
    }
    return false;
  }
  // a byte swap whose stores all write its operand's bytes reversed
  RIVR_NOINLINE bool swappedStores(Inst* s) {
    bool any = false;
    for (Inst* u : s->users) {
      if (u->op == Op::DbgValue)
        continue;
      if (!(u->op == Op::Store && misaligned(u) && u->args[1] == s && u->args[0] != s && u->size * 8u == s->imm))
        return false;
      any = true;
    }
    return any;
  }

  // the steps from an odd n > 1 to a smaller odd m, f(m, sh, s, factor):
  // n = (m << sh) + s or n = m (2^sh + s), s = 1 or -1
  template <class F>
  void mulSteps(u64 n, F f) {
    for (i32 s = -1; s <= 1; s += 2) {
      u64 m = n - (u64)(i64)s;
      if (m) {
        u32 sh = (u32)__builtin_ctzll(m);
        f(m >> sh, sh, s, false);
      }
      for (u32 sh = 1; sh < W; sh++) {
        u64 d = ((u64)1 << sh) + (u64)(i64)s;
        if (d > 1 && d < n && n % d == 0)
          f(n / d, sh, s, true);
      }
    }
  }
  // a step's instructions: one for an add or subtract with a shift that shAdd or shSub has
  u32 stepOps(u32 sh, i32 s) { return ((s > 0 ? M.shAdd : M.shSub) >> sh & 1) ? 1 : 2; }
  // the fewest instructions computing x n for an odd n by shifts, adds and
  // subtracts, branch and bound, above bound if none fits (Bernstein,
  // "Multiplication by Integer Constants", Software: Practice and Experience 16(7), 1986)
  struct MulCost {
    u64 n = 0;
    u32 cost = 0, bound = 0;  // what mulCost(n, bound) found
  };
  static constexpr u32 MUL_COSTS = 1024;
  Vec<MulCost> mulCosts;  // direct mapped
  RIVR_NOINLINE u32 mulCost(u64 n, u32 bound) {
    if (n == 1)
      return 0;
    mulCosts.resize(MUL_COSTS);
    u32 slot = (u32)(n * 0x9e3779b97f4a7c15ull >> 32) % MUL_COSTS;
    MulCost m = mulCosts[slot];
    if (m.n == n && (m.cost <= m.bound || bound <= m.bound))
      return m.cost <= bound ? m.cost : bound + 1;
    u32 best = bound + 1;
    mulSteps(n, [&](u64 m, u32 sh, i32 s, bool) {
      u32 c = stepOps(sh, s);
      if (c < best)
        c += mulCost(m, best - 1 - c);
      if (c < best)
        best = c;
    });
    mulCosts[slot] = MulCost{n, best, bound};
    return best;
  }
  RIVR_NOINLINE Inst* mulChain(Inst* x, u64 n, u32 cost) {
    if (n == 1)
      return x;
    Inst* r = nullptr;
    mulSteps(n, [&](u64 m, u32 sh, i32 s, bool factor) {
      u32 c = stepOps(sh, s);
      if (r || c > cost || c + mulCost(m, cost - c) != cost)
        return;
      Inst* y = mulChain(x, m, cost - c);
      r = w(s > 0 ? Op::Add : Op::Sub, w(Op::Shl, y, k(sh)), factor ? y : x);
    });
    return r;
  }
  // a product with a constant by at most budget instructions: the odd
  // part's chain and a shift, or the negated constant's and a negation
  RIVR_NOINLINE Inst* mulConst(Inst* x, u64 c, u32 budget) {
    u64 neg = (0 - c) & lowMask(W);
    u32 t = (u32)__builtin_ctzll(c), tn = (u32)__builtin_ctzll(neg);
    u32 cp = mulCost(c >> t, budget) + (t > 0), cn = mulCost(neg >> tn, budget) + (tn > 0) + 1;
    if (cp > budget && cn > budget)
      return nullptr;
    bool p = cp <= cn;
    u32 sh = p ? t : tn;
    Inst* r = mulChain(x, (p ? c : neg) >> sh, (p ? cp : cn - 1) - (sh > 0));
    r = sh ? w(Op::Shl, r, k(sh)) : r;
    return p ? r : w(Op::Neg, r);
  }
  // a product with a constant as shifts and adds where they are cheaper, or
  // null: what mulDigits signed digits take (d shifts, d - 1 adds; of a
  // constant that fits mulImm bits mulImmDigits), at least two instructions
  RIVR_NOINLINE Inst* mulK(Inst* x, u64 c) {
    if (!c)
      return k(0);
    i64 sc = (i64)(c << (64 - W)) >> (64 - W);
    bool imm = M.mulImm && sc >= -(1ll << (M.mulImm - 1)) && sc < 1ll << (M.mulImm - 1);
    u32 d = !has(FT_MUL) ? 4 : imm ? M.mulImmDigits
                                   : M.mulDigits;
    if (has(FT_MUL) && !d && !M.shAdd)
      return nullptr;
    return mulConst(x, c, d > 1 ? 2 * d - 1 : 2);
  }

  // a constant divisor's quotient or remainder by shifts or a
  // multiplication, null for other divisors
  RIVR_NOINLINE Inst* divConst(Inst* i) {
    if (i->imm)
      return nullptr;
    Inst *a = i->args[0], *b = i->args[1];
    bool sign = i->op == Op::DivS || i->op == Op::RemS, rem = i->op == Op::RemS || i->op == Op::RemU;
    u64 c = b->op == Op::Const ? (u64)b->imm & lowMask(W) : 0;
    if (!c)
      return nullptr;
    bool negd = sign && c >> (W - 1) & 1;
    u64 ad = negd ? (0 - c) & lowMask(W) : c;
    // a nonnegative dividend (known zero high bits) divides unsigned
    if (sign && !negd && a->zeroAbove)
      sign = false;
    if (ad == 1)
      return rem ? k(0) : negd ? w(Op::Neg, a)
                               : a;
    // an exact quotient (ptr: a pointer difference): the divisor's power of
    // two shifted out, then a product with the inverse of its odd part modulo
    // 2^W (Hacker's Delight, 2nd ed., 10-15)
    u32 tz = (u32)__builtin_ctzll(ad);
    u64 odd = ad >> tz;
    if (i->ptr && !rem && (odd == 1 || has(FT_MUL))) {
      Inst* q = tz ? w(sign ? Op::ShrA : Op::ShrL, a, k(tz)) : a;
      if (odd > 1) {
        u64 inv = odd;  // correct in 3 bits, each step doubles them
        for (u32 b = 3; b < W; b *= 2)
          inv *= 2 - odd * inv;
        q = w(Op::Mul, q, k((i64)(inv & lowMask(W))));
      }
      return negd ? w(Op::Neg, q) : q;
    }
    if (!(ad & (ad - 1))) {
      u32 sh = (u32)__builtin_ctzll(ad);
      if (!sign)
        return rem ? w(Op::And, a, k((i64)(c - 1))) : w(Op::ShrL, a, k(sh));
      // round toward zero: add |d| - 1 to negative dividends first
      Inst* _h0 = k(W - sh);
      Inst* bias = w(Op::ShrL, sh == 1 ? a : w(Op::ShrA, a, k(W - 1)), _h0);
      Inst* t = w(Op::Add, a, bias);
      if (rem)
        return w(Op::Sub, a, w(Op::And, t, k((i64)(0 - ad))));
      Inst* q = w(Op::ShrA, t, k(sh));
      return negd ? w(Op::Neg, q) : q;
    }
    // other constants by a multiplication (Granlund and Montgomery,
    // "Division by Invariant Integers using Multiplication", PLDI 1994);
    // -Oz keeps hardware divide/remainder to avoid the multi-op magic sequence
    if (M.size >= 2 && has(FT_DIV) && (!rem || has(FT_REM)))
      return nullptr;
    if (!has(FT_MUL) && !has(FT_MULSTEP))
      return nullptr;
    Inst* q = sign ? divSigned(a, ad) : divUnsigned(a, c);
    if (!rem)
      return negd ? w(Op::Neg, q) : q;
    remQuot = has(FT_REM) ? nullptr : q;
    Inst* p = mulK(q, ad);
    return w(Op::Sub, a, p ? p : w(Op::Mul, q, k((i64)ad)));
  }
  // with a divide instruction: the sequence where its latency on the
  // critical path, by the CPU model, is below the divide's (or no model);
  // a remainder weighs its quotient alone where a divide needs the same
  // product and difference after it (no FT_REM)
  Inst* remQuot = nullptr;
  RIVR_NOINLINE Inst* divFast(Inst* i) {
    u32 mark = out.n;
    remQuot = nullptr;
    Inst* r = divConst(i);
    if (!r || !M.latDiv)
      return r;
    Vec<u32> depth;
    depth.resize(out.n - mark);
    u32 d = 0;
    for (u32 j = mark; j < out.n; j++) {
      Op o = out[j]->op;
      u32 in = 0, lat = o == Op::Const                                     ? 0
                        : o == Op::Mul || o == Op::MulHU || o == Op::MulHS ? M.latMul
                        : o == Op::Shl || o == Op::ShrL || o == Op::ShrA   ? M.latShift
                                                                           : M.latAlu;
      for (Inst* y : out[j]->args)
        for (u32 t = mark; t < j; t++)
          if (out[t] == y && depth[t - mark] > in)
            in = depth[t - mark];
      depth[j - mark] = in + lat;
      if (remQuot ? out[j] == remQuot : in + lat > d)
        d = in + lat;
    }
    if (d < M.latDiv)
      return r;
    for (u32 j = out.n; j-- > mark;)
      for (Inst* y : out[j]->args)
        removeUser(y, out[j]);
    out.resize(mark);
    return nullptr;
  }

  RIVR_NOINLINE Inst* divide(Inst* i) {
    Inst *a = i->args[0], *b = i->args[1];
    bool sign = i->op == Op::DivS || i->op == Op::RemS, rem = i->op == Op::RemS || i->op == Op::RemU;
    if (i->imm == 32 && W > 32) {
      a = raw(sign ? Op::SExt : Op::ZExt, a, nullptr);
      a->imm = 32;
      b = raw(sign ? Op::SExt : Op::ZExt, b, nullptr);
      b->imm = 32;
    }
    if (Inst* r = divConst(i))
      return r;
    static const DivHelpers names[] = {
        {"__divhi3", "__udivhi3", "__modhi3", "__umodhi3"},
        {"__divsi3", "__udivsi3", "__modsi3", "__umodsi3"},
        {"__divdi3", "__udivdi3", "__moddi3", "__umoddi3"},
    };
    const char* h = names[W == 64 ? 2 : W == 32][(rem ? 2 : 0) + !sign];
    // the target's own helper is its sequence for the operation
    if (M.ownHelpers && S(f->name) == std::string_view(h))
      return nullptr;
    // the generic ones (64-bit words with multiplication) divide unsigned
    // words by the reciprocal, when called
    if (!M.ownHelpers && W == 64 && has(FT_MUL) && divHelper(f, names[2])) {
      if (sign)
        fatal("internal: signed division in '%s'", S(f->name));
      return divCalled(names[2]) ? divRecip(a, b, rem) : nullptr;
    }
    return call(h, IT_W, a, b);
  }
  static bool divHelper(IRFunc* g, const DivHelpers& names) {
    for (const char* n : names)
      if (S(g->name) == std::string_view(n))
        return true;
    return false;
  }
  // whether a reachable function other than the helpers divides by a
  // variable or calls one
  RIVR_NOINLINE bool divCalled(const DivHelpers& names) {
    auto helper = [&](IRFunc* g) { return divHelper(g, names); };
    for (IRFunc* g : M.funcs) {
      if (helper(g) || (g->index < M.reach.n && !M.reach[g->index]))
        continue;
      for (Block* b : g->blocks)
        for (Inst* i : b->insts) {
          if (i->dead)
            continue;
          if (i->op == Op::Call && helper(M.funcs[i->imm]))
            return true;
          bool div = i->op == Op::DivS || i->op == Op::DivU || i->op == Op::RemS || i->op == Op::RemU;
          if (div && i->ty == IT_W && !(i->args[1]->op == Op::Const && (u64)i->args[1]->imm & lowMask(W)))
            return true;
        }
    }
    return false;
  }
  // the leading zeros s of a word x (W - 1 for 0) by a binary search, and x << s
  RIVR_NOINLINE Inst* clzSearch(Inst* x, Inst*& norm) {
    Inst* s = k(0);
    for (i32 l = (i32)log2u(W) - 1; l >= 0; l--) {
      Inst* _h0 = k(l);
      Inst* _h1 = k(0);
      Inst* sh = w(Op::Shl, w(Op::Eq, w(Op::ShrL, x, k(W - (1u << l))), _h1), _h0);
      x = w(Op::Shl, x, sh);
      s = w(Op::Add, s, sh);
    }
    norm = x;
    return s;
  }
  // the low n bits at the top and ones below them, so that 0 counts n
  RIVR_NOINLINE Inst* clz(Inst* x, u32 n) {
    Inst* norm;
    if (n < W) {
      Inst* _h0 = k((i64)lowMask(W - n));
      return clzSearch(w(Op::Or, w(Op::Shl, x, k(W - n)), _h0), norm);
    }
    Inst* s = clzSearch(x, norm);
    Inst* _h1 = k(1);
    return w(Op::Add, s, w(Op::Xor, w(Op::ShrL, norm, k(W - 1)), _h1));
  }
  // the width of the target's count for n bits: 32 by FT_COUNT32, else the word
  u32 countWidth(u32 n) const { return n <= 32 && has(FT_COUNT32) ? 32 : W; }
  Inst* count(Op op, Inst* x, u32 n, bool nonzero) {
    Inst* c = raw(op, x, nullptr);
    c->imm = n;
    c->sign = nonzero;
    return c;
  }
  // a count of the low n bits by the target's count of countWidth(n) bits:
  // the field zero extended (Clz less the bits above it), for Ctz a set bit
  // above it, so zero counts n; FT_CLZNZ: the field shifted to the top with
  // a set bit below it, never zero (Hacker's Delight, 2nd ed., 5-3)
  RIVR_NOINLINE Inst* wideCount(Op op, Inst* x, u32 n, bool nonzero) {
    u32 cn = countWidth(n);
    if (op == Op::Ctz)
      return count(Op::Ctz, nonzero ? x : w(Op::Or, x, k((i64)1 << n)), cn, true);
    if (op == Op::Clz && has(FT_CLZNZ)) {
      x = w(Op::Shl, x, k(cn - n));
      return count(Op::Clz, nonzero ? x : w(Op::Or, x, k((i64)1 << (cn - n - 1))), cn, true);
    }
    if (unsignedBits(x) > n) {
      x = raw(Op::ZExt, x, nullptr);
      x->imm = n;
      x->zeroAbove = (u8)n;
    }
    Inst* c = count(op, x, cn, nonzero);
    return op == Op::Clz ? w(Op::Sub, c, k(cn - n)) : c;
  }
  // trailing zeros via clz(x & -x): x == 0 ? n : (c - 1) - clz(x & -x, c), c the
  // width of that count
  RIVR_NOINLINE Inst* ctz(Inst* x, u32 n, bool nonzero) {
    if (n < W)
      x = w(Op::And, x, k((i64)lowMask(n)));
    Inst* lsb = w(Op::And, x, w(Op::Neg, x));
    u32 cn = n;
    Inst* c;
    if (!has(FT_CLZ))
      c = clz(lsb, n);
    else if (has(FT_CLZNZ) && n < countWidth(n))
      c = wideCount(Op::Clz, lsb, n, nonzero);
    else  // lsb has no bits above n
      c = count(Op::Clz, lsb, cn = countWidth(n), nonzero);
    Inst* nz = w(Op::Sub, k(cn - 1), c);
    if (nonzero)
      return nz;
    Inst* isz = w(Op::Eq, x, k(0));
    if (has(FT_SELECT)) {
      Inst* sel = raw(Op::Select, isz, k(n));
      addArg(sel, nz);
      return sel;
    }
    Inst* _h0 = w(Op::Neg, isz);
    return w(Op::Add, nz, w(Op::And, k(n + 1), _h0));
  }
  // the low bit of popcnt: the halves' parity, 4 bits by a table
  RIVR_NOINLINE Inst* parity(Inst* x, u32 n) {
    for (; n > 4; n /= 2)
      x = w(Op::Xor, x, w(Op::ShrL, x, k(n / 2)));
    Inst* _h0 = w(Op::And, x, k(15));
    return w(Op::ShrL, k(0x6996), _h0);
  }
  // branchless SWAR parallel bit-count (Hacker's Delight, 2nd ed., Fig. 5-2)
  RIVR_NOINLINE Inst* popcnt(Inst* x, u32 n) {
    if (n < W)
      x = w(Op::And, x, k((i64)lowMask(n)));
    u64 m1 = 0x5555555555555555ull & lowMask(n);
    u64 m2 = 0x3333333333333333ull & lowMask(n);
    u64 m4 = 0x0f0f0f0f0f0f0f0full & lowMask(n);
    Inst* _h0 = k((i64)m1);
    x = w(Op::Sub, x, w(Op::And, w(Op::ShrL, x, k(1)), _h0));
    Inst* _h1 = k((i64)m2);
    Inst* _h2 = w(Op::And, w(Op::ShrL, x, k(2)), _h1);
    x = w(Op::Add, w(Op::And, x, k((i64)m2)), _h2);
    Inst* _h3 = k((i64)m4);
    x = w(Op::And, w(Op::Add, x, w(Op::ShrL, x, k(4))), _h3);
    if (n >= 16)
      x = w(Op::Add, x, w(Op::ShrL, x, k(8)));
    if (n >= 32)
      x = w(Op::Add, x, w(Op::ShrL, x, k(16)));
    if (n == 64)
      x = w(Op::Add, x, w(Op::ShrL, x, k(32)));
    return n == 8 ? x : w(Op::And, x, k(0x7f));
  }
  // byte swap plus three SWAR intra-byte bit swaps
  RIVR_NOINLINE Inst* bitrev(Inst* x, u32 n) {
    if (n > 8) {
      if (has(FT_BSWAP)) {
        Inst* s = raw(Op::Bswap, x, nullptr);
        s->imm = n;
        x = s;
      } else {
        x = bswap(x, n / 8);
      }
    } else if (n < W) {
      x = w(Op::And, x, k(0xff));
    }
    u64 m1 = 0x5555555555555555ull & lowMask(n);
    u64 m2 = 0x3333333333333333ull & lowMask(n);
    u64 m4 = 0x0f0f0f0f0f0f0f0full & lowMask(n);
    Inst* _h0 = k((i64)m1);
    Inst* _h1 = w(Op::And, w(Op::ShrL, x, k(1)), _h0);
    Inst* _h2 = k(1);
    x = w(Op::Or, w(Op::Shl, w(Op::And, x, k((i64)m1)), _h2), _h1);
    Inst* _h3 = k((i64)m2);
    Inst* _h4 = w(Op::And, w(Op::ShrL, x, k(2)), _h3);
    Inst* _h5 = k(2);
    x = w(Op::Or, w(Op::Shl, w(Op::And, x, k((i64)m2)), _h5), _h4);
    Inst* _h6 = k((i64)m4);
    Inst* _h7 = w(Op::And, w(Op::ShrL, x, k(4)), _h6);
    Inst* _h8 = k(4);
    return w(Op::Or, w(Op::Shl, w(Op::And, x, k((i64)m4)), _h8), _h7);
  }
  RIVR_NOINLINE Inst* crc32(Inst* crc, Inst* val, u32 bytes, bool castagnoli) {
    Inst* tbl = raw(Op::Global, nullptr, nullptr);
    tbl->imm = crc32Table(M, castagnoli);
    if (W > 32)
      crc = w(Op::And, crc, k(0xffffffffll));
    for (u32 j = 0; j < bytes; j++) {
      Inst* byte = j ? w(Op::ShrL, val, k(8 * j)) : val;
      Inst* _h0 = k(0xff);
      Inst* idx = w(Op::And, w(Op::Xor, crc, byte), _h0);
      Inst* addr = w(Op::Add, tbl, w(Op::Shl, idx, k(2)));
      Inst* entry = raw(Op::Load, addr, nullptr);
      entry->size = 4;
      entry->sign = false;
      crc = w(Op::Xor, w(Op::ShrL, crc, k(8)), entry);
    }
    return crc;
  }
  // high word of unsigned word product without hardware multiply
  RIVR_NOINLINE Inst* mulHU(Inst* a, Inst* b) {
    u32 h = W / 2;
    Inst* hm = k((i64)lowMask(h));
    const char* fn = W == 64 ? "__muldi3" : W == 32 ? "__mulsi3"
                                                    : "__mulhi3";
    Inst *a0 = w(Op::And, a, hm), *a1 = w(Op::ShrL, a, k(h));
    Inst *b0 = w(Op::And, b, hm), *b1 = w(Op::ShrL, b, k(h));
    Inst *p00 = call(fn, IT_W, a0, b0), *p01 = call(fn, IT_W, a0, b1);
    Inst *p10 = call(fn, IT_W, a1, b0), *p11 = call(fn, IT_W, a1, b1);
    Inst* _h0 = w(Op::And, p10, hm);
    Inst* _h1 = w(Op::And, p01, hm);
    Inst* mid = w(Op::Add, w(Op::Add, w(Op::ShrL, p00, k(h)), _h1), _h0);
    Inst* _h2 = w(Op::ShrL, mid, k(h));
    Inst* _h3 = w(Op::ShrL, p10, k(h));
    return w(Op::Add, w(Op::Add, p11, w(Op::Add, w(Op::ShrL, p01, k(h)), _h3)),
             _h2);
  }
  // carry-less multiplication over GF(2) by an inline loop over the multiplier's bits
  RIVR_NOINLINE Inst* clmul(Inst* a, Inst* b, u32 n, bool hi) {
    if (n < W) {
      a = w(Op::And, a, k((i64)lowMask(n)));
      b = w(Op::And, b, k((i64)lowMask(n)));
    }
    Inst* inits[3] = {hi ? w(Op::ShrL, b, k(1)) : b, k(0), hi ? k(1) : a};
    Inst* phis[3] = {};
    buildLoop(inits, phis, [&](Block* body, Inst*(&p)[3], Inst*(&nx)[3]) {
      Inst* k1 = f->emitConstEnd(body, 1, IT_W, loc);
      Inst* msk = addBlkInst(body, Op::Neg, IT_W, addBlkInst(body, Op::And, IT_W, p[0], k1));
      Inst* term;
      if (hi) {
        Inst* kn = f->emitConstEnd(body, canonW((i64)n, W), IT_W, loc);
        term = addBlkInst(body, Op::ShrL, IT_W, a, addBlkInst(body, Op::Sub, IT_W, kn, p[2]));
        nx[2] = addBlkInst(body, Op::Add, IT_W, p[2], k1);
      } else {
        term = p[2];
        nx[2] = addBlkInst(body, Op::Shl, IT_W, p[2], k1);
      }
      nx[1] = addBlkInst(body, Op::Xor, IT_W, p[1], addBlkInst(body, Op::And, IT_W, term, msk));
      nx[0] = addBlkInst(body, Op::ShrL, IT_W, p[0], k1);
    });
    return !hi && n < W ? w(Op::And, phis[1], k((i64)lowMask(n))) : phis[1];
  }

  RIVR_NOINLINE bool wordAligned(Inst* a) const {
    u32 wb = M.accessAlign(W / 8);
    if (a->op == Op::Slot)
      return f->slots[(u32)a->imm].align >= wb;
    return a->op == Op::Add && a->args[0]->op == Op::Slot && f->slots[(u32)a->args[0]->imm].align >= wb &&
           a->args[1]->op == Op::Const && ((u64)a->args[1]->imm % wb) == 0;
  }

  // the current block ends with the expansion so far (its terminator t,
  // targets the caller's); the rest and the successors move to the result
  RIVR_NOINLINE Block* splitHere(Inst* t) {
    Block *pre = cur, *exit = f->newBlock(pre);
    for (Block* s : pre->succs) {
      exit->succs.push(s);
      for (u32 p = 0; p < s->preds.n; p++)
        if (s->preds[p] == pre)
          s->preds[p] = exit;
    }
    pre->succs.clear();
    t->ty = IT_VOID;
    pre->insts.clear();
    for (Inst* x : out) {
      x->bb = pre;
      pre->insts.push(x);
    }
    out.clear();
    doubled.clear();
    return exit;
  }

  RIVR_NOINLINE Block* splitForLoop(Block*& hdr, Block*& body) {
    Block* pre = cur;
    hdr = f->newBlock(pre);
    body = f->newBlock(pre);
    Inst* pbr = raw(Op::Br, nullptr, nullptr);
    pbr->tgt[0] = hdr;
    Block* exit = splitHere(pbr);
    pre->succs.push(hdr);
    hdr->preds.push(pre);
    hdr->preds.push(body);
    hdr->succs.push(body);
    hdr->succs.push(exit);
    body->preds.push(hdr);
    body->succs.push(hdr);
    exit->preds.push(hdr);
    return exit;
  }

  Inst* addBlkInst(Block* blk, Op op, u8 ty = IT_W, Inst* x = nullptr, Inst* y = nullptr) {
    return f->emitEnd(blk, op, ty, loc, x, y);
  }

  template <u32 N, class F>
  void buildLoop(Inst* const (&inits)[N], Inst* (&phis)[N], F buildBody) {
    Block *hdr = nullptr, *body = nullptr;
    Block* exit = splitForLoop(hdr, body);
    for (u32 j = 0; j < N; j++)
      phis[j] = addBlkInst(hdr, Op::Phi);
    Inst* k0 = f->emitConstEnd(hdr, 0, IT_W, loc);
    Inst* cbr = addBlkInst(hdr, Op::CondBr, IT_VOID, addBlkInst(hdr, Op::Ne, IT_W, phis[0], k0));
    cbr->tgt[0] = body;
    cbr->tgt[1] = exit;
    Inst* nexts[N] = {};
    buildBody(body, phis, nexts);
    addBlkInst(body, Op::Br, IT_VOID)->tgt[0] = hdr;
    for (u32 j = 0; j < N; j++) {
      addArg(phis[j], inits[j]);
      addArg(phis[j], nexts[j]);
    }
    cur = exit;
    f->cfgEpoch++;
  }

  // a branch on c to a new block that falls into the rest (join, cur after
  // it; phi operands: from before first, then from the side block)
  RIVR_NOINLINE Block* sideBranch(Inst* c, Block*& join) {
    Block *pre = cur, *side = f->newBlock(pre);
    Inst* cbr = raw(Op::CondBr, c, nullptr);
    cbr->tgt[0] = side;
    join = splitHere(cbr);
    cbr->tgt[1] = join;
    pre->succs.push(side);
    pre->succs.push(join);
    side->preds.push(pre);
    side->succs.push(join);
    join->preds.push(pre);
    join->preds.push(side);
    cur = join;
    f->cfgEpoch++;
    return side;
  }
  // the phi of the join of a side branch: a from before, b from the side
  Inst* joined(Block* side, Block* join, u8 ty, Inst* a, Inst* b) {
    addBlkInst(side, Op::Br, IT_VOID)->tgt[0] = join;
    Inst* r = mk(Op::Phi, ty);
    addArg(r, a);
    addArg(r, b);
    return r;
  }
  Inst* conv(Block* b, Op op, u8 ty, Inst* x) {
    Inst* c = b ? addBlkInst(b, op, ty, x) : mk(op, ty, x);
    c->sign = true;
    return c;
  }

  // scalar FMin/FMax without hardware support for i->imm:
  // FMM_ORD: a < b ? a : b (a > b ? a : b)
  // FMM_NUM / FMM_IEEE: IEEE 754-2008 minNum/maxNum or 754-2019 minimum/maximum
  RIVR_NOINLINE Inst* fMinMax(Inst* i) {
    Inst *a = i->args[0], *b = i->args[1];
    u8 ty = i->ty;
    bool isMin = i->op == Op::FMin;
    if (i->imm == FMM_ORD) {
      Inst* c = mk(Op::FLt, IT_W, isMin ? a : b, isMin ? b : a);
      if (has(FT_FSELECT)) {
        Inst* s = mk(Op::Select, ty, c, a);
        addArg(s, b);
        return s;
      }
      Block* join;
      Block* side = sideBranch(c, join);
      return joined(side, join, ty, b, a);
    }
    bool propNan = i->imm == FMM_IEEE;
    Block* pre = cur;
    Block *b2 = f->newBlock(pre), *b3 = f->newBlock(pre), *b4 = f->newBlock(pre);
    Block *b5 = f->newBlock(pre), *b6 = f->newBlock(pre);
    Inst* c1 = mk(Op::FLt, IT_W, isMin ? a : b, isMin ? b : a);
    Inst* br1 = raw(Op::CondBr, c1, nullptr);
    Block* join = splitHere(br1);
    br1->tgt[0] = join;
    br1->tgt[1] = b2;
    auto link = [](Block* from, Block* t0, Block* t1) {
      from->succs.push(t0);
      t0->preds.push(from);
      if (t1) {
        from->succs.push(t1);
        t1->preds.push(from);
      }
    };
    link(pre, join, b2);
    // b2: b < a (min) or a < b (max) -> b
    Inst* c2 = addBlkInst(b2, Op::FLt, IT_W, isMin ? b : a, isMin ? a : b);
    Inst* br2 = addBlkInst(b2, Op::CondBr, IT_VOID, c2);
    br2->tgt[0] = join;
    br2->tgt[1] = b3;
    link(b2, join, b3);
    // b3: a != a (a is NaN) -> propNan ? a : b
    Inst* c3 = addBlkInst(b3, Op::FNe, IT_W, a, a);
    Inst* br3 = addBlkInst(b3, Op::CondBr, IT_VOID, c3);
    br3->tgt[0] = join;
    br3->tgt[1] = b4;
    link(b3, join, b4);
    // b4: b != b (b is NaN) -> propNan ? b : a
    Inst* c4 = addBlkInst(b4, Op::FNe, IT_W, b, b);
    Inst* br4 = addBlkInst(b4, Op::CondBr, IT_VOID, c4);
    br4->tgt[0] = join;
    br4->tgt[1] = b5;
    link(b4, join, b5);
    // b5: a != 0.0 (equal non-zero, including inf) -> a
    Inst* z = f->emitConstEnd(b5, 0, ty, loc);
    Inst* c5 = addBlkInst(b5, Op::FNe, IT_W, a, z);
    Inst* br5 = addBlkInst(b5, Op::CondBr, IT_VOID, c5);
    br5->tgt[0] = join;
    br5->tgt[1] = b6;
    link(b5, join, b6);
    // b6: both +/-0.0 -> max: a + b (+0 wins); min: -((-a) + (-b)) (-0 wins)
    Inst* zr = isMin ? addBlkInst(b6, Op::FNeg, ty,
                                  addBlkInst(b6, Op::FAdd, ty, addBlkInst(b6, Op::FNeg, ty, a),
                                             addBlkInst(b6, Op::FNeg, ty, b)))
                     : addBlkInst(b6, Op::FAdd, ty, a, b);
    addBlkInst(b6, Op::Br, IT_VOID)->tgt[0] = join;
    link(b6, join, nullptr);
    cur = join;
    f->cfgEpoch++;
    Inst* r = mk(Op::Phi, ty);
    addArg(r, a);
    addArg(r, b);
    addArg(r, propNan ? a : b);
    addArg(r, propNan ? b : a);
    addArg(r, a);
    addArg(r, zr);
    return r;
  }

  // unsigned word to float without the target's own: converted signed; with
  // the top bit set 2^W added where the float holds the word exactly (f64 of
  // 32 bits), else halved (the low bit kept, sticky for the rounding),
  // converted and doubled
  RIVR_NOINLINE Inst* uToF(Inst* i) {
    Inst *x = i->args[0], *one = k(1), *c = conv(nullptr, Op::IToF, i->ty, x), *wrap = nullptr;
    if (i->ty == IT_F64 && W < 53) {
      wrap = mk(Op::Const, IT_F64);
      wrap->imm = encodeFloat(IT_F64, (double)(1ull << W));
    }
    Block* join;
    Block* side = sideBranch(w(Op::LtS, x, k(0)), join);
    if (wrap)
      return joined(side, join, i->ty, c, addBlkInst(side, Op::FAdd, i->ty, c, wrap));
    Inst* _h0 = addBlkInst(side, Op::And, IT_W, x, one);
    Inst* h = addBlkInst(side, Op::Or, IT_W, addBlkInst(side, Op::ShrL, IT_W, x, one), _h0);
    Inst* hc = conv(side, Op::IToF, i->ty, h);
    return joined(side, join, i->ty, c, addBlkInst(side, Op::FAdd, i->ty, hc, hc));
  }
  // float to unsigned word without the target's own: below 2^(W-1)
  // converted signed, from it on 2^(W-1) less converted, the top bit set
  RIVR_NOINLINE Inst* fToU(Inst* i) {
    Inst *x = i->args[0], *top = k((i64)(1ull << (W - 1))), *lim = mk(Op::Const, x->ty);
    lim->imm = encodeFloat(x->ty, (double)(1ull << (W - 1)));
    Block *pre = cur, *hi = f->newBlock(pre), *lo = f->newBlock(pre);
    Inst* cbr = raw(Op::CondBr, mk(Op::FLe, IT_W, lim, x), nullptr);
    cbr->tgt[0] = hi;
    cbr->tgt[1] = lo;
    Block* join = splitHere(cbr);
    pre->succs.push(hi);
    pre->succs.push(lo);
    hi->preds.push(pre);
    lo->preds.push(pre);
    hi->succs.push(join);
    lo->succs.push(join);
    join->preds.push(hi);
    join->preds.push(lo);
    Inst* t = conv(hi, Op::FToI, IT_W, addBlkInst(hi, Op::FSub, x->ty, x, lim));
    Inst* hiRes = addBlkInst(hi, Op::Xor, IT_W, t, top);
    addBlkInst(hi, Op::Br, IT_VOID)->tgt[0] = join;
    Inst* loRes = conv(lo, Op::FToI, IT_W, x);
    addBlkInst(lo, Op::Br, IT_VOID)->tgt[0] = join;
    cur = join;
    f->cfgEpoch++;
    Inst* r = mk(Op::Phi, IT_W);
    addArg(r, hiRes);
    addArg(r, loRes);
    return r;
  }

  // old = *p; loop: got = cas(p, old, old op v) until got == old (Herlihy,
  // "Wait-Free Synchronization", 1991: compare-and-swap is universal)
  RIVR_NOINLINE Inst* casLoop(Inst* i) {
    Inst *p = i->args[0], *v = i->args[1];
    // a 64-bit target's 32-bit exchange: compared as the zero extended load
    Inst* m32 = W == 64 && i->size == 4 ? k(0xffffffff) : nullptr;
    Inst* ld = raw(Op::Load, p, nullptr);
    ld->ty = i->ty;
    ld->size = i->size;
    ld->vol = true;
    Block *hdr = nullptr, *body = nullptr;
    Block* exit = splitForLoop(hdr, body);
    Inst* old = addBlkInst(hdr, Op::Phi, i->ty);
    static const Op ops[] = {Op::Add, Op::Or, Op::And, Op::Xor};
    u32 o = i->imm == AO_ADD ? 0 : i->imm == AO_OR ? 1
                               : i->imm == AO_AND  ? 2
                                                   : 3;
    Inst* nw = i->imm == AO_XCHG ? v : addBlkInst(hdr, ops[o], i->ty, old, v);
    Inst* got = addBlkInst(hdr, Op::AtomicCmpXchg, i->ty, p, old);
    addArg(got, nw);
    got->size = i->size;
    Inst* cmp = m32 ? addBlkInst(hdr, Op::And, i->ty, got, m32) : got;
    Inst* cbr = addBlkInst(hdr, Op::CondBr, IT_VOID, addBlkInst(hdr, Op::Ne, IT_W, cmp, old));
    cbr->tgt[0] = body;
    cbr->tgt[1] = exit;
    addBlkInst(body, Op::Br, IT_VOID)->tgt[0] = hdr;
    addArg(old, ld);
    addArg(old, cmp);
    cur = exit;
    f->cfgEpoch++;
    return got;
  }

  // one the target's memory order makes unnecessary only orders the code: an empty asm
  void fence(Fence k) {
    bool need = M.fences >> k & 1;
    if (!need && M.orderAsm == ~0u) {
      M.orderAsm = M.asms.n;
      AsmBlob& b = M.asms.add();
      b.vol = b.clobMem = true;
    }
    Inst* i = raw(need ? Op::AtomicRmw : Op::Asm, nullptr, nullptr);
    i->ty = IT_VOID;
    i->imm = need ? fenceImm(k) : M.orderAsm;
    i->vol = !need;
  }

  // a byte or halfword atomic: a compare-and-swap loop on its aligned 32-bit
  // word, the other bytes kept; a compare-exchange whose field differs ends
  // without a store. The old value zero extended.
  RIVR_NOINLINE Inst* narrowAtomic(Inst* i) {
    bool cas = i->op == Op::AtomicCmpXchg;
    i64 low = i->size == 1 ? 0xff : 0xffff;
    Inst* p = i->args[0];
    Inst* aw = w(Op::And, p, k(-4));
    Inst* off = w(Op::And, p, k(3));
    if (M.bigEndian)
      off = w(Op::Xor, off, k(4 - i->size));
    Inst* sh = w(Op::Shl, off, k(3));
    Inst* mask = w(Op::Shl, k(low), sh);
    Inst* nmask = w(Op::Xor, mask, k(0xffffffff));
    Inst* v = w(Op::Shl, w(Op::And, i->args[1], k(low)), sh);
    Inst* d = cas ? w(Op::Shl, w(Op::And, i->args[2], k(low)), sh) : nullptr;
    Inst* m32 = W == 64 ? k(0xffffffff) : nullptr;
    // a compare-exchange that fails at once is only this load
    if (cas)
      fence(FENCE_PRE_LOAD);
    Inst* ld = raw(Op::Load, aw, nullptr);
    ld->size = 4;
    ld->vol = true;
    if (cas)
      fence(FENCE_POST_LOAD);
    Block *hdr = nullptr, *body = nullptr;
    Block* exit = splitForLoop(hdr, body);
    Inst* old = addBlkInst(hdr, Op::Phi);
    Block* blk = hdr;
    Inst* nw;
    if (cas) {
      // the field equal: on to the exchange in body, else done
      Inst* cbr = addBlkInst(hdr, Op::CondBr, IT_VOID, addBlkInst(hdr, Op::Eq, IT_W, addBlkInst(hdr, Op::And, IT_W, old, mask), v));
      cbr->tgt[0] = body;
      cbr->tgt[1] = exit;
      body->succs.push(exit);
      exit->preds.push(body);
      blk = body;
      nw = addBlkInst(blk, Op::Or, IT_W, addBlkInst(blk, Op::And, IT_W, old, nmask), d);
    } else if (i->imm == AO_ADD) {
      nw = addBlkInst(blk, Op::Add, IT_W, old, v);
      Inst* _h0 = addBlkInst(blk, Op::And, IT_W, old, nmask);
      nw = addBlkInst(blk, Op::Or, IT_W, addBlkInst(blk, Op::And, IT_W, nw, mask), _h0);
    } else if (i->imm == AO_AND) {
      nw = addBlkInst(blk, Op::And, IT_W, old, addBlkInst(blk, Op::Or, IT_W, v, nmask));
    } else if (i->imm == AO_XCHG) {
      nw = addBlkInst(blk, Op::Or, IT_W, addBlkInst(blk, Op::And, IT_W, old, nmask), v);
    } else {
      nw = addBlkInst(blk, i->imm == AO_OR ? Op::Or : Op::Xor, IT_W, old, v);
    }
    // the word's compare-exchange: the target's or its runtime helper
    Inst* got;
    if (has(FT_ATOMIC) || has(FT_CAS)) {
      got = addBlkInst(blk, Op::AtomicCmpXchg, IT_W, aw, old);
      got->size = 4;
    } else {
      got = addBlkInst(blk, Op::Call, IT_W, aw, old);
      got->imm = helperFunc(M, "__sync_val_compare_and_swap_4");
    }
    addArg(got, nw);
    // 64-bit targets: compared as the zero extended load
    if (W == 64)
      got = addBlkInst(blk, Op::And, IT_W, got, m32);
    Inst* br = addBlkInst(blk, Op::CondBr, IT_VOID, addBlkInst(blk, Op::Ne, IT_W, got, old));
    if (cas) {
      br->tgt[0] = hdr;
      br->tgt[1] = exit;
    } else {
      br->tgt[0] = body;
      br->tgt[1] = exit;
      addBlkInst(body, Op::Br, IT_VOID)->tgt[0] = hdr;
    }
    addArg(old, ld);
    addArg(old, got);
    cur = exit;
    f->cfgEpoch++;
    Inst* _h1 = k(low);
    return w(Op::And, w(Op::ShrL, old, sh), _h1);
  }

  bool vecMem16() const {
    return has(FT_VEC) && M.vec.regs > 0 && M.vec.width(IT_V32) == 16 &&
           M.vec.caps[IT_V32 - IT_V8] != 0 && !M.bigEndian && has(FT_MISALIGNED) &&
           (!M.vec.align || M.vec.alignOpt);
  }

  RIVR_NOINLINE void expandMemSet(Inst* i) {
    Inst *dst = i->args[0], *val = i->args[1], *len = i->args[2];
    if (len->op == Op::Const && len->imm == 0)
      return;
    u32 wb = W / 8;
    bool wordMode = val->op == Op::Const && len->op == Op::Const && len->imm > 0 && ((u64)len->imm % wb) == 0 && (has(FT_MISALIGNED) || wordAligned(dst));
    if (wordMode && (u64)len->imm <= 64) {
      Inst* sv = k((i64)((u64)(u8)val->imm * 0x0101010101010101ull));
      for (u64 off = 0; off < (u64)len->imm; off += wb) {
        Inst* st = raw(Op::Store, at(dst, (u32)off), sv);
        st->ty = IT_VOID;
        st->size = (u8)wb;
      }
      return;
    }
    if (vecMem16()) {
      Inst* b8 = w(Op::And, val, k(0xff));
      Inst* w32 = w(Op::Mul, b8, k(0x01010101));
      Inst* vval = raw(Op::VSplat, w32, nullptr);
      vval->ty = IT_V32;
      Inst* vl = k(4);  // a fixed unit: its lanes
      Inst* nvec = w(Op::ShrL, len, k(4));
      Inst* tail = w(Op::And, len, k(15));
      Inst *vInits[2] = {nvec, dst}, *vPhis[2] = {};
      buildLoop(vInits, vPhis, [&](Block* body, Inst*(&p)[2], Inst*(&nx)[2]) {
        Inst* st = addBlkInst(body, Op::VStore, IT_VOID, p[1], vval);
        addArg(st, vl);
        st->size = 4;
        Inst* k1 = f->emitConstEnd(body, 1, IT_W, loc);
        Inst* k16 = f->emitConstEnd(body, 16, IT_W, loc);
        nx[0] = addBlkInst(body, Op::Sub, IT_W, p[0], k1);
        nx[1] = addBlkInst(body, Op::Add, IT_W, p[1], k16);
      });
      if (!(len->op == Op::Const && ((u64)len->imm & 15) == 0)) {
        Inst *tInits[2] = {tail, vPhis[1]}, *tPhis[2] = {};
        buildLoop(tInits, tPhis, [&](Block* body, Inst*(&p)[2], Inst*(&nx)[2]) {
          addBlkInst(body, Op::Store, IT_VOID, p[1], val)->size = 1;
          Inst* k1 = f->emitConstEnd(body, 1, IT_W, loc);
          nx[0] = addBlkInst(body, Op::Sub, IT_W, p[0], k1);
          nx[1] = addBlkInst(body, Op::Add, IT_W, p[1], k1);
        });
      }
      return;
    }
    u32 step = wordMode ? wb : 1;
    Inst* sv = wordMode ? k((i64)((u64)(u8)val->imm * 0x0101010101010101ull)) : val;
    Inst *inits[2] = {len, dst}, *phis[2] = {};
    buildLoop(inits, phis, [&](Block* body, Inst*(&p)[2], Inst*(&nx)[2]) {
      addBlkInst(body, Op::Store, IT_VOID, p[1], sv)->size = (u8)step;
      Inst* ks = f->emitConstEnd(body, (i64)step, IT_W, loc);
      nx[0] = addBlkInst(body, Op::Sub, IT_W, p[0], ks);
      nx[1] = addBlkInst(body, Op::Add, IT_W, p[1], ks);
    });
  }

  RIVR_NOINLINE void expandMemCopy(Inst* i) {
    Inst *dst = i->args[0], *src = i->args[1], *len = i->args[2];
    if (len->op == Op::Const && len->imm == 0)
      return;
    u32 wb = W / 8;
    bool wordMode = len->op == Op::Const && len->imm > 0 && ((u64)len->imm % wb) == 0 && (has(FT_MISALIGNED) || (wordAligned(dst) && wordAligned(src)));
    if (wordMode && (u64)len->imm <= 64) {
      for (u64 off = 0; off < (u64)len->imm; off += wb) {
        Inst* ld = raw(Op::Load, at(src, (u32)off), nullptr);
        ld->size = (u8)wb;
        Inst* st = raw(Op::Store, at(dst, (u32)off), ld);
        st->ty = IT_VOID;
        st->size = (u8)wb;
      }
      return;
    }
    if (vecMem16()) {
      Inst* vl = k(4);  // a fixed unit: its lanes
      Inst* nvec = w(Op::ShrL, len, k(4));
      Inst* tail = w(Op::And, len, k(15));
      Inst *vInits[3] = {nvec, dst, src}, *vPhis[3] = {};
      buildLoop(vInits, vPhis, [&](Block* body, Inst*(&p)[3], Inst*(&nx)[3]) {
        Inst* ld = addBlkInst(body, Op::VLoad, IT_V32, p[2], vl);
        ld->size = 4;
        Inst* st = addBlkInst(body, Op::VStore, IT_VOID, p[1], ld);
        addArg(st, vl);
        st->size = 4;
        Inst* k1 = f->emitConstEnd(body, 1, IT_W, loc);
        Inst* k16 = f->emitConstEnd(body, 16, IT_W, loc);
        nx[0] = addBlkInst(body, Op::Sub, IT_W, p[0], k1);
        nx[1] = addBlkInst(body, Op::Add, IT_W, p[1], k16);
        nx[2] = addBlkInst(body, Op::Add, IT_W, p[2], k16);
      });
      if (!(len->op == Op::Const && ((u64)len->imm & 15) == 0)) {
        Inst *tInits[3] = {tail, vPhis[1], vPhis[2]}, *tPhis[3] = {};
        buildLoop(tInits, tPhis, [&](Block* body, Inst*(&p)[3], Inst*(&nx)[3]) {
          Inst* ld = addBlkInst(body, Op::Load, IT_W, p[2]);
          ld->size = 1;
          addBlkInst(body, Op::Store, IT_VOID, p[1], ld)->size = 1;
          Inst* k1 = f->emitConstEnd(body, 1, IT_W, loc);
          nx[0] = addBlkInst(body, Op::Sub, IT_W, p[0], k1);
          nx[1] = addBlkInst(body, Op::Add, IT_W, p[1], k1);
          nx[2] = addBlkInst(body, Op::Add, IT_W, p[2], k1);
        });
      }
      return;
    }
    u32 step = wordMode ? wb : 1;
    Inst *inits[3] = {len, dst, src}, *phis[3] = {};
    buildLoop(inits, phis, [&](Block* body, Inst*(&p)[3], Inst*(&nx)[3]) {
      Inst* ld = addBlkInst(body, Op::Load, IT_W, p[2]);
      ld->size = (u8)step;
      addBlkInst(body, Op::Store, IT_VOID, p[1], ld)->size = (u8)step;
      Inst* ks = f->emitConstEnd(body, (i64)step, IT_W, loc);
      nx[0] = addBlkInst(body, Op::Sub, IT_W, p[0], ks);
      nx[1] = addBlkInst(body, Op::Add, IT_W, p[1], ks);
      nx[2] = addBlkInst(body, Op::Add, IT_W, p[2], ks);
    });
  }
  // the table of the reciprocal's first 11 bits, floor((2^19 - 3 * 2^8) / d9)
  // for the top 9 bits d9 of the normalized divisor
  RIVR_NOINLINE u32 recipTable() {
    Sym nm = strtab.intern(".Lrecip");
    u32 gi = findGlobal(M, nm);
    if (gi != ~0u)
      return gi;
    Global& g = M.globals.add();
    g.name = nm;
    g.sect = Global::RODATA;
    g.align = 2;
    for (u32 d9 = 256; d9 < 512; d9++) {
      u32 v = 0x7fd00 / d9;
      g.data.push((u8)(M.bigEndian ? v >> 8 : v));
      g.data.push((u8)(M.bigEndian ? v : v >> 8));
    }
    g.size = g.data.n;
    if (M.escapes.n)
      M.escapes.push((u8)0);
    return M.globals.n - 1;
  }
  // n / d or n % d of 64-bit words, branch free: d normalized by its leading
  // zeros (Clz or a binary search), its reciprocal floor((2^128 - 1) / d) - 2^64
  // and the 2/1 division by it (Möller and Granlund, "Improved division by
  // invariant integers", IEEE Trans. Computers 60(2), 2011, algorithms 2
  // and 4, as GMP's invert_limb and udiv_qrnnd_preinv); n / 0 is ~0, n % 0 n
  RIVR_NOINLINE Inst* divRecip(Inst* n, Inst* d, bool rem) {
    Inst *x, *s;
    if (has(FT_CLZ)) {
      s = raw(Op::Clz, d, nullptr);
      s->imm = 64;
      x = w(Op::Shl, d, s);
    } else {
      s = clzSearch(d, x);
    }
    Inst* _h0 = w(Op::Sub, k(63), s);
    Inst* u1 = w(Op::ShrL, w(Op::ShrL, n, k(1)), _h0);
    Inst* u0 = w(Op::Shl, n, s);
    Inst* tab = raw(Op::Global, nullptr, nullptr);
    tab->imm = recipTable();
    Inst* _h1 = k(0x1fe);
    Inst* v0 = raw(Op::Load, w(Op::Add, tab, w(Op::And, w(Op::ShrL, x, k(54)), _h1)), nullptr);
    v0->size = 2;
    Inst* _h2 = k(1);
    Inst* d40 = w(Op::Add, w(Op::ShrL, x, k(24)), _h2);
    Inst* _h3 = k(1);
    Inst* _h4 = k(40);
    Inst* _h5 = w(Op::ShrL, w(Op::Mul, w(Op::Mul, v0, v0), d40), _h4);
    Inst* v1 = w(Op::Sub, w(Op::Sub, w(Op::Shl, v0, k(11)), _h5), _h3);
    Inst* _h6 = k(47);
    Inst* _h7 = w(Op::Mul, v1, d40);
    Inst* _h8 = w(Op::ShrL, w(Op::Mul, v1, w(Op::Sub, k(1ll << 60), _h7)), _h6);
    Inst* v2 = w(Op::Add, w(Op::Shl, v1, k(13)),
                 _h8);
    Inst* d0 = w(Op::And, x, k(1));
    Inst* _h9 = w(Op::Mul, v2, w(Op::Add, w(Op::ShrL, x, k(1)), d0));
    Inst* _h10 = w(Op::Neg, d0);
    Inst* e = w(Op::Sub, w(Op::And, w(Op::ShrL, v2, k(1)), _h10), _h9);
    Inst* _h11 = k(1);
    Inst* _h12 = w(Op::ShrL, w(Op::MulHU, v2, e), _h11);
    Inst* v3 = w(Op::Add, w(Op::Shl, v2, k(31)), _h12);
    Inst* t = w(Op::Add, w(Op::Mul, v3, x), x);
    Inst* _h13 = w(Op::LtU, t, x);
    Inst* v = w(Op::Sub, v3, w(Op::Add, w(Op::Add, w(Op::MulHU, v3, x), x), _h13));
    // the quotient estimate of (u1 u0) / x, corrected at most twice
    Inst* q0 = w(Op::Add, w(Op::Mul, v, u1), u0);
    Inst* _h14 = w(Op::LtU, q0, u0);
    Inst* _h15 = w(Op::Add, u1, k(1));
    Inst* q = w(Op::Add, w(Op::Add, w(Op::MulHU, v, u1), _h15), _h14);
    Inst* r = w(Op::Sub, u0, w(Op::Mul, q, x));
    Inst* c = w(Op::LtU, q0, r);
    q = w(Op::Sub, q, c);
    r = w(Op::Add, r, w(Op::And, w(Op::Neg, c), x));
    c = w(Op::LeU, x, r);
    q = w(Op::Add, q, c);
    r = w(Op::Sub, r, w(Op::And, w(Op::Neg, c), x));
    Inst* z = w(Op::Neg, w(Op::Eq, d, k(0)));
    if (!rem)
      return w(Op::Or, q, z);
    r = w(Op::ShrL, r, s);
    return w(Op::Xor, r, w(Op::And, w(Op::Xor, r, n), z));
  }
  u32 constCost(u64 v) const { return M.cost ? M.cost->constCost(canonW((i64)v, W)) : 1; }
  // the multiplier of the lowest constant cost in (lo, hi]: hi with low bits
  // cleared, the most where equal
  u64 cheapest(u64 lo, u64 hi) const {
    u64 best = hi;
    for (u32 t = 1; t < W && (hi >> t << t) > lo; t++)
      if (constCost(hi >> t << t) <= constCost(best))
        best = hi >> t << t;
    return best;
  }
  // the bits of x as an unsigned value, and as a signed one (|x| <= 2^(b - 1))
  u32 unsignedBits(Inst* x) const { return ::unsignedBits(x, W); }
  RIVR_NOINLINE u32 signedBits(Inst* x) const {
    u32 b = unsignedBits(x);
    b = b < W ? b + 1 : W;
    if (x->op == Op::SExt && x->imm < b)
      b = (u32)x->imm;
    if ((x->op == Op::Load || x->op == Op::Arg) && x->sign && x->size && x->size * 8u < b)
      b = x->size * 8u;
    return b;
  }
  // the smaller or larger of two signed values whose difference d is exact:
  // b + m or a - m of the "difference or zero" m = d & d >> W - 1 (Hacker's Delight 2-19)
  RIVR_NOINLINE Inst* exactMinMax(Inst* a, Inst* b, bool min) {
    // a compare of the low words needs no extensions
    if ((b->op != Op::Const || b->imm) && (signedBits(a) >= W || signedBits(b) >= W || (has(FT_CMP32) && (a->op == Op::SExt || b->op == Op::SExt))))
      return nullptr;
    Inst* d = w(Op::Sub, a, b);
    Inst* m = w(Op::And, d, w(Op::ShrA, d, k(W - 1)));
    return min ? w(Op::Add, b, m) : w(Op::Sub, a, m);
  }
  // n / d by figure 4.2 for a dividend of p bits (its known zero high bits),
  // even divisors whose multiplier exceeds the precision shifting n first.
  // With a high-word multiply the multiplier of the lowest constant cost
  // (a p <= W / 2 bit dividend: one MulHU, no shift); else, with 2p <= W,
  // the p-bit multiplier and the product's low word (Hacker's Delight 10-8)
  RIVR_NOINLINE Inst* divUnsigned(Inst* n, u64 d) {
    u32 p = unsignedBits(n), sh, pre = 0;
    // n < 2^p <= 2d: the quotient is 0 or 1
    if (ceilLog2(d) >= p)
      return w(Op::LeU, k((i64)d), n);
    u32 N = M.cost && M.cost->mulHighCost() > 1 && 2 * p <= W ? p : W;
    Wide lo, m = chooseMultiplier(d, N, p, sh, &lo);
    if (m.top && !(d & 1)) {
      pre = (u32)__builtin_ctzll(d);
      m = chooseMultiplier(d >> pre, N, p - pre, sh, &lo);
    }
    Inst* x = pre ? w(Op::ShrL, n, k(pre)) : n;
    if (N < W) {
      u64 mm = m.lo | (u64)m.top << N;
      if (!m.top || 2 * p < W) {
        Inst* _h0 = k(N + sh);
        return w(Op::ShrL, w(Op::Mul, x, k((i64)mm)), _h0);
      }
      // m of N + 1 bits and 2N = W: figure 4.2's correction
      Inst* _h1 = k(N);
      Inst* t = w(Op::ShrL, w(Op::Mul, n, k((i64)m.lo)), _h1);
      Inst* _h2 = k(1);
      Inst* s = w(Op::Add, t, w(Op::ShrL, w(Op::Sub, n, t), _h2));
      return sh > 1 ? w(Op::ShrL, s, k(sh - 1)) : s;
    }
    if (!m.top) {
      Inst* t = w(Op::MulHU, x, k((i64)cheapest(lo.lo, m.lo)));
      return sh ? w(Op::ShrL, t, k(sh)) : t;
    }
    Inst* t = w(Op::MulHU, n, k((i64)m.lo));
    Inst* _h3 = k(1);
    Inst* s = w(Op::Add, t, w(Op::ShrL, w(Op::Sub, n, t), _h3));
    return sh > 1 ? w(Op::ShrL, s, k(sh - 1)) : s;
  }
  // n / d by figure 5.2. A dividend of s bits with 2s <= W: the s-bit m and
  // the product's low word, m * n >> (s + sh) plus 1 where n is negative;
  // else floor(m * n / 2^W) as MULUH(m, n) minus m where n is negative
  // (m < 2^W: also its form with MULSH(m - 2^W, n) + n)
  RIVR_NOINLINE Inst* divSigned(Inst* n, i64 d) {
    u64 ad = d < 0 ? (0 - (u64)d) & lowMask(W) : (u64)d;
    u32 s = signedBits(n), sh;
    Inst *neg = w(Op::ShrA, n, k(W - 1)), *q;
    Wide m;
    if (2 * s <= W && ceilLog2(ad) < s && !(m = chooseMultiplier(ad, s, s - 1, sh)).top) {
      Inst* _h0 = k(s + sh);
      q = w(Op::Sub, w(Op::ShrA, w(Op::Mul, n, k((i64)m.lo)), _h0), neg);
    } else {
      m = chooseMultiplier(ad, W, W - 1, sh);
      Inst* mk = k((i64)m.lo);
      Inst* hs;
      if (has(FT_MULHS)) {
        hs = w(Op::MulHS, n, mk);
        if (m.lo >> (W - 1))
          hs = w(Op::Add, hs, n);
      } else {
        Inst* _h1 = w(Op::And, neg, mk);
        hs = w(Op::Sub, w(Op::MulHU, n, mk), _h1);
      }
      q = w(Op::Sub, sh ? w(Op::ShrA, hs, k(sh)) : hs, neg);
    }
    return d < 0 ? w(Op::Neg, q) : q;
  }

  static bool sameOpnd(Inst* x, Inst* y) {
    return x == y || (x->op == Op::Const && y->op == Op::Const && x->ty == y->ty && x->imm == y->imm);
  }
  Inst* mulCall(Inst* x, Inst* y) {
    return call(W == 64 ? "__muldi3" : W == 32 ? "__mulsi3"
                                               : "__mulhi3",
                IT_W, x, y);
  }
  // remainder without FT_REM: a - (a / b) * b, sharing an existing Div of the
  // same operands in the block (before or after i)
  RIVR_NOINLINE Inst* expandRem(Inst* i) {
    Inst *a = i->args[0], *b = i->args[1];
    Op divOp = i->op == Op::RemS ? Op::DivS : Op::DivU;
    auto match = [&](Inst* x) {
      return !x->dead && x->op == divOp && x->ty == i->ty && x->imm == i->imm && sameOpnd(x->args[0], a) &&
             sameOpnd(x->args[1], b);
    };
    Inst* q = nullptr;
    for (Inst* x : out)
      if (match(x)) {
        q = x;
        q->lowBits = 0;
        break;
      }
    if (!q) {
      q = raw(divOp, a, b);
      q->imm = i->imm;
      for (u32 m = curIdx + 1; m < orig.n; m++) {
        Inst* x = orig[m];
        if (match(x)) {
          replaceAllUses(x, q);
          x->dead = true;
          dead.push(x);
        }
      }
    }
    Inst* r = w(Op::Sub, a, has(FT_MUL) ? w(Op::Mul, q, b) : mulCall(q, b));
    if (i->imm == 32) {
      Inst* ext = raw(i->op == Op::RemS ? Op::SExt : Op::ZExt, r, nullptr);
      ext->imm = 32;
      return ext;
    }
    return r;
  }

  // the replacement of i, or null to keep it
  RIVR_NOINLINE Inst* expand(Inst* i, Inst* next) {
    Inst* a = i->args.n ? i->args[0] : nullptr;
    switch (i->op) {
    case Op::RotL:
    case Op::RotR:
      if (isVecTy(i->ty))
        return vecOp(M, i->op, i->ty) > 1 ? rotateLanes(i) : nullptr;
      if (i->ty != IT_W || (i->imm == 32 && has(FT_ROT32)) || (i->imm == 64 && W == 64 && has(FT_ROT64)))
        return nullptr;
      return rotate(i);
    // the operations by a compare-and-swap loop where the backend has only
    // that, else (and the compare-and-swap) the target's helpers; fences stay
    case Op::AtomicRmw:
    case Op::AtomicCmpXchg: {
      if (i->ty != IT_VOID && i->size < 4 && !has(FT_ATOMIC_NARROW))
        return narrowAtomic(i);
      if (has(FT_ATOMIC) || i->ty == IT_VOID || (i->op == Op::AtomicCmpXchg && has(FT_CAS)))
        return nullptr;
      if (has(FT_CAS))
        return casLoop(i);
      const char* n = i->op == Op::AtomicCmpXchg ? "__sync_val_compare_and_swap"
                      : i->imm == AO_ADD         ? "__atomic_fetch_add"
                      : i->imm == AO_OR          ? "__atomic_fetch_or"
                      : i->imm == AO_AND         ? "__atomic_fetch_and"
                      : i->imm == AO_XOR         ? "__atomic_fetch_xor"
                                                 : "__atomic_exchange";
      char buf[40];
      snprintf(buf, sizeof buf, "%s_%u", n, i->size);
      Inst* last = i->op == Op::AtomicCmpXchg ? i->args[2] : k(5);  // before the call
      return call(buf, i->ty, a, i->args[1], last);
    }
    case Op::Bswap:
      if (misaligned(a) && !has(FT_MISALIGNED) && a->size * 8u == i->imm && irSoleUser(a) == i && canSinkLoad(a, i))
        return loadBytes(a->args[0], a->size, true, false, a->vol);
      if (!has(FT_MISALIGNED) && swappedStores(i))
        return nullptr;
      if (has(FT_BSWAP) || (has(FT_BSWAP_MEM) && (swapLoad(i) || swapStores(i))))
        return nullptr;
      return bswap(a, (u32)i->imm / 8);
    case Op::Clz:
    case Op::Ctz:
    case Op::Popcnt: {
      u32 n = i->imm ? (u32)i->imm : W;
      if (i->ty != IT_W)
        return nullptr;
      if (has(i->op == Op::Clz ? FT_CLZ : i->op == Op::Ctz ? FT_CTZ
                                                           : FT_POPCNT))
        return n < countWidth(n) ? wideCount(i->op, a, n, i->sign) : nullptr;
      return i->op == Op::Clz ? clz(a, n) : i->op == Op::Ctz                     ? ctz(a, n, i->sign)
                                        : i->lowBits == 1 && isPow2(n) && n >= 4 ? parity(a, n)
                                                                                 : popcnt(a, n);
    }
    case Op::BitRev:
      if (i->ty != IT_W || has(FT_BITREV))
        return nullptr;
      return bitrev(a, (u32)i->imm);
    case Op::Crc32:
      if (i->aux ? has(FT_CRC32C) : has(FT_CRC32))
        return nullptr;
      return crc32(a, i->args[1], i->size, i->aux != 0);
    case Op::Clmul:
    case Op::ClmulH:
      if (i->ty != IT_W || has(FT_CLMUL))
        return nullptr;
      return clmul(a, i->args[1], (u32)i->imm, i->op == Op::ClmulH);
    case Op::UAddSat: {
      if (i->ty != IT_W || has(FT_UADDSAT))
        return nullptr;
      u32 wb = (u32)i->imm;
      Inst* x = wb < W && unsignedBits(a) > wb ? w(Op::And, a, k((i64)lowMask(wb))) : a;
      Inst* y = wb < W && unsignedBits(i->args[1]) > wb ? w(Op::And, i->args[1], k((i64)lowMask(wb))) : i->args[1];
      Inst* s = w(Op::Add, x, y);
      if (wb >= W) {
        Inst* ov = w(Op::LtU, s, x);
        return w(Op::Or, s, w(Op::Neg, ov));
      }
      Inst* m = k((i64)lowMask(wb));
      if (has(FT_SELECT)) {
        Inst* sel = raw(Op::Select, w(Op::LtU, m, s), m);
        addArg(sel, s);
        return sel;
      }
      Inst* ov = w(Op::ShrL, s, k((i64)wb));
      return w(Op::And, w(Op::Or, s, w(Op::Neg, ov)), m);
    }
    // the sign as a value
    case Op::LtS: {
      if (i->ty != IT_W || i->args[1]->op != Op::Const || i->args[1]->imm || (i->imm && i->imm != W && i->imm != 32))
        return nullptr;
      for (Inst* u : i->users)
        if (u->op == Op::CondBr || u->op == Op::Select || u->op == Op::And || u->op == Op::Or || u->op == Op::Mul)
          return nullptr;
      bool half = i->imm && i->imm < W;
      Inst* _h0 = k(half ? 31 : W - 1);
      return w(Op::ShrL, half ? w(Op::And, a, k(0xffffffff)) : a, _h0);
    }
    case Op::Abs: {
      if (isVecTy(i->ty))
        return vecOp(M, i->op, i->ty) > 1 ? absLanes(a, i->ty) : nullptr;
      if (i->ty != IT_W || has(FT_ABS) || (i->aux && M.satAbs))
        return nullptr;
      if (has(FT_SELECT)) {
        Inst *c = w(Op::LtS, a, k(0)), *n = w(Op::Neg, a);
        Inst* sel = raw(Op::Select, c, n);
        addArg(sel, a);
        return sel;
      }
      Inst* s = w(Op::ShrA, a, k(W - 1));
      return w(Op::Sub, w(Op::Xor, a, s), s);
    }
    case Op::SMin:
    case Op::SMax:
    case Op::UMin:
    case Op::UMax: {
      if (isVecTy(i->ty))
        return vecOp(M, i->op, i->ty) > 1 ? extremeLanes(i) : nullptr;
      if (i->ty != IT_W || has(FT_MINMAX))
        return nullptr;
      Op cmpOp = i->op == Op::SMin || i->op == Op::SMax ? Op::LtS : Op::LtU;
      bool isMin = i->op == Op::SMin || i->op == Op::UMin;
      Inst *x = a, *y = i->args[1];
      if (x->op == Op::Const && y->op != Op::Const)
        std::swap(x, y);
      Inst *tv = isMin ? x : y, *fv = isMin ? y : x;
      // (unsigned ones where the signed order is the same)
      if (!has(FT_SELECT) && (cmpOp == Op::LtS || (unsignedBits(x) < W && unsignedBits(y) < W)))
        if (Inst* r = exactMinMax(x, y, isMin))
          return r;
      Inst* c = w(cmpOp, x, y);
      if (has(FT_SELECT)) {
        Inst* sel = raw(Op::Select, c, tv);
        addArg(sel, fv);
        return sel;
      }
      Inst* _h0 = w(Op::Neg, c);
      return w(Op::Xor, fv, w(Op::And, w(Op::Xor, tv, fv), _h0));
    }
    case Op::Load:
      if (oddSize(i))
        return loadBytes(a, i->size, false, i->sign, i->vol);
      if (!misaligned(i) || has(FT_MISALIGNED) || swappedLoad(i, next))
        return nullptr;
      return loadBytes(a, i->size, false, i->sign, i->vol);
    case Op::Mul: {
      if (i->ty != IT_W)
        return nullptr;
      Inst *x = i->args[0], *y = i->args[1];
      if (x->op == Op::Const || (y->zeroAbove == 1 && y->op != Op::Const))
        std::swap(x, y);
      // A bit times a word is a mask. Prefer a single shift or shifted add where possible.
      if (x->zeroAbove == 1 && y->zeroAbove == 1)
        return w(Op::And, x, y);
      bool bit = x->zeroAbove == 1 && (!has(FT_MUL) || (!M.size && (!M.latMul || M.latMul > 2 * M.latAlu)));
      if (y->op == Op::Const) {
        u64 c = (u64)y->imm & lowMask(W);
        if (Inst* r = bit && c ? mulConst(x, c, 1) : mulK(x, c))
          return r;
      }
      if (bit)
        return w(Op::And, w(Op::Neg, x), y);
      if (has(FT_MUL) || ownProduct() || (has(FT_MULSTEP) && fewSteps(x, y, W)))
        return nullptr;
      return mulCall(i->args[0], i->args[1]);
    }
    // square root, fused multiply-add and division without instructions:
    // the helpers, those of the target are its sequences for the operation
    // (vector lanes: the unit's)
    case Op::FSqrt:
    case Op::FMA:
    case Op::FDiv: {
      if (isVecTy(i->ty) || (i->op != Op::FMA && i->ty == IT_F128) || (i->op == Op::FMA ? hasFMA(M.features, i->ty) : has(i->op == Op::FSqrt ? FT_FSQRT : FT_FDIV)) ||
          (i->op == Op::FMA && i->aux && has(FT_MADD)))
        return nullptr;
      const char* h = floatHelper(i);
      if (S(f->name) == std::string_view(h))
        return nullptr;
      return call(h, i->ty, a, i->args.n > 1 ? i->args[1] : nullptr, i->args.n > 2 ? i->args[2] : nullptr);
    }
    // scalar FMin/FMax without native support for i->imm
    case Op::FMin:
    case Op::FMax: {
      if (isVecTy(i->ty) || i->ty == IT_F128 || hasFMinMax(M, (u8)i->imm))
        return nullptr;
      if (M.fast && (M.features & FT_FMINMAX) && M.fminmaxModes) {
        i->imm = hasFMinMax(M, FMM_ORD) ? FMM_ORD : hasFMinMax(M, FMM_NUM) ? FMM_NUM
                                                                           : FMM_IEEE;
        return nullptr;
      }
      if (i->imm == FMM_ORD && hasFMinMax(M, FMM_NUM) && isSafeFMinMaxNumConst(i->op, i->args[1])) {
        i->imm = FMM_NUM;
        return nullptr;
      }
      return fMinMax(i);
    }
    // rounding to integral values: the prelude's integer code per mode
    case Op::FRound: {
      if (isVecTy(i->ty) || (has(FT_FROUND) && M.froundModes >> i->imm & 1))
        return nullptr;
      const char* h = floatHelper(i);
      if (S(f->name) == std::string_view(h))
        return nullptr;
      return call(h, i->ty, a);
    }
    case Op::IToF:
      return i->sign || a->ty != IT_W || i->ty == IT_F128 || i->args.n != 1 || has(FT_UITOF) ? nullptr : uToF(i);
    case Op::FToI:
      return i->sign || i->ty != IT_W || a->ty == IT_F128 || i->imm != 0 || has(FT_UFTOI) ? nullptr : fToU(i);
    // without register moves: stored and loaded back through a stack slot
    case Op::Bitcast: {
      if (isVecTy(i->ty) || has(FT_FMOVE))
        return nullptr;
      u32 n = floatBits(isFloatTy(i->ty) ? i->ty : a->ty) / 8;
      Inst* s = raw(Op::Slot, nullptr, nullptr);
      s->imm = f->slots.n;
      f->slots.push(Slot{n, n});
      Inst* st = raw(Op::Store, s, a);
      st->ty = IT_VOID;
      st->size = (u8)n;
      Inst* l = raw(Op::Load, s, nullptr);
      l->ty = i->ty;
      l->size = (u8)n;
      if (M.level) {
        Inst* e = raw(Op::SlotEnd, nullptr, nullptr);
        e->ty = IT_VOID;
        e->imm = s->imm;
      }
      return l;
    }
    // without selects: branch-free mask arithmetic; simplify when an arm is 0
    // or a delta of the other, and use the sign bit directly for x <s 0
    case Op::Select: {
      if (i->ty != IT_W || has(FT_SELECT))
        return nullptr;
      Inst* c = isCmp(a->op) ? a : w(Op::Ne, a, k(0));
      Inst *t = i->args[1], *e = i->args[2];
      bool sign = c->op == Op::LtS && c->args[1]->op == Op::Const && !c->args[1]->imm && (!c->imm || c->imm == 32);
      auto mkMask = [&](bool inv) -> Inst* {
        if (sign) {
          Inst* x = c->args[0];
          bool w32 = c->imm == 32 || (W > 32 && x->op == Op::SExt && x->imm == 32);
          u32 sh = w32 ? 31 : W - 1;
          if (w32 && W > 32 && (x->op != Op::SExt || x->imm != 32)) {
            Inst* ext = raw(Op::SExt, x, nullptr);
            ext->imm = 32;
            x = ext;
          }
          Inst* m = w(Op::ShrA, x, k(sh));
          return inv ? w(Op::Xor, m, k(-1)) : m;
        }
        return inv ? w(Op::Add, c, k(-1)) : w(Op::Neg, c);
      };
      // c or d, of the 0 or 1 of d
      if (t->op == Op::Const && t->imm == 1 && unsignedBits(e) <= 1)
        return w(Op::Or, c, e);
      if (e->op == Op::Const && !e->imm)
        return w(Op::And, t, mkMask(false));
      if (t->op == Op::Const && !t->imm)
        return w(Op::And, e, mkMask(true));
      // an arm sign extended from 32 bits (as the other one is): its operation
      // computed, then the result extended
      auto inner = [&](Inst* x, Inst* other) {
        return W > 32 && x->op == Op::SExt && x->imm == 32 && signedBits(other) <= 32 ? x->args[0] : x;
      };
      auto outer = [&](Inst* r, bool ext) {
        if (ext && !(i->lowBits && i->lowBits <= 32)) {
          r = raw(Op::SExt, r, nullptr);
          r->imm = 32;
        }
        return r;
      };
      // x or -x: (x ^ m) - m, m all ones where negated
      auto negated = [&](Inst* n, Inst* x) {
        return (n->op == Op::Neg && n->args[0] == x) ||
               (n->op == Op::Sub && x->op == Op::Sub && n->args[0] == x->args[1] && n->args[1] == x->args[0]);
      };
      for (u32 inv = 0; inv < 2; inv++) {
        Inst *x = inv ? t : e, *n = inv ? e : t, *in = inner(n, x);
        if (!negated(in, x))
          continue;
        Inst* m = mkMask(inv);
        x = w(Op::Xor, x, m);
        return outer(!inv && !sign ? w(Op::Add, x, c) : w(Op::Sub, x, m), in != n);
      }
      Inst *p = c->args[0], *q = c->args[1];
      if ((c->op == Op::LtS || c->op == Op::LeS) && !c->imm && ((t == p && e == q) || (t == q && e == p)))
        if (Inst* r = exactMinMax(p, q, t == p))
          return r;
      auto deltaOp = [&](Inst* alt, Inst* base, bool inv) -> Inst* {
        Inst* full = alt;
        alt = inner(alt, base);
        Op op = alt->op;
        if (op != Op::Add && op != Op::Sub && op != Op::Or && op != Op::Xor)
          return nullptr;
        Inst* d = alt->args[0] == base                    ? alt->args[1]
                  : op != Op::Sub && alt->args[1] == base ? alt->args[0]
                                                          : nullptr;
        return d ? outer(w(op, base, w(Op::And, d, mkMask(inv))), alt != full) : nullptr;
      };
      if (Inst* r = deltaOp(t, e, false))
        return r;
      if (Inst* r = deltaOp(e, t, true))
        return r;
      Inst* _h1 = mkMask(false);
      return w(Op::Xor, e, w(Op::And, w(Op::Xor, t, e), _h1));
    }
    case Op::MulHU:
      if (i->ty == IT_W && !has(FT_MUL | FT_MULSTEP) && !ownProduct())
        return mulHU(a, i->args[1]);
      return nullptr;
    case Op::DivS:
    case Op::DivU:
    case Op::RemS:
    case Op::RemU:
      if (i->ty != IT_W)
        return nullptr;
      if (!has(FT_DIV))
        return divide(i);
      if (Inst* r = divFast(i))
        return r;
      if ((i->op == Op::RemS || i->op == Op::RemU) && !has(FT_REM))
        return expandRem(i);
      return nullptr;
    default: return nullptr;
    }
  }

  RIVR_NOINLINE void run() {
    dead.clear();
    if (!has(FT_MISALIGNED))
      for (Block* b : f->blocks)
        for (Inst* i : b->insts)
          if ((i->op == Op::Load || i->op == Op::Store) && !i->dead && provablyMisaligned(i))
            i->aux = 1;
    u32 nb = f->blocks.n;
    for (u32 bi = 0; bi < nb; bi++) {
      Block* b = f->blocks[bi];
      cur = b;
      out.clear();
      doubled.clear();
      orig.clear();
      for (Inst* i : b->insts)
        orig.push(i);
      for (u32 j = 0; j < orig.n; j++) {
        curIdx = j;
        Inst* i = orig[j];
        if (i->dead)
          continue;
        loc = i->loc;
        // without atomic operations the program runs on one processor: no fences
        if ((i->op == Op::Prefetch && !(M.features & (FT_PREFETCH | FT_PREFETCH_OP))) || (i->op == Op::AtomicRmw && i->ty == IT_VOID && !hasAtomics(M.features))) {
          dead.push(i);
          continue;
        }
        if (isFence(i)) {
          fence(fenceKind(i));
          dead.push(i);
          continue;
        }
        if (i->op == Op::MemSet || i->op == Op::MemCopy) {
          i64 clen = i->args[2]->op == Op::Const ? i->args[2]->imm : -1;
          if (!wantMemOp(M, i->op, clen)) {
            if (i->op == Op::MemSet)
              expandMemSet(i);
            else
              expandMemCopy(i);
            dead.push(i);
            continue;
          }
        }
        // a misaligned store as bytes, of a stored byte swap's operand reversed
        // unless the swap stays its operand's swapped load (the load's only user)
        if (i->op == Op::Store && ((misaligned(i) && !has(FT_MISALIGNED)) || oddSize(i))) {
          Inst* v = i->args[1];
          bool rev = v->op == Op::Bswap && v->imm == i->size * 8u && (has(FT_BSWAP) || swappedStores(v) || !swapLoad(v));
          storeBytes(i->args[0], rev ? v->args[0] : v, i->size, rev, i->vol);
          dead.push(i);
          continue;
        }
        if (i->op == Op::DbgValue) {
          i->bb = cur;
          out.push(i);
          continue;
        }
        u32 k = j + 1;
        while (k < orig.n && orig[k]->op == Op::DbgValue)
          k++;
        Inst* r = expand(i, k < orig.n ? orig[k] : nullptr);
        if (!r) {
          i->bb = cur;
          out.push(i);
          continue;
        }
        replaceAllUses(i, r);
        dead.push(i);
      }
      place();
    }
    if (dead.n) {
      sweep();
      irCleanup(f);
    }
  }
  // A byte swap that stayed for its swapped load or stores (FT_BSWAP_MEM) and
  // that the passes since took apart from them: expanded after all
  void loneSwaps() {
    dead.clear();
    Vec<Inst*> orig;
    auto lone = [](Inst* i) { return !i->dead && i->op == Op::Bswap && !swapLoad(i) && !swapStores(i); };
    for (Block* b : f->blocks) {
      bool any = false;
      for (Inst* i : b->insts)
        any |= lone(i);
      if (!any)
        continue;
      cur = b;
      out.clear();
      orig.clear();
      for (Inst* i : b->insts)
        orig.push(i);
      for (Inst* i : orig) {
        if (!lone(i)) {
          out.push(i);
          continue;
        }
        loc = i->loc;
        replaceAllUses(i, bswap(i->args[0], (u32)i->imm / 8));
        dead.push(i);
      }
      place();
    }
    if (dead.n) {
      sweep();
      irCleanup(f);
    }
  }
};

// Vectors of a unit in integer registers (VecUnit::words) as words of lanes
// (SWAR). Lane masks stay in sign form, the top bit of each true lane: a lane
// of d is nonzero where ((d & L) + L | d) has its top bit set, L the lanes'
// 0x7f.. (exact, no carries between lanes: Hacker's Delight, 2nd ed., 6-1).
// With ZBytes, byte masks that only masks, VAll and VFirst take are bits,
// bit j for lane j (by significance), set where the lane is false.
struct WordLanes : Expander {
  enum Form : u8 { WORD,
                   SIGN,
                   BITS };
  Vec<Inst*> rep;  // by id: the vector's word in its form
  Vec<u8> form;    // by id: Form
  WordLanes(IRModule& m, IRFunc* fn) : Expander(m, fn) {}

  static u32 laneBits(Inst* x) { return 8 * laneBytes(x->ty); }
  Inst* lanes(u32 lb, u64 v) { return k((i64)((v & lowMask(lb)) * (lowMask(W) / lowMask(lb)))); }
  Inst* top(u32 lb) { return lanes(lb, 1ull << (lb - 1)); }
  Inst* truth(u8 fm, u32 lb) { return fm == BITS ? k((i64)lowMask(W / 8)) : top(lb); }
  // the false lanes: set bits of the bits form, top bits of the sign form
  Inst* falseLanes(Inst* x, u8 fm) {
    if (fm == BITS)
      return as(x, BITS);
    Inst* t = top(laneBits(x));
    return w(Op::Xor, as(x, SIGN), t);
  }
  Inst* nonzero(Inst* d, u32 lb) {
    Inst* l = lanes(lb, lowMask(lb - 1));
    Inst* _h0 = top(lb);
    return w(Op::And, w(Op::Or, w(Op::Add, w(Op::And, d, l), l), d), _h0);
  }
  Inst* zeroBytes(Inst* d) { return w(Op::ZBytes, d); }
  // x's word in form fm: a sign mask's lanes all ones where set, any value's
  // nonzero lanes as a mask
  RIVR_NOINLINE Inst* as(Inst* x, u8 fm) {
    Inst* r = rep[x->id];
    u32 lb = laneBits(x);
    if (form[x->id] == fm)
      return r;
    if (fm == BITS)
      return zeroBytes(r);
    if (fm == SIGN)
      return nonzero(r, lb);
    return w(Op::Or, w(Op::Sub, r, w(Op::ShrL, r, k(lb - 1))), r);
  }

  RIVR_NOINLINE Inst* lower(Inst* x) {
    Inst* a = x->args.n ? x->args[0] : nullptr;
    Inst* b = x->args.n > 1 ? x->args[1] : nullptr;
    u8 fm = isVecTy(x->ty) ? form[x->id] : (u8)WORD;
    u32 lb = laneBits(x->op == Op::VAll || x->op == Op::VFirst ? a : x);
    switch (x->op) {
    case Op::VLoad:
    case Op::VStore: {
      Inst* m = x->op == Op::VLoad ? raw(Op::Load, a, nullptr) : raw(Op::Store, a, as(b, WORD));
      m->ty = x->op == Op::VLoad ? (u8)IT_W : (u8)IT_VOID;
      m->size = W / 8;
      m->tc = x->tc;
      return m;
    }
    case Op::VSplat: {
      if (a->op == Op::Const)
        return lanes(lb, (u64)a->imm);
      Inst* v = w(Op::And, a, k((i64)lowMask(lb)));
      for (u32 s = lb; s < W; s *= 2)
        v = w(Op::Or, v, w(Op::Shl, v, k(s)));
      return v;
    }
    case Op::SExt:
    case Op::ZExt: return as(a, fm);
    case Op::Not: {
      if (fm == WORD)
        return w(Op::Not, rep[a->id]);
      Inst* t = truth(fm, lb);
      return w(Op::Xor, as(a, fm), t);
    }
    case Op::And:
    case Op::Or:
    case Op::Xor: {
      // bits: false where either (and) or both (or) are, xor where they are the same
      Op op = fm != BITS || x->op == Op::Xor ? x->op : x->op == Op::And ? Op::Or
                                                                        : Op::And;
      Inst* _h0 = as(b, fm);
      Inst* r = w(op, as(a, fm), _h0);
      return fm == BITS && x->op == Op::Xor ? w(Op::Xor, r, truth(fm, lb)) : r;
    }
    case Op::Eq:
    case Op::Ne: {
      Inst* _h1 = as(b, WORD);
      Inst* d = w(Op::Xor, as(a, WORD), _h1);
      Inst* ne = fm == BITS ? zeroBytes(d) : nonzero(d, lb);
      return x->op == Op::Ne ? ne : w(Op::Xor, ne, truth(fm, lb));
    }
    // the false lanes among the first n (all without n); the first in memory
    // order: the low one, the high one big endian
    case Op::VAll:
    case Op::VFirst: {
      u8 af = form[a->id] == BITS ? (u8)BITS : (u8)SIGN;
      u32 n = (u32)x->imm, nl = W / lb, eb = af == BITS ? 1 : lb;
      Inst* fl = falseLanes(a, af);
      if (n && n < nl)
        fl = w(Op::And, fl, k((i64)(M.bigEndian ? lowMask(nl * eb) & ~lowMask((nl - n) * eb) : lowMask(n * eb))));
      if (x->op == Op::VAll)
        return w(Op::Eq, fl, k(0));
      Inst* c = raw(M.bigEndian ? Op::Clz : Op::Ctz, fl, nullptr);
      c->imm = nl * eb;
      return w(Op::ShrL, c, k(__builtin_ctz(eb)));
    }
    default: fatal("internal: no word form of vector '%s'", opName(x->op));
    }
  }

  static bool vectorOp(Inst* x) { return isVecTy(x->ty) || x->op == Op::VStore || x->op == Op::VAll || x->op == Op::VFirst; }
  static bool maskOp(Op op) {
    return op == Op::Eq || op == Op::Ne || op == Op::Not || op == Op::And || op == Op::Or || op == Op::Xor || op == Op::SExt ||
           op == Op::ZExt || op == Op::Phi;
  }

  // masks: compares, and logic and phis of masks only; bits: byte masks
  // whose users are VAll, VFirst and such masks (both greatest fixpoints)
  RIVR_NOINLINE void forms(const Vec<Inst*>& vs) {
    for (bool again = true; again;) {
      again = false;
      for (Inst* x : vs) {
        if (!form[x->id] || x->op == Op::Eq || x->op == Op::Ne)
          continue;
        for (Inst* a : x->args)
          if (!form[a->id]) {
            form[x->id] = WORD;
            again = true;
            break;
          }
      }
    }
    if (!has(FT_ZBYTES))
      return;
    for (Inst* x : vs)
      if (form[x->id] && x->ty == IT_V8)
        form[x->id] = BITS;
    for (bool again = true; again;) {
      again = false;
      for (Inst* x : vs) {
        if (form[x->id] != BITS)
          continue;
        for (Inst* u : x->users)
          if (!u->dead && u->op != Op::DbgValue && u->op != Op::VAll && u->op != Op::VFirst &&
              (form[u->id] != BITS || u->op == Op::Eq || u->op == Op::Ne)) {
            form[x->id] = SIGN;
            again = true;
            break;
          }
      }
    }
  }

  void run() {
    rep.assign(f->nextId, nullptr);
    form.assign(f->nextId, WORD);
    Vec<Inst*> vs;
    for (Block* bb : f->blocks)
      for (Inst* x : bb->insts)
        if (!x->dead && isVecTy(x->ty)) {
          vs.push(x);
          form[x->id] = maskOp(x->op) ? SIGN : WORD;
        }
    if (!vs.n)
      return;
    forms(vs);
    const Vec<Block*>& rpo = irRPO(f);
    Vec<Inst*> phis;
    for (Block* bb : rpo) {
      cur = bb;
      out.clear();
      orig.clear();
      for (Inst* x : bb->insts)
        orig.push(x);
      for (Inst* x : orig) {
        if (x->dead)
          continue;
        if (!vectorOp(x)) {
          bool vecDbg = false;
          for (Inst* a : x->args)
            vecDbg |= x->op == Op::DbgValue && isVecTy(a->ty);
          if (vecDbg)
            dead.push(x);
          else
            out.push(x);
          continue;
        }
        loc = x->loc;
        Inst* r;
        if (x->op == Op::Phi) {
          r = mk(Op::Phi, IT_W);
          phis.push(x);
        } else {
          r = lower(x);
        }
        if (isVecTy(x->ty))
          rep[x->id] = r;
        else if (x->op != Op::VStore)
          replaceAllUses(x, r);
        dead.push(x);
      }
      place();
    }
    // phi operands in the phi's form, converted at the end of the predecessor
    for (Inst* x : phis)
      for (u32 j = 0; j < x->args.n; j++) {
        Block* pred = x->bb->preds[j];
        cur = pred;
        loc = pred->term()->loc;
        out.clear();
        addArg(rep[x->id], as(x->args[j], form[x->id]));
        for (Inst* y : out)
          pred->insts.insert(pred->insts.n - 1, y);
      }
    sweep();
    irCleanup(f);
  }
};

}  // namespace

RIVR_NOINLINE bool swapLoad(Inst* s) {
  Inst* a = s->args[0];
  if (a->op != Op::Load || a->vol || a->ty != IT_W || a->size * 8u != s->imm || a->bb != s->bb)
    return false;
  if (irSoleUser(a) != s)
    return false;
  // the load can move to its swap: nothing between them writes memory
  bool after = false;
  for (Inst* x : a->bb->insts) {
    if (x == s)
      return after;
    if (x == a)
      after = true;
    else if (after && !x->dead && x->op != Op::DbgValue && !isPure(x))
      return false;
  }
  return false;
}

bool swapStores(Inst* s) {
  bool any = false;
  for (Inst* u : s->users) {
    if (u->op == Op::DbgValue)
      continue;
    if (u->op != Op::Store || u->vol || u->args[1] != s || u->args[0] == s || u->size * 8u != s->imm)
      return false;
    any = true;
  }
  return any;
}

const char* floatHelper(const Inst* i) {
  static const char* const names[][2] = {{"__rv_sqrt", "__rv_sqrtf"}, {"__rv_fma", "__rv_fmaf"}, {"__rv_fdiv", "__rv_fdivf"}};
  static const char* const rounds[FR_COUNT][2] = {
      {"__rv_trunc", "__rv_truncf"}, {"__rv_floor", "__rv_floorf"}, {"__rv_ceil", "__rv_ceilf"}, {"__rv_round", "__rv_roundf"}, {"__rv_rint", "__rv_rintf"}};
  return (i->op == Op::FRound ? rounds[i->imm] : names[i->op == Op::FSqrt ? 0 : i->op == Op::FMA ? 1
                                                                                                 : 2])[i->ty == IT_F32];
}

// the operations of the select's mask form above: its own, in mask those of the mask that selects of c share
u32 maskSelectOps(const Inst* c, const Inst* t, const Inst* e, u32& mask) {
  auto zero = [](const Inst* x) { return x->op == Op::Const && !x->imm; };
  auto delta = [](const Inst* alt, const Inst* base) {
    return (alt->op == Op::Add || alt->op == Op::Sub || alt->op == Op::Or || alt->op == Op::Xor) &&
           (alt->args[0] == base || (alt->op != Op::Sub && alt->args[1] == base));
  };
  mask = c->op == Op::LtS && zero(c->args[1]) ? 1 : 2;
  return zero(t) || zero(e) || delta(t, e) || delta(e, t) ? 1 : 3;
}

bool expandCalls(const IRModule& m, const Inst* i) {
  // f16 without conversion instructions: the soft prelude's (comp/half.cc)
  bool half = i->ty == IT_F16 || (i->args.n && i->args[0]->ty == IT_F16);
  if (half && !(m.features & (FT_F16 | FT_F16CVT)) && i->op >= Op::FAdd && i->op <= Op::FRound)
    return true;
  switch (i->op) {
  case Op::Mul: return i->ty == IT_W && !(m.features & FT_MUL) && !((m.features & FT_MULSTEP) && fewSteps(i->args[0], i->args[1], m.wordBits));
  case Op::FSqrt: return !isVecTy(i->ty) && i->ty != IT_F128 && !(m.features & FT_FSQRT);  // (of 80 bits: the FPU's)
  case Op::FMA: return !isVecTy(i->ty) && !hasFMA(m.features, i->ty) && !(i->aux && (m.features & FT_MADD));
  case Op::FDiv: return !isVecTy(i->ty) && !(m.features & FT_FDIV);
  case Op::FRound: return !isVecTy(i->ty) && (!(m.features & FT_FROUND) || !(m.froundModes >> i->imm & 1));
  case Op::DivS:
  case Op::DivU: return i->ty == IT_W && !(m.features & FT_DIV);
  case Op::RemS:
  case Op::RemU: return i->ty == IT_W && (!(m.features & FT_DIV) || !(m.features & (FT_REM | FT_MUL)));
  default: return false;
  }
}

u32 vecOp(const IRModule& m, Op op, u8 ty) {
  u32 c = m.vec.caps[ty - IT_V8];
  auto has = [&](u32 need) { return (c & need) == need; };
  switch (op) {
  case Op::RotL:
  case Op::RotR: return has(VC_ROT) ? 1 : has(VC_SHL | VC_SHRL | VC_LOGIC) ? 3
                                                                           : 0;
  case Op::Abs:
    if (has(VC_ABS) || !has(VC_ADD))
      return has(VC_ABS);
    return c & (VC_SMIN | VC_UMIN) ? 2 : has(VC_LOGIC | VC_SHRA) ? 3
                                     : has(VC_LOGIC | VC_LT)     ? 4
                                                                 : 0;
  case Op::SMin:
  case Op::SMax: return has(VC_SMIN) ? 1 : has(VC_LT | VC_LOGIC) ? 4
                                                                 : 0;
  case Op::UMin:
  case Op::UMax: return has(VC_UMIN) ? 1 : has(VC_LTU | VC_LOGIC) ? 4
                                       : has(VC_LT | VC_LOGIC)    ? 7
                                                                  : 0;
  default: return 0;
  }
}

void expand(IRModule& m, IRFunc* f) {
  alignSlots(m, f);
  expandHalf(m, f);
  lowerSwitches(m, f);
  lowerWordVectors(m, f);
  Expander e(m, f);
  e.run();
}

// the stack pointer, below which a call's arguments lie, aligned around the
// calls with arguments there
static void alignCalls(IRModule& m, IRFunc* f, u32 align) {
  for (Block* b : f->blocks)
    for (u32 j = 0; j < b->insts.n; j++) {
      Inst* i = b->insts[j];
      if (i->dead || (i->op != Op::Call && i->op != Op::CallInd) ||
          !(i->op == Op::Call ? m.funcs[(u32)i->imm]->abi : m.sigs[(u32)i->imm]).argStack)
        continue;
      auto put = [&](Op op, u8 ty) {
        Inst* x = f->newInst(op, ty, b, i->loc);
        b->insts.insert(j++, x);
        return x;
      };
      Inst *sp = put(Op::StackSave, IT_W), *k = put(Op::Const, IT_W), *to = put(Op::And, IT_W);
      k->imm = -(i64)align;
      addArg(to, sp);
      addArg(to, k);
      addArg(put(Op::StackRestore, IT_VOID), to);
      for (j++; j < b->insts.n && b->insts[j]->op == Op::CallRes;)
        j++;
      addArg(put(Op::StackRestore, IT_VOID), sp);
      j--;
    }
}

// slots aligned beyond the types' 8 bytes and what the frames keep: grown by
// the difference, their address rounded up at run time (with alloca the frame
// is not realigned). Where the address does not escape nothing can tell.
void alignSlots(IRModule& m, IRFunc* f) {
  u32 keep = m.stackAlign, lim = f->hasAlloca ? std::max(keep, 8u) : m.slotAlign;
  Vec<u32> want;
  want.resize(f->slots.n);
  Vec<u8> seen;
  seen.resize(f->slots.n);
  for (Block* b : f->blocks)
    for (Inst* i : b->insts)
      if (!i->dead && i->op == Op::Slot && f->slots[(u32)i->imm].align > lim)
        seen[(u32)i->imm] |= addressEscapes(i) ? 2 : 1;
  bool any = false;
  u32 args = 0;  // the alignment calls want of their stack arguments
  for (u32 k = 0; k < f->slots.n; k++) {
    Slot& s = f->slots[k];
    if (seen[k] == 1)
      s.align = lim;
    want[k] = s.align > lim ? s.align : 0;
    if (want[k] && !s.size) {
      args = std::max(args, s.align);
      s.align = keep;
    } else if (want[k]) {
      s.size += s.align - keep;
      s.align = keep;
      any = true;
    }
  }
  if (args)
    alignCalls(m, f, args);
  if (!any)
    return;
  for (Block* b : f->blocks)
    for (u32 j = 0; j < b->insts.n; j++) {
      Inst* i = b->insts[j];
      if (i->dead || i->op != Op::Slot || !want[(u32)i->imm])
        continue;
      i64 a = want[(u32)i->imm];
      Inst *c = f->newInst(Op::Const, IT_W, b, i->loc), *t = f->newInst(Op::Add, IT_W, b, i->loc);
      Inst *n = f->newInst(Op::Const, IT_W, b, i->loc), *r = f->newInst(Op::And, IT_W, b, i->loc);
      c->imm = a - 1;
      n->imm = -a;
      replaceAllUses(i, r);
      addArg(t, i);
      addArg(t, c);
      addArg(r, t);
      addArg(r, n);
      Inst* seq[] = {c, t, n, r};
      for (Inst* x : seq)
        b->insts.insert(++j, x);
    }
  // the variable's offset in its slot is known at run time only
  for (DbgVar& v : f->dbgVars)
    if (v.slot >= 0 && want[(u32)v.slot])
      v.slot = -1;
}

void lowerWordVectors(IRModule& m, IRFunc* f) {
  if (m.vec.words) {
    WordLanes l(m, f);
    l.run();
  }
}

// the products induction variables were reduced to after the expansion
void expandProducts(IRModule& m, IRFunc* f) {
  if (m.features & FT_MUL)
    return;
  for (Block* b : f->blocks)
    for (Inst* i : b->insts)
      if (!i->dead && i->op == Op::Mul && expandCalls(m, i)) {
        Expander e(m, f);
        e.run();
        return;
      }
}

void expandLoneSwaps(IRModule& m, IRFunc* f) {
  if ((m.features & FT_BSWAP) || !(m.features & FT_BSWAP_MEM))
    return;
  Expander e(m, f);
  e.loneSwaps();
}

// The constant of x & c, x | c, x ^ c, x + c and x * c, of whose bits only those
// below b matter (the users' demanded bits; of a mask also x's known zero
// high bits), becomes the one of the target's lowest immediate cost among
// those with the same low b bits: zero, one or sign filled above.
void shrinkConstants(IRModule& m, IRFunc* f) {
  u32 W = m.wordBits;
  auto cost = [&](Op op, u64 v) { return m.cost ? m.cost->immCost(op, canonW((i64)v, W)) : 1; };
  bool any = false;
  Vec<u8> seen;
  for (Block* bb : f->blocks)
    for (u32 j = 0; j < bb->insts.n; j++) {
      Inst* i = bb->insts[j];
      bool andOp = i->op == Op::And;
      if (i->dead || i->ty != IT_W || !(andOp || i->op == Op::Or || i->op == Op::Xor || i->op == Op::Add || i->op == Op::Mul))
        continue;
      Inst *x = i->args[0], *c = i->args[1];
      if (c->op != Op::Const || x->op == Op::Const)
        continue;
      // the bits that matter: those users read, of a mask those x may have set
      // x's known zeros only below the bits its users read: above them the
      // backend leaves x's register undefined (Alpha's ldl for an unsigned load)
      u32 b = i->lowBits ? i->lowBits : W;
      if (andOp && unsignedBits(x, W) < b && (!x->lowBits || x->lowBits >= b))
        b = unsignedBits(x, W);
      if (b >= W)
        continue;
      u64 care = lowMask(b), v = (u64)c->imm & lowMask(W), best = v;
      u64 cand[] = {v & care, (v | ~care) & lowMask(W), (u64)extConst((i64)v, b, true) & lowMask(W)};
      for (u64 k : cand)
        if (cost(i->op, k) < cost(i->op, best))
          best = k;
      // all bits that matter kept, or none changed
      if ((andOp && (best | ~care) == ~0ull) ||
          (!andOp && i->op != Op::Mul && !(best & care)) ||
          (i->op == Op::Mul && (best & care) == 1)) {
        if (i->lowBits && f->dbgVars.n)
          dropMarkers(f, i, i->lowBits, seen);
        replaceAllUses(i, x);
        any = true;
        continue;
      }
      if (i->op == Op::Mul && !(best & care)) {
        if (i->lowBits && f->dbgVars.n)
          dropMarkers(f, i, i->lowBits, seen);
        Inst* z = f->newConst(0, IT_W, bb, i->loc);
        bb->insts.insert(j++, z);
        replaceAllUses(i, z);
        any = true;
        continue;
      }
      if (best == v)
        continue;
      // keep a shared constant unless the shrunk value folds as an immediate
      if (cost(i->op, best) > 0) {
        bool shared = false;
        for (Inst* u : c->users)
          if (u != i && !u->dead && u->op != Op::DbgValue) {
            shared = true;
            break;
          }
        if (shared)
          continue;
      }
      if (i->lowBits && f->dbgVars.n)
        dropMarkers(f, i, i->lowBits, seen);
      Inst* k = f->newConst(canonW((i64)best, W), IT_W, bb, i->loc);
      bb->insts.insert(j++, k);
      removeUser(c, i);
      i->args[1] = k;
      k->users.push(i);
      irEpoch++;
      any = true;
    }
  irCleanup(f);
  // the results' bits above those that matter changed, and so what follows
  // from them: the known zero bits again
  if (any)
    knownZeros(m, f);
}

// Add with carry and subtract with borrow (FT_CARRY) from the carry of the
// legalized wide sums: (a + b) + (s <u y) for s = x + y is AddC(a, b, s), (a - b) -
// (x <u y) for s = x - y is SubC(a, b, s); right after s, which moves down
// to its user when a or b come later. x - k that became x + -k is a
// subtraction again (the add's carry is no borrow)
void formCarries(IRModule& m, IRFunc* f) {
  if (!(m.features & FT_CARRY))
    return;
  u32 W = m.wordBits;
  bool any = false;
  Vec<u32> instPos;
  for (Block* bb : f->blocks) {
    // indices, those from 'exact' on without the 'more' instructions made since
    u32 exact = 0, more = 0;
    auto syncPos = [&](u32 from, u32 to) {
      if (instPos.n < f->nextId)
        instPos.resize(f->nextId);
      for (u32 k = from; k < to; k++)
        instPos[bb->insts[k]->id] = k;
    };
    auto posOf = [&](Inst* x) {
      u32 p = instPos[x->id];
      return p < exact && bb->insts[p] == x ? p : p + more;
    };
    syncPos(0, bb->insts.n);
    for (u32 j = 0; j < bb->insts.n; j++) {
      Inst *c = bb->insts[j], *s = nullptr;
      bool eq0 = c->op == Op::Eq && c->args[1]->op == Op::Const && !c->args[1]->imm;
      if (c->dead || (!eq0 && c->op != Op::LtU) || c->imm || c->ty != IT_W)
        continue;
      Inst* u = irSoleUser(c);
      if (!u || u->bb != bb || u->ty != IT_W || (u->op != Op::Add && u->op != Op::Sub) || u->args[0] == u->args[1] ||
          (u->op == Op::Sub && u->args[1] != c))
        continue;
      Inst *x = c->args[0], *y = c->args[1];
      auto isY = [&](Inst* v) { return eq0 ? v->op == Op::Const && canonW(v->imm, W) == 1 : v == y; };
      i64 yImm = eq0 ? 1 : (y->op == Op::Const ? canonW(y->imm, W) : 0);
      bool yConst = eq0 || (y->op == Op::Const && yImm);
      bool sub = false, negK = false;
      if (x->op == Op::Add && x->bb == bb && (isY(x->args[0]) || isY(x->args[1]))) {
        s = x;
      } else if (u->op == Op::Sub) {
        sub = true;
        // x - y, among the users of the one that has fewer
        Inst* few = !eq0 && y->users.n < x->users.n ? y : x;
        for (u32 k = 0; !s && k < few->users.n; k++) {
          Inst* w = few->users[k];
          if (!w->dead && w->op == Op::Sub && w->bb == bb && w->args[0] == x && isY(w->args[1]))
            s = w;
        }
        for (u32 k = 0; !s && yConst && k < x->users.n; k++) {
          Inst* w = x->users[k];
          if (!w->dead && w->op == Op::Add && w->bb == bb && w->args[0] == x && w->args[1]->op == Op::Const &&
              canonW((i64)(0 - (u64)yImm), W) == canonW(w->args[1]->imm, W))
            s = w, negK = true;
        }
      }
      if (!s || u->op != (sub ? Op::Sub : Op::Add) || s->ty != IT_W)
        continue;
      for (Inst* w : s->users)
        u = w->op == Op::AddC || w->op == Op::SubC ? nullptr : u;
      if (!u)
        continue;
      Inst *p = u->args[u->args[0] == c ? 1 : 0], *a = p, *b = nullptr;
      if (p->op == u->op && p->bb == bb && p->ty == IT_W && irSoleUser(p) == u) {
        a = p->args[0];
        b = p->args[1];
      }
      u32 P = posOf(s), Q = posOf(u), dirtyP = P, n = bb->insts.n;
      bool up = P < Q, down = P < Q;
      for (Inst* o : {a, b})
        up &= !o || o->bb != bb || posOf(o) < P;
      for (Inst* w : s->users)
        down &= w == c || w->dead || w->op == Op::DbgValue || w->bb != bb || posOf(w) > Q;
      if (!up && !down)
        continue;
      if (Q >= exact) {
        syncPos(exact, Q + 1);
        exact = Q + 1;
      }
      if (!up) {
        bb->insts.erase(P);
        bb->insts.insert(--Q, s);
        // s's debug markers move along behind it
        for (u32 k = Q; k-- > P;) {
          Inst* d = bb->insts[k];
          bool of = false;
          for (Inst* o : d->args)
            of |= o == s;
          if (d->op != Op::DbgValue || !of)
            continue;
          bb->insts.erase(k);
          bb->insts.insert(Q--, d);
        }
        P = Q;
      }
      auto konst = [&](i64 v) {
        Inst* k = f->newConst(v, IT_W, bb, u->loc);
        bb->insts.insert(P++, k);
        return k;
      };
      if (!b)
        b = konst(0);
      if (negK) {
        Inst* k = konst(yImm);
        removeUser(s->args[1], s);
        s->op = Op::Sub;
        s->args[1] = k;
        k->users.push(s);
      }
      Inst* r = f->emitAt(bb, P + 1, sub ? Op::SubC : Op::AddC, IT_W, u->loc, a, b, s);
      r->lowBits = u->lowBits;
      replaceAllUses(u, r);
      n = bb->insts.n - n;
      exact += n;
      more += n;
      syncPos(dirtyP < Q ? dirtyP : Q, exact);
      any = true;
      if (up && P < j)
        j = P;
      else if (!up && dirtyP < j)
        j = instPos[c->id];
    }
  }
  if (any)
    irCleanup(f);
}

// A compare of two word pairs as legalization builds it, hi < || (hi == &&
// lo < or <=), in the shapes simplification leaves of it
struct WideCmp {
  Inst *al, *bl, *ah, *bh, *ne, *low, *hi;  // hi: the high words' <, null for an And alone
  bool sign, le;
};
static bool wordCmp(Inst* c, Op op) { return c->op == op && !c->imm && c->ty == IT_W && c->args[0]->ty == IT_W; }
static bool isZero(Inst* x) { return x->op == Op::Const && x->ty == IT_W && !x->imm; }
static bool sameWord(Inst* x, Inst* y) { return x == y || (x->op == Op::Const && y->op == Op::Const && x->ty == y->ty && x->imm == y->imm); }
// the low words' part: <, <=, and those with 0 that became != 0 and == 0
static bool lowCmp(Inst* l, WideCmp& w) {
  bool lt = wordCmp(l, Op::LtU), ne = wordCmp(l, Op::Ne) && isZero(l->args[1]);
  if (!lt && !ne && !wordCmp(l, Op::LeU) && !(wordCmp(l, Op::Eq) && isZero(l->args[1])))
    return false;
  w.al = l->args[ne];
  w.bl = l->args[!ne];
  w.le = !lt && !ne;
  w.low = l;
  return true;
}
// 0 <u x is x != 0 (ne, which absorbs the And's x == 0), x <u 0 never holds
// (an And alone, x:al < 0:bl), and x <s 0 || (x | al) == 0 is x:al <= 0
static bool wideCmp(Inst* o, WideCmp& w) {
  if (o->ty != IT_W || (o->op != Op::Or && o->op != Op::And))
    return false;
  w.ne = w.hi = nullptr;
  for (u32 k = 0; k < 2; k++) {
    Inst *h = o->args[k], *x = o->args[1 - k];
    if (o->op == Op::And) {
      if (!wordCmp(h, Op::Eq) || !isZero(h->args[1]) || !lowCmp(x, w))
        continue;
      w.ah = h->args[0];
      w.bh = h->args[1];
      w.sign = false;
      return true;
    }
    bool ne = wordCmp(h, Op::Ne) && isZero(h->args[1]);
    if (!ne && !wordCmp(h, Op::LtS) && !wordCmp(h, Op::LtU))
      continue;
    w.ah = h->args[ne];
    w.bh = h->args[!ne];
    w.sign = h->op == Op::LtS;
    if (ne && lowCmp(x, w))
      return true;
    for (u32 j = 0; j < 2 && x->op == Op::And; j++) {
      Inst* e = x->args[j];
      if (wordCmp(e, Op::Eq) && ((sameWord(e->args[0], w.ah) && sameWord(e->args[1], w.bh)) || (sameWord(e->args[0], w.bh) && sameWord(e->args[1], w.ah))) &&
          lowCmp(x->args[1 - j], w)) {
        w.ne = ne ? h : nullptr;
        w.hi = h;
        return true;
      }
    }
    Inst* r = wordCmp(x, Op::Eq) && isZero(x->args[1]) && w.sign && isZero(w.bh) ? x->args[0] : nullptr;
    if (r && r->op == Op::Or && (r->args[0] == w.ah || r->args[1] == w.ah)) {
      w.al = r->args[r->args[0] == w.ah];
      w.bl = w.bh;
      w.le = true;
      return true;
    }
  }
  return false;
}

// The compares of word pairs as LtC (FT_CARRY), whatever else uses their
// parts: a <= b is !(b < a), and a constant low word becomes the
// subtrahend, a <= k as a < k + 1, k < b as !(b < k + 1). On every target
// unsigned a < 1 is (al | ah) == 0, and without the chain 0 <u ah absorbs;
// other compares then take three compares, an Or and a last compare
void formWideCompares(IRModule& m, IRFunc* f) {
  u32 W = m.wordBits;
  bool any = false;
  WideCmp w;
  for (Block* bb : f->blocks)
    for (u32 j = 0; j < bb->insts.n; j++) {
      Inst* o = bb->insts[j];
      if (o->dead || !wideCmp(o, w))
        continue;
      // an And its Or takes
      bool part = false;
      for (Inst* u : o->users)
        part |= !u->dead && u->op == Op::Or && o->op == Op::And && wideCmp(u, w);
      if (part || !wideCmp(o, w))
        continue;
      Inst* k = w.le ? w.bl : w.al;
      bool inc = k->op == Op::Const && ((u64)k->imm & lowMask(W)) != lowMask(W), swap = w.le != inc;
      Inst *xl = swap ? w.bl : w.al, *xh = swap ? w.bh : w.ah, *yh = swap ? w.ah : w.bh, *r;
      if (inc && !k->imm && !w.sign && isZero(yh)) {
        Inst* x = f->emitAt(bb, j++, Op::Or, IT_W, o->loc, xl, xh);
        r = f->emitAt(bb, j++, swap ? Op::Ne : Op::Eq, IT_W, o->loc, x, yh);
      } else if (!(m.features & FT_CARRY) || (w.sign && !(m.features & FT_CARRY_SIGN))) {
        auto word = [](Inst* x) { return x->op != Op::Const || isZero(x); };
        if (w.ne) {
          r = f->emitAt(bb, j++, Op::Or, IT_W, o->loc, w.ne, w.low);
        } else if (o->op == Op::And) {
          r = f->emitAt(bb, j++, Op::LtU, IT_W, o->loc, w.ah, w.low);
        } else if ((m.features & FT_CARRY) || !w.hi || !word(w.ah) || !word(w.bh)) {
          continue;
        } else {
          // a < b is !(bh < ah) && (ah < bh || al < bl), of bits gt <u x; a <= b is !(b < a)
          Inst* gt = f->emitAt(bb, j++, w.hi->op, IT_W, o->loc, w.bh, w.ah);
          Inst* low = w.le ? f->emitAt(bb, j++, Op::LtU, IT_W, o->loc, w.bl, w.al) : w.low;
          Inst* x = f->emitAt(bb, j++, Op::Or, IT_W, o->loc, w.le ? gt : w.hi, low);
          r = f->emitAt(bb, j++, w.le ? Op::LeU : Op::LtU, IT_W, o->loc, w.le ? x : gt, w.le ? w.hi : x);
        }
      } else {
        if (inc) {
          k = f->newConst(canonW((i64)((u64)k->imm + 1), W), IT_W, bb, o->loc);
          bb->insts.insert(j++, k);
        } else {
          k = swap ? w.al : w.bl;
        }
        r = f->emitAt(bb, j++, Op::LtC, IT_W, o->loc, xl, k);
        addArg(r, xh);
        addArg(r, yh);
        r->sign = w.sign;
        r->imm = swap;
      }
      r->lowBits = o->lowBits;
      r->zeroAbove = o->zeroAbove;
      replaceAllUses(o, r);
      any = true;
    }
  if (any)
    irCleanup(f);
}

void misalignedFloats(IRModule& M, IRFunc* f) {
  auto wide = [](Inst* i) { return !i->dead && i->aux == 1 && (i->op == Op::Load || i->op == Op::Store); };
  Rewriter r(M, f);
  for (Block* b : f->blocks) {
    bool any = false;
    for (Inst* i : b->insts)
      any |= wide(i) && isFloatTy(i->op == Op::Load ? i->ty : i->args[1]->ty);
    if (!any)
      continue;
    r.cur = b;
    r.out.clear();
    for (Inst* i : b->insts) {
      r.loc = i->loc;
      u8 ty = !wide(i) ? (u8)IT_W : i->op == Op::Load ? i->ty
                                                      : i->args[1]->ty;
      u8 ity = i->size * 8u > M.wordBits ? IT_I64 : IT_W;
      if (isFloatTy(ty) && i->op == Op::Store) {
        Inst* v = r.mk(Op::Bitcast, ity, i->args[1]);
        removeUser(i->args[1], i);
        i->args.n = 1;
        addArg(i, v);
      }
      r.out.push(i);
      if (isFloatTy(ty) && i->op == Op::Load) {
        Inst* v = r.mk(Op::Bitcast, ty);
        replaceAllUses(i, v);
        addArg(v, i);
        i->ty = ity;
      }
    }
    r.place();
  }
}

u32 crc32Table(IRModule& M, bool castagnoli) {
  Sym nm = strtab.intern(castagnoli ? ".Lcrc32_c" : ".Lcrc32_ieee");
  u32 gi = findGlobal(M, nm);
  if (gi != ~0u)
    return gi;
  Global& g = M.globals.add();
  g.name = nm;
  g.align = 4;
  g.size = 1024;
  u32 poly = castagnoli ? 0x82f63b78u : 0xedb88320u;
  for (u32 idx = 0; idx < 256; idx++) {
    u32 c = idx;
    for (u32 b = 0; b < 8; b++)
      c = (c >> 1) ^ ((c & 1) ? poly : 0u);
    for (u32 k = 0; k < 4; k++)
      g.data.push((u8)(c >> (8 * (M.bigEndian ? 3 - k : k))));
  }
  if (M.escapes.n)
    M.escapes.push((u8)0);
  return M.globals.n - 1;
}
