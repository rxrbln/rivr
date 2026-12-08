// rivr - SSA optimizations
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// -O1 iterates to a fixpoint: constant folding and algebraic simplification,
// folding of constant branches, merging of straight-line blocks, dominator
// based common subexpression elimination, hoisting of what both sides of a
// branch compute, removal of extensions whose users only read low bits, and
// dead code removal by irCleanup. Then element-wise
// loops become vector loops (comp/vectorize.cc), repeated loads of a block
// are removed, and byte loads and stores of consecutive addresses combine
// into wide accesses. Instructions move only to the end of a loop preheader
// (loop-invariant code motion), so the order constraints of the
// backends (phis first, CallRes right after its call) stay intact.
#include "simplify.h"

namespace {

struct Opt {
  IRModule& M;
  IRFunc* f;
  bool changed = false;
  bool expanded = false;

  Opt(IRModule& m, IRFunc* fn) : M(m), f(fn) {}
  bool stale = false;  // unrollLoops: the CFG changed since its analyses
  // -Os and -O1: no transformations that copy code
  bool lean() const { return M.size || M.level < 2; }

  static bool isC(Inst* i) { return i->op == Op::Const; }
  static bool isK(Inst* i, i64 v) { return isC(i) && !isFloatTy(i->ty) && i->imm == v; }

  void kill(Inst* i) {
    for (Inst* a : i->args)
      removeUser(a, i);
    i->args.clear();
    i->dead = true;
    irEpoch++;
    changed = true;
  }
  void replace(Inst* i, Inst* by) {
    replaceAllUses(i, by);
    kill(i);
  }
  // turns i into a constant in place, keeping its users and position
  void toConst(Inst* i, i64 v, u8 ty) {
    for (Inst* a : i->args)
      removeUser(a, i);
    i->args.clear();
    i->op = Op::Const;
    i->ty = ty;
    i->imm = ty == IT_W ? canonW(v, M.wordBits) : v;
    changed = true;
  }

  // a new constant right before at, in its block
  Inst* constBefore(Inst* at, i64 v, u8 ty) {
    Inst* k = M.A.make<Inst>();
    k->op = Op::Const;
    k->ty = ty;
    k->imm = v;
    k->id = f->nextId++;
    k->bb = at->bb;
    k->loc = at->loc;
    for (u32 j = 0; j < at->bb->insts.n; j++)
      if (at->bb->insts[j] == at) {
        at->bb->insts.insert(j, k);
        break;
      }
    return k;
  }
  static void setArg(Inst* i, u32 n, Inst* v) {
    removeUser(i->args[n], i);
    i->args[n] = v;
    v->users.push(i);
  }

  static bool binary(Op o) {
    return (o >= Op::Add && o <= Op::RotR) || isCmp(o) || (o >= Op::FAdd && o <= Op::FDiv) || isFCmp(o) ||
           o == Op::UAddSat || (o >= Op::SMin && o <= Op::UMax) || o == Op::MulHU;
  }
  static bool unary(Op o) {
    switch (o) {
    case Op::Neg:
    case Op::Not:
    case Op::SExt:
    case Op::ZExt:
    case Op::FNeg:
    case Op::IToF:
    case Op::FToI:
    case Op::FConv:
    case Op::Ext64:
    case Op::Trunc64:
    case Op::Bitcast:
    case Op::Clz:
    case Op::Abs:
      return true;
    default: return false;
    }
  }

  // !(a < b) is b <= a for integers, used when a compare feeds a boolean not
  static bool invert(Inst* c) {
    switch (c->op) {
    case Op::Eq: c->op = Op::Ne; return true;
    case Op::Ne: c->op = Op::Eq; return true;
    case Op::LtS: c->op = Op::LeS; break;
    case Op::LeS: c->op = Op::LtS; break;
    case Op::LtU: c->op = Op::LeU; break;
    case Op::LeU: c->op = Op::LtU; break;
    default: return false;
    }
    std::swap(c->args[0], c->args[1]);
    return true;
  }

  // the n bytes of read-only data at global g + off in target byte order,
  // false outside its data
  bool rodata(u32 g, i64 off, u32 n, u64& v) {
    const Global& gl = M.globals[g];
    if (gl.sect != Global::RODATA || off < 0 || (u64)off + n > gl.data.n || n > 8)
      return false;
    v = 0;
    for (u32 k = 0; k < n; k++) {
      u64 b = gl.data[(u32)off + (M.bigEndian ? k : n - 1 - k)];
      v = v << 8 | b;
    }
    return true;
  }
  // a load of read-only data at a constant address is its value; of a
  // function's address in relocated read-only data (a vtable) the function
  bool foldLoad(Inst* i) {
    if (i->vol)
      return false;
    i64 off;
    Inst* b = addrBase(i->args[0], off);
    u64 v;
    if (b->op == Op::Global && i->ty == IT_W && i->size * 8u == M.wordBits) {
      const Global& gl = M.globals[(u32)b->imm];
      if (gl.sect == Global::RELRO || gl.sect == Global::RODATA)
        for (const GlobalRef& r : gl.refs)
          if (r.func && !r.addend && (i64)r.off == off) {
            i->op = Op::Func;
            i->imm = r.index;
            for (Inst* a : i->args)
              removeUser(a, i);
            i->args.clear();
            i->size = 0;
            changed = true;
            return true;
          }
    }
    if (b->op != Op::Global || !rodata((u32)b->imm, off, i->size, v))
      return false;
    if (isFloatTy(i->ty)) {
      toConst(i, (i64)v, i->ty);
      return true;
    }
    if (i->ty != IT_W)
      return false;
    toConst(i, extConst((i64)v, i->size * 8, i->sign), IT_W);
    return true;
  }

  // --- known bits ---
  // an upper bound on the significant low bits of word x as an unsigned
  // value from its operands' (arg(k)), W if unknown
  template <class Arg>
  u32 widthOf(Inst* x, Arg arg) {
    u32 W = M.wordBits;
    auto bitsOf = [](u64 v) { u32 n = 0; while (v) { v >>= 1; n++; } return n; };
    auto cap = [&](u32 n) { return n < W ? n : W; };
    switch (x->op) {
    case Op::Const: return x->imm >= 0 ? bitsOf((u64)x->imm) : W;
    case Op::ZExt: {
      u32 a = arg(0);
      return a < x->imm ? a : (u32)x->imm;
    }
    case Op::SExt: {
      u32 a = arg(0);
      return a < x->imm ? a : W;
    }
    case Op::And: {
      u32 a = arg(0), b = arg(1);
      return a < b ? a : b;
    }
    case Op::Or:
    case Op::Xor:
    case Op::Select: {
      u32 a = arg(x->op == Op::Select ? 1 : 0), b = arg(x->op == Op::Select ? 2 : 1);
      return a > b ? a : b;
    }
    case Op::Add: {
      u32 a = arg(0), b = arg(1);
      return cap((a > b ? a : b) + 1);
    }
    case Op::UAddSat: {
      u32 a = arg(0), b = arg(1), n = (a > b ? a : b) + 1;
      return cap(n < (u32)x->imm ? n : (u32)x->imm);
    }
    case Op::Abs: return arg(0);
    case Op::UMin: {
      u32 a = arg(0), b = arg(1);
      return a < b ? a : b;
    }
    case Op::UMax: {
      u32 a = arg(0), b = arg(1);
      return a > b ? a : b;
    }
    case Op::SMin:
    case Op::SMax: {
      u32 a = arg(0), b = arg(1);
      if (a >= W || b >= W)
        return W;
      return x->op == Op::SMin ? (a < b ? a : b) : (a > b ? a : b);
    }
    case Op::Mul: return cap(arg(0) + arg(1));
    case Op::ShrL:
      if (isC(x->args[1]) && (u64)x->args[1]->imm < W) {
        u32 a = arg(0), c = (u32)x->args[1]->imm;
        return a > c ? a - c : 0;
      }
      return W;
    case Op::Shl:
      if (isC(x->args[1]) && (u64)x->args[1]->imm < W)
        return cap(arg(0) + (u32)x->args[1]->imm);
      return W;
    case Op::DivU: return x->imm && arg(0) > x->imm ? (u32)x->imm : arg(0);
    case Op::RemU: return x->imm ? (u32)x->imm : W;
    case Op::Load:
    case Op::Arg: return !x->sign && x->size && x->size * 8u < W ? x->size * 8u : W;
    case Op::Phi: {
      u32 n = 0;
      for (u32 k = 0; k < x->args.n; k++)
        if (x->args[k] != x) {
          u32 w = arg(k);
          if (w > n)
            n = w;
        }
      return n;
    }
    default: return isCmp(x->op) || isFCmp(x->op) ? 1 : W;
    }
  }
  // known widths of the words of f for simplify(), wtab by id: an
  // optimistic fixpoint over reverse postorder, phis widened to W where
  // they grow after their first evaluation (Cousot and Cousot, POPL 1977)
  Vec<u8> wtab;
  u8 wState = 0;  // 1: wanted for this round of simplify(), 2: computed
  void knownWidths() {
    Vec<Block*> order;
    reversePostorder(f, order);
    wtab.resize(f->nextId);
    wtab.fill(0);
    Vec<u8> seen;
    seen.resize(f->nextId);
    seen.fill(0);
    u32 W = M.wordBits;
    for (bool grew = true; grew;) {
      grew = false;
      for (Block* b : order)
        for (Inst* x : b->insts) {
          if (x->dead || x->ty != IT_W)
            continue;
          u32 w = widthOf(x, [&](u32 k) { Inst* a = x->args[k]; return a->ty != IT_W ? W : a->id < wtab.n ? (u32)wtab[a->id] : W; });
          if (x->op == Op::Phi && seen[x->id] && w > wtab[x->id])
            w = W;
          seen[x->id] = 1;
          if (w != wtab[x->id]) {
            wtab[x->id] = (u8)w;
            grew = true;
          }
        }
    }
    wState = 2;
  }
  // the width of x depth limited like LLVM's computeKnownBits; in simplify()
  // from the table where that limit is reached
  bool wDeep = false;
  u32 width(Inst* x) {
    if (wState == 2 && x->id < wtab.n)
      return x->ty != IT_W ? M.wordBits : wtab[x->id];
    wDeep = false;
    u32 w = widthTo(x, 6);
    if (!wDeep || wState != 1)
      return w;
    knownWidths();
    return width(x);
  }
  u32 widthTo(Inst* x, u32 depth) {
    if (x->ty != IT_W)
      return M.wordBits;
    if (wState == 2 && x->id < wtab.n)
      return wtab[x->id];
    if (!depth) {
      wDeep = true;
      return M.wordBits;
    }
    return widthOf(x, [&](u32 k) { return widthTo(x->args[k], depth - 1); });
  }
  static u64 lowMask(u32 bits) { return bits >= 64 ? ~0ull : (1ull << bits) - 1; }
  // an upper bound on the signed bit width of word x (bits [n-1, W-1] equal
  // bit n-1), depth limited like widthTo
  u32 signWidthTo(Inst* x, u32 depth) {
    u32 W = M.wordBits;
    if (x->ty != IT_W || !depth)
      return W;
    auto cap = [&](u32 n) { return n < W ? n : W; };
    switch (x->op) {
    case Op::Const: {
      u64 v = x->imm < 0 ? ~(u64)x->imm : (u64)x->imm;
      u32 n = 1;
      for (; v; v >>= 1)
        n++;
      return cap(n);
    }
    case Op::SExt: {
      u32 a = signWidthTo(x->args[0], depth - 1);
      return cap(a < x->imm ? a : (u32)x->imm);
    }
    case Op::ZExt: {
      u32 a = widthTo(x->args[0], depth - 1);
      u32 w = a < x->imm ? a : (u32)x->imm;
      return cap(w + 1);
    }
    case Op::Load:
    case Op::Arg:
      if (x->size && x->size * 8u < W)
        return cap(x->size * 8u + !x->sign);
      return W;
    case Op::And:
    case Op::Or:
    case Op::Xor: {
      u32 a = signWidthTo(x->args[0], depth - 1), b = signWidthTo(x->args[1], depth - 1);
      return a > b ? a : b;
    }
    case Op::ShrA:
      if (isC(x->args[1]) && (u64)x->args[1]->imm < W) {
        u32 a = signWidthTo(x->args[0], depth - 1), c = (u32)x->args[1]->imm;
        return a > c ? a - c : 1;
      }
      return W;
    case Op::Select: {
      u32 a = signWidthTo(x->args[1], depth - 1), b = signWidthTo(x->args[2], depth - 1);
      return a > b ? a : b;
    }
    default: {
      u32 u = widthTo(x, depth);
      return u < W ? u + 1 : W;
    }
    }
  }
  // masked compare (x & m) == c (or !=) as a range compare when the matching
  // values form one interval at an unsigned or signed domain boundary
  bool foldMaskedCmp(Inst* i) {
    if ((i->op != Op::Eq && i->op != Op::Ne) || i->ty != IT_W || i->imm)
      return false;
    Inst *a = i->args[0], *b = i->args[1];
    if (isC(a) && !isC(b))
      std::swap(a, b);
    if (!isC(b) || a->op != Op::And || a->ty != IT_W)
      return false;
    Inst *x = a->args[0], *km = a->args[1];
    if (isC(x) && !isC(km))
      std::swap(x, km);
    if (!isC(km) || isC(x))
      return false;
    u32 W = M.wordBits;
    u64 wmask = lowMask(W), m = (u64)km->imm & wmask, c = (u64)b->imm & wmask;
    bool eq = i->op == Op::Eq;
    if (c & ~m) {
      toConst(i, eq ? 0 : 1, IT_W);
      return true;
    }
    u32 uw = width(x);
    u64 umask = lowMask(uw), mw = m & umask;
    if (c & ~mw) {
      toConst(i, eq ? 0 : 1, IT_W);
      return true;
    }
    if (!mw) {
      toConst(i, (c == 0) == eq ? 1 : 0, IT_W);
      return true;
    }
    auto rewrite = [&](Op op, Inst* lhs, Inst* rhs) {
      i->op = op;
      setArg(i, 0, lhs);
      setArg(i, 1, rhs);
      changed = true;
      return true;
    };
    auto k = [&](i64 v) { return constBefore(i, canonW(v, W), IT_W); };
    // signed comparison on v (sign-extended from bw bits)
    auto emitSigned = [&](Inst* v, u32 bw, u32 shift, u64 cv, bool isEq) -> bool {
      u64 sbit = 1ull << (bw - 1), step = 1ull << shift;
      if (cv == sbit) {
        u64 smin = bw == 64 ? (1ull << 63) : (~0ull << (bw - 1));
        i64 bound = canonW((i64)(smin + step), W);
        if (!bound)
          return isEq ? rewrite(Op::LtS, v, k(0)) : rewrite(Op::LeS, k(0), v);
        return isEq ? rewrite(Op::LtS, v, k(bound)) : rewrite(Op::LtS, k(bound - 1), v);
      }
      if (cv == sbit - step) {
        if (!cv)
          return isEq ? rewrite(Op::LeS, k(0), v) : rewrite(Op::LtS, v, k(0));
        return isEq ? rewrite(Op::LtS, k((i64)(cv - 1)), v) : rewrite(Op::LtS, v, k((i64)cv));
      }
      return false;
    };
    // x already sign-extended from sw bits (including full-width words)
    u32 sw = signWidthTo(x, 6);
    if (sw < W && !(m & lowMask(sw - 1))) {
      if (c == 0)
        return eq ? rewrite(Op::LeS, k(0), x) : rewrite(Op::LtS, x, k(0));
      if (c == m)
        return eq ? rewrite(Op::LtS, x, k(0)) : rewrite(Op::LeS, k(0), x);
      toConst(i, eq ? 0 : 1, IT_W);
      return true;
    }
    if (sw <= W) {
      u32 shift = (u32)__builtin_ctzll(m);
      if (shift > 0 && shift < W) {
        u64 lo = lowMask(shift), top = m | lo;
        u32 bw = 0;
        bool hiOnes = false;
        if (top == wmask) {
          bw = sw > shift + 1 ? sw : shift + 1;
          hiOnes = bw < W;
        } else if (top < wmask && ((top + 1) & top) == 0) {
          bw = (u32)__builtin_ctzll(top + 1);
          if (bw < sw)
            bw = 0;
        }
        if (bw > shift && bw <= W) {
          u64 bmask = lowMask(bw), bm = m & bmask, bc = c & bmask;
          if (hiOnes) {
            u64 hi = wmask & ~bmask;
            u64 expect = (bc & (1ull << (bw - 1))) ? hi : 0;
            if ((c & hi) != expect) {
              toConst(i, eq ? 0 : 1, IT_W);
              return true;
            }
          }
          if (emitSigned(x, bw, shift, bc, eq))
            return true;
          if (bc == 0) {
            u64 lim = 1ull << shift;
            return eq ? rewrite(Op::LtU, x, k((i64)lim)) : rewrite(Op::LtU, k((i64)(lim - 1)), x);
          }
          if (bc == bm) {
            i64 loBound = canonW((i64)(0ull - (1ull << shift)), W);
            return eq ? rewrite(Op::LtU, k((i64)((u64)loBound - 1)), x) : rewrite(Op::LtU, x, k(loBound));
          }
        }
      }
    }
    // x unsigned within uw < W bits
    if (uw < W) {
      u32 shift = (u32)__builtin_ctzll(mw);
      if (shift > 0) {
        u64 lo = lowMask(shift), top = mw | lo;
        u32 bw = 0;
        if (top == ~0ull)
          bw = 64;
        else if (((top + 1) & top) == 0)
          bw = (u32)__builtin_ctzll(top + 1);
        if (bw >= uw && bw > shift && bw < W) {
          bool nat = bw == 8 || bw == 16 || bw == 32;
          u64 sbit = 1ull << (bw - 1), step = 1ull << shift;
          bool load = x->op == Op::Load && !x->sign && x->size * 8u == bw &&
                      (realUsers(x) == 1 || (x->lowBits && x->lowBits <= bw));
          // single-bit MSB tests only sign-extend a matching load (which
          // narrowLoads flips to signed); other values stay unsigned
          if (nat && (c == sbit || c == sbit - step) && (shift < bw - 1 || load)) {
            u32 at = 0;
            while (i->bb->insts[at] != i)
              at++;
            Inst* sx = insertAt(i->bb, at, Op::SExt, IT_W, i->loc);
            sx->imm = bw;
            addArg(sx, x);
            return emitSigned(sx, bw, shift, c, eq);
          }
          if (c == 0) {
            u64 lim = 1ull << shift;
            return eq ? rewrite(Op::LtU, x, k((i64)lim)) : rewrite(Op::LtU, k((i64)(lim - 1)), x);
          }
          if (c == mw)
            return eq ? rewrite(Op::LtU, k((i64)(mw - 1)), x) : rewrite(Op::LtU, x, k((i64)mw));
        }
      }
    }
    return false;
  }
  // operations the known bits make redundant: masks keeping every possible
  // bit, extensions of values that fit, x == 1 and x != 0 of a 0 or 1
  bool knownBits(Inst* i) {
    if (i->ty != IT_W)
      return false;
    switch (i->op) {
    case Op::And:
      for (u32 k = 0; k < 2; k++) {
        Inst* m = i->args[1 - k];
        if (isC(m) && ((u64)m->imm & lowMask(width(i->args[k]))) == lowMask(width(i->args[k]))) {
          replace(i, i->args[k]);
          return true;
        }
      }
      return false;
    case Op::ZExt:
      if (width(i->args[0]) <= i->imm) {
        replace(i, i->args[0]);
        return true;
      }
      return false;
    case Op::UAddSat:
      if (isK(i->args[1], 0) && width(i->args[0]) <= i->imm) {
        replace(i, i->args[0]);
        return true;
      }
      return false;
    case Op::SExt:
      if (width(i->args[0]) < i->imm) {
        replace(i, i->args[0]);
        return true;
      }
      return false;
    case Op::Eq:
    case Op::Ne: {
      Inst *a = i->args[0], *b = i->args[1];
      if (isC(a))
        std::swap(a, b);
      if (a->ty == IT_W && isK(b, i->op == Op::Eq ? 1 : 0) && width(a) <= 1) {
        replace(i, a);
        return true;
      }
      return foldMaskedCmp(i);
    }
    default: return false;
    }
  }

  // unsigned saturating add: select(a + b > M, M, a + b) for a, b fitting in
  // w bits (w < W), or select(a + b <u a, M, a + b) / select(M - a <u b, M, a + b)
  bool foldUAddSat(Inst* i) {
    if (expanded)
      return false;
    u32 W = M.wordBits;
    Inst *c = i->args[0], *t = i->args[1], *e = i->args[2];
    if (i->ty != IT_W || !isCmp(c->op))
      return false;
    u64 wmask = W >= 64 ? ~0ull : (1ull << W) - 1;
    auto isSatWidth = [&](i64 v, u32& w) {
      u64 u = (u64)v & wmask;
      for (u32 b : {8u, 16u, 32u, W}) {
        if (b > W)
          continue;
        u64 m = b >= 64 ? ~0ull : (1ull << b) - 1;
        if (u == m) {
          w = b;
          return true;
        }
      }
      return false;
    };
    for (u32 k = 0; k < 2; k++) {
      Inst *sat = k ? e : t, *sum = k ? t : e;
      u32 w = 0;
      if (!isC(sat) || !isSatWidth(sat->imm, w))
        continue;
      u64 m = w >= 64 ? ~0ull : (1ull << w) - 1;
      bool onTrue = k == 0;
      Inst* add = sum;
      bool wrapped = false;
      if (w < W && ((sum->op == Op::ZExt && sum->imm == w) ||
                    (sum->op == Op::And && isC(sum->args[1]) && ((u64)sum->args[1]->imm & wmask) == m))) {
        add = sum->args[0];
        wrapped = true;
      }
      if (add->op != Op::Add || add->ty != IT_W)
        continue;
      Inst *x = add->args[0], *y = add->args[1];
      bool ok = false;
      if (!wrapped && w < W && (!c->imm || (c->imm == 32 && w < 32)) && width(x) <= w && width(y) <= w) {
        Inst *a = c->args[0], *b = c->args[1];
        bool gt = ((c->op == Op::LtU || c->op == Op::LtS) && b == sum && isK(a, (i64)m)) ||
                  ((c->op == Op::LeU || c->op == Op::LeS) && b == sum && isK(a, (i64)(m + 1)));
        bool le = ((c->op == Op::LeU || c->op == Op::LeS) && a == sum && isK(b, (i64)m)) ||
                  ((c->op == Op::LtU || c->op == Op::LtS) && a == sum && isK(b, (i64)(m + 1)));
        ok = onTrue ? gt : le;
      }
      if (!ok && (c->op == Op::LtU || c->op == Op::LeU) &&
          ((w == W && !c->imm) || (wrapped && !c->imm) || (w == 32 && c->imm == 32)) &&
          (w == W || (width(x) <= w && width(y) <= w))) {
        Inst *a = c->args[0], *b = c->args[1];
        bool ov = c->op == Op::LtU && a == sum && (b == x || b == y);
        bool no = c->op == Op::LeU && b == sum && (a == x || a == y);
        ok = onTrue ? ov : no;
      }
      if (!ok && !wrapped && (c->op == Op::LtU || c->op == Op::LeU) && !c->imm &&
          (w == W || (width(x) <= w && width(y) <= w))) {
        i64 km = canonW((i64)m, W);
        auto isComp = [&](Inst* d, Inst* v) {
          if (w == W && d->op == Op::Not && d->args[0] == v)
            return true;
          if (d->op == Op::Xor && ((d->args[0] == v && isK(d->args[1], km)) || (d->args[1] == v && isK(d->args[0], km))))
            return true;
          return d->op == Op::Sub && isK(d->args[0], km) && d->args[1] == v;
        };
        Inst *a = c->args[0], *b = c->args[1];
        bool ov = c->op == Op::LtU && ((isComp(a, x) && b == y) || (isComp(a, y) && b == x));
        bool no = c->op == Op::LeU && ((isComp(b, x) && a == y) || (isComp(b, y) && a == x));
        ok = onTrue ? ov : no;
      }
      if (!ok)
        continue;
      for (Inst* a : i->args)
        removeUser(a, i);
      i->args.clear();
      i->op = Op::UAddSat;
      i->imm = w;
      addArg(i, x);
      addArg(i, y);
      changed = true;
      return true;
    }
    return false;
  }

  // integer abs, smin, smax, umin, umax from select idioms
  bool foldAbsMinMax(Inst* i) {
    if (expanded || i->ty != IT_W)
      return false;
    Inst *c = i->args[0], *t = i->args[1], *e = i->args[2];
    if (!isCmp(c->op) || c->imm)
      return false;
    Inst *a = c->args[0], *b = c->args[1];
    auto toUn = [&](Op op, Inst* x) {
      for (Inst* o : i->args)
        removeUser(o, i);
      i->args.clear();
      i->op = op;
      i->imm = 0;
      addArg(i, x);
      changed = true;
      return true;
    };
    auto toBin = [&](Op op, Inst* x, Inst* y) {
      for (Inst* o : i->args)
        removeUser(o, i);
      i->args.clear();
      i->op = op;
      i->imm = 0;
      addArg(i, x);
      addArg(i, y);
      changed = true;
      return true;
    };
    auto isNegOf = [](Inst* n, Inst* x) {
      return (n->op == Op::Neg && n->args[0] == x) || (n->op == Op::Sub && isK(n->args[0], 0) && n->args[1] == x);
    };
    // abs(x): (x < 0 ? -x : x), (x <= 0 ? -x : x), (0 <= x ? x : -x), (0 < x ? x : -x)
    if (c->op == Op::LtS || c->op == Op::LeS) {
      if (isK(b, 0) && e == a && isNegOf(t, a))
        return toUn(Op::Abs, a);
      if (isK(a, 0) && t == b && isNegOf(e, b))
        return toUn(Op::Abs, b);
    }
    if (c->op == Op::Eq || c->op == Op::Ne)
      return false;
    bool sg = c->op == Op::LtS || c->op == Op::LeS;
    if (t == a && e == b)
      return toBin(sg ? Op::SMin : Op::UMin, a, b);
    if (t == b && e == a)
      return toBin(sg ? Op::SMax : Op::UMax, a, b);
    // off-by-one constant boundary: (x < k ? x : k - 1) -> min(x, k - 1), etc.
    u32 W = M.wordBits;
    i64 wmin = W >= 64 ? INT64_MIN : -(1ll << (W - 1));
    i64 wmax = W >= 64 ? INT64_MAX : (1ll << (W - 1)) - 1;
    u64 wmask = W >= 64 ? ~0ull : (1ull << W) - 1;
    auto canDec = [&](i64 k) { return sg ? k > wmin : ((u64)k & wmask) > 0; };
    auto canInc = [&](i64 k) { return sg ? k < wmax : ((u64)k & wmask) < wmask; };
    if ((c->op == Op::LtS || c->op == Op::LtU) && isC(b) && canDec(b->imm) && t == a && isK(e, canonW(b->imm - 1, W)))
      return toBin(sg ? Op::SMin : Op::UMin, a, e);
    if ((c->op == Op::LeS || c->op == Op::LeU) && isC(a) && canDec(a->imm) && e == b && isK(t, canonW(a->imm - 1, W)))
      return toBin(sg ? Op::SMin : Op::UMin, b, t);
    if ((c->op == Op::LtS || c->op == Op::LtU) && isC(a) && canInc(a->imm) && t == b && isK(e, canonW(a->imm + 1, W)))
      return toBin(sg ? Op::SMax : Op::UMax, b, e);
    if ((c->op == Op::LeS || c->op == Op::LeU) && isC(b) && canInc(b->imm) && e == a && isK(t, canonW(b->imm + 1, W)))
      return toBin(sg ? Op::SMax : Op::UMax, a, t);
    return false;
  }

  bool simplifyInst(Inst* i) {
    i64 r;
    if (knownBits(i))
      return true;
    // a select on a constant, or of one value, is that value
    if (i->op == Op::Select) {
      Inst* c = i->args[0];
      if (isC(c)) {
        replace(i, i->args[c->imm ? 1 : 2]);
        return true;
      }
      if (i->args[1] == i->args[2]) {
        replace(i, i->args[1]);
        return true;
      }
      // of 1 and 0 on a 0 or 1 condition: the condition, or its inverse
      if (i->ty == IT_W && c->ty == IT_W && width(c) <= 1) {
        if (isK(i->args[1], 1) && isK(i->args[2], 0)) {
          replace(i, c);
          return true;
        }
        if (isK(i->args[1], 0) && isK(i->args[2], 1) && isCmp(c->op) && c->users.n == 1 && invert(c)) {
          replace(i, c);
          return true;
        }
      }
      if (foldUAddSat(i))
        return true;
      if (foldAbsMinMax(i))
        return true;
      // select(c, ext_b(u), ext_b(v)) -> ext_b(select(c, u, v))
      if (i->ty == IT_W) {
        Inst *x = i->args[1], *y = i->args[2];
        auto isExt = [](Inst* e) { return e->op == Op::SExt || e->op == Op::ZExt; };
        Op eop = isExt(x) ? x->op : isExt(y) ? y->op
                                             : Op::Const;
        i64 eb = isExt(x) ? x->imm : isExt(y) ? y->imm
                                              : 0;
        auto fitsExt = [&](Inst* v) {
          return (v->op == eop && v->imm == eb) ||
                 (isC(v) && extConst(v->imm, (u32)eb, eop == Op::SExt) == v->imm);
        };
        if (eop != Op::Const && fitsExt(x) && fitsExt(y) &&
            ((isExt(x) && realUsers(x) == 1) || (isExt(y) && realUsers(y) == 1))) {
          Inst *ux = isExt(x) ? x->args[0] : x, *uy = isExt(y) ? y->args[0] : y;
          if (ux->ty == IT_W && uy->ty == IT_W) {
            u32 pos = 0;
            while (i->bb->insts[pos] != i)
              pos++;
            Inst* s = insertAt(i->bb, pos, Op::Select, IT_W, i->loc);
            addArg(s, c);
            addArg(s, ux);
            addArg(s, uy);
            setArg(i, 0, s);
            removeUser(i->args[1], i);
            removeUser(i->args[2], i);
            i->args.resize(1);
            i->op = eop;
            i->imm = eb;
            changed = true;
            return true;
          }
        }
      }
      return false;
    }
    if (i->op == Op::Load)
      return foldLoad(i);
    // a call of a known function is direct (the types match, so the convention)
    if (i->op == Op::CallInd && i->args[0]->op == Op::Func) {
      Inst* t = i->args[0];
      i->op = Op::Call;
      i->imm = t->imm;
      removeUser(t, i);
      i->args.erase(0);
      return true;
    }
    // lane masks are no scalar truth values
    if (isVecTy(i->ty) && (isCmp(i->op) || isFCmp(i->op)))
      return false;
    if (binary(i->op)) {
      Inst *a = i->args[0], *b = i->args[1];
      u8 rty = isCmp(i->op) || isFCmp(i->op) ? (u8)IT_W : i->ty;
      Simplified s;
      if (simplifyBinary(i->op, a, b, M.wordBits, s, (u32)i->imm)) {
        if (s.value)
          replace(i, s.value);
        else
          toConst(i, s.k, rty);
        return true;
      }
      // constants of commutative operations on the right, where the rules look
      if (commutative(i->op) && isC(a) && !isC(b)) {
        std::swap(i->args[0], i->args[1]);
        irEpoch++;
        changed = true;
        return true;
      }
      Inst* x;
      if (reassociate(i->op, a, b, M.wordBits, x, r)) {
        setArg(i, 0, x);
        setArg(i, 1, constBefore(i, r, IT_W));
        changed = true;
        return true;
      }
      if (!isFloatTy(a->ty) && !isWideTy(i->ty)) {
        // x - c becomes x + -c, so equal sums meet in CSE
        if (i->op == Op::Sub && isC(b)) {
          setArg(i, 1, constBefore(i, canonW((i64)(0 - (u64)b->imm), M.wordBits), b->ty));
          i->op = Op::Add;
          changed = true;
          return true;
        }
        // strength reduction of a multiplication by a power of two
        if (i->op == Op::Mul && isC(b) && b->imm > 1 && isPow2((u64)b->imm)) {
          setArg(i, 1, constBefore(i, log2u((u64)b->imm), IT_W));
          i->op = Op::Shl;
          changed = true;
          return true;
        }
        // !cmp: invert a compare with no other users
        if (i->op == Op::Xor && isK(b, 1) && isCmp(a->op) && a->users.n == 1 && invert(a)) {
          replace(i, a);
          return true;
        }
        // min(x + y, 2^w - 1) -> uaddsat_w(x, y) when x, y fit in w bits
        if (!expanded && i->ty == IT_W && (i->op == Op::UMin || i->op == Op::SMin) && isC(b) && a->op == Op::Add && a->ty == IT_W) {
          u32 W = M.wordBits;
          u64 wmask = W >= 64 ? ~0ull : (1ull << W) - 1, u = (u64)b->imm & wmask;
          for (u32 w : {8u, 16u, 32u}) {
            if (w >= W || u != (1ull << w) - 1)
              continue;
            Inst *x = a->args[0], *y = a->args[1];
            if (width(x) <= w && width(y) <= w) {
              setArg(i, 0, x);
              setArg(i, 1, y);
              i->op = Op::UAddSat;
              i->imm = w;
              changed = true;
              return true;
            }
          }
        }
      }
      return false;
    }
    // the integer of two words (FT_FCVT64)
    if (i->op == Op::IToF && i->args.n == 2) {
      Inst *lo = i->args[0], *hi = i->args[1];
      u32 w = M.wordBits;
      if (!isC(lo) || !isC(hi) ||
          !foldUnary(Op::IToF, i->ty, IT_I64, (i64)(((u64)lo->imm & (~0ull >> (64 - w))) | (u64)hi->imm << w), 0,
                     i->sign, w, r))
        return false;
      toConst(i, r, i->ty);
      return true;
    }
    if (unary(i->op)) {
      Inst* a = i->args[0];
      if (isC(a) && foldUnary(i->op, i->ty, a->ty, a->imm, i->imm, i->sign, M.wordBits, r)) {
        toConst(i, r, i->ty);
        return true;
      }
      if ((i->op == Op::Neg || i->op == Op::Not || i->op == Op::FNeg) && a->op == i->op) {
        replace(i, a->args[0]);
        return true;
      }
      if (i->op == Op::Abs && i->ty == IT_W) {
        if (a->op == Op::Abs || width(a) < M.wordBits) {
          replace(i, a);
          return true;
        }
        if (a->op == Op::Neg && a->ty == IT_W) {
          setArg(i, 0, a->args[0]);
          changed = true;
          return true;
        }
      }
      // an extension of a value already extended at most as wide
      if ((i->op == Op::SExt || i->op == Op::ZExt) && a->op == i->op && a->imm <= i->imm) {
        replace(i, a);
        return true;
      }
      if (loadExtends(i)) {
        replace(i, a);
        return true;
      }
      return false;
    }
    if (i->op == Op::Phi) {
      Inst* same = nullptr;
      bool copies = false;
      for (Inst* a : i->args) {
        if (a == i || a == same)
          continue;
        if (same && !(isC(a) && isC(same) && a->ty == same->ty && a->imm == same->imm))
          return false;
        copies |= same != nullptr;
        same = a;
      }
      // equal constants of several blocks: one in the phi's block
      if (same && copies) {
        u32 k = 0;
        while (i->bb->insts[k]->op == Op::Phi)
          k++;
        same = constBefore(i->bb->insts[k], same->imm, same->ty);
      }
      if (same) {
        replace(i, same);
        return true;
      }
    }
    return false;
  }

  // the known widths stay true while the rules keep every value
  void simplify() {
    wState = 1;
    for (bool again = true; again;) {
      again = false;
      for (Block* b : f->blocks)
        for (u32 k = 0; k < b->insts.n; k++) {
          Inst* i = b->insts[k];
          if (!i->dead && simplifyInst(i))
            again = true;
        }
    }
    wState = 0;
  }

  // --- reassociation by rank (Briggs and Cooper, "Effective partial
  // redundancy elimination", PLDI 1994; LLVM's Reassociate) ---
  Vec<u64> rank;           // by id: the block's order in RPO, then the depth in it
  Vec<u32> fedAt, seenAt;  // stamps: the phis a root feeds within an iteration
  Vec<u32> treeAt;         // stamps: the operations of the current tree
  Vec<u64> height;         // by id: of the current tree's operations
  u32 stamp = 0, tree = 0;

  u64 rankOf(Inst* x) { return isC(x) ? 0 : x->id < rank.n ? rank[x->id]
                                                           : 0; }
  Inst* emit(Op op, Inst* x, Inst* y, Block* b, u32& j, Loc loc) {
    Inst* a = op2(op, x, y, b, j, loc);
    rank.resize(f->nextId);
    rank[a->id] = (rankOf(x) > rankOf(y) ? rankOf(x) : rankOf(y)) + 1;
    return a;
  }
  void ranks() {
    dominators();
    rank.resize(f->nextId);
    rank.fill(0);
    for (u32 n = 0; n < rpo.n; n++)
      for (Inst* i : rpo[n]->insts) {
        u64 r = (u64)(n + 1) << 32;
        // phis, loads and effects rank as their block (no expressions); x and ~x alike
        bool expr = i->op != Op::Phi && i->op != Op::Load && isPure(i);
        u32 d = i->op != Op::Not && i->op != Op::Neg;
        for (Inst* a : i->args)
          if (expr && rankOf(a) + d > r)
            r = rankOf(a) + d;
        rank[i->id] = r;
      }
  }
  // the phis r feeds through operations of the same iteration: a recurrence adds them last
  void feeds(Inst* r, Vec<Inst*>& wl) {
    stamp++;
    fedAt.resize(f->nextId);
    seenAt.resize(f->nextId);
    wl.clear();
    wl.push(r);
    while (wl.n) {
      Inst* x = wl.back();
      wl.pop();
      for (Inst* u : x->users)
        if (u->dead || u->id >= fedAt.n)
          continue;
        else if (u->op == Op::Phi)
          fedAt[u->id] = stamp;
        else if (seenAt[u->id] != stamp) {
          seenAt[u->id] = stamp;
          wl.push(u);
        }
    }
  }
  // x is an inner node of r's tree: of its operation, its one user in the tree
  static bool innerOf(Inst* x, Inst* r) { return x->op == r->op && x->ty == r->ty && x->bb == r->bb && realUsers(x) == 1; }
  // x in y out x in z as x in (y out z) among the leaves of an out tree
  bool factor(Op out, Vec<Inst*>& ls, Block* b, u32& j, Loc loc) {
    bool any = false;
    for (u32 p = 0; p < ls.n; p++)
      for (u32 q = p + 1; q < ls.n; q++) {
        Inst *x = ls[p], *y = ls[q];
        if (x->op != y->op || x->ty != IT_W || y->ty != IT_W || !distributes(x->op, out) || realUsers(x) != 1 || realUsers(y) != 1)
          continue;
        for (u32 s = 0; s < 4; s++) {
          Inst* c = x->args[s >> 1];
          if (c != y->args[s & 1])
            continue;
          Inst* t = emit(out, x->args[1 - (s >> 1)], y->args[1 - (s & 1)], b, j, loc);
          ls[p] = emit(x->op, c, t, b, j, loc);
          ls.erase(q);
          q = p;
          any = true;
          break;
        }
      }
    return any;
  }
  // the new operations [from, to) each right after its operands, not before the tree's first
  void place(Block* b, u32 lo, u32 from, u32 to) {
    for (u32 j = from; j < to; j++) {
      Inst* x = b->insts[j];
      u32 at = lo;
      for (u32 p = lo; p < j; p++)
        for (Inst* a : x->args)
          if (b->insts[p] == a)
            at = p + 1;
      if (at < j) {
        b->insts.erase(j);
        b->insts.insert(at, x);
      }
    }
  }
  // the most leaves of b[lo..k] live at once, from definition to use: the
  // tree's operations (old) or a chain placed as early as its leaves allow
  u32 liveLeaves(const Vec<Inst*>& xs, Block* b, u32 lo, u32 k, bool chain) {
    Vec<i32> def, use;
    i32 c = -1;
    for (u32 p = 0; p < xs.n; p++) {
      i32 d = -1;
      for (u32 q = lo; q <= k; q++)
        if (b->insts[q] == xs[p])
          d = (i32)q;
      def.push(d);
    }
    for (u32 p = 0; p < xs.n; p++) {
      i32 u = -1;
      if (chain) {
        c = def[p] > c ? def[p] : c;
        u = p ? c : def[1] > def[0] ? def[1]
                                    : def[0];
      } else
        for (u32 q = lo; q <= k; q++)
          for (Inst* a : b->insts[q]->args)
            u = a == xs[p] && treeAt[b->insts[q]->id] == tree ? (i32)q : u;
      use.push(u);
    }
    u32 most = 0;
    for (i32 t : def) {
      u32 n = 0;
      for (u32 p = 0; p < xs.n; p++)
        n += def[p] >= 0 && def[p] <= t && t < use[p];
      most = n > most ? n : most;
    }
    return most;
  }
  // chains of an associative and commutative integer operation combine the
  // earliest available operands first, constants last for immediates and addresses
  bool reassociateByRank() {
    ranks();
    bool any = false;
    Vec<Inst*> ls, st, sorted;
    Vec<u64> key;
    for (Block* b : f->blocks)
      for (u32 k = 0; k < b->insts.n; k++) {
        Inst* r = b->insts[k];
        if (r->dead || !associative(r->op) || r->ty != IT_W || r->args.n != 2)
          continue;
        Inst* u = nullptr;
        for (Inst* x : r->users)
          if (!x->dead && x->op != Op::DbgValue)
            u = x;
        // addresses stay to the address modes and induction variables
        if ((u && innerOf(r, u)) || (r->op == Op::Add && addressOnly(r)))
          continue;
        // the leaves, in chain order when the tree is a chain
        ls.clear();
        treeAt.resize(f->nextId);
        tree++;
        bool chain = true;
        for (Inst* n = r; n;) {
          treeAt[n->id] = tree;
          bool i0 = innerOf(n->args[0], r), i1 = innerOf(n->args[1], r);
          chain &= !(i0 && i1);
          if (i0 && i1)
            break;
          if (!i0)
            ls.push(n->args[0]);
          if (!i1)
            ls.push(n->args[1]);
          n = i0 ? n->args[0] : i1 ? n->args[1]
                                   : nullptr;
        }
        if (!chain) {
          ls.clear();
          st.clear();
          st.push(r);
          while (st.n) {
            Inst* n = st.back();
            st.pop();
            treeAt[n->id] = tree;
            for (Inst* a : n->args)
              (innerOf(a, r) ? st : ls).push(a);
          }
        }
        for (u32 p = 0, q = ls.n - 1; p < q; p++, q--)
          std::swap(ls[p], ls[q]);
        if (ls.n < 2 || (ls.n == 2 && !distributes(ls[0]->op, r->op)))
          continue;
        bool phi = false;
        for (Inst* x : ls)
          phi |= x->op == Op::Phi;
        if (phi)
          feeds(r, st);
        // leaves complete at their rank, a recurrence's phi the latest; the tree's height
        u64 late = 0, h = 0;
        for (Inst* x : ls)
          late = rankOf(x) > late ? rankOf(x) : late;
        auto at = [&](Inst* x) { return x->op == Op::Phi && fedAt[x->id] == stamp ? late + 1 : rankOf(x); };
        u32 lo = 0;
        while (treeAt[b->insts[lo]->id] != tree)
          lo++;
        height.resize(f->nextId);
        for (u32 p = lo; p <= k; p++) {
          Inst* n = b->insts[p];
          if (treeAt[n->id] != tree)
            continue;
          h = 0;
          for (Inst* a : n->args) {
            u64 t = treeAt[a->id] == tree ? height[a->id] : at(a);
            h = t > h ? t : h;
          }
          height[n->id] = ++h;
        }
        u32 j = k;
        bool factored = factor(r->op, ls, b, j, r->loc);
        key.resize(f->nextId);
        for (Inst* x : ls)
          key[x->id] = isC(x) ? ~0ull : x->op == Op::Phi && fedAt[x->id] == stamp ? ~0ull - 1
                                                                                  : rankOf(x);
        sorted.clear();
        for (Inst* x : ls)
          sorted.push(x);
        msort(sorted, [&](Inst* x, Inst* y) { return key[x->id] < key[y->id]; });
        // rewritten when lower (tree height, Baer and Bovet 1968) or with fewer operations
        u64 g = at(sorted[0]);
        for (u32 p = 1; p < sorted.n; p++)
          g = (at(sorted[p]) > g ? at(sorted[p]) : g) + 1;
        if (!factored && g >= h)
          continue;
        // a recurrence's or with registers to spare; else not more leaves live
        // at once (a factored tree is already rewritten in place)
        bool rec = false;
        for (Inst* x : ls)
          rec |= x->op == Op::Phi && fedAt[x->id] == stamp;
        if (!factored && !rec && M.addr.intRegs < 24 &&
            liveLeaves(sorted, b, lo, k, true) > liveLeaves(ls, b, lo, k, false))
          continue;
        Inst* acc = sorted[0];
        for (u32 p = 1; p < sorted.n; p++)
          acc = emit(r->op, acc, sorted[p], b, j, r->loc);
        replace(r, acc);
        place(b, lo, k, j);
        k = j;
        any = true;
      }
    return any;
  }

  // constant conditions become jumps, the other edge disappears
  void foldBranches() {
    for (Block* b : f->blocks) {
      Inst* t = b->term();
      if (t && t->op == Op::Switch) {
        foldSwitch(b, t);
        continue;
      }
      if (!t || t->op != Op::CondBr)
        continue;
      Inst* c = t->args[0];
      Block *keep, *drop;
      if (t->tgt[0] == t->tgt[1]) {
        keep = t->tgt[0];
        drop = t->tgt[1];
      } else if (isC(c)) {
        keep = c->imm ? t->tgt[0] : t->tgt[1];
        drop = c->imm ? t->tgt[1] : t->tgt[0];
      } else
        continue;
      removeEdge(b, drop);
      removeUser(c, t);
      t->args.clear();
      t->op = Op::Br;
      t->tgt[0] = keep;
      t->tgt[1] = nullptr;
      changed = true;
    }
  }

  // a switch on a constant, or with one target, is a jump
  void foldSwitch(Block* b, Inst* t) {
    Block* keep = nullptr;
    if (isC(t->args[0]))
      keep = decided(t, t->args[0]->imm);
    else {
      bool one = true;
      for (Block* s : b->succs)
        one &= s == b->succs[0];
      if (one)
        keep = b->succs[0];
    }
    if (!keep)
      return;
    Vec<Block*> ss;
    for (Block* s : b->succs)
      ss.push(s);
    bool kept = false;
    for (Block* s : ss) {
      if (s == keep && !kept) {
        kept = true;
        continue;
      }
      removeEdge(b, s);
    }
    for (Inst* a : t->args)
      removeUser(a, t);
    t->args.clear();
    t->op = Op::Br;
    t->tgt[0] = keep;
    changed = true;
  }

  // --- if-conversion ---

  // A branch to two sides that join in J (a diamond, or a triangle with
  // one side J itself), where J merges a word per side in its phis, becomes
  // the sides' operations in the branch's block and a Select per phi (Allen
  // et al., "Conversion of control dependence to data dependence", 1983).
  // Each side has at most IFC_MAX operations that are pure, read no memory
  // and cannot trap: the path not taken adds at most IFC_MAX operations,
  // less than a branch that may be mispredicted.
  static const u32 IFC_MAX = 3;
  // s's operations if it is a side from B to J that may run unconditionally
  bool side(Block* s, Block* B, Block* J, u32& cost) {
    Inst* t = s->term();
    if (s->preds.n != 1 || s->preds[0] != B || !t || t->op != Op::Br || t->tgt[0] != J)
      return false;
    for (Inst* i : s->insts) {
      if (i->dead || i == t || i->op == Op::DbgValue || isC(i))
        continue;
      if (i->op == Op::Phi || !isPure(i->op) || i->op == Op::Load || i->op == Op::VLoad || isVecTy(i->ty) ||
          i->op == Op::DivS || i->op == Op::DivU || i->op == Op::RemS || i->op == Op::RemU || ++cost > IFC_MAX)
        return false;
    }
    return true;
  }
  void hoist(Block* s, Block* B) {
    for (Inst* i : s->insts) {
      if (i->dead || i == s->term())
        continue;
      // markers of one path describe values the other does not have
      if (i->op == Op::DbgValue) {
        kill(i);
        continue;
      }
      i->bb = B;
      B->insts.insert(B->insts.n - 1, i);
    }
    Inst* st = s->term();
    s->insts.clear();
    s->insts.push(st);
  }
  void ifConvert() {
    for (Block* B : f->blocks) {
      Inst* t = B->term();
      if (!t || t->op != Op::CondBr || t->tgt[0] == t->tgt[1])
        continue;
      Block *s0 = t->tgt[0], *s1 = t->tgt[1], *J = nullptr;
      u32 cost = 0, cost1 = 0;
      bool h0 = false, h1 = false;
      Inst *j0 = s0->term(), *j1 = s1->term();
      if (j0 && j1 && j0->op == Op::Br && j1->op == Op::Br && j0->tgt[0] == j1->tgt[0]) {
        J = j0->tgt[0];
        h0 = h1 = true;
        if (!side(s0, B, J, cost) || !side(s1, B, J, cost1))
          continue;
      } else if (j0 && j0->op == Op::Br && j0->tgt[0] == s1) {
        J = s1;
        h0 = true;
        if (!side(s0, B, J, cost))
          continue;
      } else if (j1 && j1->op == Op::Br && j1->tgt[0] == s0) {
        J = s0;
        h1 = true;
        if (!side(s1, B, J, cost))
          continue;
      } else {
        continue;
      }
      if (J == B || J->preds.n != 2)
        continue;
      Block *p0 = h0 ? s0 : B, *p1 = h1 ? s1 : B;
      u32 k0 = J->preds[0] == p0 ? 0 : 1;
      bool ok = J->preds[k0] == p0 && J->preds[1 - k0] == p1, phis = false;
      for (Inst* p : J->insts)
        if (!p->dead && p->op == Op::Phi) {
          phis = true;
          ok &= p->ty == IT_W;
        }
      if (!ok || !phis)
        continue;
      if (h0)
        hoist(s0, B);
      if (h1)
        hoist(s1, B);
      Inst* c = t->args[0];
      for (Inst* p : J->insts) {
        if (p->dead || p->op != Op::Phi)
          continue;
        Inst* sel = insertAt(B, B->insts.n - 1, Op::Select, IT_W, t->loc);
        addArg(sel, c);
        addArg(sel, p->args[k0]);
        addArg(sel, p->args[1 - k0]);
        replace(p, sel);
      }
      // B jumps to J, the sides are left unreachable
      if (h0)
        removeEdge(s0, J);
      if (h1)
        removeEdge(s1, J);
      while (B->succs.n)
        removeEdge(B, B->succs[0]);
      removeUser(c, t);
      t->args.clear();
      t->op = Op::Br;
      t->tgt[0] = J;
      t->tgt[1] = nullptr;
      B->succs.push(J);
      J->preds.push(B);
      changed = true;
    }
  }

  // --- merged conditions ---

  // A branch on a compare of x with a constant to O or to B, where B only
  // branches on another such compare of x to O or to F: x reaches O for
  // the union of both sets (LLVM's FoldBranchToCommonDest, then InstCombine
  // merging the compares' constant ranges). Sets are wrapped intervals of
  // W-bit words, so the union, or its complement, becomes one compare: an
  // interval [lo, lo + len] (x - lo) <=u len, two values d apart for a
  // power of two d ((x - lo) & ~d) == 0 (c >= '0' && c <= '9', c == 'E' || c == 'e').
  struct Ival {
    u64 lo, len;
  };  // len + 1 values from lo, modulo 2^W
  u64 wmask() { return lowMask(M.wordBits); }
  // the values of x where compare c holds, x a value plus a constant; false
  // for an empty set or another condition
  bool condSet(Inst* c, Inst*& x, Ival& s) {
    if (!isCmp(c->op) || c->imm || c->args[0]->ty != IT_W)
      return false;
    u64 m = wmask(), smin = (m >> 1) + 1, smax = m >> 1;
    bool left = isC(c->args[1]);
    if (!left && !isC(c->args[0]))
      return false;
    Inst* v = c->args[left ? 0 : 1];
    u64 k = (u64)c->args[left ? 1 : 0]->imm & m;
    switch (c->op) {
    case Op::Eq: s = Ival{k, 0}; break;
    case Op::Ne: s = Ival{(k + 1) & m, m - 1}; break;
    case Op::LtU:
      if (left ? !k : k == m)
        return false;
      s = left ? Ival{0, k - 1} : Ival{(k + 1) & m, m - k - 1};
      break;
    case Op::LeU: s = left ? Ival{0, k} : Ival{k, m - k}; break;
    case Op::LtS:
      if (left ? k == smin : k == smax)
        return false;
      s = left ? Ival{smin, (k - 1 - smin) & m} : Ival{(k + 1) & m, (smax - k - 1) & m};
      break;
    case Op::LeS: s = left ? Ival{smin, (k - smin) & m} : Ival{k, (smax - k) & m}; break;
    default: return false;
    }
    // x + k2 in s: x in s - k2
    x = v;
    if (v->op == Op::Add && isC(v->args[1]) && v->args[1]->ty == IT_W) {
      x = v->args[0];
      s.lo = (s.lo - (u64)v->args[1]->imm) & m;
    }
    return true;
  }
  Ival complement(Ival s) {
    u64 m = wmask();
    return Ival{(s.lo + s.len + 1) & m, m - s.len - 1};
  }
  // a ∪ b as one interval (len m: all values); false if they are apart
  bool unite(Ival a, Ival b, Ival& u) {
    u64 m = wmask();
    for (u32 k = 0; k < 2; k++, std::swap(a, b)) {
      u64 d = (b.lo - a.lo) & m;
      if (a.len != m && d > a.len + 1)
        continue;
      // b's end as an offset from a.lo, at most m
      u64 e = b.len > m - d ? m : d + b.len;
      u = Ival{a.lo, e > a.len ? e : a.len};
      return true;
    }
    return false;
  }
  // x in s as a compare before the terminator of A
  Inst* inSet(Block* A, Inst* x, Ival s) {
    u64 m = wmask();
    Inst* t = A->term();
    auto k = [&](u64 v) { return constBefore(t, canonW((i64)(v & m), M.wordBits), IT_W); };
    auto op = [&](Op o, Inst* a, Inst* b) {
      Inst* i = insertAt(A, A->insts.n - 1, o, IT_W, t->loc);
      addArg(i, a);
      addArg(i, b);
      return i;
    };
    if (!s.len)
      return op(Op::Eq, x, k(s.lo));
    if (!s.lo)
      return op(Op::LeU, x, k(s.len));
    if (s.lo + s.len == m)
      return op(Op::LeU, k(s.lo), x);
    return op(Op::LeU, op(Op::Add, x, k(0 - s.lo)), k(s.len));
  }
  // a set of words as sorted intervals [lo, hi], disjoint and not adjacent
  struct Range {
    u64 lo, hi;
  };
  void toRanges(Ival s, Vec<Range>& r) {
    u64 m = wmask();
    r.clear();
    if (s.len == m) {
      r.push(Range{0, m});
      return;
    }
    u64 hi = (s.lo + s.len) & m;
    if (hi >= s.lo)
      r.push(Range{s.lo, hi});
    else {
      r.push(Range{0, hi});
      r.push(Range{s.lo, m});
    }
  }
  void uniteRanges(Vec<Range>& a, const Vec<Range>& b) {
    for (const Range& x : b)
      a.push(x);
    msort(a, [](const Range& x, const Range& y) { return x.lo < y.lo; });
    u32 k = 0;
    for (u32 i = 0; i < a.n; i++) {
      if (k && (a[k - 1].hi == wmask() || a[i].lo <= a[k - 1].hi + 1)) {
        if (a[i].hi > a[k - 1].hi)
          a[k - 1].hi = a[i].hi;
      } else
        a[k++] = a[i];
    }
    a.resize(k);
  }
  void complementRanges(const Vec<Range>& a, Vec<Range>& c) {
    u64 m = wmask(), next = 0;
    c.clear();
    for (const Range& x : a) {
      if (x.lo > next)
        c.push(Range{next, x.lo - 1});
      if (x.hi == m)
        return;
      next = x.hi + 1;
    }
    c.push(Range{next, m});
  }
  // the set as one wrapped interval
  bool asIval(const Vec<Range>& r, Ival& s) {
    u64 m = wmask();
    if (r.n == 1) {
      s = Ival{r[0].lo, r[0].hi - r[0].lo};
      return true;
    }
    if (r.n == 2 && !r[0].lo && r[1].hi == m) {
      s = Ival{r[1].lo, (r[0].hi - r[1].lo) & m};
      return true;
    }
    return false;
  }
  Inst* op2(Block* A, Op o, Inst* a, Inst* b) {
    Inst* t = A->term();
    Inst* i = insertAt(A, A->insts.n - 1, o, IT_W, t->loc);
    addArg(i, a);
    addArg(i, b);
    return i;
  }
  Inst* kBefore(Block* A, u64 v) { return constBefore(A->term(), canonW((i64)(v & wmask()), M.wordBits), IT_W); }
  // a test of one compare: an interval, or the values lo and lo + d (a
  // power of two)
  struct Test {
    Ival iv;
    u64 d;
  };
  // the set as such tests: intervals (one wrapping around the end), pairs
  void testsOf(const Vec<Range>& r, Vec<Test>& t) {
    u64 m = wmask();
    t.clear();
    u32 from = 0, to = r.n;
    if (r.n >= 2 && !r[0].lo && r[r.n - 1].hi == m) {
      t.push(Test{Ival{r[r.n - 1].lo, (r[0].hi - r[r.n - 1].lo) & m}, 0});
      from = 1;
      to = r.n - 1;
    }
    for (u32 k = from; k < to; k++) {
      if (k + 1 < to && r[k].lo == r[k].hi && r[k + 1].lo == r[k + 1].hi) {
        u64 d = r[k + 1].lo - r[k].lo;
        if (!(d & (d - 1))) {
          t.push(Test{Ival{r[k].lo, 0}, d});
          k++;
          continue;
        }
      }
      t.push(Test{Ival{r[k].lo, r[k].hi - r[k].lo}, 0});
    }
  }
  // one test before A's terminator: an interval, or a pair
  // (x - lo) & ~d == 0, x & ~d == lo where lo lacks d
  Inst* emitTest(Block* A, Inst* x, const Test& te) {
    if (!te.d)
      return inSet(A, x, te.iv);
    u64 lo = te.iv.lo, d = te.d;
    Inst* v = x;
    if (lo & d) {
      v = op2(A, Op::Add, x, kBefore(A, 0 - lo));
      lo = 0;
    }
    Inst *km = kBefore(A, ~d), *kl = kBefore(A, lo);
    return op2(A, Op::Eq, op2(A, Op::And, v, km), kl);
  }
  // A chain of branches on compares of x with constants, each to O or to
  // the next, the last one to F: x reaches O for the union of the sets
  // (LLVM's FoldBranchToCommonDest and switch lowering by clusters). The
  // set or its complement, whichever needs fewer, is tested one interval
  // per branch (c >= '0' && c <= '9' one, st == 3 || st == 0 || st == 1
  // two); the prefix of the chain that saves the most branches.
  void mergeConditions() {
    u64 m = wmask();
    Vec<Block*> chain, finals;
    Vec<Vec<Range>> sets;
    Vec<Range> q, cur, neg;
    Vec<Test> ts, tn;
    for (u32 ai = 0; ai < f->blocks.n; ai++) {
      Block* A = f->blocks[ai];
      Inst* ta = A->term();
      // blocks a merge left without a way in keep their branches until cleanup
      if ((A != f->blocks[0] && !A->preds.n) || !ta || ta->op != Op::CondBr || ta->tgt[0] == ta->tgt[1])
        continue;
      for (u32 bi = 0; bi < 2; bi++) {
        Block* O = ta->tgt[1 - bi];
        Inst* x;
        Ival p;
        if (!condSet(ta->args[0], x, p) || isC(x) || p.len == m)
          continue;
        toRanges(bi == 0 ? complement(p) : p, cur);
        u32 ka = 0;
        while (ka < O->preds.n && O->preds[ka] != A)
          ka++;
        if (ka == O->preds.n)
          continue;
        chain.clear();
        finals.clear();
        sets.clear();
        for (Block *prev = A, *b = ta->tgt[bi];;) {
          Inst* tb = b->term();
          if (b == A || b->preds.n != 1 || b->preds[0] != prev || !tb || tb->op != Op::CondBr || tb->tgt[0] == tb->tgt[1])
            break;
          u32 oi = tb->tgt[0] == O ? 0 : tb->tgt[1] == O ? 1
                                                         : 2;
          if (oi == 2)
            break;
          Block* F = tb->tgt[1 - oi];
          bool dup = F == b || F == A;
          for (Block* c : chain)
            dup |= F == c;
          Inst* c2 = tb->args[0];
          u32 uses = 0;
          for (Inst* u2 : c2->users)
            uses += u2->op != Op::DbgValue;
          bool only = !dup && c2->bb == b && uses == 1;
          for (Inst* i : b->insts)
            only &= i->dead || i == tb || i == c2 || isC(i) || i->op == Op::DbgValue;
          Inst* x2;
          Ival qi;
          if (!only || !condSet(c2, x2, qi) || x2 != x || qi.len == m)
            break;
          // O's phis take the same value from A and from b
          u32 kb = 0;
          while (O->preds[kb] != b)
            kb++;
          bool same = true;
          for (Inst* i : O->insts)
            if (!i->dead && i->op == Op::Phi)
              same &= i->args[ka] == i->args[kb];
          if (!same)
            break;
          toRanges(oi == 1 ? complement(qi) : qi, q);
          uniteRanges(cur, q);
          chain.push(b);
          finals.push(F);
          sets.add();
          for (Range& r : cur)
            sets.back().push(r);
          prev = b;
          b = F;
        }
        // the prefix saving the most branches (n + 1 compares before)
        u32 best = 0, saved = 0;
        bool toO = true;
        for (u32 n = chain.n; n > 0; n--) {
          if (sets[n - 1].n == 1 && sets[n - 1][0].lo == 0 && sets[n - 1][0].hi == m)
            continue;
          complementRanges(sets[n - 1], neg);
          testsOf(sets[n - 1], ts);
          testsOf(neg, tn);
          u32 k = ts.n < tn.n ? ts.n : tn.n;
          if (k < n + 1 && n + 1 - k > saved) {
            saved = n + 1 - k;
            best = n;
          }
        }
        if (!best)
          continue;
        u32 n = best;
        complementRanges(sets[n - 1], neg);
        testsOf(sets[n - 1], ts);
        testsOf(neg, tn);
        // fewer tests; of one interval each, the shorter (as before)
        toO = ts.n < tn.n;
        if (ts.n == tn.n) {
          toO = true;
          if (ts.n == 1 && !ts[0].d && !tn[0].d)
            toO = !(tn[0].iv.len < ts[0].iv.len || (tn[0].iv.len == ts[0].iv.len && tn[0].iv.lo < ts[0].iv.lo));
        }
        Vec<Test>& tests = toO ? ts : tn;
        Block *F = finals[n - 1], *last = chain[n - 1];
        Block *T = toO ? O : F, *E = toO ? F : O;
        // what T and E's phis take: O's from A, F's from the last block
        // (its constants made in A)
        u32 kf = 0;
        while (F->preds[kf] != last)
          kf++;
        // constants of the chain that value numbering shares with other blocks move to A
        for (u32 k = 0; k < n; k++)
          for (u32 j = chain[k]->insts.n; j-- > 0;) {
            Inst* i = chain[k]->insts[j];
            bool out = false;
            for (Inst* u : i->users)
              out |= !i->dead && isC(i) && u->op != Op::DbgValue && u->bb != chain[k];
            if (!out)
              continue;
            chain[k]->insts.erase(j);
            A->insts.insert(indexOf(A, ta), i);
            i->bb = A;
          }
        Vec<Inst*> vo, vf;
        for (Inst* i : O->insts)
          if (!i->dead && i->op == Op::Phi)
            vo.push(i->args[ka]);
        for (Inst* i : F->insts)
          if (!i->dead && i->op == Op::Phi) {
            Inst* v = i->args[kf];
            vf.push(v->bb == last ? constBefore(ta, v->imm, v->ty) : v);
          }
        Vec<Inst*>&vt = toO ? vo : vf, &ve = toO ? vf : vo;
        // the chain is left without a way in
        for (u32 k = 0; k < n; k++)
          for (Inst* i : chain[k]->insts)
            if (!i->dead && i->op == Op::DbgValue)
              kill(i);
        for (u32 k = 0; k < n; k++)
          removeEdge(chain[k], O);
        removeEdge(last, F);
        for (u32 k = n; k-- > 1;)
          removeEdge(chain[k - 1], chain[k]);
        removeEdge(A, chain[0]);
        removeEdge(A, O);
        removeUser(ta->args[0], ta);
        ta->args.clear();
        // a block per test: to T where it holds, else on to the next, the
        // last one to E
        auto edge = [&](Block* from, Block* to, Vec<Inst*>& vals) {
          from->succs.push(to);
          to->preds.push(from);
          u32 j = 0;
          for (Inst* i : to->insts)
            if (!i->dead && i->op == Op::Phi)
              addArg(i, vals[j++]);
        };
        Block* b = A;
        for (u32 k = 0; k < tests.n; k++) {
          Inst* c = emitTest(b, x, tests[k]);
          Inst* t = b->term();
          addArg(t, c);
          t->tgt[0] = T;
          edge(b, T, vt);
          if (k + 1 == tests.n) {
            t->tgt[1] = E;
            edge(b, E, ve);
            break;
          }
          Block* nb = blockAfter(b);
          Inst* j = M.A.make<Inst>();
          j->op = Op::CondBr;
          j->ty = IT_VOID;
          j->id = f->nextId++;
          j->bb = nb;
          j->loc = ta->loc;
          nb->insts.push(j);
          t->tgt[1] = nb;
          b->succs.push(nb);
          nb->preds.push(b);
          b = nb;
        }
        changed = true;
        break;
      }
    }
  }

  // a block ending in a jump to its only successor, which has no other
  // predecessor, takes over that successor's instructions
  void mergeBlocks() {
    for (Block* b : f->blocks) {
      for (;;) {
        Inst* t = b->term();
        if (!t || t->op != Op::Br)
          break;
        Block* s = t->tgt[0];
        if (s == b || s == f->blocks[0] || s->preds.n != 1)
          break;
        for (Inst* p : s->insts)
          if (p->op == Op::Phi && !p->dead)
            replace(p, p->args[0]);
        b->insts.pop();
        t->dead = true;
        irEpoch++;
        for (Inst* i : s->insts)
          if (!i->dead) {
            i->bb = b;
            b->insts.push(i);
          }
        s->insts.clear();
        b->succs.clear();
        for (Block* x : s->succs) {
          b->succs.push(x);
          for (Block*& p : x->preds)
            if (p == s)
              p = b;
        }
        s->succs.clear();
        s->preds.clear();
        changed = true;
      }
    }
  }

  // a block of only a jump: its predecessors jump to the target directly,
  // the target's phis take the block's value for each of them; only: just
  // the blocks it marks (by id), into targets without phis
  void forward(const Vec<u8>* only = nullptr) {
    for (Block* X : f->blocks) {
      Inst* t = X->term();
      if (!t || t->op != Op::Br || X == f->blocks[0] || !X->preds.n || (only && !(*only)[X->id]))
        continue;
      Block* S = t->tgt[0];
      if (S == X)
        continue;
      bool empty = true, ends = false;
      for (Inst* i : X->insts) {
        ends |= !i->dead && i->op == Op::SlotEnd;
        empty &= i->dead || i == t || i->op == Op::DbgValue || i->op == Op::SlotEnd;
      }
      if (!empty)
        continue;
      u32 xs = 0;
      while (S->preds[xs] != X)
        xs++;
      bool phis = false;
      for (Inst* i : S->insts)
        phis |= !i->dead && i->op == Op::Phi;
      if (only && phis)
        continue;
      for (u32 k = X->preds.n; k-- > 0;) {
        Block* p = X->preds[k];
        // a predecessor of S already would need two values in S's phis
        bool already = false;
        for (Block* q : S->preds)
          already |= q == p;
        // the ends of slots move to a predecessor without other ways; one
        // with others keeps X on its edge (else the slots live to the end)
        if ((already && phis) || (ends && p->succs.n > 1))
          continue;
        for (Inst* i : X->insts)
          if (!i->dead && i->op == Op::SlotEnd)
            insertAt(p, p->insts.n - 1, Op::SlotEnd, IT_VOID, i->loc)->imm = i->imm;
        Inst* pt = p->term();
        for (u32 q = 0; q < countof(pt->tgt); q++)
          if (pt->tgt[q] == X) {
            pt->tgt[q] = S;
            break;
          }
        for (Block*& s : p->succs)
          if (s == X) {
            s = S;
            break;
          }
        X->preds.erase(k);
        S->preds.push(p);
        for (Inst* i : S->insts)
          if (!i->dead && i->op == Op::Phi)
            addArg(i, i->args[xs]);
        changed = true;
      }
      // unreachable now, irCleanup removes it and its phi operands
      if (!X->preds.n)
        for (Inst* i : X->insts)
          if (i->op == Op::DbgValue && !i->dead)
            kill(i);
    }
  }

  // --- dominator based common subexpression elimination ---

  Vec<Block*> rpo;
  Vec<i32> order, idom;   // by block id
  Vec<Vec<Block*>> kids;  // dominator tree
  u64 domHash = 0;

  u64 cfgHash() const {
    u64 h = 0x9E3779B97F4A7C15ull ^ f->blocks.n;
    auto mix = [&](u64 v) { h = (h ^ v) * 0x9E3779B97F4A7C15ull; };
    for (u32 k = 0; k < f->blocks.n; k++) {
      Block* b = f->blocks[k];
      mix((u64)(uintptr_t)b);
      mix(b->id == k ? k : ~0ull);
      mix(b->preds.n);
      for (Block* p : b->preds)
        mix((u64)(uintptr_t)p);
      mix(b->succs.n);
      for (Block* s : b->succs)
        mix((u64)(uintptr_t)s);
    }
    return h ? h : 1;
  }

  void dominators() {
    u64 h = cfgHash();
    if (h == domHash && rpo.n && idom.n == f->blocks.n && kids.n == f->blocks.n)
      return;
    dominatorTree(f, rpo, order, idom);
    u32 nb = f->blocks.n;
    kids.clear();
    kids.resize(nb);
    for (Block* b : rpo)
      if (b->id && idom[b->id] >= 0)
        kids[idom[b->id]].push(b);
    domHash = cfgHash();
  }

  // chained hash table, scopes undo their insertions in LIFO order
  struct Entry {
    u64 h;
    Inst* i;
    i32 next;
  };
  Vec<Entry> ents;
  Vec<i32> heads;

  static bool samePhi(Inst* x, Inst* y) {
    if (x->op != Op::Phi || x->bb != y->bb || x->ty != y->ty || x->args.n != y->args.n)
      return false;
    for (u32 k = 0; k < x->args.n; k++) {
      Inst *a = x->args[k], *c = y->args[k];
      if (a != c && !(isC(a) && isC(c) && a->ty == c->ty && a->imm == c->imm))
        return false;
    }
    return true;
  }
  // vector values stay in their block: they have no spill slots, and the
  // vectorizer counts their registers per block
  void cseBlock(Block* b) {
    u32 mark = ents.n;
    u32 mask = heads.n - 1;
    for (Inst* i : b->insts) {
      // phis of one block with equal operands are one value
      if (i->op == Op::Phi && !i->dead) {
        u64 h = (u64)(uintptr_t)b * 0x9E3779B97F4A7C15ull;
        for (Inst* a : i->args)
          h = h * 31 + (isC(a) ? (u64)a->imm ^ a->ty : (u64)(uintptr_t)a);
        Inst* found = nullptr;
        for (i32 e = heads[h & mask]; e >= 0 && !found; e = ents[e].next)
          if (ents[e].h == h && samePhi(ents[e].i, i))
            found = ents[e].i;
        if (found) {
          replace(i, found);
          continue;
        }
        ents.push(Entry{h, i, heads[h & mask]});
        heads[h & mask] = (i32)ents.n - 1;
        continue;
      }
      if (!numberable(i))
        continue;
      u64 h = valueHash(i);
      Inst* found = nullptr;
      for (i32 e = heads[h & mask]; e >= 0; e = ents[e].next)
        if (ents[e].h == h && valueEqual(ents[e].i, i)) {
          found = ents[e].i;
          break;
        }
      if (found && (!isVecTy(i->ty) || found->bb == b)) {
        replace(i, found);
        continue;
      }
      ents.push(Entry{h, i, heads[h & mask]});
      heads[h & mask] = (i32)ents.n - 1;
    }
    for (Block* k : kids[b->id])
      cseBlock(k);
    while (ents.n > mark) {
      heads[ents.back().h & mask] = ents.back().next;
      ents.pop();
    }
  }

  void cse() {
    dominators();
    u32 n = 64;
    while (n < f->nextId)
      n *= 2;
    heads.clear();
    heads.resize(n);
    heads.fill(-1);
    ents.clear();
    cseBlock(f->blocks[0]);
  }

  bool dominates(Block* a, Block* b) {
    for (i32 x = (i32)b->id;; x = idom[x]) {
      if (x == (i32)a->id)
        return true;
      if (x <= 0 || idom[x] < 0 || idom[x] == x)
        return x == (i32)a->id;
    }
  }

  // --- code hoisting ---

  // An operation both successors of a branch compute, each with the branch's
  // block as its only predecessor, runs once at that block's end (code
  // hoisting of very busy expressions: Muchnick, "Advanced Compiler Design
  // and Implementation", 1997, 13.5). Loads and divisions only from before
  // any side effect of their blocks; constants and addresses go along.
  struct HEnt {
    u64 h;
    Inst* i;
    i32 next;
  };
  static bool leaf(Inst* i) { return !i->args.n && numberable(i); }
  static bool ordered(Inst* i) {
    return i->op == Op::Load || i->op == Op::DivS || i->op == Op::DivU || i->op == Op::RemS || i->op == Op::RemU;
  }
  static bool effect(Inst* i) { return !i->dead && !isPure(i) && i->op != Op::DbgValue; }
  // i computes its value from operands available at the end of s's predecessor
  static bool hoistable(Inst* i, Block* s) {
    if (i->dead || i->op == Op::Phi || leaf(i) || isVecTy(i->ty) ||
        !(numberable(i) || (i->op == Op::Load && !i->vol)))
      return false;
    for (Inst* a : i->args)
      if (a->bb == s && !leaf(a))
        return false;
    return true;
  }
  static u64 hoistKey(Inst* i) {
    u64 h = (u64)i->op * 1000003u ^ (u64)i->ty * 7919u ^ (u64)i->imm * 31u ^ (u64)i->size << 8 ^ (u64)i->sign;
    u64 sum = 0, seq = 0;
    for (Inst* a : i->args) {
      u64 k = leaf(a) ? valueHash(a) : (u64)(uintptr_t)a * 0xC2B2AE3D27D4EB4Full;
      sum += k;
      seq = seq * 31 ^ k;
    }
    return h ^ (commutative(i->op) ? sum : seq);
  }
  static bool sameOperand(Inst* a, Inst* b) { return a == b || (leaf(a) && leaf(b) && valueEqual(a, b)); }
  static bool sameOp(Inst* x, Inst* y) {
    if (x->op != y->op || x->ty != y->ty || x->imm != y->imm || x->size != y->size || x->sign != y->sign ||
        x->aux != y->aux || x->args.n != y->args.n)
      return false;
    if (x->args.n == 1)
      return sameOperand(x->args[0], y->args[0]);
    return (sameOperand(x->args[0], y->args[0]) && sameOperand(x->args[1], y->args[1])) ||
           (commutative(x->op) && sameOperand(x->args[0], y->args[1]) && sameOperand(x->args[1], y->args[0]));
  }
  static void moveToEnd(Inst* i, Block* B) {
    i->bb = B;
    B->insts.insert(B->insts.n - 1, i);
  }
  void hoistCommon() {
    Vec<u8> late;
    Vec<HEnt> ents;
    Vec<i32> heads;
    for (Block* B : f->blocks) {
      Inst* t = B->term();
      if (!t || t->op != Op::CondBr)
        continue;
      Block *s0 = t->tgt[0], *s1 = t->tgt[1];
      if (s0 == s1 || s0 == B || s1 == B || s0->preds.n != 1 || s1->preds.n != 1)
        continue;
      late.resize(f->nextId);
      u32 n = 16;
      while (n < 2 * s1->insts.n)
        n *= 2;
      heads.resize(n);
      heads.fill(-1);
      ents.clear();
      // s1's candidates, more as their operands are hoisted
      auto offer = [&](Inst* j) {
        if (j->bb != s1 || !hoistable(j, s1) || (late[j->id] && ordered(j)))
          return;
        u64 h = hoistKey(j);
        ents.push(HEnt{h, j, heads[h & (n - 1)]});
        heads[h & (n - 1)] = (i32)ents.n - 1;
      };
      bool side = false;
      for (Inst* j : s1->insts) {
        late[j->id] = side;
        side |= effect(j);
      }
      for (Inst* j : s1->insts)
        offer(j);
      side = false;
      bool any = false;
      for (Inst* i : s0->insts) {
        if (i->dead)
          continue;
        bool now = side;
        side |= effect(i);
        if (!hoistable(i, s0) || (now && ordered(i)))
          continue;
        u64 h = hoistKey(i);
        Inst* j = nullptr;
        for (i32 e = heads[h & (n - 1)]; e >= 0 && !j; e = ents[e].next)
          if (ents[e].h == h && !ents[e].i->dead && sameOp(i, ents[e].i))
            j = ents[e].i;
        if (!j)
          continue;
        for (Inst* a : i->args)
          if (a->bb == s0)
            moveToEnd(a, B);
        moveToEnd(i, B);
        if (i->lowBits != j->lowBits)
          i->lowBits = 0;
        replace(j, i);
        any = true;
        for (u32 u = 0; u < i->users.n; u++)
          offer(i->users[u]);
      }
      if (!any)
        continue;
      u32 w = 0;
      for (Inst* i : s0->insts)
        if (i->bb == s0)
          s0->insts[w++] = i;
      s0->insts.resize(w);
    }
  }

  // --- SSA repair ---

  // A value defined in several blocks (a copy of its instruction, or a
  // value standing in for it): every use outside them reads the
  // definition that reaches it, with new phis where definitions meet
  // (Braun et al., "Simple and Efficient Construction of SSA Form").
  struct Repair {
    Opt& o;
    u8 ty;
    Vec<Inst*> end, phi;  // by block id: value at the end, phi at the entry
    Vec<u8> def;
    Inst* none = nullptr;  // the value before any definition, if there is one
    Inst* dead = nullptr;  // the value in blocks left unreachable, if any
    Repair(Opt& op, u8 t) : o(op), ty(t) {
      u32 n = o.f->blocks.n;
      for (u32 k = 0; k < n; k++)
        o.f->blocks[k]->id = k;
      end.resize(n);
      phi.resize(n);
      def.resize(n);
    }
    void define(Block* b, Inst* v) {
      end[b->id] = v;
      def[b->id] = 1;
    }
    Inst* atEnd(Block* b) { return end[b->id] ? end[b->id] : atEntry(b); }
    Inst* atEntry(Block* b) {
      Vec<Block*> chain;
      Inst* v = nullptr;
      Block* at = b;
      while (at->preds.n == 1) {
        Block* p = at->preds[0];
        if (end[p->id]) {
          v = end[p->id];
          break;
        }
        chain.push(p);
        at = p;
      }
      if (!v && !at->preds.n) {
        if (dead && at != o.f->blocks[0])
          v = dead;
        else if (!none)
          fatal("internal: SSA repair without a reaching definition");
        else
          v = none;
      }
      if (!v) {
        if (!phi[at->id]) {
          Inst* x = o.M.A.make<Inst>();
          x->op = Op::Phi;
          x->ty = ty;
          x->id = o.f->nextId++;
          x->bb = at;
          x->loc = at->insts.n ? at->insts[0]->loc : Loc();
          at->insts.insert(0, x);
          phi[at->id] = x;
          if (!def[at->id])
            end[at->id] = x;
          for (Block* p : at->preds)
            addArg(x, atEnd(p));
        }
        v = phi[at->id];
      }
      for (Block* c : chain)
        end[c->id] = v;
      if (at != b && !def[b->id] && b->preds.n == 1)
        end[b->id] = v;
      return v;
    }
    // the uses of v outside the defining blocks and the blocks in skip
    void rewrite(Inst* v, const Vec<u8>* skip = nullptr) {
      Vec<Inst*> us;
      for (Inst* u : v->users)
        if (!skip || u->bb->id >= skip->n || !(*skip)[u->bb->id])
          us.push(u);
      for (Inst* u : us) {
        if (u->dead || u->op == Op::Phi)
          continue;
        if (def[u->bb->id])
          continue;
        Inst* r = atEntry(u->bb);
        if (r != v)
          o.swapArg(u, v, r);
      }
      for (Inst* u : us) {
        if (u->dead || u->op != Op::Phi || phi[u->bb->id] == u)
          continue;
        for (u32 k = 0; k < u->args.n; k++) {
          if (u->args[k] != v)
            continue;
          Inst* r = atEnd(u->bb->preds[k]);
          if (r != v)
            o.setArg(u, k, r);
        }
      }
    }
  };
  // every operand v of u becomes r
  void swapArg(Inst* u, Inst* v, Inst* r) {
    for (u32 k = 0; k < u->args.n; k++)
      if (u->args[k] == v)
        setArg(u, k, r);
  }

  // --- jump threading ---

  // The value x of block T on the edge from its k-th predecessor p, when
  // known: a constant, or p's own branch condition, which the edge decides
  // (exact for compares, else only nonzero).
  bool edgeValue(Block* T, u32 k, Inst* x, i64& v, bool& exact, u32 depth) {
    Block* p = T->preds[k];
    exact = true;
    if (isC(x) && !isFloatTy(x->ty)) {
      v = x->imm;
      return true;
    }
    if (x->bb != T || depth > 4)
      return false;
    if (x->op == Op::Phi) {
      Inst* a = x->args[k];
      if (isC(a) && !isFloatTy(a->ty)) {
        v = a->imm;
        return true;
      }
      Inst* t = p->term();
      if (t && t->op == Op::CondBr && t->args[0] == a && t->tgt[0] != t->tgt[1]) {
        v = t->tgt[0] == T ? 1 : 0;
        exact = !v || isCmp(a->op) || isFCmp(a->op);
        return true;
      }
      return false;
    }
    if (!binary(x->op) || x->op == Op::RotL || x->op == Op::RotR || isFloatTy(x->args[0]->ty))
      return false;
    i64 a, b;
    bool ea, eb;
    if (!edgeValue(T, k, x->args[0], a, ea, depth + 1) || !edgeValue(T, k, x->args[1], b, eb, depth + 1) || !ea || !eb)
      return false;
    return foldBinary(x->op, x->args[0]->ty, a, b, M.wordBits, v, (u32)x->imm);
  }

  // Value ranges known on an edge (LLVM's JumpThreading with
  // LazyValueInfo): the conditions of the branches that lead to it.
  struct Known {
    i64 slo, shi;  // signed, of the compare's width
    u64 ulo, uhi;
    Vec<i64> ne;
  };
  struct Fact {
    Inst* c;
    bool v;
  };
  // facts on the edge from T's k-th predecessor: its branch, then those at
  // the entry of each dominator reached through a single conditional edge
  void edgeFacts(Block* T, u32 k, Vec<Fact>& fs) {
    Block* p = T->preds[k];
    Inst* t = p->term();
    if (t && t->op == Op::CondBr && t->tgt[0] != t->tgt[1])
      fs.push(Fact{t->args[0], t->tgt[0] == T});
    factsAt(p, fs);
  }
  // facts at b's entry: the branches into each dominator entered over a
  // single conditional edge (current dominators)
  void factsAt(Block* b, Vec<Fact>& fs) {
    for (u32 d = 0; d < 16 && b != f->blocks[0] && b->id < idom.n && f->blocks[b->id] == b; d++) {
      if (b->preds.n == 1) {
        Inst* q = b->preds[0]->term();
        if (q && q->op == Op::CondBr && q->tgt[0] != q->tgt[1])
          fs.push(Fact{q->args[0], q->tgt[0] == b});
      }
      i32 id = idom[b->id];
      if (id < 0 || id == (i32)b->id)
        break;
      b = f->blocks[(u32)id];
    }
  }
  // x op c with x not constant: x, c and whether the operands were swapped
  static bool cmpConst(Op op, Inst* a0, Inst* a1, Inst*& x, i64& c, bool& swapped) {
    if (!isCmp(op))
      return false;
    swapped = isC(a0);
    x = swapped ? a1 : a0;
    Inst* k = swapped ? a0 : a1;
    if (!isC(k) || isC(x) || isFloatTy(k->ty))
      return false;
    c = k->imm;
    return true;
  }
  // whether x (op) c holds for x = v, all values in the compare's width
  static bool holds(Op op, bool swapped, i64 v, i64 c) {
    i64 a = swapped ? c : v, b = swapped ? v : c;
    switch (op) {
    case Op::Eq: return a == b;
    case Op::Ne: return a != b;
    case Op::LtS: return a < b;
    case Op::LeS: return a <= b;
    case Op::LtU: return (u64)a < (u64)b;
    default: return (u64)a <= (u64)b;
    }
  }
  // the outcome of compare q on the edge into T from its k-th predecessor
  bool edgeDecides(Block* T, u32 k, Inst* q, i64& out) {
    if (q->args.n != 2)
      return false;
    Vec<Fact> fs;
    edgeFacts(T, k, fs);
    Inst *a0 = q->args[0], *a1 = q->args[1];
    if (a0->op == Op::Phi && a0->bb == T)
      a0 = a0->args[k];
    if (a1->op == Op::Phi && a1->bb == T)
      a1 = a1->args[k];
    return decides(fs, q->op, a0, a1, (u32)q->imm, out);
  }
  // the outcome of compare op a0, a1 (imm 32: of the low 32 bits) under fs
  bool decides(const Vec<Fact>& fs, Op op, Inst* a0, Inst* a1, u32 imm, i64& out) {
    for (const Fact& F : fs)
      if (F.c->op == op && F.c->imm == imm && F.c->args.n == 2 && F.c->args[0] == a0 && F.c->args[1] == a1) {
        out = F.v;
        return true;
      }
    Inst* x;
    i64 c;
    bool sw;
    if (!cmpConst(op, a0, a1, x, c, sw))
      return false;
    u32 w = imm == 32 ? 32 : M.wordBits;
    u64 mask = w >= 64 ? ~0ull : (1ull << w) - 1;
    auto sx = [&](i64 v) { return w >= 64 ? v : (i64)((u64)v << (64 - w)) >> (64 - w); };
    Known K{w >= 64 ? INT64_MIN : -(1ll << (w - 1)), w >= 64 ? INT64_MAX : (1ll << (w - 1)) - 1, 0, mask, {}};
    for (const Fact& F : fs) {
      Inst* y;
      i64 d;
      bool fsw;
      if (F.c->args.n != 2 || !cmpConst(F.c->op, F.c->args[0], F.c->args[1], y, d, fsw) || y != x ||
          (F.c->imm == 32 ? 32u : M.wordBits) != w)
        continue;
      Op o = F.c->op;
      bool v = F.v;
      // normalized to x o d, true when v
      if (fsw && o != Op::Eq && o != Op::Ne) {
        // d < x is !(x <= d), d <= x is !(x < d)
        o = o == Op::LtS ? Op::LeS : o == Op::LeS ? Op::LtS
                                 : o == Op::LtU   ? Op::LeU
                                                  : Op::LtU;
        v = !v;
      }
      if (o == Op::Ne) {
        o = Op::Eq;
        v = !v;
      }
      i64 s = sx(d);
      u64 u = (u64)d & mask;
      // an edge no execution takes: nothing to decide
      if ((o == Op::LtS && v && s == sx((i64)(mask ^ (mask >> 1)))) || (o == Op::LeS && !v && s == (i64)(mask >> 1)) ||
          (o == Op::LtU && v && !u) || (o == Op::LeU && !v && u == mask))
        return false;
      switch (o) {
      case Op::Eq:
        if (v) {
          K.slo = std::max(K.slo, s);
          K.shi = std::min(K.shi, s);
          K.ulo = std::max(K.ulo, u);
          K.uhi = std::min(K.uhi, u);
        } else
          K.ne.push(s);
        break;
      case Op::LtS:  // x < s, or x >= s
        if (v)
          K.shi = std::min(K.shi, s - 1);
        else
          K.slo = std::max(K.slo, s);
        break;
      case Op::LeS:
        if (v)
          K.shi = std::min(K.shi, s);
        else
          K.slo = std::max(K.slo, s + 1);
        break;
      case Op::LtU:
        if (v)
          K.uhi = std::min(K.uhi, u - 1);
        else
          K.ulo = std::max(K.ulo, u);
        break;
      default:
        if (v)
          K.uhi = std::min(K.uhi, u);
        else
          K.ulo = std::max(K.ulo, u + 1);
        break;
      }
    }
    // the non-negative parts of both views agree
    if (K.slo >= 0) {
      K.ulo = std::max(K.ulo, (u64)K.slo);
      K.uhi = std::min(K.uhi, (u64)K.shi);
    }
    if (K.uhi <= (mask >> 1)) {
      K.slo = std::max(K.slo, (i64)K.ulo);
      K.shi = std::min(K.shi, (i64)K.uhi);
    }
    if (K.slo > K.shi || K.ulo > K.uhi)
      return false;
    Op o = op;
    bool sgn = o == Op::LtS || o == Op::LeS;
    i64 cs = sgn ? sx(c) : (i64)((u64)c & mask);
    if (o == Op::Eq || o == Op::Ne) {
      i64 s = sx(c);
      u64 u = (u64)c & mask;
      bool never = s < K.slo || s > K.shi || u < K.ulo || u > K.uhi;
      for (i64 e : K.ne)
        never |= e == s;
      if (never) {
        out = o == Op::Ne;
        return true;
      }
      if (K.slo == K.shi) {
        out = (o == Op::Eq) == (K.slo == s);
        return true;
      }
      return false;
    }
    // monotone in x: decided where both ends of the range agree
    bool lo = sgn ? holds(o, sw, K.slo, cs) : holds(o, sw, (i64)K.ulo, cs);
    bool hi = sgn ? holds(o, sw, K.shi, cs) : holds(o, sw, (i64)K.uhi, cs);
    if (lo != hi)
      return false;
    out = lo;
    return true;
  }

  // A branch or select whose condition the branches into its block's
  // dominators decide (factsAt: the edge dominates it) takes the known
  // value, so a loop's test of an invariant its guard tested folds.
  void dominatingConditions() {
    dominators();
    Vec<Fact> fs;
    for (Block* b : rpo) {
      bool got = false;
      for (u32 j = 0; j < b->insts.n; j++) {
        Inst* i = b->insts[j];
        if (i->dead || !((i->op == Op::CondBr && i->tgt[0] != i->tgt[1]) || i->op == Op::Select) || isC(i->args[0]))
          continue;
        if (!got) {
          fs.clear();
          factsAt(b, fs);
          got = true;
        }
        Inst* c = i->args[0];
        i64 v = 0;
        bool known = false;
        for (const Fact& F : fs)
          if (F.c == c) {
            v = F.v;
            known = true;
          }
        if (!known && !((isCmp(c->op) && decides(fs, c->op, c->args[0], c->args[1], (u32)c->imm, v))))
          continue;
        setArg(i, 0, constBefore(i, v, IT_W));
        changed = true;
        j++;
      }
    }
  }

  // A block of phis and a few pure operations that ends in a branch its
  // predecessor p already decides: p goes to the known target through a
  // copy of the block, which folds to a jump. Loop headers stay, their
  // shape is the vectorizer's and loop rotation's.
  i32 threadBudget = 0;  // copied operations for decisions by known ranges, -1: not yet counted
  void thread() {
    if (threadBudget < 0) {
      threadBudget = 0;
      for (Block* b : f->blocks)
        for (Inst* i : b->insts)
          threadBudget += !i->dead && i->op != Op::DbgValue;
      threadBudget = 16 + threadBudget / 8;
    }
    dominators();
    for (u32 bi = 0; bi < f->blocks.n; bi++) {
      Block* T = f->blocks[bi];
      Inst* t = T->term();
      if (!t || t->op != Op::CondBr || t->tgt[0] == t->tgt[1] || T == f->blocks[0])
        continue;
      bool ok = true, header = false;
      u32 ops = 0;
      for (Inst* i : T->insts) {
        if (i->dead || i == t || i->op == Op::Phi || i->op == Op::DbgValue)
          continue;
        if (!numberable(i) || ++ops > 4) {
          ok = false;
          break;
        }
      }
      for (Block* p : T->preds)
        header |= order[p->id] >= 0 && dominates(T, p);
      if (!ok || header)
        continue;
      for (u32 k = T->preds.n; k-- > 0;) {
        Block* p = T->preds[k];
        Inst* pt = p->term();
        if (!pt || pt->tgt[0] == pt->tgt[1] || p == T)
          continue;
        i64 v;
        bool exact;
        if (!edgeValue(T, k, t->args[0], v, exact, 0)) {
          if (threadBudget < (i32)ops || !edgeDecides(T, k, t->args[0], v))
            continue;
          threadBudget -= (i32)ops + 1;
        }
        threadEdge(T, k, t->tgt[v ? 0 : 1]);
        dominators();
        changed = true;
      }
    }
  }

  void threadEdge(Block* T, u32 k, Block* S) {
    Block* p = T->preds[k];
    Block* Tp = M.A.make<Block>();
    Tp->sealed = Tp->reachable = true;
    Vec<Inst*> map, vals;
    map.resize(f->nextId);
    for (Inst* i : T->insts)
      if (!i->dead && i->op == Op::Phi)
        map[i->id] = i->args[k];
    auto mapped = [&](Inst* a) { return a->id < map.n && map[a->id] && a->bb == T ? map[a->id] : a; };
    for (Inst* i : T->insts) {
      if (i->dead || i->op == Op::Phi || i == T->term())
        continue;
      Inst* c = M.A.make<Inst>();
      c->op = i->op;
      c->ty = i->ty;
      c->size = i->size;
      c->sign = i->sign;
      c->ptr = i->ptr;
      c->tc = i->tc;
      c->imm = i->imm;
      c->aux = i->aux;
      c->loc = i->loc;
      c->id = f->nextId++;
      c->bb = Tp;
      for (Inst* a : i->args)
        addArg(c, mapped(a));
      Tp->insts.push(c);
      map.resize(f->nextId);
      map[i->id] = c;
    }
    Inst* j = M.A.make<Inst>();
    j->op = Op::Br;
    j->ty = IT_VOID;
    j->id = f->nextId++;
    j->bb = Tp;
    j->loc = T->term()->loc;
    j->tgt[0] = S;
    Tp->insts.push(j);
    // S's phis take the values that came from T
    u32 ts = 0;
    while (S->preds[ts] != T)
      ts++;
    for (Inst* x : S->insts)
      if (!x->dead && x->op == Op::Phi)
        addArg(x, mapped(x->args[ts]));
    S->preds.push(Tp);
    Tp->succs.push(S);
    // p's edge moves from T to Tp
    moveEdge(p, T, Tp);
    u32 at = 0;
    while (f->blocks[at] != p)
      at++;
    f->blocks.insert(at + 1, Tp);
    // T without a way in left: so is what only it reached, whose edges go
    // before the repair walks predecessors
    if (!T->preds.n)
      cutUnreachable(f);
    // T's values now also come from Tp
    for (Inst* i : T->insts) {
      if (i->dead || i == T->term() || !map[i->id])
        continue;
      bool outside = false;
      for (Inst* u : i->users)
        outside |= u->bb != T;
      if (!outside)
        continue;
      Repair r(*this, i->ty);
      r.dead = i;  // uses in blocks left unreachable
      r.define(T, i);
      r.define(Tp, map[i->id]);
      r.rewrite(i);
    }
  }

  // --- increments that cannot wrap ---

  // x is a b-bit value extended to the word as SExt (sign) or ZExt would:
  // by its operation, as a phi or select of such values, or as an increment
  // that fits (depth bounds the walk; the dominators must be current); a
  // phi already on the walk's path is assumed so (a cycle adds no values)
  struct ExtStep {
    Inst* x;
    u32 b;
    bool sign;
  };
  Vec<ExtStep> extPath;
  bool extendedFrom(Inst* x, u32 b, bool sign, u32 depth = 4) {
    switch (x->op) {
    case Op::SExt: return sign && x->imm <= b;
    case Op::ZExt:
    case Op::UAddSat: return sign ? x->imm < b : x->imm <= b;
    case Op::Load:
    case Op::Arg:
      return x->size && x->size * 8u <= b && (x->sign == sign || (!x->sign && sign && x->size * 8u < b));
    case Op::Const:
      if (isFloatTy(x->ty))
        return false;
      return sign ? b >= 64 || (x->imm >= -(1ll << (b - 1)) && x->imm < (1ll << (b - 1)))
                  : x->imm >= 0 && (b >= 63 || x->imm < (1ll << b));
    case Op::Phi: {
      for (const ExtStep& e : extPath)
        if (e.x == x && e.b == b && e.sign == sign)
          return true;
      if (!depth)
        return false;
      extPath.push(ExtStep{x, b, sign});
      bool ok = true;
      for (Inst* a : x->args)
        if (a != x && !extendedFrom(a, b, sign, depth - 1)) {
          ok = false;
          break;
        }
      extPath.pop();
      return ok;
    }
    case Op::Select: return depth && extendedFrom(x->args[1], b, sign, depth - 1) && extendedFrom(x->args[2], b, sign, depth - 1);
    case Op::SMin:
    case Op::SMax:
    case Op::UMin:
    case Op::UMax: return depth && extendedFrom(x->args[0], b, sign, depth - 1) && extendedFrom(x->args[1], b, sign, depth - 1);
    case Op::Add: return depth && fitsIncrement(x, b, sign, depth - 1);
    default: return false;
    }
  }
  bool below(Inst* c, Inst* v, u32 b, bool sign) {
    return (c->op == Op::LtS || (c->op == Op::LtU && !sign)) && c->args[0] == v && extendedFrom(c->args[1], b, sign, 2);
  }
  // a branch on p < n with n a b-bit value dominates x
  bool guardedBelow(Inst* x, Inst* p, u32 b, bool sign) {
    for (i32 d = (i32)x->bb->id; d > 0 && idom[d] >= 0 && idom[d] != d; d = idom[d]) {
      Block* D = f->blocks[(u32)d];
      if (D->preds.n != 1)
        continue;
      Inst* t = D->preds[0]->term();
      if (t && t->op == Op::CondBr && t->tgt[0] == D && t->tgt[1] != D && below(t->args[0], p, b, sign))
        return true;
    }
    return false;
  }
  // the edge into blk from its k-th predecessor is taken only where v < n
  // for a b-bit n: the predecessor, or the one above a chain of blocks with
  // a single predecessor, branches to it on v < n
  bool edgeBelow(Block* blk, u32 k, Inst* v, u32 b, bool sign) {
    Block *to = blk, *p = blk->preds[k];
    for (u32 d = 0; d < 8; d++) {
      Inst* t = p->term();
      if (!t)
        return false;
      if (t->op == Op::CondBr)
        return t->tgt[0] == to && t->tgt[1] != to && below(t->args[0], v, b, sign);
      if (t->op != Op::Br || p->preds.n != 1)
        return false;
      to = p;
      p = p->preds[0];
    }
    return false;
  }
  // x = p + 1 for a b-bit p is a b-bit value where p < n for a b-bit n: a
  // branch on it dominates x, or every value entering the phi p is below
  // such an n (x itself, or its extension, by induction). Then p is below
  // the largest b-bit value, which x is at most.
  bool fitsIncrement(Inst* x, u32 b, bool sign, u32 depth) {
    if (x->op != Op::Add || x->ty != IT_W || !isK(x->args[1], 1))
      return false;
    Inst* p = x->args[0];
    auto own = [&](Inst* v) { return v == x || ((v->op == Op::SExt || v->op == Op::ZExt) && v->args[0] == x && v->imm == b); };
    if (p->op == Op::Phi) {
      for (Inst* a : p->args)
        if (a != p && !own(a) && !extendedFrom(a, b, sign, depth))
          return false;
    } else if (!extendedFrom(p, b, sign, depth)) {
      return false;
    }
    if (guardedBelow(x, p, b, sign))
      return true;
    if (p->op != Op::Phi || p->args.n != p->bb->preds.n)
      return false;
    for (u32 k = 0; k < p->args.n; k++)
      if (!edgeBelow(p->bb, k, p->args[k], b, sign))
        return false;
    return true;
  }
  // An extension from b bits of an increment that fits b bits is the
  // increment itself (induction counters of narrow types).
  void boundedIncrements() {
    dominators();
    for (Block* bb : f->blocks)
      for (Inst* i : bb->insts) {
        if (i->dead || (i->op != Op::SExt && i->op != Op::ZExt) || i->imm >= M.wordBits)
          continue;
        if (!fitsIncrement(i->args[0], (u32)i->imm, i->op == Op::SExt, 4))
          continue;
        replace(i, i->args[0]);
        changed = true;
      }
  }

  // --- operator strength reduction ---

  // A product t * v of a loop invariant v and t = p or p + c, p an
  // induction variable (a phi of a loop header whose operands from the loop
  // are p or p + s, s a constant or an invariant) and c a constant, becomes
  // q + c * v of one new induction variable q per (p, v): init * v on entry,
  // plus s * v per step (Allen, Cocke and Kennedy 1981; on SSA, Cooper,
  // Simpson and Vick 2001; t as p + c as SCEV's {c, +, s} * v). Unrolled
  // copies' (p + c) * v share q. Word arithmetic wraps alike, so the values
  // are the same. Runs after the loop passes, which analyze the products.
  struct SrUse {
    Inst* u;
    Inst* v;
    i64 c;
  };
  // v * s (an invariant, or the constant c) in D before its terminator
  Inst* mulAt(Block* D, Inst* v, Inst* s, i64 c) {
    if (!s && c == 1)
      return v;
    Inst* t = D->insts.back();
    Inst* m = insertAt(D, D->insts.n - 1, Op::Mul, IT_W, t->loc);
    addArg(m, v);
    addArg(m, s ? s : constBefore(m, canonW(c, M.wordBits), IT_W));
    return m;
  }
  void strengthReduce() {
    dominators();
    Vec<u8> body;
    Vec<Block*> work, latches;
    Vec<SrUse> cand;
    for (u32 hi = 0; hi < rpo.n; hi++) {
      Block* H = rpo[hi];
      latches.clear();
      for (Block* p : H->preds)
        if (order[p->id] >= 0 && dominates(H, p))
          latches.push(p);
      if (!latches.n || idom[H->id] < 0)
        continue;
      body.resize(f->blocks.n);
      body.fill(0);
      body[H->id] = 1;
      work.clear();
      for (Block* l : latches)
        if (!body[l->id]) {
          body[l->id] = 1;
          work.push(l);
        }
      while (work.n) {
        Block* b = work.back();
        work.pop();
        for (Block* p : b->preds)
          if (!body[p->id] && order[p->id] >= 0) {
            body[p->id] = 1;
            work.push(p);
          }
      }
      // invariants available on entry: dominating every edge into H (then
      // also H's immediate dominator D, where the new invariants go)
      Block* D = f->blocks[(u32)idom[H->id]];
      auto entry = [&](Inst* v) {
        if (body[v->bb->id])
          return false;
        for (Block* q : H->preds)
          if (!body[q->id] && !dominates(v->bb, q))
            return false;
        return true;
      };
      for (u32 pi = 0; pi < H->insts.n; pi++) {
        Inst* p = H->insts[pi];
        if (p->op != Op::Phi)
          break;
        if (p->dead || p->ty != IT_W || p->args.n != H->preds.n)
          continue;
        // operands from the loop: p, or p + s of one step s
        Inst* s = nullptr;
        bool ok = true;
        for (u32 k = 0; k < p->args.n && ok; k++) {
          Inst* a = p->args[k];
          if (!body[H->preds[k]->id] || a == p)
            continue;
          Inst* t = nullptr;
          if (a->op == Op::Add && (a->args[0] == p || a->args[1] == p))
            t = a->args[a->args[0] == p];
          ok = t && (isC(t) ? !isFloatTy(t->ty) && (!s || (isC(s) && s->imm == t->imm)) : (!s || s == t) && entry(t));
          s = ok ? t : s;
        }
        if (!s || !ok)
          continue;
        // the products of p and of p + c by invariants, by v
        cand.clear();
        auto collect = [&](Inst* t, i64 c) {
          for (Inst* u : t->users) {
            if (u->dead || u->op != Op::Mul || u->ty != IT_W || !body[u->bb->id])
              continue;
            Inst* v = u->args[0] == t ? u->args[1] : u->args[0];
            if (v != t && !isC(v) && entry(v))
              cand.push(SrUse{u, v, c});
          }
        };
        collect(p, 0);
        for (Inst* t : p->users)
          if (!t->dead && t->op == Op::Add && t->args[0] == p && isC(t->args[1]) && !isFloatTy(t->args[1]->ty) &&
              body[t->bb->id])
            collect(t, t->args[1]->imm);
        msort(cand, [](const SrUse& a, const SrUse& b) { return a.v->id < b.v->id; });
        for (u32 j = 0; j < cand.n;) {
          Inst* v = cand[j].v;
          Inst* sv = isC(s) ? mulAt(D, v, nullptr, s->imm) : mulAt(D, v, s, 0);
          Inst* q = insertAt(H, 0, Op::Phi, IT_W, p->loc);
          pi++;
          for (u32 k = 0; k < H->preds.n; k++) {
            Block* e = H->preds[k];
            Inst* a = p->args[k];
            Inst* val;
            if (!body[e->id]) {
              val = insertAt(e, e->insts.n - 1, Op::Mul, IT_W, cand[j].u->loc);
              addArg(val, a);
              addArg(val, v);
            } else if (a == p) {
              val = q;
            } else {
              val = insertAt(e, e->insts.n - 1, Op::Add, IT_W, cand[j].u->loc);
              addArg(val, q);
              addArg(val, sv);
            }
            addArg(q, val);
          }
          for (; j < cand.n && cand[j].v == v; j++) {
            Inst* u = cand[j].u;
            if (!cand[j].c) {
              replace(u, q);
              continue;
            }
            Inst* cv = mulAt(D, v, nullptr, cand[j].c);
            Inst* x = insertAt(u->bb, indexOf(u->bb, u), Op::Add, IT_W, u->loc);
            addArg(x, q);
            addArg(x, cv);
            replace(u, x);
          }
        }
      }
    }
  }

  // --- DFA jump threading ---

  // A switch on a state that phis carry around a loop, set to constants on
  // the edges into them, dispatches on every transition. For each such
  // edge, a path from it to the switch along which the switch is decided
  // gets a copy of its blocks that ends in a jump to the case; the path's
  // other branches stay as exits of the copy (LLVM's DFAJumpThreading,
  // after jump threading by path duplication, Mueller and Whalley 1995).
  // The copies may make loops irreducible, so this runs after the loop
  // passes. Budgets: blocks and operations per path, and copies of at most
  // as many operations as the function has (it at most doubles; the gain
  // of the copies levels off before).
  static const u32 DFA_PATH = 16, DFA_INSTS = 48;
  struct DfaPath {
    Vec<Block*> blocks;
    Vec<u8> on;  // by block id
    Vec<i64> val;
    Vec<u8> known;        // by instruction id
    Vec<Vec<Inst*>> set;  // per path block: the values it made known
    u32 insts = 0;
    Block* target = nullptr;
    Inst* state = nullptr;  // from a case edge: the switch's value, case
    i64 stateV = 0;
    bool stateGone = false;  // the path entered the state's phi again, unknown
    bool self = false;       // only paths back to the case they start in
  };
  bool dfaKnown(DfaPath& d, Inst* x, i64& v) {
    if (isC(x) && !isFloatTy(x->ty)) {
      v = x->imm;
      return true;
    }
    if (x->id < d.known.n && d.known[x->id]) {
      v = d.val[x->id];
      return true;
    }
    if (x == d.state && !d.stateGone) {
      v = d.stateV;
      return true;
    }
    return false;
  }
  void dfaSet(DfaPath& d, Inst* x, i64 v) {
    d.val[x->id] = v;
    d.known[x->id] = 1;
    d.set.back().push(x);
  }
  // the path continues into b from 'from'; true once the switch X is decided
  bool dfaSearch(DfaPath& d, Block* from, Block* b, Block* X) {
    if (d.on[b->id] || d.blocks.n >= DFA_PATH)
      return false;
    u32 pk = 0, edges = 0;
    for (u32 k = 0; k < b->preds.n; k++)
      if (b->preds[k] == from) {
        if (!edges)
          pk = k;
        edges++;
      }
    if (edges != 1)
      return false;
    d.blocks.push(b);
    d.on[b->id] = 1;
    d.set.add();
    u32 added = 0;
    bool ok = true, gone = false;
    for (Inst* i : b->insts) {
      if (i->dead || i->op == Op::DbgValue)
        continue;
      if (isVecTy(i->ty) || i->op == Op::VLen) {
        ok = false;
        break;
      }
      i64 a, c, r;
      if (i->op == Op::Phi) {
        if (i->ty == IT_W && dfaKnown(d, i->args[pk], a))
          dfaSet(d, i, a);
        else if (i == d.state && !d.stateGone)
          gone = d.stateGone = true;
        continue;
      }
      if (i == b->term() || isC(i))
        continue;
      added++;
      if (i->ty != IT_W || (i->args.n && isFloatTy(i->args[0]->ty)))
        continue;
      if (binary(i->op) && dfaKnown(d, i->args[0], a) && dfaKnown(d, i->args[1], c) &&
          foldBinary(i->op, i->args[0]->ty, a, c, M.wordBits, r, (u32)i->imm))
        dfaSet(d, i, r);
      else if (unary(i->op) && dfaKnown(d, i->args[0], a) && foldUnary(i->op, i->ty, i->args[0]->ty, a, i->imm, i->sign, M.wordBits, r))
        dfaSet(d, i, r);
      else if (i->op == Op::Select && dfaKnown(d, i->args[0], a) && dfaKnown(d, i->args[a ? 1 : 2], r))
        dfaSet(d, i, r);
    }
    d.insts += added;
    Inst* t = b->term();
    i64 c;
    if (ok && d.insts <= DFA_INSTS && t) {
      if (b == X) {
        if (dfaKnown(d, t->args[0], c) && (!d.self || decided(t, c) == d.blocks[0])) {
          d.target = decided(t, c);
          return true;
        }
      } else if (t->op == Op::Br) {
        if (dfaSearch(d, b, t->tgt[0], X))
          return true;
      } else if (t->op == Op::CondBr || t->op == Op::Switch) {
        if (dfaKnown(d, t->args[0], c)) {
          if (dfaSearch(d, b, decided(t, c), X))
            return true;
        } else if (t->op == Op::CondBr && t->tgt[0] != t->tgt[1]) {
          if (dfaSearch(d, b, t->tgt[0], X) || dfaSearch(d, b, t->tgt[1], X))
            return true;
        }
      }
    }
    d.insts -= added;
    if (gone)
      d.stateGone = false;
    for (Inst* x : d.set.back())
      d.known[x->id] = 0;
    d.set.pop();
    d.on[b->id] = 0;
    d.blocks.pop();
    return false;
  }
  // P's edge into the path goes to a copy of it ending in a jump to target
  void dfaClone(Block* P, DfaPath& d) {
    u32 n = d.blocks.n;
    Vec<Block*> cl;
    for (u32 i = 0; i < n; i++) {
      Block* c = M.A.make<Block>();
      c->sealed = c->reachable = true;
      cl.push(c);
    }
    Vec<Inst*> map;
    map.resize(f->nextId);
    auto mapped = [&](Inst* a) { return a->id < map.n && map[a->id] ? map[a->id] : a; };
    auto predIdx = [](Block* b, Block* p) { u32 k = 0; while (b->preds[k] != p) k++; return k; };
    auto edge = [&](Block* from, Block* orig, Block* to) {
      // to's phis take what orig's edge into it carries
      u32 k = predIdx(to, orig);
      for (Inst* x : to->insts)
        if (!x->dead && x->op == Op::Phi)
          addArg(x, mapped(x->args[k]));
      from->succs.push(to);
      to->preds.push(from);
    };
    for (u32 i = 0; i < n; i++) {
      Block *b = d.blocks[i], *c = cl[i];
      u32 pk = predIdx(b, i ? d.blocks[i - 1] : P);
      for (Inst* x : b->insts)
        if (!x->dead && x->op == Op::Phi)
          map[x->id] = mapped(x->args[pk]);
      Inst* t = b->term();
      for (Inst* x : b->insts) {
        if (x->dead || x->op == Op::Phi || x == t)
          continue;
        Inst* y = M.A.make<Inst>();
        y->op = x->op;
        y->ty = x->ty;
        y->size = x->size;
        y->sign = x->sign;
        y->vol = x->vol;
        y->ptr = x->ptr;
        y->tc = x->tc;
        y->imm = x->imm;
        y->aux = x->aux;
        y->loc = x->loc;
        y->id = f->nextId++;
        y->bb = c;
        for (Inst* a : x->args)
          addArg(y, mapped(a));
        c->insts.push(y);
        map.resize(f->nextId);
        map[x->id] = y;
      }
      Block* next = i + 1 < n ? d.blocks[i + 1] : nullptr;
      // a path from the switch back to its case loops in the copy
      Block* last = d.self ? cl[0] : d.target;
      Inst* j = M.A.make<Inst>();
      j->ty = IT_VOID;
      j->id = f->nextId++;
      j->bb = c;
      j->loc = t->loc;
      i64 v;
      bool cond = t->op == Op::CondBr && next && !dfaKnown(d, t->args[0], v);
      if (cond) {
        // an undecided branch: the path's side continues in the copy
        j->op = Op::CondBr;
        addArg(j, mapped(t->args[0]));
        for (u32 q = 0; q < countof(j->tgt); q++)
          j->tgt[q] = t->tgt[q] == next ? cl[i + 1] : t->tgt[q];
      } else {
        j->op = Op::Br;
        j->tgt[0] = next ? cl[i + 1] : last;
      }
      c->insts.push(j);
      map.resize(f->nextId);
      for (u32 q = 0; q < (cond ? 2u : 1u); q++) {
        Block* to = j->tgt[q];
        bool copy = false;
        for (Block* x : cl)
          copy |= x == to;
        if (copy) {
          c->succs.push(to);
          to->preds.push(c);
        } else
          edge(c, b, to);
      }
    }
    u32 at = 0;
    while (f->blocks[at] != P)
      at++;
    for (u32 i = 0; i < n; i++) {
      f->blocks.insert(at + 1 + i, cl[i]);
      dfaMade.push(cl[i]);
    }
    moveEdge(P, d.blocks[0], cl[0]);
    // the path's values now also come from the copies
    for (u32 i = 0; i < n; i++)
      for (Inst* x : d.blocks[i]->insts) {
        if (x->dead || x == d.blocks[i]->term() || x->id >= map.n || !map[x->id] || map[x->id] == x)
          continue;
        bool outside = false;
        for (Inst* u : x->users)
          outside |= u->bb != d.blocks[i];
        if (!outside)
          continue;
        Repair r(*this, x->ty);
        r.dead = x;
        r.define(d.blocks[i], x);
        r.define(cl[i], map[x->id]);
        r.rewrite(x);
      }
  }
  Vec<Block*> dfaMade;  // the copies this pass made
  bool dfaThread() {
    u32 grown = 0, ops = 0;
    bool any = false;
    dfaMade.clear();
    for (Block* b : f->blocks)
      for (Inst* i : b->insts)
        ops += !i->dead && i->op != Op::Phi && i->op != Op::DbgValue && !isC(i);
    const u32 budget = ops;
    for (bool again = true; again && grown < budget;) {
      again = false;
      for (u32 k = 0; k < f->blocks.n; k++)
        f->blocks[k]->id = k;
      for (u32 bi = 0; bi < f->blocks.n && !again; bi++) {
        Block* X = f->blocks[bi];
        Inst* t = X->term();
        if (!t || t->op != Op::Switch || t->args[0]->op != Op::Phi)
          continue;
        // the state's phis, and the constants on edges into them
        Vec<Inst*> web;
        web.push(t->args[0]);
        for (u32 w = 0; w < web.n && web.n < 64; w++)
          for (Inst* a : web[w]->args)
            if (a->op == Op::Phi && a->ty == IT_W) {
              bool seen = false;
              for (Inst* x : web)
                seen |= x == a;
              if (!seen)
                web.push(a);
            }
        // a case edge whose path keeps the state: the case's own loop
        for (u32 k = 1; k < t->args.n && !again; k++) {
          Block* T = X->succs[k];
          u32 edges = 0;
          for (Block* x : X->succs)
            edges += x == T;
          bool made = false;
          for (Block* m : dfaMade)
            made |= m == T;
          if (edges != 1 || T == X || made)
            continue;
          DfaPath d;
          d.on.resize(f->blocks.n);
          d.val.resize(f->nextId);
          d.known.resize(f->nextId);
          d.state = t->args[0];
          d.stateV = t->args[k]->imm;
          d.self = true;
          if (!dfaSearch(d, X, T, X) || grown + d.insts > budget)
            continue;
          grown += d.insts;
          dfaClone(X, d);
          again = any = changed = true;
        }
        for (u32 w = 0; w < web.n && !again; w++) {
          Inst* phi = web[w];
          Block* B = phi->bb;
          for (u32 k = 0; k < phi->args.n && !again; k++) {
            if (!isC(phi->args[k]))
              continue;
            Block* P = B->preds[k];
            Inst* pt = P->term();
            if (P == B || !pt || (pt->op == Op::CondBr && pt->tgt[0] == pt->tgt[1]) || pt->op == Op::Switch)
              continue;
            DfaPath d;
            d.on.resize(f->blocks.n);
            d.on[P->id] = 1;
            d.val.resize(f->nextId);
            d.known.resize(f->nextId);
            if (!dfaSearch(d, P, B, X) || grown + d.insts > budget)
              continue;
            grown += d.insts;
            dfaClone(P, d);
            again = any = changed = true;
          }
        }
      }
    }
    return any;
  }

  // --- stack slots to SSA values ---

  // A slot only loaded and stored at its address, in one size and one kind
  // of value (its address does not escape), holds an SSA value: its
  // stores define it, its loads use what reaches them, the SSA repair joins
  // them with phis, slots start zeroed. A variable kept in it is described
  // by markers at the stores instead.
  // Scalar replacement of aggregates (LLVM's SROA): a slot only loaded and
  // stored at its address plus constants, one size per offset and no two
  // accesses overlapping in part, gets a slot of its own per accessed field,
  // which promote() makes a value (a struct only inlined code took the
  // address of). A store of an integer constant over whole fields (the
  // zeroing of a declaration) becomes one per field, of its bytes there.
  // Its debug variable becomes unavailable.
  void sroa() {
    u32 ns = f->slots.n;
    struct Acc {
      Inst* u;
      i64 off;
    };
    Vec<u8> bad;
    bad.resize(ns);
    Vec<Vec<Acc>> acc;
    acc.resize(ns);
    Vec<u8> offset;  // an access through slot + constant
    offset.resize(ns);
    auto access = [&](Inst* u, Inst* a) {
      return (u->op == Op::Load || (u->op == Op::Store && u->args[1] != a)) && u->args[0] == a && u->size && !u->vol;
    };
    for (Block* b : f->blocks)
      for (Inst* i : b->insts) {
        if (i->dead || i->op != Op::Slot)
          continue;
        u32 s = (u32)i->imm;
        for (Inst* u : i->users) {
          if (u->op == Op::DbgValue)
            continue;
          if (access(u, i)) {
            acc[s].push(Acc{u, 0});
            continue;
          }
          if (u->op != Op::Add || u->args[0] != i || !isC(u->args[1]) || u->args[1]->imm < 0) {
            bad[s] = 1;
            continue;
          }
          offset[s] = 1;
          for (Inst* w : u->users) {
            if (w->op == Op::DbgValue)
              continue;
            if (access(w, u))
              acc[s].push(Acc{w, u->args[1]->imm});
            else
              bad[s] = 1;
          }
        }
      }
    auto cstore = [&](Inst* u) { return u->op == Op::Store && isC(u->args[1]) && u->args[1]->ty == IT_W; };
    for (u32 s = 0; s < ns; s++) {
      if (bad[s] || !acc[s].n)
        continue;
      // constant stores spanning more than one field split at the fields
      Vec<Acc> a, wide;
      for (Acc& x : acc[s])
        (cstore(x.u) ? wide : a).push(x);
      for (Acc& w : wide) {
        bool field = false;
        for (Acc& x : a)
          field |= x.off == w.off && x.u->size == w.u->size;
        if (field)
          a.push(w);
      }
      msort(a, [](const Acc& x, const Acc& y) { return x.off < y.off; });
      // fields: one size per offset, inside the slot, apart from each other
      u32 groups = 0;
      bool ok = true;
      for (u32 k = 0; k < a.n && ok; k++) {
        if (a[k].off + a[k].u->size > (i64)f->slots[s].size)
          ok = false;
        if (!k || a[k].off != a[k - 1].off)
          groups++;
        else if (a[k].u->size != a[k - 1].u->size)
          ok = false;
        if (k && a[k].off != a[k - 1].off && a[k - 1].off + a[k - 1].u->size > a[k].off)
          ok = false;
      }
      // a wide store covers fields whole or not at all
      Vec<Acc> split;
      for (Acc& w : wide) {
        bool field = false;
        for (Acc& x : a)
          field |= x.u == w.u;
        if (field)
          continue;
        for (u32 k = 0; k < a.n && ok; k++) {
          if (k && a[k].off == a[k - 1].off)
            continue;
          i64 lo = a[k].off, hi = lo + a[k].u->size, wl = w.off, wh = wl + w.u->size;
          if (hi <= wl || lo >= wh)
            continue;
          if (lo < wl || hi > wh)
            ok = false;
        }
        split.push(w);
      }
      if (!ok || (groups == 1 && !offset[s] && !split.n))
        continue;
      // each field a wide store covers gets the constant's bytes there
      Vec<Acc> made;
      for (Acc& w : split) {
        u64 v = (u64)w.u->args[1]->imm;
        u32 n = w.u->size;
        for (u32 k = 0; k < a.n; k++) {
          if (k && a[k].off == a[k - 1].off)
            continue;
          i64 lo = a[k].off;
          u32 fs = a[k].u->size;
          if (lo < w.off || lo + fs > w.off + n)
            continue;
          u64 fv = 0;
          for (u32 j = 0; j < fs; j++) {
            u32 m = (u32)(lo - w.off) + (M.bigEndian ? j : fs - 1 - j);
            u32 sh = 8 * (M.bigEndian ? n - 1 - m : m);
            fv = fv << 8 | (sh < 64 ? v >> sh & 0xff : 0);
          }
          // before the wide store; its address becomes the field's slot below
          u32 at = 0;
          while (w.u->bb->insts[at] != w.u)
            at++;
          Inst* st = insertAt(w.u->bb, at, Op::Store, IT_VOID, w.u->loc);
          st->size = (u8)fs;
          addArg(st, w.u->args[0]);
          addArg(st, constBefore(st, canonW((i64)fv, M.wordBits), IT_W));
          made.push(Acc{st, lo});
        }
        kill(w.u);
      }
      for (Acc& x : made)
        a.push(x);
      msort(a, [](const Acc& x, const Acc& y) { return x.off < y.off; });
      Block* entry = f->blocks[0];
      Inst* ns2 = nullptr;
      for (u32 k = 0; k < a.n; k++) {
        if (!k || a[k].off != a[k - 1].off) {
          u32 sz = a[k].u->size;
          f->slots.push(Slot{sz, sz});
          ns2 = insertAt(entry, 0, Op::Slot, IT_W, f->loc);
          ns2->imm = f->slots.n - 1;
        }
        setArg(a[k].u, 0, ns2);
      }
      // markers of the old slot's address describe nothing now
      for (Block* b : f->blocks)
        for (Inst* i : b->insts)
          if (!i->dead && i->op == Op::DbgValue)
            for (Inst* x : i->args)
              if (x->op == Op::Slot && x->imm == (i64)s) {
                kill(i);
                break;
              }
      for (DbgVar& v : f->dbgVars)
        if (v.slot == (i32)s)
          v.slot = -1;
      f->slots[s].size = 0;
      f->slots[s].align = 1;
      changed = true;
    }
  }

  void promote() {
    u32 ns = f->slots.n;
    Vec<u8> bad, kind, sizes;
    bad.resize(ns);
    kind.resize(ns);
    sizes.resize(ns);
    Vec<Vec<Inst*>> acc;
    acc.resize(ns);
    for (Block* b : f->blocks)
      for (Inst* i : b->insts) {
        if (i->dead || i->op != Op::Slot)
          continue;
        u32 s = (u32)i->imm;
        for (Inst* u : i->users) {
          if (u->op == Op::DbgValue)
            continue;
          Inst* v = u->op == Op::Store ? u->args[1] : u;
          u32 size = u->size;
          bool ok = (u->op == Op::Load || (u->op == Op::Store && v != i)) && u->args[0] == i && size && !u->vol &&
                    size <= f->slots[s].size &&
                    (isFloatTy(v->ty) ? floatBits(v->ty) == size * 8 : v->ty == IT_W && size * 8 <= M.wordBits);
          if (ok && kind[s] && (kind[s] != v->ty + 1 || sizes[s] != size))
            ok = false;
          if (!ok) {
            bad[s] = 1;
            continue;
          }
          kind[s] = (u8)(v->ty + 1);
          sizes[s] = (u8)size;
          acc[s].push(u);
        }
      }
    for (u32 s = 0; s < ns; s++) {
      if (bad[s] || !acc[s].n)
        continue;
      u8 ty = (u8)(kind[s] - 1);
      Repair r(*this, ty);
      Block* entry = f->blocks[0];
      Inst* zero = M.A.make<Inst>();
      zero->op = Op::Const;
      zero->ty = ty;
      zero->id = f->nextId++;
      zero->bb = entry;
      zero->loc = f->loc;
      entry->insts.insert(0, zero);
      r.none = zero;
      // in block order: the last store of each block defines its end
      Vec<u8> mark;
      mark.resize(f->nextId);
      for (Inst* a : acc[s])
        mark[a->id] = 1;
      for (Block* b : f->blocks)
        for (Inst* i : b->insts)
          if (i->id < mark.n && mark[i->id] && i->op == Op::Store)
            r.define(b, i->args[1]);
      Vec<i32> vars;
      if (M.debug)
        for (u32 v = 0; v < f->dbgVars.n; v++)
          if (f->dbgVars[v].slot == (i32)s) {
            vars.push((i32)v);
            f->dbgVars[v].slot = -1;
          }
      for (Block* b : f->blocks) {
        Inst* cur = nullptr;
        for (u32 k = 0; k < b->insts.n; k++) {
          Inst* i = b->insts[k];
          // a phi the repair inserts here shifts the instructions
          if (i->dead || i->id >= mark.n || !mark[i->id] || (i->op != Op::Load && i->op != Op::Store))
            continue;
          if (i->op == Op::Store) {
            cur = i->args[1];
            for (i32 v : vars) {
              Inst* d = M.A.make<Inst>();
              d->op = Op::DbgValue;
              d->ty = IT_VOID;
              d->imm = v;
              d->id = f->nextId++;
              d->bb = b;
              d->loc = i->loc;
              addArg(d, cur);
              b->insts.insert(++k, d);
            }
            kill(i);
            continue;
          }
          Inst* v = cur ? cur : r.atEntry(b);
          if (i->size * 8u >= M.wordBits || isFloatTy(ty))
            replace(i, v);
          else
            toExt(i, v);
        }
      }
      f->slots[s].size = 0;
      f->slots[s].align = 1;
      changed = true;
    }
  }

  // A slot that is only written, at its address plus constants (nothing
  // reads it, its address does not escape), needs none of its stores.
  void deadSlots() {
    u32 ns = f->slots.n;
    Vec<u8> bad;
    bad.resize(ns);
    Vec<Vec<Inst*>> stores;
    stores.resize(ns);
    Vec<Inst*> work;
    for (Block* b : f->blocks)
      for (Inst* i : b->insts) {
        if (i->dead || i->op != Op::Slot)
          continue;
        u32 s = (u32)i->imm;
        work.clear();
        work.push(i);
        while (work.n && !bad[s]) {
          Inst* a = work.back();
          work.pop();
          for (Inst* u : a->users) {
            if (u->op == Op::DbgValue)
              continue;
            if (u->op == Op::Add && u->args[0] == a && isC(u->args[1]))
              work.push(u);
            else if ((u->op == Op::Store || u->op == Op::VStore) && u->args[0] == a && u->args[1] != a && !u->vol)
              stores[s].push(u);
            else {
              bad[s] = 1;
              break;
            }
          }
        }
      }
    for (u32 s = 0; s < ns; s++) {
      if (bad[s] || !stores[s].n)
        continue;
      for (Inst* st : stores[s])
        if (!st->dead)
          kill(st);
      if (M.debug)
        for (DbgVar& v : f->dbgVars)
          if (v.slot == (i32)s)
            v.slot = -1;
      f->slots[s].size = 0;
      f->slots[s].align = 1;
    }
  }

  // an extension of a load that extends from no more bits (zero extension
  // from fewer bits is both)
  static bool loadExtends(Inst* e) {
    Inst* a = e->args[0];
    if ((e->op != Op::SExt && e->op != Op::ZExt) || a->op != Op::Load || a->ty != IT_W)
      return false;
    u32 w = a->size * 8u;
    return w <= (u32)e->imm && (a->sign == (e->op == Op::SExt) || (!a->sign && w < (u32)e->imm));
  }
  // a load whose users read no more than its bytes zero extends, the plain
  // form on every target; extensions it already does are removed first. One
  // whose users read fewer bytes reads only those (the low end of the word:
  // at its start little endian, its end big endian; LLVM's ReduceLoadWidth)
  void narrowLoads() {
    for (Block* b : f->blocks)
      for (u32 k = 0; k < b->insts.n; k++) {
        Inst* i = b->insts[k];
        if (i->dead || i->op != Op::Load || i->ty != IT_W || !i->lowBits)
          continue;
        u32 n = 1;
        while (n * 8 < i->lowBits)
          n *= 2;
        // only where a mask or zero extension then goes (an x86 and of
        // memory with a narrower mask stays one instruction)
        bool gone = false;
        for (Inst* u : i->users) {
          if (u->dead)
            continue;
          gone |= u->op == Op::ZExt && (u32)u->imm >= 8 * n;
          for (u32 j = 0; j < 2 && u->op == Op::And; j++)
            gone |= u->args[j] == i && isC(u->args[1 - j]) && ((u64)u->args[1 - j]->imm & lowMask(8 * n)) == lowMask(8 * n);
        }
        if (!i->vol && n < i->size && gone) {
          if (M.bigEndian) {
            Inst* a = make(Op::Add, i->args[0], constBefore(i, i->size - n, IT_W), b, i->loc);
            k += 1;
            insertAt(b, k++, a);
            setArg(i, 0, a);
          }
          i->size = (u8)n;
          i->sign = false;
          changed = true;
        }
        if (i->sign && i->lowBits <= i->size * 8u) {
          bool ext = false;
          for (Inst* u : i->users)
            ext |= !u->dead && loadExtends(u);
          if (!ext)
            i->sign = false;
          changed = true;
        } else if (!i->sign && !i->vol && i->size * 8u < M.wordBits && i->lowBits <= i->size * 8u) {
          bool sext = false, zext = false;
          for (Inst* u : i->users) {
            if (u->dead || u->op == Op::DbgValue)
              continue;
            sext |= u->op == Op::SExt && (u32)u->imm == i->size * 8u;
            zext |= u->op == Op::ZExt && (u32)u->imm == i->size * 8u;
          }
          if (sext && !zext) {
            i->sign = true;
            i->zeroAbove = 0;
            changed = true;
          }
        }
      }
  }

  // --- loop rotation ---

  Inst* clone(Inst* i, Block* b) {
    Inst* c = M.A.make<Inst>();
    c->op = i->op;
    c->ty = i->ty;
    c->size = i->size;
    c->sign = i->sign;
    c->vol = i->vol;
    c->ptr = i->ptr;
    c->tc = i->tc;
    c->imm = i->imm;
    c->aux = i->aux;
    c->loc = i->loc;
    c->id = f->nextId++;
    c->bb = b;
    for (u32 t = 0; t < countof(c->tgt); t++)
      c->tgt[t] = i->tgt[t];
    b->insts.push(c);
    return c;
  }
  Block* blockAfter(Block* after) {
    Block* b = M.A.make<Block>();
    b->sealed = b->reachable = true;
    u32 at = 0;
    while (f->blocks[at] != after)
      at++;
    f->blocks.insert(at + 1, b);
    return b;
  }

  // the predecessors ps of H jump to a new block after the last of them
  Block* funnel(Block* H, const Vec<Block*>& ps) {
    stale = true;
    Vec<u32> ks;
    for (u32 k = 0; k < H->preds.n; k++)
      for (Block* p : ps)
        if (H->preds[k] == p) {
          ks.push(k);
          break;
        }
    return splitEdges(M, f, H, ks, H->preds[ks.back()], H->term()->loc);
  }

  // --- complete unrolling by evaluation ---

  // A value while a loop is evaluated: unknown, a constant, or the address
  // of a global plus an offset.
  // the address of a global, or of a slot with slot set; data: computed
  // from what a load of constant memory gave
  struct EVal {
    u8 k = 0;
    bool slot = false;
    u32 g = 0;
    i64 v = 0;
    bool data = false;
  };
  enum : u8 { EV_NONE,
              EV_CONST,
              EV_ADDR };

  // x's value, from env for loop values (in[block id]) and from its operands
  // outside; depth bounds the walk over invariant address arithmetic
  EVal evalOf(Inst* x, const Vec<u8>& in, const Vec<EVal>& env, u32 depth = 0) {
    if (in[x->bb->id])
      return x->id < env.n ? env[x->id] : EVal();
    EVal r;
    if (isC(x) && !isFloatTy(x->ty)) {
      r.k = EV_CONST;
      r.v = x->imm;
      return r;
    }
    if (x->op == Op::Global || x->op == Op::Slot) {
      r.k = EV_ADDR;
      r.slot = x->op == Op::Slot;
      r.g = (u32)x->imm;
      return r;
    }
    if (x->op == Op::Add && depth < 8) {
      EVal a = evalOf(x->args[0], in, env, depth + 1), b = evalOf(x->args[1], in, env, depth + 1);
      return add(a, b);
    }
    // a phi before the loop whose operands all have one value
    if (x->op == Op::Phi && depth < 8 && x->args.n) {
      EVal a = evalOf(x->args[0], in, env, depth + 1);
      for (u32 k = 1; k < x->args.n && a.k; k++) {
        EVal b = evalOf(x->args[k], in, env, depth + 1);
        if (b.k != a.k || b.slot != a.slot || b.g != a.g || b.v != a.v)
          a = EVal();
      }
      return a;
    }
    return r;
  }
  // sums wrap around as the machine's (two's complement)
  EVal add(EVal a, EVal b) {
    EVal r;
    i64 s = (i64)((u64)a.v + (u64)b.v);
    if (a.k == EV_CONST && b.k == EV_CONST) {
      r.k = EV_CONST;
      r.v = canonW(s, M.wordBits);
    } else if ((a.k == EV_ADDR && b.k == EV_CONST) || (a.k == EV_CONST && b.k == EV_ADDR)) {
      r = a.k == EV_ADDR ? a : b;
      r.v = s;
    }
    r.data = r.k && (a.data || b.data);
    return r;
  }
  // the value instruction i computes from its operands' values
  EVal evalInst(Inst* i, const Vec<u8>& in, const Vec<EVal>& env) {
    EVal r;
    auto arg = [&](u32 k) { return evalOf(i->args[k], in, env); };
    if (isC(i) && !isFloatTy(i->ty)) {
      r.k = EV_CONST;
      r.v = i->imm;
      return r;
    }
    if (i->op == Op::Global || i->op == Op::Slot) {
      r.k = EV_ADDR;
      r.slot = i->op == Op::Slot;
      r.g = (u32)i->imm;
      return r;
    }
    if (i->op == Op::Add)
      return add(arg(0), arg(1));
    if (i->op == Op::Select) {
      EVal c = arg(0);
      if (c.k != EV_CONST)
        return r;
      r = arg(c.v ? 1 : 2);
      r.data |= r.k && c.data;
      return r;
    }
    if (i->op == Op::Load && i->ty == IT_W && !i->vol) {
      EVal a = arg(0);
      u64 v;
      if (a.k == EV_ADDR && ((!a.slot && rodata(a.g, a.v, i->size, v)) || known(a, i->size, v))) {
        r.k = EV_CONST;
        r.v = extConst((i64)v, i->size * 8, i->sign);
        r.data = true;
      }
      return r;
    }
    if (binary(i->op) && i->op != Op::RotL && i->op != Op::RotR && !isFloatTy(i->args[0]->ty)) {
      EVal a = arg(0), b = arg(1);
      if (a.k == EV_CONST && b.k == EV_CONST && foldBinary(i->op, i->args[0]->ty, a.v, b.v, M.wordBits, r.v, (u32)i->imm))
        r.k = EV_CONST;
      r.data = r.k && (a.data || b.data);
      return r;
    }
    if (unary(i->op) && !isFloatTy(i->ty) && !isFloatTy(i->args[0]->ty)) {
      EVal a = arg(0);
      if (a.k == EV_CONST && foldUnary(i->op, i->ty, i->args[0]->ty, a.v, i->imm, i->sign, M.wordBits, r.v))
        r.k = EV_CONST;
      r.data = r.k && a.data;
    }
    return r;
  }

  // --- memory known at a loop's entry ---

  // The bytes of a private slot or global the loop does not write, as they
  // are at the end of its preheader: a forward dataflow to its fixpoint,
  // one byte map per block (-1 unknown; the meet keeps equal bytes).
  // Constant stores into it set bytes, other stores into it end them,
  // calls end a global's (callees write it by name). At the entry of main
  // globals hold their initial data, unless code calls main.
  struct KnownMem {
    bool slot;
    u32 obj;
    bool ok;
    Vec<i16> bytes;
  };
  Vec<KnownMem> knownMem;
  Block* evalP = nullptr;
  const Vec<Block*>* evalLoop = nullptr;
  i8 mainCalled = -1;

  bool isMainEntry() {
    if (!M.hasMain || f->index != M.mainIdx)
      return false;
    if (mainCalled < 0) {
      mainCalled = 0;
      for (IRFunc* g : M.funcs)
        for (Block* b : g->blocks)
          for (Inst* i : b->insts)
            if (!i->dead && (i->op == Op::Call || i->op == Op::Func) && (u32)i->imm == M.mainIdx) {
              mainCalled = 1;
              return false;
            }
    }
    return !mainCalled;
  }

  bool known(const EVal& a, u32 n, u64& v) {
    KnownMem* km = nullptr;
    for (KnownMem& k : knownMem)
      if (k.slot == a.slot && k.obj == a.g)
        km = &k;
    if (!km) {
      knownMem.add();
      km = &knownMem.back();
      km->slot = a.slot;
      km->obj = a.g;
      km->ok = memoryAt(*km);
    }
    if (!km->ok || a.v < 0 || (u64)a.v + n > km->bytes.n)
      return false;
    v = 0;
    for (u32 k = 0; k < n; k++) {
      i16 b = km->bytes[(u32)a.v + (M.bigEndian ? k : n - 1 - k)];
      if (b < 0)
        return false;
      v = v << 8 | (u64)b;
    }
    return true;
  }
  // whether the store or call i may change object (slot, obj); off is
  // its constant offset in it when known (-1 otherwise)
  bool writes(Inst* i, bool slot, u32 obj, i64& off) {
    off = -1;
    if (isCall(i->op) || i->op == Op::Syscall)
      return !slot;
    if (i->op != Op::Store && i->op != Op::VStore)
      return false;
    Inst* o = addrObject(i->args[0]);
    if (!o || o->op != (slot ? Op::Slot : Op::Global) || (u32)o->imm != obj)
      return false;
    i64 d;
    Inst* b = addrBase(i->args[0], d);
    if (i->op == Op::Store && b == o)
      off = d;
    return true;
  }
  // a slot whose address escapes only where no path leads to the loop is
  // private for it
  bool privateAtLoop(u32 slot) {
    if (!slotPrivateAt(slot, evalP))
      return false;
    for (Block* b : *evalLoop)
      if (!slotPrivateAt(slot, b))
        return false;
    return true;
  }
  bool memoryAt(KnownMem& km) {
    bool priv = km.slot ? km.obj < slotEscapes.n && (!slotEscapes[km.obj] || privateAtLoop(km.obj))
                        : globalPrivate(km.obj);
    u64 size = km.slot ? f->slots[km.obj].size : M.globals[km.obj].size;
    if (!priv || size > 4096 || !size)
      return false;
    i64 off;
    for (Block* b : *evalLoop)
      for (Inst* i : b->insts)
        if (!i->dead && writes(i, km.slot, km.obj, off))
          return false;
    // initial data of a global at main's entry
    Vec<i16> init;
    init.resize((u32)size);
    init.fill(-1);
    bool mainEntry = !km.slot && isMainEntry();
    if (mainEntry) {
      const Global& gl = M.globals[km.obj];
      for (u32 k = 0; k < (u32)size; k++)
        init[k] = gl.sect == Global::BSS ? 0 : k < gl.data.n ? gl.data[k]
                                                             : 0;
      // addresses are known after linking
      for (const GlobalRef& r : gl.refs)
        for (u32 k = 0; k < M.wordBits / 8; k++)
          init[r.off + k] = -1;
    }
    u32 nb = f->blocks.n;
    Vec<Vec<i16>> out;
    out.resize(nb);
    Vec<u8> done;
    done.resize(nb);
    Vec<i16> st;
    for (bool changed = true; changed;) {
      changed = false;
      for (Block* b : rpo) {
        st.clear();
        if (b == f->blocks[0])
          for (i16 x : init)
            st.push(x);
        bool first = st.n == 0;
        for (Block* p : b->preds) {
          if (!done[p->id])
            continue;
          if (first) {
            for (i16 x : out[p->id])
              st.push(x);
            first = false;
            continue;
          }
          for (u32 k = 0; k < st.n; k++)
            if (st[k] != out[p->id][k])
              st[k] = -1;
        }
        if (first) {
          st.resize((u32)size);
          st.fill(-1);
        }
        for (Inst* i : b->insts) {
          if (i->dead || !writes(i, km.slot, km.obj, off))
            continue;
          bool cst = i->op == Op::Store && off >= 0 && isC(i->args[1]) && !isFloatTy(i->args[1]->ty);
          if (off < 0 || (u64)off + i->size > size) {
            st.fill(-1);
            continue;
          }
          for (u32 k = 0; k < i->size; k++) {
            u32 sh = M.bigEndian ? 8 * (i->size - 1 - k) : 8 * k;
            st[(u32)off + k] = cst ? (i16)((u64)i->args[1]->imm >> sh & 255) : (i16)-1;
          }
        }
        bool same = done[b->id];
        for (u32 k = 0; same && k < st.n; k++)
          same = st[k] == out[b->id][k];
        if (!same) {
          out[b->id].clear();
          for (i16 x : st)
            out[b->id].push(x);
          done[b->id] = 1;
          changed = true;
        }
      }
    }
    for (i16 x : out[evalP->id])
      km.bytes.push(x);
    return true;
  }

  // A loop whose exit evaluation decides, from the values entering it,
  // within a budget of iterations and instructions, runs those iterations
  // as straight code: each iteration's path through the loop is copied with
  // its branches decided (GCC's loop_niter_by_eval, generalized to paths).
  // The SSA repair joins the copies' values for uses after the loop. A loop
  // whose branches read constant data (an interpreter of it, as printf of
  // its format) is unfolded by its static control as in partial evaluation
  // (Jones, Gomard and Sestoft 1993): the budget is then of the copies'
  // operations that do not fold, the evaluation bounded at 16 times that.
  bool unroll(Block* H) {
    const u32 MAXIT = 128, MAXINSTS = M.level >= 3 ? 1200 : 600;
    bool driven = false;
    Vec<Block*> latches, outside;
    for (Block* p : H->preds)
      (order[p->id] >= 0 && dominates(H, p) ? latches : outside).push(p);
    if (!latches.n || !outside.n)
      return false;
    // one entry and one latch, funneled
    if (outside.n > 1 || latches.n > 1) {
      if (outside.n > 1)
        funnel(H, outside);
      if (latches.n > 1)
        funnel(H, latches);
      dominators();
      latches.clear();
      outside.clear();
      for (Block* p : H->preds)
        (order[p->id] >= 0 && dominates(H, p) ? latches : outside).push(p);
      if (latches.n != 1 || outside.n != 1)
        return false;
    }
    Block *P = outside[0], *L = latches[0];
    Vec<u8> in;
    in.resize(f->blocks.n);
    in[H->id] = 1;
    Vec<Block*> work;
    if (!in[L->id]) {
      in[L->id] = 1;
      work.push(L);
    }
    while (work.n) {
      Block* b = work.back();
      work.pop();
      for (Block* p : b->preds)
        if (!in[p->id]) {
          in[p->id] = 1;
          work.push(p);
        }
    }
    Vec<Block*> loop;
    for (u32 k = 0; k < in.n; k++)
      if (in[k])
        loop.push(f->blocks[k]);
    knownMem.clear();
    evalP = P;
    evalLoop = &loop;
    // the iterations' paths: blocks and the block each one came from
    Vec<EVal> env, phis;
    env.resize(f->nextId);
    Vec<Block*> path;
    Vec<u32> starts;
    Block *exitFrom = nullptr, *exitTo = nullptr;
    u32 insts = 0, residual = 0;  // residual: copied operations of unknown value
    for (u32 it = 0; it < MAXIT && !exitTo; it++) {
      starts.push(path.n);
      Block *from = it ? L : P, *b = H;
      for (;;) {
        if (path.n > (driven ? 16 * MAXINSTS : MAXINSTS))
          return false;
        path.push(b);
        u32 pk = 0;
        while (b->preds[pk] != from)
          pk++;
        phis.clear();
        for (Inst* i : b->insts)
          if (!i->dead && i->op == Op::Phi)
            phis.push(evalOf(i->args[pk], in, env));
        u32 q = 0;
        for (Inst* i : b->insts) {
          if (i->dead || i->op == Op::DbgValue)
            continue;
          if (i->op == Op::Phi) {
            env[i->id] = phis[q++];
            continue;
          }
          if (++insts > (driven ? 16 * MAXINSTS : MAXINSTS))
            return false;
          if (isCall(i->op) || i->op == Op::Syscall || i->op == Op::VLen || isVecTy(i->ty))
            return false;
          env[i->id] = evalInst(i, in, env);
          residual += !isC(i) && env[i->id].k == EV_NONE;
          if (residual > MAXINSTS)
            return false;
        }
        Inst* t = b->term();
        if (!t || t->op == Op::Ret || t->op == Op::JumpTable)
          return false;
        Block* next = t->tgt[0];
        if (t->op == Op::CondBr || t->op == Op::Switch) {
          EVal c = evalOf(t->args[0], in, env);
          if (c.k != EV_CONST)
            return false;
          driven |= c.data;
          next = decided(t, c.v);
        }
        if (next == H) {
          if (b != L)
            return false;
          break;
        }
        if (!in[next->id]) {
          exitFrom = b;
          exitTo = next;
          break;
        }
        from = b;
        b = next;
      }
    }
    if (!exitTo)
      return false;
    // -Os, -O1: only where the copies are no larger than the loop (its
    // branches included), what evaluates to constants folds away
    if (lean()) {
      u32 own = 0;
      for (Block* b : loop)
        for (Inst* i : b->insts)
          own += !i->dead && i->op != Op::Phi && i->op != Op::DbgValue && !isC(i);
      if (residual > own)
        return false;
    }
    starts.push(path.n);

    // values used after the loop, defined in each copy
    Vec<Inst*> outsideUsed;
    for (u32 k = 0; k < f->blocks.n; k++) {
      if (!in[k])
        continue;
      for (Inst* i : f->blocks[k]->insts) {
        if (i->dead || i->op == Op::DbgValue || i == f->blocks[k]->term())
          continue;
        bool out = false;
        for (Inst* u : i->users)
          out |= !in[u->bb->id];
        if (out)
          outsideUsed.push(i);
      }
    }
    Vec<Vec<std::pair<Block*, Inst*>>> defs;
    defs.resize(outsideUsed.n);
    Vec<i32> slotOf;
    slotOf.resize(f->nextId);
    slotOf.fill(-1);
    for (u32 k = 0; k < outsideUsed.n; k++)
      slotOf[outsideUsed[k]->id] = (i32)k;
    Vec<Inst*> map;
    map.resize(f->nextId);
    auto mapped = [&](Inst* a) { return in[a->bb->id] && map[a->id] ? map[a->id] : a; };
    Block *prev = P, *at = P;
    Vec<Inst*> vals;
    for (u32 it = 0; it + 1 < starts.n; it++) {
      Block* from = it ? L : P;
      for (u32 j = starts[it]; j < starts[it + 1]; j++) {
        Block* b = path[j];
        Block* nb = blockAfter(at);
        at = nb;
        u32 pk = 0;
        while (b->preds[pk] != from)
          pk++;
        // phis first, all from the values before this block
        vals.clear();
        for (Inst* i : b->insts)
          if (!i->dead && i->op == Op::Phi)
            vals.push(from == P ? i->args[pk] : mapped(i->args[pk]));
        u32 q = 0;
        for (Inst* i : b->insts) {
          if (i->dead)
            continue;
          Inst* c;
          if (i->op == Op::Phi)
            c = vals[q++];
          else if (i == b->term())
            break;
          else {
            c = clone(i, nb);
            for (Inst* a : i->args)
              addArg(c, mapped(a));
            c->tgt[0] = c->tgt[1] = nullptr;
          }
          map.resize(f->nextId);
          map[i->id] = c;
          if (slotOf[i->id] >= 0)
            defs[(u32)slotOf[i->id]].push(std::make_pair(nb, c));
        }
        // the jump from the previous copy
        if (prev == P) {
          moveEdge(P, H, nb);
        } else {
          prev->term()->tgt[0] = nb;
          prev->succs.push(nb);
          nb->preds.push(prev);
        }
        Inst* j2 = M.A.make<Inst>();
        j2->op = Op::Br;
        j2->ty = IT_VOID;
        j2->id = f->nextId++;
        j2->bb = nb;
        j2->loc = b->term()->loc;
        nb->insts.push(j2);
        prev = nb;
        from = b;
      }
    }
    // the last copy continues at the exit with the exit edge's phi values
    u32 xk = 0;
    while (exitTo->preds[xk] != exitFrom)
      xk++;
    for (Inst* x : exitTo->insts)
      if (!x->dead && x->op == Op::Phi)
        addArg(x, mapped(x->args[xk]));
    prev->term()->tgt[0] = exitTo;
    prev->succs.push(exitTo);
    exitTo->preds.push(prev);
    // the original loop has no way in left; its edges out go, and so do
    // those of outside blocks left unreachable (an exit the copies do not
    // take, also cycles behind it), before the repair walks predecessors
    for (Block* b : loop)
      for (u32 s = b->succs.n; s-- > 0;) {
        Block* t = b->succs[s];
        bool inside = false;
        for (Block* x : loop)
          inside |= x == t;
        if (!inside)
          removeEdge(b, t);
      }
    cutUnreachable(f);
    for (u32 k = 0; k < outsideUsed.n; k++) {
      Inst* v = outsideUsed[k];
      Repair r(*this, v->ty);
      r.dead = v;  // uses in exits the copies left unreachable
      for (auto& d : defs[k])
        r.define(d.first, d.second);
      Vec<u8> skip;
      skip.resize(f->blocks.n);
      for (Block* b : loop)
        skip[b->id] = 1;
      r.rewrite(v, &skip);
    }
    changed = true;
    return true;
  }

  bool unrollLoops() {
    bool any = false;
    Vec<Block*> heads;
    for (Block* b : f->blocks)
      heads.push(b);
    // a header removed with an unrolled loop is no longer reachable; the
    // copy's loads of read-only data and its branches fold before the next
    // loop's evaluation
    // the analyses again only after a change (an unrolled loop, funnel())
    stale = true;
    for (Block* h : heads) {
      if (!h->reachable)
        continue;
      if (stale) {
        dominators();
        slotEscapeAnalysis();
        stale = false;
      }
      if (order[h->id] >= 0 && unroll(h)) {
        irCleanup(f);
        simplify();
        foldBranches();
        irCleanup(f);
        any = true;
        stale = true;
      }
    }
    return any;
  }

  // A loop tested at its top, header H of phis and a few operations that
  // branches into the loop or out of it, gets a copy H2 of the test at its
  // end: H runs once as the guard, H2 branches back into the loop, so an
  // iteration takes one branch instead of a branch and a jump.
  bool rotate(Block* H) {
    Inst* t = H->term();
    if (!t || t->op != Op::CondBr || t->tgt[0] == t->tgt[1] || H == f->blocks[0])
      return false;
    Vec<Block*> latches, outside;
    for (Block* p : H->preds)
      (order[p->id] >= 0 && dominates(H, p) ? latches : outside).push(p);
    if (!latches.n || !outside.n)
      return false;
    // the loop: blocks that reach a latch without passing H
    Vec<u8> in;
    in.resize(f->blocks.n);
    in[H->id] = 1;
    Vec<Block*> work;
    for (Block* l : latches)
      if (!in[l->id]) {
        in[l->id] = 1;
        work.push(l);
      }
    while (work.n) {
      Block* b = work.back();
      work.pop();
      for (Block* p : b->preds)
        if (!in[p->id]) {
          in[p->id] = 1;
          work.push(p);
        }
    }
    u32 bk = in[t->tgt[0]->id] ? 0 : 1;
    Block *B = t->tgt[bk], *X = t->tgt[1 - bk];
    if (!in[B->id] || in[X->id] || B == H)
      return false;
    u32 ops = 0;
    for (Inst* i : H->insts) {
      if (i->dead || i == t || i->op == Op::Phi || i->op == Op::DbgValue)
        continue;
      if (!isPure(i->op) || ++ops > 16)
        return false;
    }
    if (outside.n > 1)
      funnel(H, outside);
    Block* L = latches.n > 1 ? funnel(H, latches) : latches[0];
    u32 lk = 0;
    while (H->preds[lk] != L)
      lk++;

    // H2 copies H with phis of one operand, the latch's: a value of H the
    // latch passes is that of the iteration ending, which the repair finds
    // H dominates the loop and what follows it once it is the guard, so
    // its operations on invariants (no memory access) are shared, not copied
    Block* H2 = blockAfter(L);
    Vec<Inst*> map;
    map.resize(f->nextId);
    Vec<u8> shared;
    shared.resize(f->nextId);
    for (Inst* i : H->insts) {
      if (i->dead)
        continue;
      bool inv = i->op != Op::Phi && i != t && i->op != Op::DbgValue && isPure(i->op) && i->op != Op::Load &&
                 i->op != Op::VLoad;
      for (Inst* a : i->args)
        inv = inv && (a->bb == H ? shared[a->id] != 0 : a->bb->id >= in.n || !in[a->bb->id]);
      if (inv) {
        shared[i->id] = 1;
        map[i->id] = i;
        continue;
      }
      map.resize(f->nextId + 1);
      map[i->id] = clone(i, H2);
    }
    auto mapped = [&](Inst* a) { return a->bb == H && a->id < map.n && map[a->id] ? map[a->id] : a; };
    for (Inst* i : H->insts) {
      if (i->dead || shared[i->id])
        continue;
      if (i->op == Op::Phi)
        addArg(map[i->id], i->args[lk]);
      else
        for (Inst* a : i->args)
          addArg(map[i->id], mapped(a));
    }
    // the targets of H2 take what H passed them
    for (Block* s : {B, X}) {
      u32 hs = 0;
      while (s->preds[hs] != H)
        hs++;
      for (Inst* x : s->insts)
        if (!x->dead && x->op == Op::Phi)
          addArg(x, mapped(x->args[hs]));
      s->preds.push(H2);
      H2->succs.push(s);
    }
    // the latch continues at H2
    moveEdge(L, H, H2);
    for (Inst* i : H->insts) {
      if (i->dead || i == t || i->op == Op::DbgValue || shared[i->id])
        continue;
      bool outsideUse = false;
      for (Inst* u : i->users)
        outsideUse |= u->bb != H && (u->bb != H2 || u->op == Op::Phi);
      if (!outsideUse)
        continue;
      Repair r(*this, i->ty);
      r.define(H, i);
      r.define(H2, map[i->id]);
      r.rewrite(i);
    }
    changed = true;
    return true;
  }

  // An edge from a branch to a block with phis gets a block of its own, so
  // the phi copies run only on that edge (loop exits after rotation).
  // a block on the edge into S from its k-th predecessor, S's phis keep
  // their operands
  Block* splitEdge(Block* S, u32 k) {
    Block* p = S->preds[k];
    Inst* pt = p->term();
    Block* E = M.A.make<Block>();
    E->sealed = E->reachable = true;
    u32 at = 0;
    while (f->blocks[at] != S)
      at++;
    f->blocks.insert(at, E);
    E->id = f->blocks.n;
    Inst* j = M.A.make<Inst>();
    j->op = Op::Br;
    j->ty = IT_VOID;
    j->id = f->nextId++;
    j->bb = E;
    j->loc = pt->loc;
    j->tgt[0] = S;
    E->insts.push(j);
    for (u32 q = 0; q < countof(pt->tgt); q++)
      if (pt->tgt[q] == S) {
        pt->tgt[q] = E;
        break;
      }
    for (Block*& s : p->succs)
      if (s == S) {
        s = E;
        break;
      }
    S->preds[k] = E;
    E->preds.push(p);
    E->succs.push(S);
    return E;
  }
  void splitCritical() {
    Vec<Block*> blocks;
    for (Block* b : f->blocks)
      blocks.push(b);
    for (Block* S : blocks) {
      if (S->preds.n < 2)
        continue;
      bool phis = false;
      for (Inst* i : S->insts)
        phis |= !i->dead && i->op == Op::Phi;
      if (!phis)
        continue;
      for (u32 k = 0; k < S->preds.n; k++) {
        Block* p = S->preds[k];
        Inst* pt = p->term();
        if (p->succs.n < 2 || (pt->op == Op::CondBr && pt->tgt[0] == pt->tgt[1]))
          continue;
        splitEdge(S, k);
      }
    }
  }

  // A header of two nested loops (the inner one's preheader empty) has
  // back edges that pass a phi its own value: those are the inner loop's,
  // the other edges get a header of their own, the outer loop's (LLVM's
  // LoopSimplify, separateNestedLoop). The inner loop's own headers may
  // pass it on through phis not yet simplified.
  static bool passes(Inst* v, Inst* x, u32 depth = 0) {
    if (v == x)
      return true;
    if (v->op != Op::Phi || depth > 8)
      return false;
    for (Inst* a : v->args)
      if (a != v && !passes(a, x, depth + 1))
        return false;
    return true;
  }
  bool separateNested(Block* H) {
    Vec<u8> latch;
    latch.resize(H->preds.n);
    u32 nl = 0;
    for (u32 k = 0; k < H->preds.n; k++) {
      Block* p = H->preds[k];
      latch[k] = order[p->id] >= 0 && dominates(H, p);
      nl += latch[k];
      Inst* pt = p->term();
      if (!pt || (pt->op != Op::Br && pt->op != Op::CondBr))
        return false;
    }
    if (nl < 2)
      return false;
    for (Inst* x : H->insts) {
      if (x->dead || x->op != Op::Phi)
        continue;
      Vec<Block*> outer;
      bool self = false, outerLatch = false;
      for (u32 k = 0; k < H->preds.n; k++) {
        if (latch[k] && passes(x->args[k], x)) {
          self = true;
          continue;
        }
        outer.push(H->preds[k]);
        outerLatch |= latch[k] != 0;
      }
      if (!self || !outerLatch)
        continue;
      funnel(H, outer);
      changed = true;
      return true;
    }
    return false;
  }

  void rotateLoops() {
    Vec<Block*> heads;
    for (Block* b : f->blocks)
      heads.push(b);
    bool fresh = false;
    for (Block* h : heads) {
      if (!fresh) {
        dominators();
        fresh = true;
      }
      if (order[h->id] < 0)
        continue;
      if (separateNested(h))
        dominators();
      if (rotate(h))
        fresh = false;
    }
  }

  // --- demanded bits ---

  // low bits of operand k that user u needs, given its own demand du
  u32 needs(Inst* u, u32 k, u32 du) {
    u32 W = M.wordBits;
    switch (u->op) {
    case Op::Add:
    case Op::Sub:
    case Op::Mul:
    case Op::Or:
    case Op::Xor:
    case Op::Not:
    case Op::Neg:
    case Op::Phi:
      return du;
    // result bits below du of x << c read x's bits below du - c
    case Op::Shl:
      if (k)
        return W;
      return isC(u->args[1]) && (u64)u->args[1]->imm < W ? (du > (u32)u->args[1]->imm ? du - (u32)u->args[1]->imm : 0) : du;
    // result bits below du of x >> c read x's bits below c + du (ShrA
    // copies x's sign bit only past the word)
    case Op::ShrL:
    case Op::ShrA:
      if (k || !isC(u->args[1]) || (u64)u->args[1]->imm >= W)
        return W;
      return du + (u32)u->args[1]->imm < W ? du + (u32)u->args[1]->imm : W;
    // a rotate count is taken modulo the width
    case Op::RotL:
    case Op::RotR: return k ? (u->imm == 64 ? 6 : u->imm == 32 ? 5
                                              : u->imm == 16   ? 4
                                                               : 3)
                            : (u32)u->imm;
    case Op::SExt:
    case Op::ZExt: return du < u->imm ? du : (u32)u->imm;
    case Op::Clz:
    case Op::UAddSat: return (u32)u->imm;
    case Op::DivS:
    case Op::DivU:
    case Op::RemS:
    case Op::RemU: return u->imm ? (u32)u->imm : W;
    case Op::Select: return k ? du : W;
    case Op::Eq:
    case Op::Ne:
    case Op::LtS:
    case Op::LeS:
    case Op::LtU:
    case Op::LeU: return u->imm ? (u32)u->imm : W;
    case Op::Store: return k ? u->size * 8u : W;
    case Op::And: {
      Inst* m = u->args[1 - k];
      if (!isC(m) || m->imm < 0)
        return du;
      u32 n = 0;
      for (u64 v = (u64)m->imm; v; v >>= 1)
        n++;
      return n < du ? n : du;
    }
    case Op::Bitcast: return u->ty == IT_F32 ? 32 : W;
    case Op::DbgValue: return 0;
    default: return W;
    }
  }

  // by instruction id the fewest low bits whose sign extension is the value,
  // from its operands' (LLVM's ComputeNumSignBits) and its known zero bits:
  // in reverse postorder, operands not yet seen (back edges) unknown, 0
  void signWidths(Vec<u8>& sw) {
    u32 W = M.wordBits;
    sw.resize(f->nextId);
    sw.fill(0);
    dominators();
    auto get = [&](Inst* a) { return a->ty == IT_W && sw[a->id] ? (u32)sw[a->id] : W; };
    auto max = [](u32 a, u32 b) { return a > b ? a : b; };
    for (Block* b : rpo)
      for (Inst* x : b->insts) {
        if (x->dead || x->ty != IT_W)
          continue;
        u32 a = x->args.n ? get(x->args[0]) : W, c = x->args.n > 1 ? get(x->args[1]) : W, n = W;
        i64 sh = x->args.n > 1 && isC(x->args[1]) && (u64)x->args[1]->imm < W ? x->args[1]->imm : -1;
        switch (x->op) {
        case Op::Const: {
          u64 v = x->imm < 0 ? ~(u64)x->imm : (u64)x->imm;
          n = 1;
          for (; v; v >>= 1)
            n++;
          break;
        }
        case Op::SExt: n = a < x->imm ? a : (u32)x->imm; break;
        case Op::Load:
        case Op::Arg:
          if (x->size && x->size * 8u < W)
            n = x->size * 8u + !x->sign;
          break;
        case Op::Add:
        case Op::Sub: n = max(a, c) + 1; break;
        case Op::Neg:
        case Op::Abs: n = a + 1; break;
        case Op::Not: n = a; break;
        case Op::Mul: n = a + c; break;
        case Op::And:
        case Op::Or:
        case Op::Xor:
        case Op::SMin:
        case Op::SMax:
        case Op::UMin:
        case Op::UMax: n = max(a, c); break;
        case Op::Shl: n = sh >= 0 ? a + (u32)sh : W; break;
        case Op::ShrA:
          n = sh < 0 ? W : a > sh ? a - (u32)sh
                                  : 1;
          break;
        case Op::Select: n = max(get(x->args[1]), get(x->args[2])); break;
        case Op::Phi:
          n = 0;
          for (Inst* p : x->args)
            n = max(n, p == x ? 0 : get(p));
          break;
        default: break;
        }
        u32 u = width(x);
        if (u < W && u + 1 < n)
          n = u + 1;
        sw[x->id] = (u8)(n < W ? n : W);
      }
  }

  // Narrow values are kept sign or zero extended in registers. An extension
  // whose users only read the bits it keeps is removed, so narrow arithmetic
  // runs at word width and is extended where a full value is needed.
  void narrow() {
    Vec<u8> dem;
    dem.resize(f->nextId);
    dem.fill(0);
    // a worklist: an operand is evaluated again when a user's bits change,
    // first all in reverse program order (popped from the back)
    Vec<Inst*> wl;
    Vec<u8> queued;
    queued.resize(f->nextId);
    queued.fill(0);
    for (Block* bb : f->blocks)
      for (Inst* i : bb->insts)
        if (!i->dead && i->ty == IT_W) {
          wl.push(i);
          queued[i->id] = 1;
        }
    while (wl.n) {
      Inst* i = wl.back();
      wl.pop();
      queued[i->id] = 0;
      u32 d = 0;
      for (Inst* u : i->users) {
        for (u32 k = 0; k < u->args.n && d < M.wordBits; k++)
          if (u->args[k] == i) {
            u32 n = needs(u, k, u->ty == IT_W ? dem[u->id] : M.wordBits);
            if (n > d)
              d = n;
          }
      }
      if (d == dem[i->id])
        continue;
      dem[i->id] = (u8)d;
      for (Inst* a : i->args)
        if (!a->dead && a->ty == IT_W && a->id < queued.n && !queued[a->id]) {
          queued[a->id] = 1;
          wl.push(a);
        }
    }
    // a user that reads only bits an extension or a mask keeps takes its
    // operand (per use; markers keep the extended value)
    for (Block* bb : f->blocks)
      for (Inst* u : bb->insts) {
        if (u->dead || u->op == Op::DbgValue || u->id >= dem.n)
          continue;
        for (u32 k = 0; k < u->args.n; k++) {
          Inst* a = u->args[k];
          if (a->ty != IT_W || a->dead)
            continue;
          u32 n = needs(u, k, u->ty == IT_W ? dem[u->id] : M.wordBits);
          if (n >= M.wordBits)
            continue;
          Inst* x = nullptr;
          if ((a->op == Op::SExt || a->op == Op::ZExt) && n <= a->imm)
            x = a->args[0];
          else if (a->op == Op::And)
            for (u32 j = 0; j < 2 && !x; j++) {
              Inst* m = a->args[1 - j];
              if (isC(m) && ((u64)m->imm & lowMask(n)) == lowMask(n))
                x = a->args[j];
            }
          if (x && x->ty == IT_W) {
            setArg(u, k, x);
            changed = true;
          }
        }
      }
    Vec<u8> sw, ub;
    signWidths(sw);
    // unsigned bit widths in RPO, using signWidths for Abs (|x| of k signed bits fits in k unsigned bits when k < W)
    ub.resize(f->nextId);
    ub.fill((u8)M.wordBits);
    for (Block* bb : rpo)
      for (Inst* i : bb->insts) {
        if (i->dead || i->ty != IT_W)
          continue;
        u32 wd = widthOf(i, [&](u32 k) {
          Inst* a = i->args[k];
          return a->ty == IT_W && a->id < ub.n ? (u32)ub[a->id] : M.wordBits;
        });
        if (i->op == Op::Abs && i->args[0]->ty == IT_W && sw[i->args[0]->id] && sw[i->args[0]->id] < wd)
          wd = sw[i->args[0]->id];
        ub[i->id] = (u8)(wd < M.wordBits ? wd : M.wordBits);
      }
    for (Block* bb : f->blocks)
      for (Inst* i : bb->insts) {
        if (i->dead || i->ty != IT_W)
          continue;
        i->lowBits = dem[i->id] < M.wordBits ? dem[i->id] : 0;
        u32 wd = ub[i->id];
        i->zeroAbove = wd && wd < M.wordBits ? (u8)wd : 0;
        if ((i->op == Op::SExt || i->op == Op::ZExt) && dem[i->id] <= i->imm)
          replace(i, i->args[0]);
        // a value that is the sign extension of its low bits already (of
        // loads: loadExtends, so narrowLoads keeps their sign)
        else if (i->op == Op::SExt && i->args[0]->ty == IT_W && i->args[0]->op != Op::Load && sw[i->args[0]->id] &&
                 sw[i->args[0]->id] <= i->imm)
          replace(i, i->args[0]);
        // a mask that keeps every bit the users read (LLVM's SimplifyDemandedBits)
        else if (i->op == Op::And && dem[i->id] < M.wordBits)
          for (u32 k = 0; k < 2; k++) {
            Inst* m = i->args[1 - k];
            if (isC(m) && ((u64)m->imm & lowMask(dem[i->id])) == lowMask(dem[i->id])) {
              replace(i, i->args[k]);
              break;
            }
          }
      }
    splitPhis(dem);
  }
  // A loop header's phi of b-bit extended values, some of them extensions,
  // whose users in the loop need only its low b bits: those keep it, the
  // users after the loop get its extension at the use (for a
  // phi, at the end of the edge's block). Its extended operands then need
  // no extension: a narrow accumulator of a loop is extended where the
  // loop is left.
  void splitPhis(const Vec<u8>& dem) {
    static const u32 widths[] = {8, 16, 32};
    dominators();
    Vec<u8> body;
    Vec<Block*> work;
    Vec<Inst*> phis;
    for (Block* bb : f->blocks)
      for (Inst* p : bb->insts) {
        if (p->op != Op::Phi)
          break;
        if (!p->dead && p->ty == IT_W)
          phis.push(p);
      }
    for (Inst* p : phis) {
      u32 b = 0;
      bool sign = false;
      for (u32 w : widths) {
        if (w >= M.wordBits || b)
          continue;
        if (extendedFrom(p, w, true)) {
          b = w;
          sign = true;
        } else if (extendedFrom(p, w, false))
          b = w;
      }
      if (!b)
        continue;
      // only an extension among its operands gains: counters have none
      auto ext = [&](Inst* a, auto& self) -> bool {
        if ((a->op == Op::SExt || a->op == Op::ZExt) && a->imm == b && (a->op == Op::SExt) == sign)
          return true;
        return a->op == Op::Select && (self(a->args[1], self) || self(a->args[2], self));
      };
      bool gain = false;
      for (Inst* a : p->args)
        gain |= ext(a, ext);
      if (!gain)
        continue;
      // the phi heads a loop, and the users needing more are outside it
      Block* H = p->bb;
      body.resize(f->blocks.n);
      body.fill(0);
      work.clear();
      for (Block* q : H->preds)
        if (order[q->id] >= 0 && dominates(H, q) && !body[q->id]) {
          body[q->id] = 1;
          work.push(q);
        }
      if (!work.n)
        continue;
      body[H->id] = 1;
      while (work.n) {
        Block* x = work.back();
        work.pop();
        for (Block* q : x->preds)
          if (!body[q->id] && order[q->id] >= 0) {
            body[q->id] = 1;
            work.push(q);
          }
      }
      // the phi and what its latches pass it (a rotated loop is left there)
      Vec<Inst*> web;
      web.push(p);
      for (u32 k = 0; k < H->preds.n; k++) {
        Inst* a = p->args[k];
        bool seen = false;
        for (Inst* w : web)
          seen |= w == a;
        if (!seen && body[H->preds[k]->id] && body[a->bb->id] && a->ty == IT_W)
          web.push(a);
      }
      auto isWeb = [&](Inst* u) { for (Inst* w : web) if (w == u) return true; return false; };
      bool low = false, high = false, inside = false;
      for (Inst* w : web)
        for (Inst* u : w->users)
          for (u32 k = 0; k < u->args.n; k++)
            if (u->args[k] == w) {
              u32 n = needs(u, k, u->ty == IT_W && u->id < dem.n ? dem[u->id] : M.wordBits);
              if (n <= b) {
                low = true;
                continue;
              }
              high = true;
              inside |= body[u->bb->id] && !isWeb(u);
            }
      if (!low || !high || inside)
        continue;
      // a new block invalidates the dominators: the rest waits a round
      bool split = false;
      for (Inst* w : web) {
        Vec<Inst*> us;
        for (Inst* u : w->users)
          if (!isWeb(u))
            us.push(u);
        for (Inst* u : us)
          for (u32 k = 0; k < u->args.n; k++) {
            if (u->args[k] != w || needs(u, k, u->ty == IT_W && u->id < dem.n ? dem[u->id] : M.wordBits) <= b)
              continue;
            Block* at = u->op == Op::Phi ? u->bb->preds[k] : u->bb;
            // on an exit edge from the loop, in a block of its own
            if (u->op == Op::Phi && at->id < body.n && body[at->id] && at->succs.n > 1) {
              at = splitEdge(u->bb, k);
              split = true;
            }
            u32 pos = u->op == Op::Phi ? at->insts.n - 1 : 0;
            while (u->op != Op::Phi && at->insts[pos] != u)
              pos++;
            Inst* e = insertAt(at, pos, sign ? Op::SExt : Op::ZExt, IT_W, u->loc);
            e->imm = b;
            addArg(e, w);
            setArg(u, k, e);
          }
        if (split)
          return;
      }
    }
  }

  // A word compare of two values extended from 32 bits compares their low
  // 32 bits, so their extensions may go (32-bit instruction forms): signed
  // order of sign extended values is that of i32, unsigned order that of
  // u32, either for zero extended ones; last, so earlier passes see words.
  bool narrowCompares() {
    if (M.wordBits != 64 || !(M.features & FT_CMP32))
      return false;
    dominators();
    bool any = false;
    for (Block* bb : f->blocks)
      for (Inst* i : bb->insts) {
        if (i->dead || !isCmp(i->op) || i->imm || i->args[0]->ty != IT_W)
          continue;
        Inst *a = i->args[0], *b = i->args[1];
        bool s = extendedFrom(a, 32, true) && extendedFrom(b, 32, true);
        bool z = !s && extendedFrom(a, 32, false) && extendedFrom(b, 32, false);
        if (!s && !z)
          continue;
        if (z && i->op == Op::LtS)
          i->op = Op::LtU;
        else if (z && i->op == Op::LeS)
          i->op = Op::LeU;
        i->imm = 32;
        any = true;
      }
    return any;
  }
  // Likewise a division of such values by a variable (FT_DIV32: 32-bit
  // divide instructions, faster than the 64-bit ones; constant divisors
  // multiply): signed of sign extended values, unsigned of zero extended ones
  bool narrowDivisions() {
    if (M.wordBits != 64 || (M.features & (FT_DIV | FT_DIV32)) != (FT_DIV | FT_DIV32))
      return false;
    bool any = false;
    for (Block* bb : f->blocks)
      for (Inst* i : bb->insts) {
        if (i->dead || i->imm || i->ty != IT_W || i->op < Op::DivS || i->op > Op::RemU || isC(i->args[1]))
          continue;
        Inst *a = i->args[0], *b = i->args[1];
        bool s = i->op == Op::DivS || i->op == Op::RemS;
        // signed division of zero extended values is unsigned
        if (s && !(extendedFrom(a, 32, true) && extendedFrom(b, 32, true))) {
          if (!extendedFrom(a, 32, false) || !extendedFrom(b, 32, false))
            continue;
          i->op = i->op == Op::DivS ? Op::DivU : Op::RemU;
        } else if (!s && !(extendedFrom(a, 32, false) && extendedFrom(b, 32, false))) {
          continue;
        }
        i->imm = 32;
        any = true;
      }
    return any;
  }

  // --- redundant loads ---

  // by slot: its address escapes; and for escaping slots, the blocks
  // reached after an escaping use (flow sensitive: before it, no other code
  // holds the address); computed by loads() and the unrolling. By global:
  // its address escapes here now (transformations merge addresses in phis)
  Vec<u8> slotEscapes, globalEscapes;
  Vec<Vec<u8>> slotReach;
  void slotEscapeAnalysis() {
    u32 ns = f->slots.n, nb = f->blocks.n;
    for (u32 k = 0; k < nb; k++)
      f->blocks[k]->id = k;
    slotEscapes.resize(ns);
    slotEscapes.fill(0);
    globalEscapes.resize(M.globals.n);
    globalEscapes.fill(0);
    slotReach.clear();
    slotReach.resize(ns);
    Vec<Vec<Inst*>> esc;
    esc.resize(ns);
    for (Block* b : f->blocks)
      for (Inst* i : b->insts) {
        if (!i->dead && i->op == Op::Slot && addressEscapes(i, &esc[(u32)i->imm]))
          slotEscapes[(u32)i->imm] = 1;
        if (!i->dead && i->op == Op::Global && globalPrivate((u32)i->imm) && addressEscapes(i))
          globalEscapes[(u32)i->imm] = 1;
      }
    Vec<Block*> work;
    for (u32 s = 0; s < ns; s++) {
      if (!slotEscapes[s])
        continue;
      Vec<u8>& r = slotReach[s];
      r.resize(nb);
      for (Inst* u : esc[s])
        if (!r[u->bb->id]) {
          r[u->bb->id] = 1;
          work.push(u->bb);
        }
      while (work.n) {
        Block* b = work.back();
        work.pop();
        for (Block* x : b->succs)
          if (!r[x->id]) {
            r[x->id] = 1;
            work.push(x);
          }
      }
    }
  }
  // no escaping use of slot s leads to block b: its address is not out yet
  bool slotPrivateAt(u32 s, Block* b) {
    return s < slotEscapes.n && (!slotEscapes[s] || (b->id < slotReach[s].n && !slotReach[s][b->id]));
  }
  // an object no pointer of other code or of unknown origin can reach
  bool privateObject(Inst* obj) {
    if (!obj)
      return false;
    if (obj->op == Op::Slot)
      return obj->imm < slotEscapes.n && !slotEscapes[(u32)obj->imm];
    return globalPrivate((u32)obj->imm);
  }
  bool globalPrivate(u32 g) { return g < M.escapes.n && !M.escapes[g] && g < globalEscapes.n && !globalEscapes[g]; }
  bool readOnly(Inst* obj) { return readOnlyObject(M, obj); }

  // whether a store of n bytes at address s (n 0: unknown) may write the
  // bytes a load of m bytes at address l reads
  // at: the store's block, for slots private only before their escape
  bool mayAlias(Inst* s, u32 n, Inst* l, u32 m, Block* at = nullptr, u8 cs = TC_ANY, u8 cl = TC_ANY) {
    Inst* ol = addrObject(l);
    if (at && !addrObject(s) && ol && ol->op == Op::Slot && slotPrivateAt((u32)ol->imm, at))
      return false;
    return ::mayAlias(M, s, n, l, m, [&](Inst* o) { return privateObject(o); }, cs, cl);
  }
  static u32 accessBytes(Inst* i) { return i->op == Op::Load || i->op == Op::Store ? i->size : 0; }
  // whether available access a stands for load l: what may write l's
  // bytes also ended a (a of any class or of l's)
  bool covers(Inst* a, Inst* l) { return !M.strictAlias || !a->tc || a->tc == l->tc; }

  // the value a load of l's size reads where store s wrote v: v itself for
  // word and float accesses, else extended like the load; null if the
  // types differ. The load becomes the extension in place.
  bool forwards(Inst* l, Inst* s) {
    Inst* v = s->args[1];
    if (s->size != l->size || s->args[0] != l->args[0] || l->op != Op::Load)
      return false;
    if (isFloatTy(l->ty) || isFloatTy(v->ty))
      return l->ty == v->ty;
    return l->ty == IT_W && v->ty == IT_W;
  }
  bool forward(Inst* l, Inst* s) {
    Inst* v = s->args[1];
    if (!forwards(l, s))
      return false;
    if (isFloatTy(l->ty) || isFloatTy(v->ty)) {
      if (l->ty != v->ty)
        return false;
      replace(l, v);
      return true;
    }
    if (l->ty != IT_W || v->ty != IT_W)
      return false;
    if (l->size * 8u >= M.wordBits) {
      replace(l, v);
      return true;
    }
    toExt(l, v);
    return true;
  }
  // a narrow load becomes the extension of v from the load's width
  void toExt(Inst* l, Inst* v) {
    for (Inst* a : l->args)
      removeUser(a, l);
    l->args.clear();
    l->op = l->sign ? Op::SExt : Op::ZExt;
    l->imm = l->size * 8;
    l->size = 0;
    l->sign = false;
    l->aux = 0;
    addArg(l, v);
    changed = true;
  }

  // A load of the same address, size and lanes as one available on every
  // path to it (no store that may alias, no call in between) is that load,
  // and a load of what an available store wrote is the stored value.
  // Blocks in reverse postorder take what all predecessors provide; a
  // predecessor not visited yet (a loop's back edge) provides nothing.
  // the transfer of block b on the available accesses av; with apply,
  // loads are replaced (the analysis only follows what would happen)
  void transferLoads(Block* b, Vec<Inst*>& av, Vec<Inst*>& keep, bool apply) {
    const u32 CAP = 128;
    for (Inst* i : b->insts) {
      if (i->dead)
        continue;
      // calls write globals by name, but no slot whose address stays here;
      // volatile accesses order those of memory other hands may reach
      if (isCall(i->op) || i->op == Op::Syscall || i->vol) {
        keep.clear();
        for (Inst* x : av) {
          Inst* o = addrObject(x->args[0]);
          if (readOnly(o) || (o && o->op == Op::Slot && slotPrivateAt((u32)o->imm, b)) || (i->vol && o && o->op == Op::Global && privateObject(o)))
            keep.push(x);
        }
        std::swap(av, keep);
        continue;
      }
      if (i->op == Op::Store || i->op == Op::VStore) {
        keep.clear();
        for (Inst* x : av)
          if (!mayAlias(i->args[0], accessBytes(i), x->args[0], accessBytes(x), b, i->tc, x->tc))
            keep.push(x);
        std::swap(av, keep);
        if (i->op == Op::Store && av.n < CAP)
          av.push(i);
        continue;
      }
      if (i->op != Op::Load && i->op != Op::VLoad)
        continue;
      Inst *same = nullptr, *st = nullptr;
      for (Inst* a : av) {
        if (!covers(a, i))
          continue;
        if (a->op == Op::Store) {
          if (forwards(i, a)) {
            st = a;
            break;
          }
          continue;
        }
        if (a->op == i->op && a->ty == i->ty && a->size == i->size && a->sign == i->sign && a->aux == i->aux && a->imm == i->imm &&
            a->args[0] == i->args[0] && (i->op == Op::Load || (a->args[1] == i->args[1] && a->bb == i->bb))) {
          same = a;
          break;
        }
      }
      if (st) {
        if (apply)
          forward(i, st);
        continue;
      }
      if (same) {
        if (apply)
          replace(i, same);
        continue;
      }
      if (av.n < CAP)
        av.push(i);
    }
  }

  // A load of the same address, size and lanes as one available on every
  // path to it (no store that may alias, no call in between) is that load,
  // and a load of what an available store wrote is the stored value. The
  // available accesses are a forward dataflow to its fixpoint (Kildall):
  // a block takes what all its visited predecessors provide, so a value
  // loaded before a loop that does not overwrite it stays available in it;
  // the replacements follow from the converged sets.
  void loads() {
    Vec<Vec<Inst*>> in, out;
    Vec<Inst*> av, keep;
    availLoads(in, out);
    for (Block* b : rpo) {
      av.clear();
      for (Inst* x : in[b->id])
        av.push(x);
      transferLoads(b, av, keep, true);
    }
  }
  // the accesses available at each block's entry and end
  bool availLoads(Vec<Vec<Inst*>>& in, Vec<Vec<Inst*>>& out) {
    dominators();
    slotEscapeAnalysis();
    u32 nb = f->blocks.n;
    in.clear();
    out.clear();
    in.resize(nb);
    out.resize(nb);
    Vec<u8> done;
    done.resize(nb);
    Vec<u32> seen;
    seen.resize(f->nextId);
    u32 gen = 0;
    Vec<Inst*> av, keep;
    auto meet = [&](Block* b, bool pessimistic) {
      av.clear();
      bool first = true;
      for (Block* p : b->preds) {
        if (!done[p->id]) {
          if (pessimistic) {
            av.clear();
            return;
          }
          continue;
        }
        if (first) {
          for (Inst* x : out[p->id])
            av.push(x);
          first = false;
          continue;
        }
        u32 g = ++gen;
        for (Inst* y : out[p->id])
          seen[y->id] = g;
        keep.clear();
        for (Inst* x : av)
          if (seen[x->id] == g)
            keep.push(x);
        std::swap(av, keep);
      }
    };
    bool stable = false;
    for (u32 pass = 0; pass < 16 && !stable; pass++) {
      stable = true;
      for (Block* b : rpo) {
        meet(b, false);
        transferLoads(b, av, keep, false);
        bool same = done[b->id] && av.n == out[b->id].n;
        for (u32 k = 0; same && k < av.n; k++)
          same = av[k] == out[b->id][k];
        if (!same) {
          stable = false;
          out[b->id].clear();
          for (Inst* x : av)
            out[b->id].push(x);
          done[b->id] = 1;
        }
      }
    }
    // the entry sets; without convergence the pessimistic ones
    for (Block* b : rpo) {
      if (!stable)
        done[b->id] = 0;
      meet(b, !stable);
      for (Inst* x : av)
        in[b->id].push(x);
      if (!stable) {
        transferLoads(b, av, keep, false);
        out[b->id].clear();
        for (Inst* x : av)
          out[b->id].push(x);
        done[b->id] = 1;
      }
    }
    return stable;
  }

  // Load PRE (Kennedy et al., "Partial redundancy elimination in SSA form",
  // TOPLAS 21(3), 1999; LLVM GVN's PerformLoadPRE): a load at a join that
  // nothing before it in its block may overwrite takes a phi of what each
  // predecessor provides at its end, a store's value or an equal load;
  // one predecessor that provides none and leads only here loads it there.
  bool loadPRE() {
    Vec<Vec<Inst*>> in, out;
    if (!availLoads(in, out))
      return false;
    bool any = false;
    Vec<Inst*> vals;
    for (Block* b : rpo) {
      if (b->preds.n < 2)
        continue;
      for (u32 k = 0; k < b->insts.n; k++) {
        Inst* i = b->insts[k];
        if (i->dead)
          continue;
        if (isCall(i->op) || i->op == Op::Syscall || i->vol || i->op == Op::Store || i->op == Op::VStore)
          break;
        if (i->op != Op::Load || (!isFloatTy(i->ty) && (i->ty != IT_W || i->size * 8u < M.wordBits)))
          continue;
        // one address on every edge: from a block strictly dominating b
        Inst* ad = i->args[0];
        if (!isC(ad) && (ad->bb == b || !dominates(ad->bb, b)))
          continue;
        vals.clear();
        u32 miss = ~0u;
        for (Block* p : b->preds) {
          Inst* v = nullptr;
          for (Inst* a : out[p->id]) {
            if (a->dead || !covers(a, i))
              continue;
            if (a->op == Op::Store ? forwards(i, a) && a->args[1]->ty == i->ty
                                   : a->op == Op::Load && a->ty == i->ty && a->size == i->size && a->sign == i->sign && a->aux == i->aux &&
                                         a->imm == i->imm && a->args[0] == i->args[0]) {
              v = a->op == Op::Store ? a->args[1] : a;
              break;
            }
          }
          if (!v) {
            if (miss != ~0u || p->succs.n != 1 || !(isC(i->args[0]) || dominates(i->args[0]->bb, p)))
              break;
            miss = vals.n;
          }
          vals.push(v);
        }
        if (vals.n != b->preds.n)
          continue;
        if (miss != ~0u) {
          Block* p = b->preds[miss];
          Inst* l = insertAt(p, p->insts.n - 1, Op::Load, i->ty, i->loc);
          l->size = i->size;
          l->sign = i->sign;
          l->tc = i->tc;
          l->aux = i->aux;
          l->imm = i->imm;
          addArg(l, i->args[0]);
          vals[miss] = l;
        }
        Inst* q = insertAt(b, 0, Op::Phi, i->ty, i->loc);
        k++;
        for (Inst* v : vals)
          addArg(q, v);
        replace(i, q);
        any = true;
      }
    }
    return any;
  }

  // --- dead stores ---

  // A store is dead when every path from it overwrites its bytes before
  // anything may read them (Muchnick, "Advanced Compiler Design and
  // Implementation", 1997, 18.10; LLVM's DeadStoreElimination): a backward
  // dataflow to its greatest fixpoint (Kildall) of the bytes of slots and
  // globals written before they are read, ranges per object intersected
  // over the successors. Loads read what they may alias; calls, system
  // calls and volatile accesses what other code may reach (a slot after its
  // address escapes, globals); a return reads globals and ends the slots.
  struct Bytes {
    u32 key;
    i64 lo, hi;
  };  // [lo, hi) of slot key / 2 or global (key odd)
  static void bytesAdd(Vec<Bytes>& v, Bytes r, Vec<Bytes>& t) {
    t.clear();
    u32 j = 0;
    while (j < v.n && (v[j].key < r.key || (v[j].key == r.key && v[j].hi < r.lo)))
      t.push(v[j++]);
    for (; j < v.n && v[j].key == r.key && v[j].lo <= r.hi; j++) {
      r.lo = std::min(r.lo, v[j].lo);
      r.hi = std::max(r.hi, v[j].hi);
    }
    t.push(r);
    while (j < v.n)
      t.push(v[j++]);
    std::swap(v, t);
  }
  // removes bytes [lo, hi) of the objects read(key) selects
  template <class R>
  static void bytesCut(Vec<Bytes>& v, R read, i64 lo, i64 hi, Vec<Bytes>& t) {
    t.clear();
    for (Bytes& x : v) {
      if (!read(x.key) || x.hi <= lo || x.lo >= hi) {
        t.push(x);
        continue;
      }
      if (x.lo < lo)
        t.push(Bytes{x.key, x.lo, lo});
      if (x.hi > hi)
        t.push(Bytes{x.key, hi, x.hi});
    }
    std::swap(v, t);
  }
  static void bytesMeet(Vec<Bytes>& v, const Vec<Bytes>& w, Vec<Bytes>& t) {
    t.clear();
    for (u32 i = 0, j = 0; i < v.n && j < w.n;) {
      if (v[i].key != w[j].key) {
        v[i].key < w[j].key ? i++ : j++;
        continue;
      }
      i64 lo = std::max(v[i].lo, w[j].lo), hi = std::min(v[i].hi, w[j].hi);
      if (lo < hi)
        t.push(Bytes{v[i].key, lo, hi});
      v[i].hi < w[j].hi ? i++ : j++;
    }
    std::swap(v, t);
  }
  static bool sameBytes(const Vec<Bytes>& v, const Vec<Bytes>& w) {
    if (v.n != w.n)
      return false;
    for (u32 k = 0; k < v.n; k++)
      if (v[k].key != w[k].key || v[k].lo != w[k].lo || v[k].hi != w[k].hi)
        return false;
    return true;
  }
  // the object of access i (null if unknown), exact when at a constant offset
  Inst* accessAt(Inst* i, u32& key, i64& off, bool& exact) {
    Inst* o = addrObject(i->args[0]);
    if (!o)
      return nullptr;
    key = (u32)o->imm * 2 + (o->op == Op::Global);
    exact = (i->op == Op::Load || i->op == Op::Store) && addrBase(i->args[0], off) == o && off > INT64_MIN / 2 && off < INT64_MAX / 2;
    return o;
  }
  // backward through block b from its exit set v; with apply, stores whose
  // bytes v holds go
  void dseBlock(Block* b, Vec<Bytes>& v, Vec<Bytes>& t, bool apply) {
    auto reach = [&](u32 k) { return k & 1 ? !globalPrivate(k / 2) : !slotPrivateAt(k / 2, b); };
    auto called = [&](u32 k) { return (k & 1) || !slotPrivateAt(k / 2, b); };
    for (u32 j = b->insts.n; j-- > 0;) {
      Inst* i = b->insts[j];
      if (i->dead)
        continue;
      if (isCall(i->op) || i->op == Op::Syscall) {
        bytesCut(v, called, INT64_MIN, INT64_MAX, t);
        continue;
      }
      bool st = i->op == Op::Store || i->op == Op::VStore;
      if (!st && i->op != Op::Load && i->op != Op::VLoad)
        continue;
      u32 key = 0;
      i64 off = 0;
      bool exact = false;
      Inst* o = accessAt(i, key, off, exact);
      if (i->vol) {
        bytesCut(v, reach, INT64_MIN, INT64_MAX, t);
        if (o)
          bytesCut(v, [&](u32 k) { return k == key; }, INT64_MIN, INT64_MAX, t);
      } else if (st) {
        if (!exact)
          continue;
        if (apply && bytesCover(v, key, off, off + i->size)) {
          kill(i);
          continue;
        }
        bytesAdd(v, Bytes{key, off, off + i->size}, t);
      } else if (!o) {
        bytesCut(v, reach, INT64_MIN, INT64_MAX, t);
      } else {
        bytesCut(v, [&](u32 k) { return k == key; }, exact ? off : INT64_MIN, exact ? off + i->size : INT64_MAX, t);
      }
    }
  }
  static bool bytesCover(const Vec<Bytes>& v, u32 key, i64 lo, i64 hi) {
    for (const Bytes& x : v)
      if (x.key == key && x.lo <= lo && hi <= x.hi)
        return true;
    return false;
  }
  // A store whose bytes every path from it writes again by a store to the
  // same address value, of at least its size, before anything may read
  // them (a load that may alias by address and type class, a call, a
  // volatile access, the return) is dead. A path into the address's block
  // ends the search (the value changes there), as does a budget of steps.
  bool overwritten(Inst* s, Vec<u32>& mark, u32 stamp, Vec<Block*>& work) {
    Inst* X = s->args[0];
    u32 steps = 0;
    const u32 BUDGET = 512;
    // 1: overwritten in b from j on, 0: b ends first, -1: may be read
    auto scan = [&](Block* b, u32 j) -> i32 {
      for (; j < b->insts.n; j++) {
        Inst* i = b->insts[j];
        if (i->dead || i->op == Op::DbgValue)
          continue;
        if (++steps > BUDGET || isCall(i->op) || i->op == Op::Syscall || i->vol || i->op == Op::Ret)
          return -1;
        if (i->op == Op::Store && i->args[0] == X && i->size >= s->size)
          return 1;
        if ((i->op == Op::Load || i->op == Op::VLoad) && mayAlias(X, s->size, i->args[0], accessBytes(i), nullptr, s->tc, i->tc))
          return -1;
      }
      return b->succs.n ? 0 : -1;
    };
    work.clear();
    i32 r = scan(s->bb, indexOf(s->bb, s) + 1);
    if (r)
      return r > 0;
    work.push(s->bb);
    while (work.n) {
      Block* b = work.back();
      work.pop();
      for (Block* t : b->succs) {
        if (mark[t->id] == stamp)
          continue;
        mark[t->id] = stamp;
        if (t == X->bb)
          return false;
        r = scan(t, 0);
        if (r < 0)
          return false;
        if (!r)
          work.push(t);
      }
    }
    return true;
  }
  void deadStoresTo() {
    Vec<u32> mark;
    mark.resize(f->blocks.n);
    Vec<Block*> work;
    u32 stamp = 0;
    for (Block* b : rpo)
      for (Inst* i : b->insts)
        if (!i->dead && i->op == Op::Store && !i->vol && !isC(i->args[0]) && overwritten(i, mark, ++stamp, work))
          kill(i);
  }

  void deadStores() {
    dominators();
    slotEscapeAnalysis();
    deadStoresTo();
    // the objects stored at constant offsets
    Vec<u32> keys;
    for (Block* b : rpo)
      for (Inst* i : b->insts) {
        u32 key = 0;
        i64 off = 0;
        bool exact = false;
        if (!i->dead && i->op == Op::Store && !i->vol && accessAt(i, key, off, exact) && exact)
          keys.push(key);
      }
    if (!keys.n)
      return;
    msort(keys, [](u32 a, u32 b) { return a < b; });
    u32 nk = 0;
    for (u32 k : keys)
      if (!nk || keys[nk - 1] != k)
        keys[nk++] = k;
    keys.resize(nk);
    u32 nb = f->blocks.n;
    Vec<Vec<Bytes>> in;
    in.resize(nb);
    Vec<u8> done;
    done.resize(nb);
    Vec<Bytes> v, t;
    // the meet of the successors' sets, those not visited yet all bytes; at
    // a return the slots' bytes
    auto exitSet = [&](Block* b) {
      v.clear();
      bool any = false;
      for (Block* s : b->succs) {
        if (!done[s->id])
          continue;
        if (any) {
          bytesMeet(v, in[s->id], t);
          continue;
        }
        for (const Bytes& x : in[s->id])
          v.push(x);
        any = true;
      }
      Inst* r = b->term();
      if (!any && (b->succs.n || (r && r->op == Op::Ret)))
        for (u32 k : keys)
          if (b->succs.n || !(k & 1))
            v.push(Bytes{k, INT64_MIN, INT64_MAX});
    };
    bool stable = false;
    for (u32 pass = 0; pass < 32 && !stable; pass++) {
      stable = true;
      for (u32 k = rpo.n; k-- > 0;) {
        Block* b = rpo[k];
        exitSet(b);
        dseBlock(b, v, t, false);
        if (done[b->id] && sameBytes(v, in[b->id]))
          continue;
        stable = false;
        std::swap(in[b->id], v);
        done[b->id] = 1;
      }
    }
    if (!stable)
      return;
    for (Block* b : rpo) {
      exitSet(b);
      dseBlock(b, v, t, true);
    }
  }

  // --- combining byte accesses ---

  // the only user besides debug markers
  static Inst* soleUser(Inst* i) {
    Inst* x = nullptr;
    for (Inst* u : i->users) {
      if (u->op == Op::DbgValue)
        continue;
      if (x)
        return nullptr;
      x = u;
    }
    return x;
  }
  Inst* insertAt(Block* b, u32 at, Op op, u8 ty, Loc loc) {
    Inst* i = M.A.make<Inst>();
    i->op = op;
    i->ty = ty;
    i->id = f->nextId++;
    i->bb = b;
    i->loc = loc;
    b->insts.insert(at, i);
    changed = true;
    return i;
  }
  static bool clobbers(Inst* i) { return i->op == Op::Store || isCall(i->op) || i->op == Op::Syscall || i->vol; }
  static constexpr u32 WIDE_BYTES = 8;  // of the widest word a combined access fills
  // byte offsets d[k] cover 0..n-1 once each, shifts are little (8 d) or big
  // endian (8 (n - 1 - d)); order 1 for little, 2 for big endian
  static u32 byteOrder(const i64* d, const u32* sh, u32 n) {
    u32 seen = 0, le = 1, be = 2;
    for (u32 k = 0; k < n; k++) {
      if (d[k] < 0 || d[k] >= (i64)n || (seen >> d[k] & 1))
        return 0;
      seen |= 1u << d[k];
      if (sh[k] != 8 * d[k])
        le = 0;
      if (sh[k] != 8 * (n - 1 - d[k]))
        be = 0;
    }
    return le | be;
  }

  // an or-tree of shifted byte loads from consecutive addresses is one wide
  // load, byte swapped when its order is not the target's; it may be
  // misaligned (aux 1), which the generic expansion handles
  void combineLoads(Block* b) {
    Vec<Inst*> leaves, stack;
    for (u32 j = 0; j < b->insts.n; j++) {
      Inst* r = b->insts[j];
      if (r->dead || r->op != Op::Or || r->ty != IT_W)
        continue;
      Inst* top = soleUser(r);
      if (top && top->op == Op::Or && top->bb == b)
        continue;
      leaves.clear();
      stack.clear();
      stack.push(r);
      while (stack.n && leaves.n <= WIDE_BYTES) {
        Inst* x = stack.back();
        stack.pop();
        if (x->op == Op::Or && (x == r || (soleUser(x) && x->bb == b))) {
          stack.push(x->args[0]);
          stack.push(x->args[1]);
        } else
          leaves.push(x);
      }
      u32 n = leaves.n;
      if (stack.n || (n != 2 && n != 4 && n != 8) || n * 8 > M.wordBits)
        continue;
      Inst *ld[WIDE_BYTES], *base = nullptr;
      i64 off[WIDE_BYTES], o0 = INT64_MAX;
      u32 sh[WIDE_BYTES];
      bool ok = true;
      for (u32 k = 0; k < n && ok; k++) {
        // zero extensions keep a shifted byte that fits their width
        Inst* x = leaves[k];
        u32 zw = 64;
        sh[k] = 0;
        for (; x->op == Op::ZExt; x = x->args[0])
          if (x->imm < zw)
            zw = (u32)x->imm;
        if (x->op == Op::Shl && isC(x->args[1]) && x->args[1]->imm >= 0 && x->args[1]->imm < 64) {
          sh[k] = (u32)x->args[1]->imm;
          x = x->args[0];
        }
        for (; x->op == Op::ZExt; x = x->args[0])
          if (x->imm < zw)
            zw = (u32)x->imm;
        ok = x->op == Op::Load && !x->vol && x->size == 1 && !x->sign && x->ty == IT_W && x->bb == b && sh[k] + 8 <= zw;
        if (!ok)
          break;
        Inst* bs = addrBase(x->args[0], off[k]);
        ok = !base || bs == base;
        base = bs;
        ld[k] = x;
        if (off[k] < o0)
          o0 = off[k];
      }
      if (!ok)
        continue;
      u32 first = 0;
      for (u32 k = 0; k < n; k++)
        off[k] -= o0, first = off[k] ? first : k;
      u32 order = byteOrder(off, sh, n);
      if (!order)
        continue;
      // no store or call from the first byte load on
      bool started = false, clob = false;
      for (u32 q = 0; q < j && !clob; q++) {
        Inst* y = b->insts[q];
        for (u32 k = 0; k < n && !started; k++)
          started = y == ld[k];
        if (started && clobbers(y))
          clob = true;
      }
      if (clob)
        continue;
      Inst* l = insertAt(b, j++, Op::Load, IT_W, r->loc);
      l->size = (u8)n;
      l->aux = 1;
      addArg(l, ld[first]->args[0]);
      Inst* v = l;
      if ((order == 2) != M.bigEndian) {
        v = insertAt(b, j++, Op::Bswap, IT_W, r->loc);
        v->imm = 8 * n;
        addArg(v, l);
      }
      replace(r, v);
    }
  }

  // consecutive byte stores of one value shifted by multiples of 8 are one
  // wide store, of the byte swapped value when the order is not the target's
  void combineStores(Block* b) {
    Vec<Inst*> g;
    for (u32 j = 0; j < b->insts.n; j++) {
      Inst* s = b->insts[j];
      if (s->dead || s->op != Op::Store || s->vol || s->size != 1 || s->args[1]->ty != IT_W)
        continue;
      auto source = [](Inst* st, u32& t) {
        Inst* v = st->args[1];
        t = 0;
        if ((v->op == Op::ShrL || v->op == Op::ShrA) && isC(v->args[1]) && v->args[1]->imm >= 0 && v->args[1]->imm < 64) {
          t = (u32)v->args[1]->imm;
          v = v->args[0];
        }
        return v;
      };
      u32 t0;
      Inst* v = source(s, t0);
      i64 o;
      Inst* base = addrBase(s->args[0], o);
      g.clear();
      g.push(s);
      u32 last[WIDE_BYTES] = {j};
      for (u32 q = j + 1; q < b->insts.n && g.n < WIDE_BYTES; q++) {
        Inst* y = b->insts[q];
        if (y->dead)
          continue;
        if (y->op == Op::Load || clobbers(y)) {
          u32 t;
          i64 oy;
          if (y->op != Op::Store || y->vol || y->size != 1 || source(y, t) != v || addrBase(y->args[0], oy) != base)
            break;
          last[g.n] = q;
          g.push(y);
        }
      }
      for (u32 n = WIDE_BYTES; n >= 2; n /= 2) {
        if (n > g.n || n * 8 > M.wordBits)
          continue;
        i64 off[WIDE_BYTES], o0 = INT64_MAX;
        u32 sh[WIDE_BYTES];
        for (u32 k = 0; k < n; k++) {
          source(g[k], sh[k]);
          addrBase(g[k]->args[0], off[k]);
          if (off[k] < o0)
            o0 = off[k];
        }
        u32 first = 0;
        for (u32 k = 0; k < n; k++)
          off[k] -= o0, first = off[k] ? first : k;
        u32 order = byteOrder(off, sh, n);
        if (!order)
          continue;
        // the wide store takes the place of the last byte store
        u32 at = last[n - 1] + 1;
        Inst* val = v;
        if ((order == 2) != M.bigEndian) {
          val = insertAt(b, at++, Op::Bswap, IT_W, s->loc);
          val->imm = 8 * n;
          addArg(val, v);
        }
        Inst* w = insertAt(b, at, Op::Store, IT_VOID, s->loc);
        w->size = (u8)n;
        w->aux = 1;
        addArg(w, g[first]->args[0]);
        addArg(w, val);
        for (u32 k = 0; k < n; k++)
          kill(g[k]);
        break;
      }
    }
  }

  // --- block placement ---

  // Static branch probabilities by Wu and Larus ("Static branch frequency
  // and program profile analysis", MICRO 1994, Algorithm 1): a branch with
  // back edges takes them 88% (the loop branch heuristic); a two-way branch
  // combines all of Ball and Larus' heuristics ("Branch prediction for
  // free", PLDI 1993) that apply, each predicting its successor with the
  // hit rate measured there, by Dempster-Shafer; a successor that throws
  // 1/2^20. Successors are seen as the machine code branches, past blocks of
  // only a jump. Block frequencies follow in reverse postorder, a loop
  // header's times 8; an edge weighs its block's frequency times its
  // probability. Chains are formed by Pettis and
  // Hansen's bottom-up placement (1990): the heaviest edges first join the
  // tail of a chain to the head of another (not back edges, which stay the
  // branch at a loop's bottom; a loop chain from its testing header is
  // rotated, the header last); from the entry's chain on, the
  // next is the one the placed blocks reach by the heaviest edge.
  Vec<i32> innermost;   // by block id: its innermost loop, -1 none
  Vec<Vec<u8>> loopIn;  // per loop: its blocks
  Vec<i32> loopOfHead;  // by block id: the loop it heads, -1 none
  Vec<Vec<double>> prob;
  bool inLoop(i32 l, Block* b) { return l >= 0 && loopIn[(u32)l][b->id]; }
  static bool calls(Block* b) {
    for (Inst* i : b->insts)
      if (!i->dead && (isCall(i->op) || i->op == Op::Syscall))
        return true;
    return false;
  }
  static bool stores(Block* b) {
    for (Inst* i : b->insts)
      if (!i->dead && (i->op == Op::Store || i->op == Op::VStore))
        return true;
    return false;
  }
  static bool returns(Block* b) {
    Inst* t = b->term();
    return t && t->op == Op::Ret && t->imm != RET_NEVER;
  }
  static bool throws(Block* b) {
    Inst* t = b->term();
    return t && t->op == Op::Ret && t->imm == RET_NEVER;
  }
  // the block a jump of only b passes control to, else null
  static Block* jumpsTo(Block* b) {
    Inst* t = b->term();
    return t && t->op == Op::Br ? t->tgt[0] : nullptr;
  }
  // b past blocks of only a jump
  Block* through(Block* b) {
    for (u32 k = 0; k < f->blocks.n; k++) {
      Block* t = jumpsTo(b);
      bool only = t != nullptr && t != b;
      for (Inst* i : b->insts)
        only &= i->op == Op::Br || i->op == Op::DbgValue;
      if (!only)
        break;
      b = t;
    }
    return b;
  }
  // immediate postdominators (Cooper, Harvey and Kennedy, "A Simple, Fast
  // Dominance Algorithm", 2001) on the reversed graph from a virtual exit
  // (index nb) that the blocks without successors reach; -1 for blocks from
  // which no exit is reached
  Vec<i32> ipdom;
  Vec<u32> pnum;
  void postDominators() {
    u32 nb = f->blocks.n;
    ipdom.resize(nb + 1);
    ipdom.fill(-1);
    pnum.resize(nb + 1);
    pnum.fill(0);
    Vec<u32> exits, post;
    for (Block* b : f->blocks)
      if (order[b->id] >= 0 && !b->succs.n)
        exits.push(b->id);
    Vec<u8> seen;
    seen.resize(nb + 1);
    seen.fill(0);
    Vec<std::pair<u32, u32>> st;
    seen[nb] = 1;
    st.push(std::make_pair(nb, 0u));
    while (st.n) {
      u32 x = st.back().first, k = st.back().second;
      u32 cnt = x == nb ? exits.n : f->blocks[x]->preds.n;
      if (k == cnt) {
        pnum[x] = post.n;
        post.push(x);
        st.pop();
        continue;
      }
      st.back().second++;
      u32 y = x == nb ? exits[k] : f->blocks[x]->preds[k]->id;
      if (!seen[y] && order[y] >= 0) {
        seen[y] = 1;
        st.push(std::make_pair(y, 0u));
      }
    }
    auto meet = [&](i32 a, i32 b) {
      while (a != b) {
        while (pnum[(u32)a] < pnum[(u32)b])
          a = ipdom[(u32)a];
        while (pnum[(u32)b] < pnum[(u32)a])
          b = ipdom[(u32)b];
      }
      return a;
    };
    ipdom[nb] = (i32)nb;
    for (bool changed = true; changed;) {
      changed = false;
      for (u32 j = post.n - 1; j-- > 0;) {
        u32 x = post[j];
        i32 d = -1;
        if (!f->blocks[x]->succs.n)
          d = (i32)nb;
        for (Block* s : f->blocks[x]->succs)
          if (ipdom[s->id] >= 0)
            d = d < 0 ? (i32)s->id : meet(d, (i32)s->id);
        if (d != ipdom[x]) {
          ipdom[x] = d;
          changed = true;
        }
      }
    }
  }
  bool postdominates(Block* a, Block* b) {
    u32 nb = f->blocks.n;
    for (i32 x = ipdom[b->id]; x >= 0 && (u32)x != nb; x = ipdom[(u32)x])
      if ((u32)x == a->id)
        return true;
    return false;
  }
  // the probability of two-way branch b to its successor succs[0]
  double branchProb(Block* b) {
    const double LBH = 0.88, PH = 0.60, CH = 0.78, OH = 0.84, LEH = 0.80, RH = 0.72, SH = 0.55, LHH = 0.75, GH = 0.62;
    Inst* t = b->term();
    Block *s = through(b->succs[0]), *o = through(b->succs[1]);
    bool st = throws(s), ot = throws(o);
    if (st != ot)
      return st ? 1.0 / (1 << 20) : 1 - 1.0 / (1 << 20);
    bool sb = dominates(s, b), ob = dominates(o, b);
    if (sb || ob)
      return sb == ob ? 0.5 : sb ? LBH
                                 : 1 - LBH;
    double p = 0.5;
    // evidence for s with probability q (Dempster-Shafer for two outcomes)
    auto ds = [&](double q) { p = p * q / (p * q + (1 - p) * (1 - q)); };
    // a property of exactly one successor predicts it taken (q) or not
    auto one = [&](bool hs, bool ho, double q) {
      if (hs != ho)
        ds(hs ? q : 1 - q);
    };
    // the condition predicted to hold with probability q
    bool sTrue = b->succs[0] == t->tgt[0];
    auto holds = [&](bool h, double q) { ds(h == sTrue ? q : 1 - q); };
    Inst* c = t->op == Op::CondBr ? t->args[0] : nullptr;
    if (c && (c->op == Op::Eq || c->op == Op::Ne) && c->ptr)
      holds(c->op == Op::Ne, PH);
    // calls (the successor's, or of a block it passes control to and dominates)
    auto call = [&](Block* x) {
      Block* y = jumpsTo(x);
      return (calls(x) || (y && dominates(x, y) && calls(y))) && !postdominates(x, b);
    };
    one(call(s), call(o), 1 - CH);
    // integers less than or equal to zero, equal to a constant; floats equal
    if (c && !c->ptr && (c->op == Op::Eq || c->op == Op::Ne || c->op == Op::LtS || c->op == Op::LeS)) {
      Inst *x = c->args[0], *y = c->args[1];
      bool zx = isC(x) && !x->imm && !isFloatTy(x->ty), zy = isC(y) && !y->imm && !isFloatTy(y->ty);
      if (c->op == Op::Eq || c->op == Op::Ne) {
        if ((isC(x) && !isFloatTy(x->ty)) || (isC(y) && !isFloatTy(y->ty)))
          holds(c->op == Op::Ne, OH);
      } else if (zy || zx)
        holds(zx, OH);
    } else if (c && (c->op == Op::FEq || c->op == Op::FNe))
      holds(c->op == Op::FNe, OH);
    i32 l = innermost[b->id];
    bool sh = loopOfHead[s->id] >= 0, oh = loopOfHead[o->id] >= 0;
    if (l >= 0 && !sh && !oh)
      one(inLoop(l, s), inLoop(l, o), LEH);
    auto ret = [&](Block* x) {
      Block* y = jumpsTo(x);
      return returns(x) || (y && returns(y));
    };
    one(ret(s), ret(o), 1 - RH);
    auto store = [&](Block* x) { return stores(x) && !postdominates(x, b); };
    one(store(s), store(o), 1 - SH);
    // loop headers and preheaders
    auto head = [&](Block* x) {
      Block* y = jumpsTo(x);
      return (loopOfHead[x->id] >= 0 || (y && loopOfHead[y->id] >= 0 && dominates(x, y))) && !postdominates(x, b);
    };
    one(head(s), head(o), LHH);
    // the compared values used in a successor (guarded uses)
    if (c) {
      auto guard = [&](Block* x) {
        if (postdominates(x, b))
          return false;
        auto used = [&](Inst* v) {
          if (isC(v))
            return false;
          for (Inst* u : v->users)
            if (u->bb == x && u->op != Op::Phi && u->op != Op::DbgValue)
              return true;
          return false;
        };
        if (!isCmp(c->op) && !isFCmp(c->op))
          return used(c);
        for (Inst* a : c->args)
          if (used(a))
            return true;
        return false;
      };
      one(guard(s), guard(o), GH);
    }
    return p;
  }
  void branchProbs() {
    prob.resize(f->blocks.n);
    for (Block* b : rpo) {
      Vec<double>& p = prob[b->id];
      p.clear();
      Inst* t = b->term();
      u32 n = b->succs.n;
      if (t && (t->op == Op::CondBr || t->op == Op::CountBr) && n == 2 && b->succs[0] != b->succs[1]) {
        double q = branchProb(b);
        p.push(q);
        p.push(1 - q);
      } else
        for (u32 k = 0; k < n; k++)
          p.push(1.0 / n);
    }
  }
  double edgeProb(Block* b, u32 k) { return prob[b->id][k]; }
  // A value of a loop that only code after it uses moves to the latest
  // block dominating its uses, where that is in fewer loops (Click, "Global
  // code motion / global value numbering", PLDI 1995: scheduled late, in
  // the block of least loop depth); a phi uses its operand at the end of
  // the predecessor (the exit edge's block, split for the phi copies).
  // Debug markers of it that the new place does not dominate are dropped.
  void sinkFromLoops() {
    dominators();
    Vec<u32> depth;
    loopDepth(depth);
    auto lca = [&](Block* a, Block* b) {
      while (a != b) {
        while (order[a->id] > order[b->id])
          a = f->blocks[(u32)idom[a->id]];
        while (order[b->id] > order[a->id])
          b = f->blocks[(u32)idom[b->id]];
      }
      return a;
    };
    for (u32 r = rpo.n; r-- > 0;) {
      Block* b = rpo[r];
      if (!depth[b->id])
        continue;
      for (u32 j = b->insts.n; j-- > 0;) {
        Inst* x = b->insts[j];
        Op o = x->op;
        if (!numberable(x) || !x->args.n || isVecTy(x->ty) || (o >= Op::DivS && o <= Op::RemU))
          continue;
        Block* l = nullptr;
        for (Inst* u : x->users) {
          if (u->op == Op::DbgValue)
            continue;
          Block* ub = u->bb;
          if (u->op == Op::Phi)
            for (u32 k = 0; k < u->args.n; k++)
              if (u->args[k] == x) {
                ub = u->bb->preds[k];
                l = l ? lca(l, ub) : ub;
              }
          if (u->op != Op::Phi)
            l = l ? lca(l, ub) : ub;
        }
        if (!l || depth[l->id] >= depth[b->id] || !dominates(b, l))
          continue;
        Vec<Inst*> dbg;
        for (Inst* u : x->users)
          if (u->op == Op::DbgValue && !dominates(l, u->bb))
            dbg.push(u);
        for (Inst* u : dbg)
          kill(u);
        b->insts.erase(j);
        u32 at = 0;
        while (at < l->insts.n && l->insts[at]->op == Op::Phi)
          at++;
        l->insts.insert(at, x);
        x->bb = l;
        changed = true;
      }
    }
  }
  // by block id: the number of natural loops the block is in (after dominators())
  void loopDepth(Vec<u32>& depth) {
    u32 nb = f->blocks.n;
    depth.resize(nb);
    depth.fill(0);
    Vec<u8> in;
    in.resize(nb);
    Vec<Block*> work;
    for (Block* h : rpo) {
      in.fill(0);
      in[h->id] = 1;
      for (Block* p : h->preds)
        if (order[p->id] >= 0 && dominates(h, p) && !in[p->id]) {
          in[p->id] = 1;
          work.push(p);
        }
      if (!work.n)
        continue;
      while (work.n) {
        Block* x = work.back();
        work.pop();
        for (Block* p : x->preds)
          if (order[p->id] >= 0 && !in[p->id]) {
            in[p->id] = 1;
            work.push(p);
          }
      }
      for (u32 k = 0; k < nb; k++)
        depth[k] += in[k];
    }
  }

  // A compare only branches and selects use, some in other blocks, is
  // computed again right before each block's tests, so the backends branch and select on
  // the compare itself (LLVM's CodeGenPrepare, sinkCmpExpression); a loop's
  // test of a value from outside it stays a test of a register. A branch on
  // a constant compared with a value tests the value: c < x as !(x <= c).
  void sinkCompares() {
    bool sel = M.features & FT_SELECT;
    dominators();
    Vec<u32> depth;
    loopDepth(depth);
    auto test = [&](Inst* u, Inst* c) {
      return u->op == Op::CondBr || (sel && u->op == Op::Select && u->args[0] == c && u->args[1] != c && u->args[2] != c);
    };
    Vec<Inst*> cmps, tests;
    for (Block* b : f->blocks)
      for (Inst* i : b->insts)
        if (!i->dead && (isCmp(i->op) || isFCmp(i->op)) && !isVecTy(i->ty))
          cmps.push(i);
    for (Inst* c : cmps) {
      // a 0/1 value that stays: its register tests are no longer than compares
      bool value = false;
      for (Inst* u : c->users)
        value |= u->op != Op::DbgValue && (!test(u, c) || depth[u->bb->id] > depth[c->bb->id]);
      while (!value) {
        tests.clear();
        for (Inst* u : c->users)
          if (u->op != Op::DbgValue && u->bb != c->bb)
            tests.push(u);
        if (!tests.n)
          break;
        // a copy for the first one's block, before its first test there
        Block* b = tests[0]->bb;
        u32 at = b->insts.n;
        for (Inst* u : tests)
          if (u->bb == b && indexOf(b, u) < at)
            at = indexOf(b, u);
        Inst* d = insertAt(b, at, c->op, c->ty, c->loc);
        d->imm = c->imm;
        d->size = c->size;
        d->sign = c->sign;
        d->ptr = c->ptr;
        for (Inst* a : c->args)
          addArg(d, a);
        for (Inst* u : tests)
          if (u->bb == b)
            setArg(u, 0, d);
      }
    }
    for (Block* b : f->blocks)
      for (Inst* c : b->insts) {
        if (c->dead || !isCmp(c->op) || !isC(c->args[0]) || isC(c->args[1]))
          continue;
        bool only = true;
        for (Inst* u : c->users)
          only &= u->op == Op::DbgValue || u->op == Op::CondBr;
        if (only && (c->op == Op::Eq || c->op == Op::Ne))
          std::swap(c->args[0], c->args[1]);
        if (!only || c->op == Op::Eq || c->op == Op::Ne || !invert(c))
          continue;
        // its debug markers say the variable is unavailable
        for (u32 k = c->users.n; k-- > 0;) {
          Inst* u = c->users[k];
          if (u->op == Op::DbgValue) {
            for (Inst* a : u->args)
              removeUser(a, u);
            u->args.clear();
          }
        }
        for (Inst* u : c->users)
          if (u->op == Op::CondBr) {
            std::swap(u->tgt[0], u->tgt[1]);
            u->aux = u->aux ? 1002 - u->aux : 0;
          }
      }
  }

  // every natural loop gets a preheader (LLVM's LoopSimplify): one block
  // that enters it from outside, for the code moved out of it after selection
  void preheaders() {
    dominators();
    for (Block* H : rpo) {
      Vec<Block*> latches, outside;
      for (Block* p : H->preds)
        (order[p->id] >= 0 && dominates(H, p) ? latches : outside).push(p);
      if (latches.n && outside.n && (outside.n > 1 || outside[0]->succs.n > 1))
        funnel(H, outside);
    }
  }

  void layout() {
    dominators();
    u32 nb = f->blocks.n;
    if (nb < 3)
      return;
    // natural loops of the back edges, by header
    innermost.resize(nb);
    innermost.fill(-1);
    loopIn.clear();
    Vec<u32> size;
    loopOfHead.resize(nb);
    loopOfHead.fill(-1);
    Vec<Block*> work;
    for (Block* b : rpo)
      for (Block* h : b->succs) {
        if (!dominates(h, b))
          continue;
        i32 l = loopOfHead[h->id];
        if (l < 0) {
          l = (i32)loopIn.n;
          loopOfHead[h->id] = l;
          loopIn.add();
          loopIn.back().resize(nb);
          size.push(1);
          loopIn.back()[h->id] = 1;
        }
        Vec<u8>& in = loopIn[(u32)l];
        if (!in[b->id]) {
          in[b->id] = 1;
          size[(u32)l]++;
          work.push(b);
        }
        while (work.n) {
          Block* x = work.back();
          work.pop();
          for (Block* p : x->preds)
            if (order[p->id] >= 0 && !in[p->id]) {
              in[p->id] = 1;
              size[(u32)l]++;
              work.push(p);
            }
        }
      }
    for (u32 k = 0; k < nb; k++)
      for (u32 l = 0; l < loopIn.n; l++)
        if (loopIn[l][k] && (innermost[k] < 0 || size[l] < size[(u32)innermost[k]]))
          innermost[k] = (i32)l;
    postDominators();
    branchProbs();
    // frequencies in reverse postorder over the forward edges
    Vec<double> freq;
    freq.resize(nb);
    freq.fill(0);
    freq[0] = 1;
    for (Block* b : rpo) {
      if (b->id) {
        double v = 0;
        for (Block* p : b->preds) {
          if (order[p->id] < 0 || dominates(b, p))
            continue;
          for (u32 k = 0; k < p->succs.n; k++)
            if (p->succs[k] == b)
              v += freq[p->id] * edgeProb(p, k);
        }
        freq[b->id] = v;
      }
      if (loopOfHead[b->id] >= 0)
        freq[b->id] *= 8;
    }
    // the branches' probabilities of tgt[0], in permille plus one (aux),
    // for targets' hints
    for (Block* b : rpo) {
      Inst* t = b->term();
      if (!t || (t->op != Op::CondBr && t->op != Op::CountBr) || b->succs.n != 2)
        continue;
      u32 k0 = b->succs[0] == t->tgt[0] ? 0 : 1;
      t->aux = 1 + (u32)(edgeProb(b, k0) * 1000 + 0.5);
    }
    struct Edge {
      double w;
      u32 from, to, seq;
    };
    // each edge's frequency, also for the machine code's placement (Block::weight)
    Vec<Edge> es;
    for (Block* b : rpo) {
      b->weight.clear();
      for (u32 k = 0; k < b->succs.n; k++) {
        Block* s = b->succs[k];
        b->weight.push(freq[b->id] * edgeProb(b, k));
        // a back edge stays a branch: as a fallthrough it would put the
        // latch above its loop's head, and the exit edge would need a jump
        if (s == b || !s->id || dominates(s, b))
          continue;
        es.push(Edge{b->weight[k], b->id, s->id, es.n});
      }
    }
    msort(es, [](const Edge& x, const Edge& y) { return x.w > y.w || (x.w == y.w && x.seq < y.seq); });
    // chains as linked blocks: next, the chain's head and tail
    Vec<i32> next, head, tail;
    next.resize(nb);
    next.fill(-1);
    head.resize(nb);
    tail.resize(nb);
    for (u32 k = 0; k < nb; k++)
      head[k] = tail[k] = (i32)k;
    auto join = [&]() {
      for (const Edge& e : es) {
        u32 hu = (u32)head[e.from], hv = (u32)head[e.to];
        if (hu == hv || (u32)tail[hu] != e.from || hv != e.to)
          continue;
        next[e.from] = (i32)e.to;
        tail[hu] = tail[hv];
        for (i32 x = (i32)e.to; x >= 0; x = next[(u32)x])
          head[(u32)x] = (i32)hu;
      }
    };
    join();
    // a loop's run in a chain, from a header that tests for the exit to a
    // latch branching back to it, is rotated, the header last (LLVM's
    // rotateLoop): the latch falls into the header, the exit may fall out
    // of it; the block before enters by a jump
    bool rotated = false;
    Vec<i32> prev;
    prev.resize(nb);
    for (u32 h = 1; h < nb; h++) {
      i32 l = loopOfHead[h];
      if (l < 0 || next[h] < 0)
        continue;
      Block* H = f->blocks[h];
      bool exits = false;
      for (Block* s2 : H->succs)
        exits |= !loopIn[(u32)l][s2->id];
      if (!exits)
        continue;
      // the loop's run after H, its last block a latch
      i32 t = -1;
      for (i32 x = next[h]; x >= 0 && loopIn[(u32)l][(u32)x]; x = next[(u32)x])
        for (Block* s2 : f->blocks[(u32)x]->succs)
          if (s2 == H)
            t = x;
      if (t < 0)
        continue;
      prev.fill(-1);
      for (u32 k = 0; k < nb; k++)
        if (next[k] >= 0)
          prev[(u32)next[k]] = (i32)k;
      i32 p = prev[h], first = next[h], after = next[(u32)t];
      // ..., p, H, first .. t, after  becomes  ..., p, first .. t, H, after
      if (p >= 0)
        next[(u32)p] = first;
      next[(u32)t] = (i32)h;
      next[h] = after;
      u32 c = (u32)head[h];
      if (c == h) {
        for (i32 x = first; x >= 0; x = next[(u32)x])
          head[(u32)x] = first;
        c = (u32)first;
      }
      if (after < 0)
        tail[c] = (i32)h;
      rotated = true;
    }
    if (rotated)
      join();
    // chains placed from the entry's
    Vec<u8> placed;
    placed.resize(nb);
    Vec<Block*> out;
    for (u32 c = 0;;) {
      for (i32 x = (i32)c; x >= 0; x = next[(u32)x]) {
        placed[(u32)x] = 1;
        out.push(f->blocks[(u32)x]);
      }
      i32 pick = -1;
      double best = -1;
      for (const Edge& e : es)
        if (placed[e.from] && !placed[e.to] && head[e.to] == (i32)e.to && e.w > best) {
          best = e.w;
          pick = (i32)e.to;
        }
      if (pick < 0)
        for (u32 k = 0; k < nb && pick < 0; k++)
          if (!placed[k] && head[k] == (i32)k)
            pick = (i32)k;
      if (pick < 0)
        break;
      c = (u32)pick;
    }
    if (out.n != nb)
      return;
    bool same = true;
    for (u32 k = 0; k < nb; k++)
      same &= out[k] == f->blocks[k];
    if (same)
      return;
    for (u32 k = 0; k < nb; k++) {
      f->blocks[k] = out[k];
      out[k]->id = k;
    }
  }

  // --- address induction variables: strength reduction (Allen, Cocke and
  // Kennedy, "Reduction of Operator Strength", 1981) by the target's
  // address modes and costs (LLVM's LoopStrengthReduce, its formulae
  // reduced to the choices below), linear function test replacement and
  // the placement of the steps ---
  Inst* make(Op op, Inst* a, Inst* b, Block* bb, Loc loc) {
    Inst* x = M.A.make<Inst>();
    x->op = op;
    x->ty = IT_W;
    x->id = f->nextId++;
    x->bb = bb;
    x->loc = loc;
    if (a)
      addArg(x, a);
    if (b)
      addArg(x, b);
    return x;
  }
  static void insertAt(Block* b, u32 j, Inst* x) { b->insts.insert(j, x); }
  static u32 indexOf(Block* b, Inst* x) {
    for (u32 j = 0; j < b->insts.n; j++)
      if (b->insts[j] == x)
        return j;
    return b->insts.n;
  }
  // only addresses of accesses (fp: of floats) and prefetches, or of
  // constant offsets from it
  static bool addressOnly(Inst* a, bool fp = false) {
    for (Inst* u : a->users) {
      if (u->op == Op::DbgValue || u->op == Op::Prefetch)
        continue;
      bool fl = isFloatTy((u->op == Op::Store ? u->args[1] : u)->ty);
      if ((u->op == Op::Load || u->op == Op::Store) && u->args[0] == a && !(u->args.n > 1 && u->args[1] == a) && (fl || !fp))
        continue;
      if (u->op == Op::Add && isC(u->args[1]) && addressOnly(u, fp))
        continue;
      return false;
    }
    return true;
  }
  // x + k (canonical constant) before instruction j of b
  Inst* addK(Inst* x, i64 k, Block* b, u32& j, Loc loc) {
    k = canonW(k, M.wordBits);
    if (!k)
      return x;
    Inst* c = make(Op::Const, nullptr, nullptr, b, loc);
    c->imm = k;
    Inst* a = make(Op::Add, x, c, b, loc);
    insertAt(b, j++, c);
    insertAt(b, j++, a);
    return a;
  }
  Inst* op2(Op op, Inst* x, Inst* y, Block* b, u32& j, Loc loc) {
    Inst* a = make(op, x, y, b, loc);
    insertAt(b, j++, a);
    return a;
  }
  static u32 realUsers(Inst* x) {
    u32 n = 0;
    for (Inst* u : x->users)
      n += !u->dead && u->op != Op::DbgValue;
    return n;
  }
  // the leaves of the word sum at x: its operands that are no sums of one user in its block
  void sumLeaves(Inst* x, Vec<Inst*>& out, u32& depth, u32 d = 1) {
    depth = d > depth ? d : depth;
    for (Inst* a : x->args)
      if (a->op == Op::Add && a->ty == IT_W && a->bb == x->bb && realUsers(a) == 1)
        sumLeaves(a, out, depth, d + 1);
      else
        out.push(a);
  }
  // sums as balanced trees for wide in-order issue (tree-height reduction,
  // Baer and Bovet, "Compilation of arithmetic expressions for parallel
  // computations", IFIP 1968), level by level a shift that fuses (shAdd) with another term
  bool balanceSums() {
    bool any = false;
    Vec<Inst*> items, next, fuse, rest;
    for (Block* b : f->blocks)
      for (u32 k = 0; k < b->insts.n; k++) {
        Inst* r = b->insts[k];
        if (r->dead || r->op != Op::Add || r->ty != IT_W)
          continue;
        bool inner = realUsers(r) == 1;
        for (Inst* u : r->users)
          inner &= u->op == Op::DbgValue || u->dead || (u->op == Op::Add && u->ty == IT_W && u->bb == b);
        u32 depth = 0, levels = 0;
        items.clear();
        if (!inner)
          sumLeaves(r, items, depth);
        while ((1u << levels) < items.n)
          levels++;
        if (inner || items.n < 4 || depth <= levels)
          continue;
        u32 j = k;
        while (items.n > 1) {
          fuse.clear();
          rest.clear();
          for (Inst* x : items) {
            bool sh = x->op == Op::Shl && isC(x->args[1]) && (u64)x->args[1]->imm < 64 && (M.shAdd >> x->args[1]->imm & 1) && realUsers(x) == 1;
            (sh ? fuse : rest).push(x);
          }
          // constants last, where the sum adds them
          msort(rest, [](Inst* x, Inst* y) { return !isC(x) && isC(y); });
          next.clear();
          u32 p = 0, q = 0;
          for (; p < rest.n && !isC(rest[p]) && q < fuse.n; p++, q++)
            next.push(op2(Op::Add, rest[p], fuse[q], b, j, r->loc));
          for (; q + 1 < fuse.n; q += 2)
            next.push(op2(Op::Add, fuse[q], fuse[q + 1], b, j, r->loc));
          for (; p + 1 < rest.n; p += 2)
            next.push(op2(Op::Add, rest[p], rest[p + 1], b, j, r->loc));
          if (!next.n)
            next.push(op2(Op::Add, rest[p++], fuse[q++], b, j, r->loc));
          if (p < rest.n)
            next.push(rest[p]);
          if (q < fuse.n)
            next.push(fuse[q]);
          std::swap(items, next);
        }
        replace(r, items[0]);
        k = j;
        any = true;
      }
    return any;
  }
  // x * m: a shift for a power of two
  Inst* scaleK(Inst* x, i64 m, Block* b, u32& j, Loc loc) {
    if (m == 1)
      return x;
    u32 s = log2of(m);
    // a shift of a shift by constants: one shift
    if (s < 64 && x->op == Op::Shl && x->ty == IT_W && !x->imm && isC(x->args[1]) && (u64)x->args[1]->imm + s < M.wordBits) {
      s += (u32)x->args[1]->imm;
      x = x->args[0];
    }
    Inst* c = make(Op::Const, nullptr, nullptr, b, loc);
    c->imm = s < 64 ? (i64)s : m;
    insertAt(b, j++, c);
    return op2(s < 64 ? Op::Shl : Op::Mul, x, c, b, j, loc);
  }
  // log2 of a power of two m > 0, else 64
  static u32 log2of(i64 m) {
    if (m <= 0 || (m & (m - 1)))
      return 64;
    u32 s = 0;
    while ((1ll << s) < m)
      s++;
    return s;
  }

  // a loop: header H, preheader P (H's one predecessor from outside, pk
  // its index), latches and blocks
  struct Loop {
    Block *H = nullptr, *P = nullptr;
    u32 pk = 0;
    Vec<Block*> latches;
    Vec<u8> in;
  };
  bool loopAt(Block* H, Loop& L) {
    L.H = H;
    L.P = nullptr;
    L.latches.clear();
    for (u32 k = 0; k < H->preds.n; k++) {
      Block* p = H->preds[k];
      if (order[p->id] >= 0 && dominates(H, p)) {
        L.latches.push(p);
      } else {
        if (L.P)
          return false;
        L.P = p;
        L.pk = k;
      }
    }
    if (!L.P || !L.latches.n)
      return false;
    L.in.resize(f->blocks.n);
    L.in.fill(0);
    L.in[H->id] = 1;
    Vec<Block*> work;
    for (Block* l : L.latches)
      if (!L.in[l->id]) {
        L.in[l->id] = 1;
        work.push(l);
      }
    while (work.n) {
      Block* b = work.back();
      work.pop();
      for (Block* p : b->preds)
        if (!L.in[p->id]) {
          L.in[p->id] = 1;
          work.push(p);
        }
    }
    return true;
  }
  // --- loop-invariant code motion ---

  // A pure operation of a loop whose operands are defined outside it (or
  // by operations moved before) runs once at the end of its preheader
  // (Aho, Lam, Sethi and Ullman, 2006, 9.5.2), inner loops first, so
  // outer loops take it further, with its constants (selection places
  // those at their uses). Not divisions (they may trap), vectors, or
  // compares that only tests use (they fold into them). No pressure limit:
  // a spilled invariant costs a reload, less than recomputing it.
  bool invariantOp(const Loop& L, Inst* x) {
    Op o = x->op;
    if (!numberable(x) || !x->args.n || isVecTy(x->ty) || (o >= Op::DivS && o <= Op::RemU))
      return false;
    for (Inst* a : x->args)
      if (L.in[a->bb->id] && !isC(a))
        return false;
    // a displacement of its accesses costs nothing (of a register, not of
    // an address constant that selection builds with it)
    if (o == Op::Add && x->args[0]->op != Op::Global && isC(x->args[1]) && M.addr.dispFits(x->args[1]->imm) &&
        addressOnly(x))
      return false;
    if (isCmp(o) || isFCmp(o)) {
      bool tests = true;
      for (Inst* u : x->users)
        tests &= u->op == Op::CondBr || u->op == Op::Select || u->op == Op::DbgValue;
      return !tests;
    }
    return true;
  }
  // x (and its constants in L) to the end of P, or the equal value there: which
  Inst* moveToEnd(const Loop& L, Inst* x, Block* P) {
    for (Inst* a : x->args)
      if (L.in[a->bb->id])
        moveToEnd(L, a, P);
    Block* b = x->bb;
    for (u32 j = 0; j < b->insts.n; j++)
      if (b->insts[j] == x) {
        b->insts.erase(j);
        break;
      }
    P->insts.insert(P->insts.n - 1, x);
    x->bb = P;
    changed = true;
    for (Inst* y : P->insts)
      if (y != x && !y->dead && numberable(y) && valueEqual(x, y)) {
        replace(x, y);
        return y;
      }
    return x;
  }
  // x computed in L only from invariants and constants (moveToEnd lifts it)
  bool liftable(const Loop& L, Inst* x, u32 depth = 0) {
    Op o = x->op;
    if (!L.in[x->bb->id] || isC(x))
      return true;
    if (depth > 4 || !numberable(x) || !x->args.n || isVecTy(x->ty) || (o >= Op::DivS && o <= Op::RemU))
      return false;
    for (Inst* a : x->args)
      if (!liftable(L, a, depth + 1))
        return false;
    return true;
  }
  bool hoistInvariants() {
    dominators();
    bool any = false;
    Loop L;
    Vec<Inst*> xs;
    for (u32 r = rpo.n; r-- > 0;) {
      if (!loopAt(rpo[r], L) || L.P->succs.n != 1)
        continue;
      for (Block* b : rpo) {
        if (!L.in[b->id])
          continue;
        xs.clear();
        for (Inst* x : b->insts)
          xs.push(x);
        for (Inst* x : xs)
          if (!x->dead && invariantOp(L, x)) {
            moveToEnd(L, x, L.P);
            any = true;
          }
      }
    }
    return any;
  }

  // a loop the count register may count (FT_CLOOP): innermost (no other
  // block of it heads a loop), one latch, no calls or jumps through tables
  // where the register does not survive them
  bool countable(const Loop& L) {
    if (!(M.features & FT_CLOOP) || L.latches.n != 1)
      return false;
    for (Block* b : f->blocks) {
      if (!L.in[b->id])
        continue;
      for (Block* p : b->preds)
        if (b != L.H && L.in[p->id] && order[p->id] >= 0 && dominates(b, p))
          return false;
      for (Inst* i : b->insts) {
        if (i->dead)
          continue;
        if ((M.cloop & CL_NOCALL) && (isCall(i->op) || i->op == Op::Syscall || expandCalls(M, i)))
          return false;
        if ((M.cloop & CL_NOJUMP) && (i->op == Op::Switch || i->op == Op::JumpTable))
          return false;
      }
    }
    return true;
  }
  // the step of a basic induction variable: a word phi of H that every
  // latch edge steps by the same addition of a constant
  static Inst* ivStep(const Loop& L, Inst* iv) {
    if (iv->dead || iv->op != Op::Phi || iv->ty != IT_W)
      return nullptr;
    Inst* x = nullptr;
    for (u32 k = 0; k < L.H->preds.n; k++) {
      if (k == L.pk)
        continue;
      Inst* a = iv->args[k];
      if (a->op != Op::Add || a->args[0] != iv || !isC(a->args[1]) || (x && a != x))
        return nullptr;
      x = a;
    }
    return x;
  }
  // or, with reg, by a loop invariant register: an induction variable for
  // the address induction variables only
  static Inst* ivStepReg(const Loop& L, Inst* iv) {
    if (iv->dead || iv->op != Op::Phi || iv->ty != IT_W)
      return nullptr;
    Inst* x = nullptr;
    for (u32 k = 0; k < L.H->preds.n; k++) {
      Inst* a = iv->args[k];
      if (k != L.pk && (a->op != Op::Add || a->args[0] != iv || (x && a != x)))
        return nullptr;
      x = k != L.pk ? a : x;
    }
    Inst* s = x ? x->args[1] : nullptr;
    return s && !isC(s) && s->ty == IT_W && (!L.in[s->bb->id] || invOp(L, s)) ? x : ivStep(L, iv);
  }
  // an operation of the loop on invariants or constants only (an invariant
  // step the loop computes), copied before instruction j of P by invCopy
  static bool invOp(const Loop& L, Inst* s) {
    bool arith = s->op == Op::Add || s->op == Op::Sub || s->op == Op::Shl || s->op == Op::Mul;
    if (!arith || s->args.n != 2)
      return false;
    for (Inst* a : s->args)
      if (!isC(a) && L.in[a->bb->id])
        return false;
    return true;
  }
  Inst* invCopy(const Loop& L, Inst* s, Block* P, u32& j) {
    if (!L.in[s->bb->id])
      return s;
    Inst* c = clone(s, P);
    P->insts.pop();
    for (u32 k = 0; k < s->args.n; k++)
      addArg(c, invCopy(L, s->args[k], P, j));
    insertAt(P, j++, c);
    return c;
  }
  // e as m * iv + k + the invariant terms sym (f * v; with L), linear
  // through additions, subtractions, shifts and products by constants (the
  // step x is iv plus its constant or invariant); extra: a term other than x's
  struct Sym {
    Inst* v;
    i64 f;
  };
  static bool linear(Inst* e, Inst* iv, Inst* x, i64& m, i64& k, bool& extra, const Loop* L = nullptr, Vec<Sym>* sym = nullptr,
                     u32 depth = 0) {
    if (e == iv || e == x) {
      m = 1;
      k = e == x && isC(x->args[1]) ? x->args[1]->imm : 0;
      if (e == x && !isC(x->args[1])) {
        if (!sym)
          return false;
        sym->push(Sym{x->args[1], 1});
      }
      return true;
    }
    if (isC(e) && !isFloatTy(e->ty)) {
      m = 0;
      k = e->imm;
      extra = true;
      return true;
    }
    if (sym && e->ty == IT_W && !L->in[e->bb->id]) {
      m = k = 0;
      sym->push(Sym{e, 1});
      extra = true;
      return true;
    }
    i64 m1, k1, m2, k2;
    u32 n0 = sym ? sym->n : 0;
    if (depth > 6 || e->ty != IT_W || e->args.n != 2 || !linear(e->args[0], iv, x, m1, k1, extra, L, sym, depth + 1))
      return false;
    Inst* b = e->args[1];
    u32 n1 = sym ? sym->n : 0;
    switch (e->op) {
    case Op::Add:
    case Op::Sub:
      if (!linear(b, iv, x, m2, k2, extra, L, sym, depth + 1))
        return false;
      if (e->op == Op::Sub) {
        m2 = (i64)(0 - (u64)m2);
        k2 = (i64)(0 - (u64)k2);
        for (u32 j = n1; j < (sym ? sym->n : 0); j++)
          (*sym)[j].f = (i64)(0 - (u64)(*sym)[j].f);
      }
      m = (i64)((u64)m1 + (u64)m2);
      k = (i64)((u64)k1 + (u64)k2);
      return true;
    case Op::Shl:
    case Op::Mul:
      if (!isC(b) || (e->op == Op::Shl && (u64)b->imm >= 32))
        return false;
      m2 = e->op == Op::Shl ? 1ll << b->imm : b->imm;
      m = (i64)((u64)m1 * (u64)m2);
      k = (i64)((u64)k1 * (u64)m2);
      for (u32 j = n0; j < (sym ? sym->n : 0); j++)
        (*sym)[j].f = (i64)((u64)(*sym)[j].f * (u64)m2);
      return true;
    default: return false;
    }
  }
  // an index term of iv: m * iv + k + sym with m > 0, sym sorted by value
  // with the factors of equal ones summed; plain: iv or x scaled, no
  // displacement of its own
  static bool ivTerm(Inst* e, Inst* iv, Inst* x, i64& m, i64& k, bool& plain, const Loop& L, Vec<Sym>& sym) {
    bool extra = false;
    sym.clear();
    if (!linear(e, iv, x, m, k, extra, &L, &sym) || m <= 0)
      return false;
    plain = !extra;
    msort(sym, [](const Sym& a, const Sym& b) { return a.v->id < b.v->id; });
    u32 n = 0;
    for (u32 j = 0; j < sym.n; j++)
      if (n && sym[n - 1].v == sym[j].v)
        sym[n - 1].f = (i64)((u64)sym[n - 1].f + (u64)sym[j].f);
      else
        sym[n++] = sym[j];
    u32 z = 0;
    for (u32 j = 0; j < n; j++)
      if (sym[j].f)
        sym[z++] = sym[j];
    sym.n = z;
    return true;
  }

  // the exit test of a loop with one latch: the latch's branch, or that of
  // its only predecessor before a latch of only a jump (T), continuing
  // into the loop on a compare of the step x with an invariant n: x < n
  // for a step of +1, n < x for -1 (down); its compare, nullptr if none
  Inst* exitTest(const Loop& L, Inst* x, Inst*& n, bool& down, Block*& T) {
    for (Block* b : f->blocks) {
      Inst* c = loopTest(L, b);
      if (!c || c->users.n != 1)
        continue;
      i64 step = x->args[1]->imm;
      down = c->args[1] == x;
      n = c->args[!down];
      if (c->args[down] == x && !L.in[n->bb->id] && step == (down ? -1 : 1)) {
        T = b;
        return c;
      }
    }
    return nullptr;
  }
  // the compare of b's branch on each iteration's path (b dominates the
  // only latch) that stays in the loop on a < b and leaves it otherwise
  Inst* loopTest(const Loop& L, Block* b) {
    Inst* t = L.in[b->id] && L.latches.n == 1 && dominates(b, L.latches[0]) ? b->term() : nullptr;
    if (!t || t->op != Op::CondBr || !L.in[t->tgt[0]->id] || L.in[t->tgt[1]->id])
      return nullptr;
    Inst* c = t->args[0];
    return c->op == Op::LtS || c->op == Op::LtU ? c : nullptr;
  }
  // the exit test compares words: a 32-bit compare of i0 and n extended
  // from 32 bits as it compares (the counter runs between them)
  bool wordTest(Inst* c, Inst* i0, Inst* n) {
    bool sign = c->op == Op::LtS;
    return !c->imm || (c->imm == 32 && extendedFrom(i0, 32, sign) && extendedFrom(n, 32, sign));
  }
  // P is entered only where a < b holds (compare c's kind): the branch of
  // its only predecessor on a < b, or the other way on b <= a (with to: P's
  // own branch into to); with ranges (current dominators) also the facts at
  // P's entry (factsAt) that hold either or decide it (unsigned 0 < b: b != 0)
  bool guarded(Block* P, Inst* c, Inst* a, Inst* b, Block* to = nullptr, bool ranges = false) {
    // or constants that hold it
    if (isC(a) && isC(b) && !c->imm) {
      u32 sh = 64 - M.wordBits;
      return c->op == Op::LtS ? a->imm < b->imm : (u64)a->imm << sh < (u64)b->imm << sh;
    }
    Inst* gt = to ? P->term() : P->preds.n == 1 ? P->preds[0]->term()
                                                : nullptr;
    to = to ? to : P;
    Inst* g = gt && gt->op == Op::CondBr && gt->tgt[0] != gt->tgt[1] ? gt->args[0] : nullptr;
    Op le = c->op == Op::LtS ? Op::LeS : Op::LeU;
    if (g && g->imm == c->imm &&
        ((g->op == c->op && g->args[0] == a && g->args[1] == b && gt->tgt[0] == to) ||
         (g->op == le && g->args[0] == b && g->args[1] == a && gt->tgt[1] == to)))
      return true;
    Vec<Fact> fs;
    i64 v;
    if (!ranges || to != P)
      return false;
    factsAt(P, fs);
    for (const Fact& F : fs)
      if (F.c->op == le && !F.v && F.c->imm == c->imm && F.c->args.n == 2 && F.c->args[0] == b && F.c->args[1] == a)
        return true;
    return decides(fs, c->op, a, b, (u32)c->imm, v) && v;
  }
  // a memory access at p (plus constants or an invariant) in a block that
  // runs on every iteration (dominating the latches): p stays in one object
  bool everyIteration(const Loop& L, Inst* p) {
    for (Inst* u : p->users) {
      bool mem = (u->op == Op::Load || u->op == Op::Store) && u->args[0] == p;
      if (mem) {
        bool all = true;
        for (Block* l : L.latches)
          all &= dominates(u->bb, l);
        if (all)
          return true;
      } else if (u->op == Op::Add && L.in[u->bb->id] && (isC(u->args[1]) || !L.in[u->args[u->args[0] == p]->bb->id]) &&
                 everyIteration(L, u)) {
        return true;
      }
    }
    return false;
  }

  // the addresses b + term of iv in a loop, by base and shift: their
  // accesses, the offsets, the costs per iteration in the index form
  // (idx: the sum b + index or a displacement apart; shift: a shift
  // instruction) and as a pointer (ptr: its step, unless an update form
  // takes it, and displacements that do not fit), reg: a pointer would
  // add a live register (the base stays live in the loop, or is none)
  struct Acc {
    Inst* m;
    i64 d;
    bool plain;  // at the register iv or x (shifted): no displacement
  };
  struct Group {
    Inst* b;
    i64 m;
    u32 s;  // log2 of m, 64 if no power of two
    Vec<Sym> sym;
    Vec<Inst*> uses;
    Vec<i64> ks;
    Vec<Acc> acc;
    i64 d0 = 0;
    u8 idx = 0, ptr = 0, reg = 0;
    bool shift = false;
    bool back = false;  // a pre form of a register step: the pointer starts a step before d0
    Block* at;          // the block of a pointer's step
  };
  static bool sameSym(const Vec<Sym>& a, const Vec<Sym>& b) {
    if (a.n != b.n)
      return false;
    for (u32 j = 0; j < a.n; j++)
      if (a[j].v != b[j].v || a[j].f != b[j].f)
        return false;
    return true;
  }
  void accessesAt(Inst* a, i64 d, bool plain, Vec<Acc>& out) {
    for (Inst* u : a->users)
      if (u->op == Op::Load || u->op == Op::Store || u->op == Op::Prefetch)
        out.push(Acc{u, d, plain});
      else if (u->op == Op::Add)
        accessesAt(u, d + u->args[1]->imm, false, out);
  }
  // the cost model of one group, for iv stepped by c (or by a register:
  // reg) in block X, the exit test in T (null: none)
  void costs(Group& g, const Loop& L, i64 c, bool reg, Block* X, const Vec<Group>& gs, Block* T) {
    const AddrModes& am = M.addr;
    bool indexed = M.features & FT_INDEXED, none = false, shift = false, disp = false;
    for (Acc& a : g.acc) {
      // prefetches without an index form
      u32 sh = indexed && a.m->op != Op::Prefetch ? am.shiftsOf(a.m->size, (a.m->op == Op::Store ? a.m->args[1] : a.m)->ty) : 0;
      if (!(sh & 1))
        none = true;
      else if (g.s >= 8 || !(sh >> g.s & 1))
        shift = true;
      disp |= a.d && !a.plain && !am.indexDisp;
    }
    // the invariant terms: one more sum
    g.idx = (none || disp) + (g.sym.n > 0);
    // b + (i << s) in one instruction (shAdd) where the sum is needed; a
    // factor of no power of two is a multiplication
    g.shift = g.m != 1 && (none || shift) && !(g.idx && g.s < 64 && (M.shAdd >> g.s & 1));
    // the pointer: an update form at the last access of X (post) or the
    // first (pre) takes the step; else the offset all displacements fit.
    // X: the step's block, or the one block of all accesses on every iteration
    g.at = g.acc[0].m->bb;
    for (Acc& a : g.acc)
      if (a.m->bb != g.at || L.latches.n != 1 || !dominates(g.at, L.latches[0]))
        g.at = X;
    Block* X0 = X;
    X = g.at;
    i64 cs = (i64)((u64)c * (u64)g.m);
    i32 post = -1, pre = -1;
    u32 at = 0, best = ~0u;
    // a register step's pre form steps before the group's first address
    bool inX = true;
    for (Inst* a : g.uses)
      inX &= a->bb == X;
    for (u32 k = 0; k < g.acc.n; k++) {
      Inst* m = g.acc[k].m;
      inX &= m->bb == X;
      if (m->bb != X || m->op == Op::Prefetch)
        continue;
      u32 j = indexOf(X, m);
      bool st = m->op == Op::Store, fp = isFloatTy((st ? m->args[1] : m)->ty);
      if ((reg ? am.updateReg(m->size, st, false, fp) : am.update(m->size, st, cs, false, fp)) && (post < 0 || j > at))
        post = (i32)k, at = j;
      if ((reg ? am.updateReg(m->size, st, true, fp) : am.update(m->size, st, cs, true, fp)) && (pre < 0 || j < best))
        pre = (i32)k, best = j;
    }
    if (reg && !inX)
      pre = -1;
    g.ptr = 1;
    g.back = false;
    if (post >= 0 || pre >= 0) {
      g.ptr = 0;
      g.back = reg && post < 0;
      g.d0 = post >= 0 ? g.acc[(u32)post].d : g.acc[(u32)pre].d - (reg ? 0 : cs);
    } else {
      // without update forms stepped after the step of iv where only that
      // reaches the exit test, which can then move to the pointer
      if (T && !dominates(g.at, T) && dominates(X0, T))
        g.at = X0;
      best = ~0u;
      auto accFp = [](const Acc& a) { return isFloatTy((a.m->op == Op::Store ? a.m->args[1] : a.m)->ty); };
      auto tryBase = [&](i64 d0) {
        u32 miss = 0;
        for (Acc& a : g.acc)
          miss += !am.dispFits(a.d - d0, accFp(a));
        if (miss < best) {
          best = miss;
          g.d0 = d0;
        }
      };
      tryBase(0);
      for (Acc& a : g.acc)
        tryBase(a.d);
      if (best > 0 && g.acc.n) {
        i64 minD = g.acc[0].d;
        bool anyFp = false;
        for (Acc& a : g.acc) {
          if (a.d < minD)
            minD = a.d;
          anyFp |= accFp(a);
        }
        i32 lo = anyFp && (am.fpDispLo || am.fpDispHi) ? am.fpDispLo : am.dispLo;
        if (lo < 0)
          tryBase(minD - lo);
      }
    }
    for (Acc& a : g.acc)
      g.ptr += !am.dispFits(a.d - g.d0, isFloatTy((a.m->op == Op::Store ? a.m->args[1] : a.m)->ty));
    // the base: a register only while it has users in the loop besides
    // the groups at it
    Inst* b = g.b;
    g.reg = b->op == Op::Global || b->op == Op::Slot || b->op == Op::Func;
    for (Inst* u : b->users)
      if (!u->dead && L.in[u->bb->id] && u->op != Op::DbgValue) {
        bool own = false;
        for (const Group& e : gs)
          for (Inst* a : e.uses)
            own |= e.b == b && a == u;
        g.reg |= !own;
      }
  }
  // iv dies when the uses in `gone` (marked by id) leave: only its step,
  // the exit compare and those reach it (through the arithmetic of terms)
  // (with L: only its uses in L count; with X: the uses of iv and its step
  // xs outside X, whose exit values are rewritten)
  bool dies(Inst* v, Inst* iv, Inst* cmp, const Vec<u8>& gone, u32 depth = 0, const Loop* L = nullptr, const Loop* X = nullptr,
            Inst* xs = nullptr) {
    for (Inst* u : v->users) {
      if (u->dead || u->op == Op::DbgValue || u == iv || u == cmp || gone[u->id] || (L && !L->in[u->bb->id]))
        continue;
      if (X && (v == iv || v == xs) && !X->in[u->bb->id])
        continue;
      bool lin = u->op == Op::Add || u->op == Op::Sub || u->op == Op::Shl || u->op == Op::Mul;
      if (lin && depth < 8 && dies(u, iv, cmp, gone, depth + 1, L, X, xs))
        continue;
      return false;
    }
    return true;
  }

  // lftr() can move the exit test in T to a new pointer (groups in mask) or
  // scaled induction variable: stepped by a power of two in a block
  // dominating T, beyond byte steps with an access on every iteration
  bool testMoves(const Loop& L, Block* T, Inst* x, i64 c, u32 mask, bool sc, const Vec<Group>& gs) {
    for (u32 k = 0; k < gs.n; k++) {
      const Group& g = gs[k];
      bool p = mask >> k & 1;
      if (!p && !(sc && g.shift && !g.sym.n))
        continue;
      u64 a = (u64)(c < 0 ? -c : c) * (u64)(g.m < 0 ? -g.m : g.m);
      if (!a || (a & (a - 1)) || !dominates(p ? g.at : x->bb, T))
        continue;
      if (a == 1)
        return true;
      for (Inst* u : g.uses) {
        bool all = true;
        for (Block* l : L.latches)
          all &= dominates(u->bb, l);
        if (all)
          return true;
      }
    }
    return false;
  }

  // an address constant, materialized anywhere
  static bool symbolic(Inst* x) { return x->op == Op::Global || x->op == Op::Func; }
  bool reduceIVs() {
    dominators();
    bool any = false;
    Vec<Block*> heads;
    for (Block* b : f->blocks)
      heads.push(b);
    Loop L;
    Vec<Inst*> phis;
    Vec<Group> gs;
    Vec<u8> gone;
    Vec<i64> ms;
    Vec<Inst*> scaled, syms;
    Vec<Sym> sym;
    for (Block* H : heads) {
      if (!loopAt(H, L))
        continue;
      phis.clear();
      for (Inst* x : H->insts) {
        if (x->op != Op::Phi)
          break;
        phis.push(x);
      }
      for (Inst* iv : phis) {
        Inst* x = ivStepReg(L, iv);
        if (!x)
          continue;
        // a register step: pointers stepped by its multiples
        Inst* sr = isC(x->args[1]) ? nullptr : x->args[1];
        i64 c = sr ? 0 : x->args[1]->imm;
        // the address groups
        gs.clear();
        for (Block* b : f->blocks) {
          if (!L.in[b->id])
            continue;
          for (Inst* a : b->insts) {
            if (a->dead || a->op != Op::Add || a->ty != IT_W || !addressOnly(a))
              continue;
            for (u32 k = 0; k < 2; k++) {
              Inst* base = a->args[1 - k];
              i64 m, d;
              bool plain;
              if (isC(base) || (L.in[base->bb->id] && !symbolic(base)) || !ivTerm(a->args[k], iv, x, m, d, plain, L, sym))
                continue;
              Group* g = nullptr;
              for (Group& e : gs)
                if (e.b == base && e.m == m && M.addr.dispFits(d - e.ks[0]) && sameSym(e.sym, sym))
                  g = &e;
              if (!g) {
                g = &gs.add();
                g->b = base;
                g->m = m;
                g->s = log2of(m);
                g->sym.clear();
                for (Sym& t : sym)
                  g->sym.push(t);
              }
              g->uses.push(a);
              g->ks.push(d);
              accessesAt(a, d, plain, g->acc);
              break;
            }
          }
        }
        if (!gs.n || gs.n > 12)
          continue;
        // the exit: a counted loop's register (FT_CLOOP), or a test of
        // another induction variable (linear function test replacement)
        Inst* n = nullptr;
        bool down = false;
        Block* T = nullptr;
        Inst* cmp = sr ? nullptr : exitTest(L, x, n, down, T);
        for (Group& g : gs)
          costs(g, L, c, sr, x->bb, gs, T);
        // exit values (LLVM IndVarSimplify's rewriteLoopExitValues): the
        // uses of iv and x after the loop, phis of exit edges leaving the
        // loop or others, become (q - b) >> s of a pointer q = b + iv << s
        // of the loop, so iv may die
        bool exitRw = !sr;
        for (u32 e = 0; e < 2 && exitRw; e++)
          for (Inst* u : (e ? x : iv)->users) {
            if (u->dead || L.in[u->bb->id])
              continue;
            if (u->op == Op::Phi)
              for (u32 k = 0; k < u->args.n; k++)
                exitRw &= u->args[k] != (e ? x : iv) || !L.in[u->bb->preds[k]->id];
          }
        bool counted = cmp && !down && countable(L);
        bool exitOk = cmp && (counted ||
                              (wordTest(cmp, iv->args[L.pk], n) && guarded(L.P, cmp, down ? n : iv->args[L.pk], down ? iv->args[L.pk] : n, nullptr, true)));
        gone.resize(f->nextId);
        // every choice: groups as pointers (mask), the scaled index of the
        // other ones as induction variables of their own (sc); per
        // iteration the instructions, and the registers beside the ones
        // they free (a margin of one where there are 24 or more)
        u32 bestMask = 0;
        bool bestScaled = false, bestRw = false;
        i64 bestCost = -1;
        // beyond the old margin what the loop's register pressure leaves
        i32 slack = M.addr.intRegs >= 24 ? 1 : 0, room = (i32)M.addr.intRegs - loopValues(f, L.in);
        slack = room > slack ? room : slack;
        for (u32 mask = 0; mask < 1u << gs.n; mask++)
          for (u32 sc = 0; sc < 2; sc++) {
            i64 cost = 0;
            i32 regs = 0;
            bool scaledOk = true;
            ms.clear();
            gone.fill(0);
            for (u32 k = 0; k < gs.n; k++) {
              Group& g = gs[k];
              bool p = mask >> k & 1;
              if (p) {
                cost += g.ptr;
                // and a scaled register step, one per factor
                bool seen = false;
                for (u32 e = 0; e < k; e++)
                  seen |= (mask >> e & 1) && gs[e].m == g.m;
                regs += 1 + (sr && g.m != 1 && !seen);
              } else {
                cost += g.idx;
                bool seen = false;
                for (i64 e : ms)
                  seen |= e == g.m;
                if (g.shift && !seen)
                  ms.push(g.m);
                scaledOk &= g.shift;
              }
              if (p || sc)
                for (Inst* a : g.uses)
                  gone[a->id] = 1;
            }
            // a base whose groups all become pointers dies: one takes its register
            for (u32 k = 0; k < gs.n; k++) {
              bool first = true, all = !gs[k].reg;
              for (u32 e = 0; e < gs.n; e++)
                if (gs[e].b == gs[k].b) {
                  first &= e >= k;
                  all &= mask >> e & 1;
                }
              regs -= first && all;
            }
            // an invariant term whose uses in the loop all leave frees its register
            syms.clear();
            for (u32 k = 0; k < gs.n; k++)
              if (mask >> k & 1)
                for (Sym& t : gs[k].sym) {
                  bool seen = false;
                  for (Inst* v : syms)
                    seen |= v == t.v;
                  if (!seen) {
                    syms.push(t.v);
                    regs -= !isC(t.v) && t.v != sr && dies(t.v, iv, nullptr, gone, 0, &L);
                  }
                }
            if (sc && (sr || !scaledOk || !ms.n))
              continue;
            cost += ms.n;
            regs += sc ? (i32)ms.n : 0;
            bool rwOk = false;
            for (u32 k = 0; k < gs.n; k++)
              rwOk |= exitRw && (mask >> k & 1) && gs[k].s < 64 && !gs[k].back;
            bool plain = dies(iv, iv, cmp, gone), rw = !plain && rwOk && dies(iv, iv, cmp, gone, 0, nullptr, &L, x);
            bool dead = (cmp ? exitOk : true) && (mask || sc) && (plain || rw) && (!cmp || counted || testMoves(L, T, x, c, mask, sc, gs));
            if (cmp && dead && !counted && !mask && !sc)
              dead = false;
            rw &= dead;
            // the rewritten exit values keep the pointer's base
            if (dead)
              regs -= !rw;
            else
              cost++;
            // then fewer multiplications in the loop (LLVM's NumIVMuls), where
            // a pointer is no spill candidate (more than 8 registers)
            u32 muls = 0;
            for (i64 e : ms)
              muls += !sc && log2of(e) == 64 && M.addr.intRegs > 8;
            cost = cost * 16 + muls;
            if (regs > slack || (bestCost >= 0 && cost >= bestCost))
              continue;
            bestCost = cost;
            bestMask = mask;
            bestScaled = sc;
            bestRw = rw;
          }
        if (bestCost < 0)
          continue;
        Loc loc = x->loc;
        Block* P = L.P;
        Inst* i0 = iv->args[L.pk];
        bool did = false;
        // pointers and scaled induction variables: i0 * m on entry, stepped
        // after x by c * m, or at the end of its accesses' block B
        // (a register step rs: at the end of B, or before at)
        auto newIV = [&](Inst* start, i64 step, Block* B, Inst* rs = nullptr, Inst* before = nullptr) {
          Inst* q = make(Op::Phi, nullptr, nullptr, H, loc);
          insertAt(H, 0, q);
          u32 at = before ? indexOf(B, before) : B == x->bb && !rs ? indexOf(B, x) + 1
                                                                   : B->insts.n - 1;
          Inst* next = rs ? op2(Op::Add, q, rs, B, at, loc) : addK(q, step, B, at, loc);
          for (u32 e = 0; e < H->preds.n; e++)
            addArg(q, e == L.pk ? start : next);
          return q;
        };
        ms.clear();
        scaled.clear();
        Inst *rwQ = nullptr, *rwBase = nullptr;
        u32 rwS = 0;
        if (sr) {
          u32 j = P->insts.n - 1;
          sr = invCopy(L, sr, P, j);
        }
        for (u32 k = 0; k < gs.n; k++) {
          Group& g = gs[k];
          i64 cm = (i64)((u64)c * (u64)g.m);
          if (bestMask >> k & 1) {
            u32 j = P->insts.n - 1;
            Inst* b = g.b;
            if (L.in[b->bb->id]) {
              b = clone(b, P);
              P->insts.pop();
              insertAt(P, j++, b);
            }
            Inst* st = b;
            for (Sym& t : g.sym)
              st = t.f < 0 ? op2(Op::Sub, st, scaleK(t.v, -t.f, P, j, loc), P, j, loc) : op2(Op::Add, st, scaleK(t.v, t.f, P, j, loc), P, j, loc);
            bool rwg = bestRw && !rwQ && g.s < 64 && !g.back;
            Inst* base = rwg ? addK(st, g.d0, P, j, loc) : nullptr;
            st = addK(op2(Op::Add, st, scaleK(i0, g.m, P, j, loc), P, j, loc), g.d0, P, j, loc);
            Inst* rs = sr ? scaleK(sr, g.m, P, j, loc) : nullptr;
            // a pre form of a register step: the step before the first address, which the addresses take
            Inst* first = nullptr;
            if (g.back) {
              st = op2(Op::Sub, st, rs, P, j, loc);
              for (Inst* a : g.uses)
                if (!first || indexOf(g.at, a) < indexOf(g.at, first))
                  first = a;
            }
            Inst* q = newIV(st, cm, g.at, rs, first);
            if (rwg) {
              rwQ = q;
              rwBase = base;
              rwS = g.s;
            }
            Inst* next = q->args[L.pk == 0 ? 1 : 0];
            // stepped after x: addresses after the step take it, q dies there
            bool after = !g.back && !rs && g.at == x->bb;
            for (Inst* a : g.uses)
              after &= a->bb == g.at ? indexOf(g.at, a) > indexOf(g.at, next) : dominates(g.at, a->bb);
            Inst* from = g.back || after ? next : q;
            for (u32 u = 0; u < g.uses.n; u++) {
              Inst* a = g.uses[u];
              u32 ja = indexOf(a->bb, a);
              replace(a, addK(from, g.ks[u] - g.d0 - (after ? cm : 0), a->bb, ja, a->loc));
            }
            did = true;
            continue;
          }
          if (g.sym.n)
            continue;
          bool sc = bestScaled && g.shift;
          // the index form: one sum b + index for several addresses, the
          // accesses at displacements
          if (!sc && (!g.idx || g.uses.n < 2))
            continue;
          Block* B = g.uses[0]->bb;
          bool one = true;
          for (Inst* a : g.uses)
            one &= a->bb == B;
          if (!sc && !one)
            continue;
          Inst* j0 = nullptr;
          for (u32 e = 0; e < ms.n; e++)
            if (ms[e] == g.m)
              j0 = scaled[e];
          if (sc && !j0) {
            u32 j = P->insts.n - 1;
            j0 = newIV(scaleK(i0, g.m, P, j, loc), cm, x->bb);
            ms.push(g.m);
            scaled.push(j0);
          }
          Inst* t = nullptr;
          if (one) {
            u32 j = indexOf(B, g.uses[0]);
            for (Inst* a : g.uses)
              if (indexOf(B, a) < j)
                j = indexOf(B, a);
            t = op2(Op::Add, g.b, sc ? j0 : scaleK(iv, g.m, B, j, loc), B, j, loc);
          }
          for (u32 u = 0; u < g.uses.n; u++) {
            Inst* a = g.uses[u];
            u32 ja = indexOf(a->bb, a);
            Inst* ta = t ? t : op2(Op::Add, g.b, j0, a->bb, ja, a->loc);
            replace(a, addK(ta, g.ks[u], a->bb, ja, a->loc));
          }
          did = true;
        }
        // the exit values from q, or from its step where that is defined
        if (rwQ) {
          Inst* qn = rwQ->args[L.pk == 0 ? 1 : 0];
          for (u32 e = 0; e < 2; e++) {
            Inst* v = e ? x : iv;
            Vec<Inst*> outs;
            for (Inst* u : v->users) {
              bool seen = false;
              for (Inst* o : outs)
                seen |= o == u;
              if (!u->dead && !L.in[u->bb->id] && !seen)
                outs.push(u);
            }
            for (Inst* u : outs)
              for (u32 k = 0; k < u->args.n; k++) {
                if (u->args[k] != v)
                  continue;
                Block* E = u->op == Op::Phi ? u->bb->preds[k] : u->bb;
                u32 j = u->op == Op::Phi ? E->insts.n - 1 : indexOf(E, u);
                bool nx = dominates(qn->bb, E);
                Inst* d = op2(Op::Sub, nx ? qn : rwQ, rwBase, E, j, loc);
                if (rwS) {
                  Inst* sh = make(Op::Const, nullptr, nullptr, E, loc);
                  sh->imm = rwS;
                  insertAt(E, j++, sh);
                  d = op2(Op::ShrA, d, sh, E, j, loc);
                }
                setArg(u, k, addK(d, (e ? c : 0) - (nx ? c : 0), E, j, loc));
              }
          }
        }
        if (!did)
          continue;
        any = true;
        irCleanup(f);
        dominators();
        if (!loopAt(H, L))
          break;
      }
    }
    return any;
  }

  // Linear function test replacement (Cocke and Kennedy, "An algorithm
  // for reduction of operator strength", CACM 1977; LLVM's IndVarSimplify
  // linearFunctionTestReplace): a counter i that is only stepped by +-1
  // and tested against an invariant n (x < n, or n < x down), entered only
  // where i0 < n (n < i0) holds, leaves at x == n; another induction
  // variable q stepped by +-2^k in a block before the test then leaves at
  // q0 +- ((n - i0) << k), and the test becomes y != that for q's step y.
  // Exact for k = 0; for k > 0 an access at q on every iteration keeps
  // its values in one object (fewer than 2^(w-k) steps; as LLVM's inbounds)
  bool lftr() {
    dominators();
    bool any = false;
    Vec<Block*> heads;
    for (Block* b : f->blocks)
      heads.push(b);
    Loop L;
    for (Block* H : heads) {
      if (!loopAt(H, L))
        continue;
      for (Inst* iv : H->insts) {
        if (iv->op != Op::Phi)
          break;
        Inst* x = ivStep(L, iv);
        Inst* n = nullptr;
        bool down = false;
        Block* T = nullptr;
        Inst* cmp = x ? exitTest(L, x, n, down, T) : nullptr;
        if (!cmp)
          continue;
        bool only = true;
        for (Inst* u : iv->users)
          only &= u == x || u->op == Op::DbgValue;
        for (Inst* u : x->users)
          only &= u == iv || u == cmp || u->op == Op::DbgValue;
        Inst* i0 = iv->args[L.pk];
        if (!only || !wordTest(cmp, i0, n) || !guarded(L.P, cmp, down ? n : i0, down ? i0 : n, nullptr, true))
          continue;
        Inst *q = nullptr, *y = nullptr;
        u32 k = 64;
        for (Inst* p : H->insts) {
          if (p->op != Op::Phi)
            break;
          Inst* s = p == iv ? nullptr : ivStep(L, p);
          if (!s || !dominates(s->bb, T))
            continue;
          u64 a = (u64)(s->args[1]->imm < 0 ? -s->args[1]->imm : s->args[1]->imm);
          u32 e = 0;
          while (e < 63 && (1ull << e) < a)
            e++;
          if (!a || (1ull << e) != a || e >= k || (e && !everyIteration(L, p) && !everyIteration(L, s)))
            continue;
          q = p;
          y = s;
          k = e;
        }
        if (!q)
          continue;
        Loc loc = cmp->loc;
        Block* P = L.P;
        u32 j = P->insts.n - 1;
        Inst* span = scaleK(op2(Op::Sub, n, i0, P, j, loc), 1ll << k, P, j, loc);
        bool up = (y->args[1]->imm > 0) == !down;
        Inst* end = op2(up ? Op::Add : Op::Sub, q->args[L.pk], span, P, j, loc);
        Inst* t = T->term();
        u32 jt = T->insts.n - 1;
        Inst* ne = op2(Op::Ne, y, end, T, jt, loc);
        setArg(t, 0, ne);
        any = true;
        break;
      }
    }
    return any;
  }

  // --- scalar promotion of memory in loops, with loop versioning ---

  // A location at an invariant address X that an innermost loop loads and
  // stores, only at X and in one size and kind of value, lives in a register
  // in the loop: loaded in the preheader, its loads the value reaching them,
  // stored on every exit edge (Lu and Cooper, "Register promotion in C
  // programs", PLDI 1997; LLVM LICM's promoteLoopAccessesToScalars). Sound
  // as a store of X runs before every exit (its block dominates the exiting
  // blocks; rotated loops run their header once entered): the loop wrote X
  // on every path, the preheader's load reads what that store could. No
  // calls, system calls, volatile or vector accesses in the loop.
  // Accesses that may alias X but are affine in the iteration t, a + t * s
  // with invariant a and s, in blocks of every iteration (so within one
  // object, without wrapping), in a loop left only by its counted exit test
  // (T iterations), get run-time checks that X's bytes do not overlap theirs
  // over the T iterations; the loop is copied, the copy promotes X when
  // none overlap, the original runs otherwise (LLVM's LoopVersioningLICM
  // with LoopAccessAnalysis's run-time checks).

  // v is the same in every iteration of L (constant addresses also in it)
  static bool fixedAddr(Inst* v) { return isC(v) || v->op == Op::Global || v->op == Op::Slot; }
  static bool invariant(const Loop& L, Inst* v) { return fixedAddr(v) || !L.in[v->bb->id]; }
  static bool sameAddr(Inst* a, Inst* b) {
    return a == b || (fixedAddr(a) && a->op == b->op && a->imm == b->imm && a->aux == b->aux && a->ty == b->ty);
  }
  // a copy of v (fixedAddr) before instruction j of b
  Inst* fixedCopy(Inst* v, Block* b, u32& j) {
    Inst* c = op2(v->op, nullptr, nullptr, b, j, v->loc);
    c->ty = v->ty;
    c->imm = v->imm;
    c->aux = v->aux;
    return c;
  }
  // x in iteration t of L as a + t * s, a and s invariant (s null: 0); with
  // emit computed before instruction j of G (constants of the loop copied)
  bool affine(const Loop& L, Inst* x, Inst*& a, Inst*& s, bool emit, Block* G, u32& j, u32 depth = 0) {
    auto op = [&](Op o, Inst* p, Inst* q) {
      if (!emit)
        return x;
      // constant strides fold, so their sign is known
      i64 r;
      bool k = p && isC(p) && (q ? isC(q) && foldBinary(o, IT_W, p->imm, q->imm, M.wordBits, r) : foldUnary(o, IT_W, IT_W, p->imm, 0, false, M.wordBits, r));
      Inst* y = op2(k ? Op::Const : o, k ? nullptr : p, k ? nullptr : q, G, j, x->loc);
      y->imm = k ? r : 0;
      return y;
    };
    auto inv = [&](Inst* v) { return !emit || !L.in[v->bb->id] ? v : fixedCopy(v, G, j); };
    if (x->ty != IT_W)
      return false;
    if (invariant(L, x)) {
      a = inv(x);
      s = nullptr;
      return true;
    }
    if (x->op == Op::Phi) {
      Inst* n = x->bb == L.H && L.H->preds.n == 2 ? x->args[!L.pk] : nullptr;
      if (!n || n->op != Op::Add || n->args[0] != x || !invariant(L, n->args[1]))
        return false;
      a = x->args[L.pk];
      s = inv(n->args[1]);
      return true;
    }
    if (depth > 8 || x->args.n != 2)
      return false;
    Inst *e = x->args[0], *b = x->args[1], *a2, *s2;
    if (x->op == Op::Mul && invariant(L, e)) {
      e = b;
      b = x->args[0];
    }
    if ((x->op == Op::Mul && !invariant(L, b)) || (x->op == Op::Shl && (!isC(b) || (u64)b->imm >= M.wordBits)) ||
        !affine(L, e, a, s, emit, G, j, depth + 1))
      return false;
    switch (x->op) {
    case Op::Add:
    case Op::Sub:
      if (!affine(L, b, a2, s2, emit, G, j, depth + 1))
        return false;
      a = op(x->op, a, a2);
      if (s2)
        s = s ? op(x->op, s, s2) : x->op == Op::Add ? s2
                                                    : op(Op::Neg, s2, nullptr);
      return true;
    case Op::Shl:
    case Op::Mul:
      b = inv(b);
      a = op(x->op, a, b);
      s = s ? op(x->op, s, b) : nullptr;
      return true;
    default: return false;
    }
  }

  // the loads of X in blocks bs become the value reaching them, its stores
  // define it: loaded at the end of pre, stored on every edge leaving bs
  void promoteIn(const Vec<Block*>& bs, Block* pre, Inst* X, u32 sz, u8 ty, u8 tc) {
    for (u32 k = 0; k < f->blocks.n; k++)
      f->blocks[k]->id = k;
    Vec<u8> in;
    in.resize(f->blocks.n);
    for (Block* b : bs)
      in[b->id] = 1;
    Vec<Block*> exits;
    for (Block* b : bs)
      for (u32 q = 0; q < b->succs.n; q++) {
        Block* s = b->succs[q];
        if (s->id < in.n && in[s->id])
          continue;
        u32 k = 0;
        while (s->preds[k] != b)
          k++;
        exits.push(splitEdge(s, k));
      }
    u32 j = pre->insts.n - 1;
    Inst* A = fixedAddr(X) ? fixedCopy(X, pre, j) : X;
    Inst* v0 = insertAt(pre, j, Op::Load, ty, pre->term()->loc);
    v0->size = (u8)sz;
    v0->tc = tc;
    addArg(v0, A);
    Repair r(*this, ty);
    r.define(pre, v0);
    auto at = [&](Inst* i) {
      return !i->dead && (i->op == Op::Load || i->op == Op::Store) && sameAddr(i->args[0], X);
    };
    for (Block* b : bs)
      for (Inst* i : b->insts)
        if (at(i) && i->op == Op::Store)
          r.define(b, i->args[1]);
    for (Block* E : exits) {
      Inst* st = insertAt(E, 0, Op::Store, IT_VOID, E->term()->loc);
      st->size = (u8)sz;
      st->tc = tc;
      addArg(st, A);
      addArg(st, r.atEnd(E));
    }
    for (Block* b : bs) {
      Inst* cur = nullptr;
      // a phi the repair inserts here shifts the instructions
      for (u32 k = 0; k < b->insts.n; k++) {
        Inst* i = b->insts[k];
        if (!at(i))
          continue;
        if (i->op == Op::Store) {
          cur = i->args[1];
          kill(i);
          continue;
        }
        Inst* v = cur ? cur : r.atEntry(b);
        if (i->size * 8u >= M.wordBits || isFloatTy(ty))
          replace(i, v);
        else
          toExt(i, v);
      }
    }
  }

  // a copy cb of the loop body (header H, entered from outside by its pk-th
  // predecessor) entered from P2; the loop's values used after it come from
  // either
  void cloneLoop(const Vec<Block*>& body, Block* H, u32 pk, Block* P2, Vec<Block*>& cb) {
    Block* after = body[body.n - 1];
    for (u32 q = 0; q < body.n; q++)
      cb.push(after = blockAfter(after));
    for (u32 k = 0; k < f->blocks.n; k++)
      f->blocks[k]->id = k;
    Vec<i32> idx;
    idx.resize(f->blocks.n);
    idx.fill(-1);
    for (u32 q = 0; q < body.n; q++)
      idx[body[q]->id] = (i32)q;
    auto copyOf = [&](Block* b) { return idx[b->id] >= 0 ? cb[idx[b->id]] : nullptr; };
    Vec<Inst*> map, out;
    for (u32 q = 0; q < body.n; q++)
      for (Inst* x : body[q]->insts)
        if (!x->dead) {
          Inst* y = clone(x, cb[q]);
          map.resize(f->nextId);
          map[x->id] = y;
          bool outside = false;
          for (Inst* u : x->users)
            outside |= idx[u->bb->id] < 0;
          if (outside)
            out.push(x);
        }
    auto mapped = [&](Inst* a) { return a->id < map.n && map[a->id] ? map[a->id] : a; };
    for (u32 q = 0; q < body.n; q++) {
      Block *b = body[q], *c = cb[q];
      for (Inst* x : b->insts)
        if (!x->dead) {
          Inst* y = map[x->id];
          for (Inst* a : x->args)
            addArg(y, mapped(a));
          for (u32 t = 0; t < countof(y->tgt); t++)
            if (y->tgt[t] && copyOf(y->tgt[t]))
              y->tgt[t] = copyOf(y->tgt[t]);
        }
      for (u32 k = 0; k < b->preds.n; k++)
        c->preds.push(b == H && k == pk ? P2 : copyOf(b->preds[k]));
      for (u32 e = 0; e < b->succs.n; e++) {
        Block* s = b->succs[e];
        c->succs.push(copyOf(s) ? copyOf(s) : s);
        bool seen = false;
        for (u32 d = 0; d < e; d++)
          seen |= b->succs[d] == s;
        if (copyOf(s) || seen)
          continue;
        // an exit: its phis take the copy's values on the copy's edges
        for (u32 k = 0, n = s->preds.n; k < n; k++) {
          if (s->preds[k] != b)
            continue;
          s->preds.push(c);
          for (Inst* x : s->insts)
            if (!x->dead && x->op == Op::Phi)
              addArg(x, mapped(x->args[k]));
        }
      }
    }
    P2->term()->tgt[0] = copyOf(H);
    P2->succs.push(copyOf(H));
    for (Inst* x : out) {
      Repair r(*this, x->ty);
      r.dead = x;
      r.define(x->bb, x);
      r.define(map[x->id]->bb, map[x->id]);
      Vec<u8> skip;
      skip.resize(f->blocks.n);
      for (u32 q = 0; q < body.n; q++)
        skip[body[q]->id] = skip[cb[q]->id] = 1;
      r.rewrite(x, &skip);
    }
  }

  // L's preheader (of one successor) branches on c to the loop (P1) or to
  // a copy cb of its body (P2)
  void versionLoop(const Loop& L, const Vec<Block*>& body, Inst* c, Block*& P1, Block*& P2, Vec<Block*>& cb) {
    Block* P = L.P;
    Inst* t = P->term();
    P1 = blockAfter(P);
    P2 = blockAfter(P1);
    for (Block* b : {P1, P2}) {
      clone(t, b);
      b->preds.push(P);
    }
    t->op = Op::CondBr;
    addArg(t, c);
    t->tgt[0] = P1;
    t->tgt[1] = P2;
    P->succs.clear();
    P->succs.push(P1);
    P->succs.push(P2);
    P1->succs.push(L.H);
    L.H->preds[L.pk] = P1;
    cloneLoop(body, L.H, L.pk, P2, cb);
  }

  // --- loop unswitching ---

  // A loop that branches on a condition invariant in it runs in two
  // copies, one per outcome, behind a test of it before the loop (Allen and
  // Cocke, "A catalogue of optimizing transformations", 1971; Muchnick
  // 1997, ch. 18): the outermost such loop of at most 64 operations (-O3
  // 128), the copies at most doubling the function (-O2).
  bool unswitchLoops() {
    i32 budget = 0;
    for (Block* b : f->blocks)
      for (Inst* i : b->insts)
        budget += !i->dead && i->op != Op::Phi && i->op != Op::DbgValue && !isC(i);
    u32 limit = M.level >= 3 ? 128 : 64;
    bool any = false;
    Loop L;
    for (bool again = true; again;) {
      again = false;
      dominators();
      for (Block* H : rpo) {
        if (!loopAt(H, L))
          continue;
        Vec<Block*> body;
        Inst* c = nullptr;
        i32 ops = 0;
        for (Block* b : f->blocks)
          if (L.in[b->id]) {
            body.push(b);
            for (Inst* i : b->insts) {
              if (i->dead || i->op == Op::Phi || i->op == Op::DbgValue || isC(i))
                continue;
              ops++;
              if (!c && i->op == Op::CondBr && i->tgt[0] != i->tgt[1] && !isC(i->args[0]) &&
                  liftable(L, i->args[0]))
                c = i->args[0];
            }
          }
        if (!c || ops > (i32)limit || ops > budget)
          continue;
        budget -= ops;
        if (L.P->succs.n != 1) {
          L.P = splitEdge(H, L.pk);
          L.in.resize(f->blocks.n + 1);
        }
        if (L.in[c->bb->id])
          c = moveToEnd(L, c, L.P);
        Block *P1, *P2;
        Vec<Block*> cb;
        versionLoop(L, body, c, P1, P2, cb);
        // the copies' tests of c decided
        for (u32 side = 0; side < 2; side++)
          for (Block* b : side ? cb : body)
            for (Inst* i : b->insts)
              if (!i->dead && i->op == Op::CondBr && i->args[0] == c)
                setArg(i, 0, constBefore(i, side ? 0 : 1, IT_W));
        any = again = changed = true;
        break;
      }
    }
    return any;
  }

  struct Promo {
    Inst* X;
    u32 sz;
    u8 ty;
    u32 c0, cn;  // chk[c0 ..] the cn accesses that may alias X
    u8 tc;       // the TypeClass of all accesses of X, else TC_ANY
  };
  // a loop's counted exit test as its only exit (see exitTest), entered
  // where i0 < n (n < i0 down): n - i0 iterations
  bool countedTest(const Loop& L, Inst*& i0, Inst*& n, bool& down) {
    u32 exits = 0;
    for (Block* b : f->blocks)
      if (L.in[b->id])
        for (Block* s : b->succs)
          exits += !L.in[s->id];
    Inst *iv = nullptr, *tst = nullptr;
    Block* T = nullptr;
    for (Inst* p : L.H->insts) {
      if (p->op != Op::Phi || tst)
        break;
      Inst* x = ivStep(L, p);
      tst = x ? exitTest(L, x, n, down, T) : nullptr;
      iv = p;
    }
    i0 = tst ? iv->args[L.pk] : nullptr;
    Block* to = L.P->succs.n > 1 ? L.H : nullptr;
    return tst && exits == 1 && wordTest(tst, i0, n) && guarded(L.P, tst, down ? n : i0, down ? i0 : n, to);
  }

  // The checks hold over the iterations of loops around L as well, by the
  // ranges of the whole nest (each access's lowest and highest address, as
  // Polly's run-time alias checks: Doerfert, Grosser and Hack, "Optimistic
  // loop optimization", CGO 2017): checked once before the outermost such
  // loop whose iterations each run L (counted loops, L entered on every
  // path or under a condition invariant in them), as LoopVersioningLICM's
  // one check: where it fails the original loop runs.
  struct Level {
    Loop L;
    Inst *i0, *n, *g;  // counted bounds; g: the condition entering the inner loop
    bool down;
  };
  void nest(Loop& L, Inst* i0, Inst* n, bool down, Vec<Level>& ls) {
    Level& z = ls.add();
    loopAt(L.H, z.L);
    z.i0 = i0;
    z.n = n;
    z.g = nullptr;
    z.down = down;
    for (i32 d = idom[L.H->id]; d >= 0; d = d && idom[d] != d ? idom[d] : -1) {
      Level& o = ls.add();
      Block* p = ls[ls.n - 2].L.P;
      if (!loopAt(f->blocks[(u32)d], o.L) || !o.L.in[L.H->id]) {
        ls.pop();
        continue;
      }
      Block* l = o.L.latches.n == 1 ? o.L.latches[0] : nullptr;
      Inst* t = p->preds.n == 1 ? p->preds[0]->term() : nullptr;
      bool each = l && dominates(p, l);
      o.g = l && !each && t && t->op == Op::CondBr && dominates(p->preds[0], l) ? t->args[0] : nullptr;
      o.down = false;
      if (!(each || o.g) || !countedTest(o.L, o.i0, o.n, o.down)) {
        ls.pop();
        return;
      }
    }
  }
  // x as a + the sum of s[l] times the iteration of ls[l] for l < m, a and
  // s[l] invariant in ls[m - 1]; with emit computed before instruction j of G
  bool nestAffine(const Vec<Level>& ls, u32 m, Inst* x, Inst*& a, Vec<Inst*>& s, bool emit, Block* G, u32& j, u32 depth = 0) {
    const Loop& top = ls[m - 1].L;
    auto op = [&](Op o, Inst* p, Inst* q) {
      if (!emit)
        return x;
      i64 r;
      bool k = p && isC(p) && (q ? isC(q) && foldBinary(o, IT_W, p->imm, q->imm, M.wordBits, r) : foldUnary(o, IT_W, IT_W, p->imm, 0, false, M.wordBits, r));
      Inst* y = op2(k ? Op::Const : o, k ? nullptr : p, k ? nullptr : q, G, j, x->loc);
      y->imm = k ? r : 0;
      return y;
    };
    auto inv = [&](Inst* v) { return emit && fixedAddr(v) ? fixedCopy(v, G, j) : v; };
    s.resize(m);
    s.fill(nullptr);
    if (x->ty != IT_W)
      return false;
    if (invariant(top, x)) {
      a = inv(x);
      return true;
    }
    if (depth > 8)
      return false;
    if (x->op == Op::Phi) {
      for (u32 l = 0; l < m; l++) {
        const Loop& L = ls[l].L;
        if (x->bb != L.H)
          continue;
        Inst* nx = L.H->preds.n == 2 ? x->args[!L.pk] : nullptr;
        if (!nx || nx->op != Op::Add || nx->args[0] != x || !invariant(top, nx->args[1]) ||
            !nestAffine(ls, m, x->args[L.pk], a, s, emit, G, j, depth + 1) || s[l])
          return false;
        s[l] = inv(nx->args[1]);
        return true;
      }
      return false;
    }
    if (x->args.n != 2)
      return false;
    Inst *e = x->args[0], *b = x->args[1], *a2;
    if (x->op == Op::Mul && invariant(top, e)) {
      e = b;
      b = x->args[0];
    }
    if ((x->op == Op::Mul && !invariant(top, b)) || (x->op == Op::Shl && (!isC(b) || (u64)b->imm >= M.wordBits)) ||
        !nestAffine(ls, m, e, a, s, emit, G, j, depth + 1))
      return false;
    switch (x->op) {
    case Op::Add:
    case Op::Sub: {
      Vec<Inst*> s2;
      if (!nestAffine(ls, m, b, a2, s2, emit, G, j, depth + 1))
        return false;
      a = op(x->op, a, a2);
      for (u32 l = 0; l < m; l++)
        if (s2[l])
          s[l] = s[l] ? op(x->op, s[l], s2[l]) : x->op == Op::Add ? s2[l]
                                                                  : op(Op::Neg, s2[l], nullptr);
      return true;
    }
    case Op::Shl:
    case Op::Mul:
      b = inv(b);
      a = op(x->op, a, b);
      for (u32 l = 0; l < m; l++)
        s[l] = s[l] ? op(x->op, s[l], b) : nullptr;
      return true;
    default: return false;
    }
  }
  // over the iterations of ls[0 .. m) the bytes of no promoted X overlap
  // those of an access that may alias it: the check (bad where some may),
  // with emit computed before instruction j of G; false if not affine
  bool nestCheck(const Vec<Level>& ls, u32 m, const Vec<Promo>& ps, const Vec<Inst*>& chk, bool emit, Block* G, u32& j, Inst*& bad) {
    const Loop& top = ls[m - 1].L;
    Loc loc = emit ? G->term()->loc : Loc();
    auto K = [&](i64 v) {
      Inst* c = op2(Op::Const, nullptr, nullptr, G, j, loc);
      c->imm = canonW(v, M.wordBits);
      return c;
    };
    auto sub = [&](Inst* x, Inst* y) { return op2(Op::Sub, x, y, G, j, loc); };
    auto add = [&](Inst* x, Inst* y) { return op2(Op::Add, x, y, G, j, loc); };
    auto fixed = [](const Vec<Inst*>& s) {
      for (Inst* x : s)
        if (x)
          return false;
      return true;
    };
    Vec<Inst*> tm1, s;
    for (u32 l = 0; l < m; l++) {
      Inst *i0, *n;
      if ((ls[l].g && !invariant(top, ls[l].g)) || !nestAffine(ls, m, ls[l].i0, i0, s, emit, G, j) || !fixed(s) ||
          !nestAffine(ls, m, ls[l].n, n, s, emit, G, j) || !fixed(s))
        return false;
      if (emit)
        tm1.push(sub(ls[l].down ? sub(i0, n) : sub(n, i0), K(1)));
    }
    // the bytes [lo, lo + len) at x (size sz) over the iterations: each
    // step's distance d to the last iteration's, k its sign as a mask:
    // lo = a + the sum of d & k, len = the sum of |d| + sz
    auto range = [&](Inst* x, u32 sz, Inst*& lo, Inst*& len) {
      if (!nestAffine(ls, m, x, lo, s, emit, G, j))
        return false;
      if (!emit)
        return true;
      len = K(sz);
      for (u32 l = 0; l < m; l++)
        if (s[l]) {
          Inst* d = op2(Op::Mul, tm1[l], s[l], G, j, loc);
          Inst* k = isC(s[l]) ? K(s[l]->imm < 0 ? -1 : 0) : op2(Op::ShrA, d, K(M.wordBits - 1), G, j, loc);
          lo = add(lo, op2(Op::And, d, k, G, j, loc));
          len = add(len, sub(op2(Op::Xor, d, k, G, j, loc), k));
        }
      return true;
    };
    bad = nullptr;
    for (const Promo& p : ps) {
      Inst *lx, *nx, *la, *na, *nx1 = nullptr;
      if (!p.cn)
        continue;
      if (!range(p.X, p.sz, lx, nx))
        return false;
      if (emit)
        nx1 = isC(nx) ? K(nx->imm - 1) : sub(nx, K(1));
      // X's bytes and the access's overlap: lx - la + nx - 1 <u na + nx - 1
      for (u32 k = p.c0; k < p.c0 + p.cn; k++) {
        if (!range(chk[k]->args[0], chk[k]->size, la, na))
          return false;
        if (!emit)
          continue;
        Inst* c = op2(Op::LtU, add(sub(lx, la), nx1), add(na, nx1), G, j, loc);
        bad = bad ? op2(Op::Or, bad, c, G, j, loc) : c;
      }
    }
    return true;
  }
  bool promoteLoop(Loop& L) {
    Block* H = L.H;
    Vec<Block*> body;
    Vec<Inst*> acc;
    u32 ops = 0;
    for (Block* b : f->blocks)
      if (L.in[b->id])
        body.push(b);
    for (Block* b : body) {
      for (Block* p : b->preds)
        if (b != H && L.in[p->id] && order[p->id] >= 0 && dominates(b, p))
          return false;
      for (Inst* i : b->insts) {
        if (i->dead || i->op == Op::DbgValue)
          continue;
        ops += i->op != Op::Phi && !isC(i);
        if (isCall(i->op) || i->op == Op::Syscall || i->op == Op::VLoad || i->op == Op::VStore ||
            i->op == Op::SlotEnd || i->vol)
          return false;
        if (i->op == Op::Load || i->op == Op::Store)
          acc.push(i);
      }
    }
    if (ops > (M.level >= 3 ? 128u : 64u))
      return false;
    // the counted exit test as the only exit: checks over T iterations
    Inst *i0 = nullptr, *n = nullptr;
    bool down = false, counted = countedTest(L, i0, n, down);
    Vec<Promo> ps;
    Vec<Inst*> chk;
    for (Inst* s : acc) {
      Inst* X = s->args[0];
      bool seen = false, sure = false;
      for (Promo& p : ps)
        seen |= sameAddr(p.X, X);
      if (s->op != Op::Store || !invariant(L, X) || seen)
        continue;
      Promo p{X, s->size, s->args[1]->ty, chk.n, 0, s->tc};
      for (Inst* i : acc)
        if (sameAddr(i->args[0], X) && i->tc != p.tc)
          p.tc = TC_ANY;
      bool ok = isFloatTy(p.ty) ? floatBits(p.ty) == p.sz * 8 : p.ty == IT_W && p.sz * 8 <= M.wordBits;
      for (Inst* i : acc) {
        Inst* a = i->args[0];
        if (!sameAddr(a, X)) {
          if (mayAlias(X, p.sz, a, i->size, nullptr, p.tc, i->tc))
            chk.push(i);
          continue;
        }
        Inst* v = i->op == Op::Store ? i->args[1] : i;
        ok &= i->size == p.sz && v->ty == p.ty && v != X;
        bool all = i->op == Op::Store;
        for (Block* b : body)
          for (Block* x : b->succs)
            all &= L.in[x->id] || dominates(i->bb, b);
        sure |= all;
      }
      // affine accesses of every iteration, at most 8 checks (LLVM's
      // runtime-memory-check-threshold)
      u32 j = 0;
      for (u32 k = p.c0; k < chk.n; k++) {
        Inst *i = chk[k], *a, *st;
        ok &= counted && dominates(i->bb, L.latches[0]) && affine(L, i->args[0], a, st, false, nullptr, j);
      }
      p.cn = chk.n - p.c0;
      if (ok && sure && chk.n <= 8)
        ps.push(p);
      else
        while (chk.n > p.c0)
          chk.pop();
    }
    if (!ps.n)
      return false;
    // the outermost loop around L (ls[m - 1]) over whose iterations the checks hold
    Vec<Level> ls;
    u32 m = 1, j = 0;
    Inst* bad = nullptr;
    if (chk.n) {
      nest(L, i0, n, down, ls);
      if (!nestCheck(ls, 1, ps, chk, false, nullptr, j, bad))
        return false;
      for (u32 k = 2; k <= ls.n; k++)
        if (nestCheck(ls, k, ps, chk, false, nullptr, j, bad))
          m = k;
    }
    if (L.P->succs.n != 1)
      L.P = splitEdge(H, L.pk);
    if (!chk.n) {
      for (Promo& p : ps)
        promoteIn(body, L.P, p.X, p.sz, p.ty, p.tc);
      return true;
    }
    // the checks before that loop (or P), then P enters the loop (P1) or
    // the copy that promotes (P2)
    Block* G = m > 1 ? ls[m - 1].L.P : L.P;
    if (G->succs.n != 1)
      G = splitEdge(ls[m - 1].L.H, ls[m - 1].L.pk);
    j = G->insts.n - 1;
    nestCheck(ls, m, ps, chk, true, G, j, bad);
    Block *P1, *P2;
    Vec<Block*> cb;
    versionLoop(L, body, bad, P1, P2, cb);
    for (Promo& p : ps) {
      if (!p.cn)
        promoteIn(body, P1, p.X, p.sz, p.ty, p.tc);
      promoteIn(cb, P2, p.X, p.sz, p.ty, p.tc);
    }
    return true;
  }
  bool promoteLoops() {
    slotEscapeAnalysis();
    Vec<Block*> heads;
    for (Block* b : f->blocks)
      heads.push(b);
    bool any = false, fresh = false;
    Loop L;
    for (Block* H : heads) {
      if (!fresh)
        dominators();
      fresh = true;
      if (order[H->id] < 0 || !loopAt(H, L) || !promoteLoop(L))
        continue;
      any = changed = true;
      fresh = false;
    }
    return any;
  }

  // --- scalar replacement of array references across iterations ---

  // In an innermost loop, a load at B + m * iv + k (B invariant, iv a basic
  // induction variable of constant step c) that runs every iteration reads
  // what the latest access to its bytes, d iterations before at k + d * m * c,
  // stored or loaded: that value rotates through d header phis, preloaded in
  // the preheader (Callahan, Carr and Kennedy, "Improving register allocation
  // for subscripted variables", PLDI 1990; Carr and Kennedy, TOPLAS 1994;
  // GCC's predictive commoning). No calls, volatile or vector stores in the
  // loop; no other store may write the object.
  struct Ref {
    Inst *i, *B;
    i64 m, k;
    i32 blk;
    u32 idx;
    bool before(const Ref& o) const { return blk < o.blk || (blk == o.blk && idx < o.idx); }
  };
  // e as s * (B + m * iv + k), added to B, m and k
  bool ivAffine(const Loop& L, Inst* e, Inst* iv, i64 s, Inst*& B, i64& m, i64& k, u32 depth = 0) {
    if (s > (1 << 24) || s < -(1 << 24) || depth > 8)
      return false;
    if (e == iv) {
      m += s;
      return true;
    }
    if (e->ty != IT_W)
      return false;
    if (isC(e)) {
      k += s * e->imm;
      return true;
    }
    if (invariant(L, e)) {
      if (s != 1 || B)
        return false;
      B = e;
      return true;
    }
    Inst *a = e->args.n == 2 ? e->args[0] : nullptr, *b = a ? e->args[1] : nullptr;
    switch (e->op) {
    case Op::Add: return ivAffine(L, a, iv, s, B, m, k, depth + 1) && ivAffine(L, b, iv, s, B, m, k, depth + 1);
    case Op::Sub: return ivAffine(L, a, iv, s, B, m, k, depth + 1) && ivAffine(L, b, iv, -s, B, m, k, depth + 1);
    case Op::Shl: return isC(b) && (u64)b->imm < 16 && ivAffine(L, a, iv, s << b->imm, B, m, k, depth + 1);
    case Op::Mul:
      if (isC(a))
        std::swap(a, b);
      return isC(b) && b->imm > -(1 << 16) && b->imm < (1 << 16) && ivAffine(L, a, iv, s * b->imm, B, m, k, depth + 1);
    default: return false;
    }
  }
  static bool sameBase(Inst* a, Inst* b) { return a == b || (a && b && sameAddr(a, b)); }
  // the value type of a word or float access of its full width, else IT_VOID
  u8 accessTy(Inst* i) {
    u8 ty = i->op == Op::Load ? i->ty : i->args[1]->ty;
    bool ok = isFloatTy(ty) ? floatBits(ty) == i->size * 8u : ty == IT_W && i->size * 8u == M.wordBits;
    return ok ? ty : (u8)IT_VOID;
  }
  bool replaceRefs(Loop& L, const u32* budget) {
    Block* H = L.H;
    if (L.latches.n != 1 || H->preds.n != 2)
      return false;
    Vec<Block*> exits;
    Vec<Inst*> st, ivs, repl, phis;
    for (Block* b : f->blocks) {
      if (!L.in[b->id])
        continue;
      for (Block* p : b->preds)
        if (b != H && L.in[p->id] && order[p->id] >= 0 && dominates(b, p))
          return false;
      for (Block* s : b->succs)
        if (!L.in[s->id]) {
          exits.push(b);
          break;
        }
      for (Inst* i : b->insts) {
        if (i->dead)
          continue;
        if (isCall(i->op) || i->op == Op::Syscall || i->op == Op::VStore || i->op == Op::SlotEnd || i->vol)
          return false;
        if (i->op == Op::Store)
          st.push(i);
      }
    }
    for (Inst* iv : H->insts)
      if (iv->op == Op::Phi && ivStep(L, iv))
        ivs.push(iv);
    // the accesses of every iteration, iteration 0 included
    auto every = [&](Block* b) {
      bool all = dominates(b, L.latches[0]);
      for (Block* x : exits)
        all &= dominates(b, x);
      return all;
    };
    Block* P = L.P;
    Loc loc = H->insts[0]->loc;
    Vec<Ref> refs, ch;
    Vec<u32> gen, gs;
    Vec<i64> dist;
    u32 used[2] = {};
    bool any = false;
    for (Inst* iv : ivs) {
      i64 c = ivStep(L, iv)->args[1]->imm;
      refs.clear();
      for (Block* b : f->blocks) {
        if (!L.in[b->id] || !every(b))
          continue;
        for (u32 q = 0; q < b->insts.n; q++) {
          Inst* i = b->insts[q];
          Ref r{i, nullptr, 0, 0, order[b->id], q};
          if (!i->dead && (i->op == Op::Load || i->op == Op::Store) && accessTy(i) != IT_VOID &&
              ivAffine(L, i->args[0], iv, 1, r.B, r.m, r.k) && r.m)
            refs.push(r);
        }
      }
      for (u32 a = 0; a < refs.n; a++) {
        Ref r = refs[a];
        i64 mc = r.m * c;
        if (!r.i || mc == 0 || (mc < 0 ? -mc : mc) < r.i->size)
          continue;
        // a chain: the accesses of the same bytes in some iteration
        ch.clear();
        Inst* tl = nullptr;
        u8 ty = accessTy(r.i);
        bool ok = true;
        for (u32 q = a; q < refs.n; q++) {
          Ref& o = refs[q];
          if (!o.i || !sameBase(o.B, r.B) || o.m != r.m || (o.k - r.k) % mc)
            continue;
          ok &= o.i->size == r.i->size && accessTy(o.i) == ty;
          if (o.i->op == Op::Load) {
            tl = tl ? tl : o.i;
            ok &= o.i->sign == tl->sign && o.i->aux == tl->aux && o.i->imm == tl->imm;
          }
          ch.push(o);
          o.i = nullptr;
        }
        if (!ok || !tl || ch.n < 2)
          continue;
        // no other store writes the chain's object, or with its stride its bytes
        for (Inst* s : st) {
          bool in = false;
          for (Ref& o : ch)
            in |= o.i == s;
          if (in)
            continue;
          Inst* B = nullptr;
          i64 m = 0, k = 0;
          if (ivAffine(L, s->args[0], iv, 1, B, m, k) && sameBase(B, r.B) && m == r.m) {
            i64 am = mc < 0 ? -mc : mc, rd = ((k - r.k) % am + am) % am;
            ok &= rd >= r.i->size && am - rd >= s->size;
            continue;
          }
          for (Ref& o : ch)
            ok &= !mayAlias(s->args[0], 0, o.i->args[0], 0, nullptr, s->tc, o.i->tc);
        }
        if (!ok)
          continue;
        // each load's latest earlier access of its bytes: d iterations before
        gen.clear();
        dist.clear();
        for (Ref& l : ch) {
          u32 g = ~0u;
          i64 bd = 0;
          for (u32 q = 0; q < ch.n; q++) {
            Ref& o = ch[q];
            i64 d = (o.k - l.k) / mc;
            if (o.i == l.i || d < 0 || (d == 0 && !o.before(l)))
              continue;
            if (g == ~0u || d < bd || (d == bd && ch[g].before(o))) {
              g = q;
              bd = d;
            }
          }
          gen.push(l.i->op == Op::Load && bd > 0 ? g : ~0u);
          dist.push(bd);
        }
        // generators by loads saved per carried value, stores first (Carr
        // and Kennedy's greedy choice under register pressure)
        gs.clear();
        for (u32 g = 0; g < ch.n; g++) {
          i64 dm = 0, n = 0;
          for (u32 q = 0; q < ch.n; q++)
            if (gen[q] == g) {
              dm = std::max(dm, dist[q]);
              n++;
            }
          if (!dm)
            continue;
          auto better = [&](u32 o) {
            i64 dn = 0, nn = 0;
            for (u32 q = 0; q < ch.n; q++)
              if (gen[q] == o) {
                dn = std::max(dn, dist[q]);
                nn++;
              }
            return n * dn > nn * dm || (n * dn == nn * dm && ch[g].i->op == Op::Store && ch[o].i->op != Op::Store);
          };
          u32 at = gs.n;
          while (at && better(gs[at - 1]))
            at--;
          gs.insert(at, g);
        }
        if (!gs.n)
          continue;
        // the phis rotating each generator's value, preloaded in P
        if (P->succs.n != 1) {
          P = L.P = splitEdge(H, L.pk);
          L.in.resize(f->blocks.n + 1);
        }
        Inst* base0 = nullptr;
        u32 j = P->insts.n - 1;
        auto K = [&](i64 v) {
          Inst* k = op2(Op::Const, nullptr, nullptr, P, j, loc);
          k->imm = canonW(v, M.wordBits);
          return k;
        };
        u32& u = used[isFloatTy(ty)];
        for (u32 g : gs) {
          i64 dm = 0;
          for (u32 q = 0; q < ch.n; q++)
            if (gen[q] == g)
              dm = std::max(dm, dist[q]);
          if (u + dm > budget[isFloatTy(ty)])
            continue;
          u += (u32)dm;
          if (!base0) {
            Inst* iv0 = iv->args[L.pk];
            base0 = r.m == 1 ? iv0 : op2(Op::Mul, iv0, K(r.m), P, j, loc);
            if (r.B)
              base0 = op2(Op::Add, fixedAddr(r.B) ? fixedCopy(r.B, P, j) : r.B, base0, P, j, loc);
          }
          Inst* gi = ch[g].i;
          Inst* v = gi->op == Op::Store ? gi->args[1] : gi;
          if (v == gi && gi->id < repl.n && repl[gi->id])
            v = repl[gi->id];
          phis.clear();
          for (i64 d = 1; d <= dm; d++) {
            Inst* ad = op2(Op::Add, base0, K(ch[g].k - d * mc), P, j, loc);
            Inst* l = insertAt(P, j++, Op::Load, ty, loc);
            l->size = tl->size;
            l->sign = tl->sign;
            l->tc = tl->tc;
            l->aux = tl->aux;
            l->imm = tl->imm;
            addArg(l, ad);
            Inst* p = insertAt(H, 0, Op::Phi, ty, gi->loc);
            for (u32 q = 0; q < 2; q++)
              addArg(p, q == L.pk ? l : v);
            phis.push(v = p);
          }
          for (u32 q = 0; q < ch.n; q++) {
            if (gen[q] != g)
              continue;
            Inst* by = phis[(u32)dist[q] - 1];
            repl.resize(f->nextId);
            repl[ch[q].i->id] = by;
            replace(ch[q].i, by);
            any = true;
          }
        }
      }
    }
    return any;
  }
  bool replaceArrayRefs() {
    slotEscapeAnalysis();
    Vec<Block*> heads;
    for (Block* b : f->blocks)
      heads.push(b);
    bool any = false, fresh = false;
    Loop L;
    // the carried values per loop: at most a third of the registers of their class
    u32 budget[2] = {std::max(1u, M.addr.intRegs / 3u), std::max(1u, M.addr.fpRegs / 3u)};
    for (Block* H : heads) {
      if (!fresh)
        dominators();
      fresh = true;
      if (order[H->id] < 0 || !loopAt(H, L) || !replaceRefs(L, budget))
        continue;
      any = changed = true;
      fresh = false;
    }
    return any;
  }

  // The steps of induction variables after the old value's last use, so
  // value and successor are not live at once (a copy on the back edge):
  // the step x = p + c moves past the last use of p in its block, the
  // uses of x it passes take p + c; or the uses of p after x take x - c.
  // Uses through address arithmetic count where their access is, and a
  // rewritten access must fold the constant (a displacement, or an index
  // with one). Targets with pre-update forms only rewrite: an access at x
  // then takes the step
  // u folds into the accesses at v's chain end (where uses count)
  bool foldOp(Inst* u, Inst* v) {
    if (u->op == Op::Add && u->args[0] == v && isC(u->args[1]))
      return true;
    if (!(M.features & FT_INDEXED) || !M.addr.shifts[0])
      return false;
    if (u->op == Op::Shl && u->args[0] == v && isC(u->args[1]) && (u64)u->args[1]->imm < 8) {
      bool any = false;
      for (u8 s : M.addr.shifts)
        any |= s >> u->args[1]->imm & 1;
      return any;
    }
    return u->op == Op::Add && addressOnly(u, M.addr.fpIndex);
  }
  void endUses(Inst* v, Inst* stop, Vec<Inst*>& out) {
    for (Inst* u : v->users) {
      if (u->dead || u->op == Op::DbgValue || u == stop)
        continue;
      if (foldOp(u, v)) {
        endUses(u, stop, out);
        continue;
      }
      bool dup = false;
      for (Inst* o : out)
        dup |= o == u;
      if (!dup)
        out.push(u);
    }
  }
  // the users of v reached through address arithmetic lie in b up to last
  bool within(Inst* v, Block* b, u32 last) {
    for (Inst* u : v->users) {
      if (u->dead || u->op == Op::DbgValue)
        continue;
      if (foldOp(u, v) ? !within(u, b, last) : u->bb != b || indexOf(b, u) > last)
        return false;
    }
    return true;
  }
  static bool dependsOn(Inst* v, Inst* from, u32 depth = 0) {
    if (v == from)
      return true;
    if (depth > 8 || (v->op != Op::Add && v->op != Op::Shl))
      return false;
    return dependsOn(v->args[0], from, depth + 1) || dependsOn(v->args[1], from, depth + 1);
  }
  // access u's address with `from` as from' + k folds k
  bool foldsRebased(Inst* u, Inst* from, i64 k) {
    if ((u->op != Op::Load && u->op != Op::Store) || (u->op == Op::Store && dependsOn(u->args[1], from)))
      return false;
    bool scaled = false;
    for (Inst* v = u->args[0]; v != from;) {
      if (v->op != Op::Add && v->op != Op::Shl)
        return false;
      u32 ai = dependsOn(v->args[0], from) ? 0 : 1;
      scaled |= v->op == Op::Shl || !isC(v->args[1 - ai]);
      v = v->args[ai];
    }
    return scaled ? (M.features & FT_INDEXED) && M.addr.indexDisp : M.addr.dispFits(k);
  }
  // the address chain v again, `from` as to + k, before instruction j of b
  Inst* rebase(Inst* v, Inst* from, Inst* to, i64 k, Block* b, u32& j) {
    if (v == from)
      return addK(to, k, b, j, v->loc);
    u32 ai = dependsOn(v->args[0], from) ? 0 : 1;
    Inst* r = rebase(v->args[ai], from, to, k, b, j);
    return op2(v->op, ai ? v->args[0] : r, ai ? r : v->args[1], b, j, v->loc);
  }
  void rebaseAccess(Inst* u, Inst* from, Inst* to, i64 k) {
    u32 j = indexOf(u->bb, u);
    setArg(u, 0, rebase(u->args[0], from, to, k, u->bb, j));
  }
  // x after a in its block, its debug markers following it
  void moveAfter(Block* B, Inst* x, Inst* a) {
    B->insts.erase(indexOf(B, x));
    insertAt(B, indexOf(B, a) + 1, x);
    for (Inst* u : x->users)
      if (u->op == Op::DbgValue && u->bb == B && indexOf(B, u) < indexOf(B, x)) {
        B->insts.erase(indexOf(B, u));
        insertAt(B, indexOf(B, x) + 1, u);
      }
  }
  bool placeSteps() {
    dominators();
    bool any = false;
    Loop L;
    Vec<Inst*> ps, xs, rs, phis;
    bool preOnly = M.addr.pre && !M.addr.post;
    for (Block* H : f->blocks) {
      if (!loopAt(H, L))
        continue;
      // the phis first: rebased accesses insert into the header's block
      phis.clear();
      for (Inst* p : H->insts) {
        if (p->op != Op::Phi)
          break;
        phis.push(p);
      }
      for (Inst* p : phis) {
        Inst* x = ivStep(L, p);
        if (!x)
          continue;
        Block* B = x->bb;
        i64 c = x->args[1]->imm;
        u32 px = indexOf(B, x), last = 0;
        Inst* lastUse = nullptr;
        bool other = false;
        ps.clear();
        endUses(p, x, ps);
        for (Inst* u : ps) {
          if (u->bb != B || u->op == Op::Phi) {
            other |= u->op == Op::Phi || dominates(B, u->bb);
          } else if (indexOf(B, u) > px && indexOf(B, u) >= last) {
            last = indexOf(B, u);
            lastUse = u;
          }
        }
        if (!lastUse && !other) {
          // no use after x: x right after p's last use, as far as can be
          // from the next iteration's address (address generation interlocks)
          Inst* a = nullptr;
          for (Inst* u : ps)
            if (u->bb == B && indexOf(B, u) < px && (!a || indexOf(B, u) > indexOf(B, a)))
              a = u;
          bool between = false;
          for (u32 k = a ? indexOf(B, a) + 1 : px; k < px; k++)
            between |= B->insts[k]->op != Op::DbgValue;
          if (between) {
            moveAfter(B, x, a);
            any = true;
          }
          continue;
        }
        if (other)
          continue;
        // sink x after p's last use
        bool ok = !preOnly && lastUse != B->term();
        for (Inst* u : x->users)
          if (ok && !u->dead && u->op != Op::DbgValue && u != p && u->bb == B && indexOf(B, u) <= last)
            ok = foldOp(u, x) ? within(u, B, last) : u->op == Op::Load || u->op == Op::Store;
        xs.clear();
        rs.clear();
        endUses(x, nullptr, xs);
        for (Inst* u : xs)
          if (u != p && u->bb == B && indexOf(B, u) <= last) {
            ok = ok && foldsRebased(u, x, c);
            rs.push(u);
          }
        if (ok) {
          for (Inst* u : rs)
            rebaseAccess(u, x, p, c);
          moveAfter(B, x, lastUse);
          any = true;
          continue;
        }
        // or p's uses after x take x - c
        ok = true;
        rs.clear();
        for (Inst* u : ps)
          if (u->bb == B && indexOf(B, u) > px) {
            ok = ok && foldsRebased(u, p, -c);
            rs.push(u);
          }
        if (!ok)
          continue;
        for (Inst* u : rs)
          rebaseAccess(u, p, x, -c);
        any = true;
      }
    }
    return any;
  }

  // Counted loops (FT_CLOOP): an innermost loop with one latch, reached
  // from a test that continues while i + 1 < n (signed or unsigned, of
  // words or their low 32 bits) for a basic induction variable i from i0
  // and a loop invariant n, takes that edge v < n ? n - v : 0 times for
  // v = i0 + 1 (wrapping like the test's operands; 32-bit ones extended
  // for the difference); the entry sets the count register to it and the
  // test becomes a CountBr. Entered through a branch on i0 < n, v <= n
  // and the count is n - v. A count register tested as signed (CL_SIGNED)
  // takes counts below 2^(w-1): unless known (v >= 0 for a signed test, n
  // below it for an unsigned one), a larger one (negative: no back edge)
  // also goes to a header phi r; the exit continues while r != 0, one back
  // edge now and min(r - 1, 2^(w-1) - 1) in the register, the rest in r.
  // A register lost across calls (CL_NOCALL) counts only loops without
  // (nor system calls or helper calls of the expansion); CL_DEC sets it
  // to the count plus one, CL_NOJUMP leaves loops with a Switch.
  // Prefetching (FT_PREFETCH; Mowry, Lam and Gupta, ASPLOS 1992): in an
  // innermost loop, the accesses at one base expression stepped by a
  // constant stride (a pointer phi, or invariant + iv * scale) form a
  // stream; one Prefetch per iteration and stream fetches the line
  // prefetchAhead bytes (at least a stride) beyond its leading access.
  // Strides below a quarter line would prefetch each line too often.
  i64 stride(Inst* x, Block* H, const Vec<u8>& in) {
    i64 scale = 1;
    Inst* t = x;
    if (t->op == Op::Add) {
      Inst *a = t->args[0], *b = t->args[1];
      if (!in[a->bb->id])
        t = b;
      else if (!in[b->bb->id])
        t = a;
      else
        return 0;
      if ((t->op == Op::Shl || t->op == Op::Mul) && isC(t->args[1])) {
        scale = t->op == Op::Shl ? (i64)1 << (t->args[1]->imm & 31) : t->args[1]->imm;
        t = t->args[0];
      }
      if ((t->op == Op::SExt || t->op == Op::ZExt) && t->imm == 32)
        t = t->args[0];
    }
    if (t->op != Op::Phi || t->bb != H)
      return 0;
    i64 step = 0;
    for (Inst* v : t->args) {
      if (!in[v->bb->id])
        continue;
      Inst* s = (v->op == Op::SExt || v->op == Op::ZExt) && v->imm == 32 ? v->args[0] : v;
      if (s->op != Op::Add || s->args[0] != t || !isC(s->args[1]) || (step && step != s->args[1]->imm))
        return 0;
      step = s->args[1]->imm;
    }
    return step * scale;
  }
  bool prefetchLoops() {
    dominators();
    bool any = false;
    u32 nb = f->blocks.n;
    Vec<u8> in;
    Vec<Block*> work, heads;
    struct Stream {
      Inst* base;
      i64 stride, lead;
      Inst* at;
      bool store;
    };
    Vec<Stream> streams;
    for (Block* b : f->blocks)
      heads.push(b);
    for (Block* H : heads) {
      Block *L = nullptr, *P = nullptr;
      bool bad = false;
      for (Block* p : H->preds) {
        if (order[p->id] >= 0 && dominates(H, p)) {
          bad |= L != nullptr;
          L = p;
        } else {
          bad |= P != nullptr;
          P = p;
        }
      }
      if (bad || !L || !P)
        continue;
      in.resize(nb);
      in.fill(0);
      in[H->id] = 1;
      if (L != H) {
        in[L->id] = 1;
        work.push(L);
      }
      while (work.n) {
        Block* b = work.back();
        work.pop();
        for (Block* p : b->preds)
          if (!in[p->id]) {
            in[p->id] = 1;
            work.push(p);
          }
      }
      bool inner = true;
      for (u32 k = 0; k < nb && inner; k++) {
        Block* b = f->blocks[k];
        if (!in[b->id] || b == H)
          continue;
        for (Block* p : b->preds)
          if (in[p->id] && order[p->id] >= 0 && dominates(b, p))
            inner = false;
      }
      if (!inner)
        continue;
      streams.clear();
      for (u32 k = 0; k < nb; k++) {
        Block* b = f->blocks[k];
        if (!in[b->id])
          continue;
        for (Inst* i : b->insts) {
          bool st = i->op == Op::Store || i->op == Op::VStore;
          if (i->dead || i->vol || !(st || i->op == Op::Load || i->op == Op::VLoad))
            continue;
          Inst* x = i->args[0];
          i64 disp = 0;
          while (x->op == Op::Add && isC(x->args[1]) && in[x->bb->id]) {
            disp += x->args[1]->imm;
            x = x->args[0];
          }
          i64 s = stride(x, H, in);
          if (!s || (u64)(s < 0 ? -s : s) * 4 < M.prefetchLine)
            continue;
          Stream* g = nullptr;
          for (Stream& e : streams)
            if (e.base == x)
              g = &e;
          if (!g) {
            streams.push(Stream{x, s, disp, i, st});
            continue;
          }
          g->store |= st;
          if (s > 0 ? disp > g->lead : disp < g->lead) {
            g->lead = disp;
            g->at = i;
          }
        }
      }
      for (Stream& e : streams) {
        i64 a = (i64)M.prefetchAhead, s = e.stride < 0 ? -e.stride : e.stride;
        if (a < s)
          a = s;
        Block* b = e.at->bb;
        u32 j = indexOf(b, e.at);
        Inst* c = make(Op::Const, nullptr, nullptr, b, e.at->loc);
        c->imm = e.lead + (e.stride < 0 ? -a : a);
        Inst* ad = make(Op::Add, e.base, c, b, e.at->loc);
        Inst* p = make(Op::Prefetch, ad, nullptr, b, e.at->loc);
        p->ty = IT_VOID;
        p->imm = e.store;
        insertAt(b, j, c);
        insertAt(b, j + 1, ad);
        insertAt(b, j + 2, p);
        any = true;
      }
    }
    return any;
  }

  // x as a W-bit unsigned value is below 2^b
  static bool below(Inst* x, u32 b, u32 W) {
    if (isC(x))
      return ((u64)x->imm << (64 - W) >> (64 - W)) < (1ull << b);
    return x->zeroAbove && x->zeroAbove <= b;
  }
  bool countedLoops() {
    dominators();
    bool any = false;
    Loop lp;
    Vec<Block*> heads;
    for (Block* b : f->blocks)
      heads.push(b);
    for (Block* H : heads) {
      if (any)
        dominators();
      if (!loopAt(H, lp) || !countable(lp))
        continue;
      Block* P = lp.P;
      Vec<u8>& in = lp.in;
      // the test: the branch of a block on each iteration's path (one that
      // dominates the latch) staying while i + 1 < n; other exits of the
      // loop leave the count register behind
      u32 pk = 0, lk = 0;
      for (u32 k = 0; k < H->preds.n; k++)
        (H->preds[k] == P ? pk : lk) = k;
      Block* T = nullptr;
      Inst *t = nullptr, *c = nullptr, *n = nullptr, *i0 = nullptr;
      for (Block* b : f->blocks) {
        c = loopTest(lp, b);
        if (!c)
          continue;
        t = b->term();
        Inst* nx = c->args[0];
        n = c->args[1];
        if (nx->op != Op::Add || !isK(nx->args[1], 1) || in[n->bb->id])
          continue;
        Inst* iv = nx->args[0];
        if (iv->op == Op::Phi && iv->bb == H && iv->args[lk] == nx) {
          T = b;
          i0 = iv->args[pk];
          break;
        }
      }
      if (!T)
        continue;
      bool w32 = c->imm == 32;
      bool split = false;
      if (M.cloop & CL_SIGNED) {
        u32 W = w32 ? 32 : M.wordBits;
        i64 s0 = (i64)((u64)i0->imm << (64 - W)) >> (64 - W);
        split = W >= M.wordBits && !(c->op == Op::LtU ? below(n, W - 1, W)
                                                      : (isC(i0) && s0 >= -1 && s0 <= (i64)((1ull << (W - 1)) - 2)) || below(i0, W - 2, W));
      }
      Loc loc = t->loc;
      Inst* pt = P->term();
      u32 at = P->insts.n - 1;
      Inst* one = make(Op::Const, nullptr, nullptr, P, loc);
      one->imm = 1;
      Inst* v = make(Op::Add, i0, one, P, loc);
      Vec<Inst*> seq;
      seq.push(one);
      seq.push(v);
      Inst *a = v, *b = n;
      if (w32) {
        Op e = c->op == Op::LtS ? Op::SExt : Op::ZExt;
        a = make(e, v, nullptr, P, loc);
        b = make(e, n, nullptr, P, loc);
        a->imm = b->imm = 32;
        seq.push(a);
        seq.push(b);
      }
      Inst* cnt = make(Op::Sub, b, a, P, loc);
      seq.push(cnt);
      // the guard: P only after a branch on i0 < n (or not n <= i0)
      bool guard = guarded(P, c, i0, n, nullptr, true);
      if (!guard) {
        Inst* lt = make(c->op, v, n, P, loc);
        lt->imm = c->imm;
        seq.push(lt);
        Inst* neg = make(Op::Neg, lt, nullptr, P, loc);
        Inst* m = make(Op::And, cnt, neg, P, loc);
        seq.push(neg);
        seq.push(m);
        cnt = m;
      }
      Inst* r0 = nullptr;
      if (split) {
        Inst* sh = make(Op::Const, nullptr, nullptr, P, loc);
        sh->imm = M.wordBits - 1;
        Inst* sg = make(Op::ShrA, cnt, sh, P, loc);
        r0 = make(Op::And, cnt, sg, P, loc);
        for (Inst* x : {sh, sg, r0})
          seq.push(x);
      }
      // CL_DEC: one more (guarded word counts: n - i0), one (no back edge)
      // where the split leaves the count to r
      if (M.cloop & CL_DEC) {
        if (split) {
          cnt = make(Op::Sub, cnt, r0, P, loc);
          seq.push(cnt);
        }
        cnt = guard && !w32 && !split ? make(Op::Sub, n, i0, P, loc) : make(Op::Add, cnt, one, P, loc);
        seq.push(cnt);
      }
      Inst* set = make(Op::CountSet, cnt, nullptr, P, loc);
      set->ty = IT_VOID;
      seq.push(set);
      for (Inst* x : seq)
        P->insts.insert(at++, x);
      (void)pt;
      Block* E = t->tgt[1];
      Inst* br = make(Op::CountBr, nullptr, nullptr, T, loc);
      br->ty = IT_VOID;
      br->tgt[0] = t->tgt[0];
      br->tgt[1] = E;
      kill(t);
      T->insts.back() = br;
      any = true;
      if (!split)
        continue;
      Block* X = newBlock(T);
      Block* Xr = newBlock(f->blocks.back());
      Inst* rr = make(Op::Phi, nullptr, nullptr, H, loc);
      for (Block* p : H->preds)
        addArg(rr, p == P ? r0 : rr);
      H->insts.insert(0, rr);
      Inst* zero = make(Op::Const, nullptr, nullptr, X, loc);
      Inst* ne = make(Op::Ne, rr, zero, X, loc);
      Inst* cb = make(Op::CondBr, ne, nullptr, X, loc);
      cb->ty = IT_VOID;
      cb->aux = 1;
      cb->tgt[0] = Xr;
      cb->tgt[1] = E;
      for (Inst* x : {zero, ne, cb})
        X->insts.push(x);
      br->tgt[1] = X;
      for (Block*& s : T->succs)
        if (s == E)
          s = X;
      for (Block*& p : E->preds)
        if (p == T)
          p = X;
      X->preds.push(T);
      X->succs.push(Xr);
      X->succs.push(E);
      Inst* one1 = make(Op::Const, nullptr, nullptr, Xr, loc);
      one1->imm = 1;
      Inst* t1 = make(Op::Sub, rr, one1, Xr, loc);
      Inst* mx = make(Op::Const, nullptr, nullptr, Xr, loc);
      mx->imm = (i64)((1ull << (M.wordBits - 1)) - 1);
      Inst* sh1 = make(Op::Const, nullptr, nullptr, Xr, loc);
      sh1->imm = M.wordBits - 1;
      Inst* over = make(Op::Sub, t1, mx, Xr, loc);
      Inst* sg1 = make(Op::ShrA, t1, sh1, Xr, loc);
      Inst* r1 = make(Op::And, over, sg1, Xr, loc);
      Inst* k1 = make(Op::Sub, t1, r1, Xr, loc);
      for (Inst* x : {one1, t1, mx, sh1, over, sg1, r1, k1})
        Xr->insts.push(x);
      if (M.cloop & CL_DEC) {
        k1 = make(Op::Add, k1, one1, Xr, loc);
        Xr->insts.push(k1);
      }
      Inst* set1 = make(Op::CountSet, k1, nullptr, Xr, loc);
      set1->ty = IT_VOID;
      Inst* j = make(Op::Br, nullptr, nullptr, Xr, loc);
      j->ty = IT_VOID;
      j->tgt[0] = H;
      Xr->insts.push(set1);
      Xr->insts.push(j);
      Xr->preds.push(X);
      Xr->succs.push(H);
      H->preds.push(Xr);
      for (Inst* x : H->insts) {
        if (x->dead || x->op != Op::Phi)
          continue;
        addArg(x, x == rr ? r1 : x->args[lk]);
      }
      irCleanup(f);
      dominators();
    }
    return any;
  }
  // an empty block after block a in the layout
  Block* newBlock(Block* a) {
    Block* B = M.A.make<Block>();
    B->sealed = B->reachable = true;
    u32 at = 0;
    while (f->blocks[at] != a)
      at++;
    f->blocks.insert(at + 1, B);
    B->id = f->blocks.n;
    return B;
  }

  void tidy() {
    for (u32 round = 0; round < 4; round++) {
      changed = false;
      simplify();
      irCleanup(f);
      cse();
      irCleanup(f);
      narrow();
      irCleanup(f);
      if (!changed)
        break;
    }
  }
  void fixpoint() {
    for (u32 round = 0; round < 16; round++) {
      changed = false;
      simplify();
      dominatingConditions();
      foldBranches();
      irCleanup(f);
      mergeBlocks();
      forward();
      irCleanup(f);
      cse();
      irCleanup(f);
      hoistCommon();
      irCleanup(f);
      loads();
      irCleanup(f);
      sroa();
      promote();
      deadSlots();
      irCleanup(f);
      thread();
      irCleanup(f);
      boundedIncrements();
      irCleanup(f);
      mergeConditions();
      irCleanup(f);
      ifConvert();
      irCleanup(f);
      narrow();
      narrowLoads();
      irCleanup(f);
      if (!changed)
        break;
    }
  }

  // A run of stores of integer constants at one base plus constants, with
  // no other memory access between, writes known bytes: they are stored
  // again with the fewest wide stores (later stores override earlier ones),
  // at the run's last store. Without misaligned accesses only aligned ones.
  void combineConstStores(Block* b) {
    u32 wb = M.wordBits / 8;
    Vec<Inst*> run;
    Vec<i16> bytes;
    for (u32 j = 0; j <= b->insts.n; j++) {
      Inst* s = j < b->insts.n ? b->insts[j] : nullptr;
      if (s && s->dead)
        continue;
      i64 o;
      bool cst = s && s->op == Op::Store && !s->vol && isC(s->args[1]) && s->args[1]->ty == IT_W && s->size <= wb;
      Inst* base = cst ? addrBase(s->args[0], o) : nullptr;
      i64 o0;
      if (cst && run.n && base == addrBase(run[0]->args[0], o0)) {
        run.push(s);
        continue;
      }
      bool mem = s && (s->op == Op::Load || s->op == Op::VLoad || clobbers(s) || s->op == Op::VStore);
      if (!s || mem) {
        if (run.n > 1)
          j = flushConst(b, run, bytes, j);
        run.clear();
        if (cst)
          run.push(s);
      }
    }
  }
  // the stores of run as wide ones; returns the scan position after them
  u32 flushConst(Block* b, Vec<Inst*>& run, Vec<i16>& bytes, u32 j) {
    u32 wb = M.wordBits / 8;
    i64 lo = INT64_MAX, hi = INT64_MIN, o;
    Inst* base = addrBase(run[0]->args[0], o);
    for (Inst* s : run) {
      addrBase(s->args[0], o);
      if (o < lo)
        lo = o;
      if (o + s->size > hi)
        hi = o + s->size;
    }
    if (hi - lo > 4096)
      return j;
    bytes.resize((u32)(hi - lo));
    bytes.fill(-1);
    for (Inst* s : run) {
      addrBase(s->args[0], o);
      for (u32 k = 0; k < s->size; k++) {
        u32 sh = M.bigEndian ? 8 * (s->size - 1 - k) : 8 * k;
        bytes[(u32)(o - lo) + k] = (i16)((u64)s->args[1]->imm >> sh & 255);
      }
    }
    // alignment of the base, for targets without misaligned accesses
    u32 balign = base->op == Op::Slot ? f->slots[(u32)base->imm].align : base->op == Op::Global ? M.globals[(u32)base->imm].align
                                                                                                : 1;
    bool mis = M.features & FT_MISALIGNED;
    Vec<std::pair<i64, u32>> plan;
    for (u32 k = 0; k < bytes.n;) {
      if (bytes[k] < 0) {
        k++;
        continue;
      }
      u32 n = wb;
      for (; n > 1; n /= 2) {
        bool ok = k + n <= bytes.n;
        for (u32 q = 0; ok && q < n; q++)
          ok = bytes[k + q] >= 0;
        if (ok && !mis)
          ok = balign >= n && (lo + k) % n == 0;
        if (ok)
          break;
      }
      plan.push(std::make_pair((i64)k, n));
      k += n;
    }
    if (plan.n >= run.n)
      return j;
    u32 at = 0;
    while (b->insts[at] != run.back())
      at++;
    at++;
    for (auto& p : plan) {
      u64 v = 0;
      for (u32 q = 0; q < p.second; q++) {
        u32 k = M.bigEndian ? q : p.second - 1 - q;
        v = v << 8 | (u64)bytes[(u32)p.first + k];
      }
      i64 off = lo + p.first;
      Inst* a = base;
      if (off) {
        Inst* c = insertAt(b, at++, Op::Const, IT_W, run.back()->loc);
        c->imm = off;
        a = insertAt(b, at++, Op::Add, IT_W, run.back()->loc);
        addArg(a, base);
        addArg(a, c);
      }
      Inst* c = insertAt(b, at++, Op::Const, IT_W, run.back()->loc);
      c->imm = canonW(extConst((i64)v, p.second * 8, false), M.wordBits);
      Inst* w = insertAt(b, at++, Op::Store, IT_VOID, run.back()->loc);
      w->size = (u8)p.second;
      w->aux = mis && (balign < p.second || off % p.second) ? 1 : 0;
      addArg(w, a);
      addArg(w, c);
    }
    for (Inst* s : run)
      kill(s);
    return at;
  }

  // Floating-point contraction as GCC's -ffp-contract=fast (convert_mult_to_fma):
  // a product whose only use is an add or subtract of its block (also through
  // a negation) becomes one fused multiply-add, negated operands FNegs the
  // backends fold into fmsub, fnmadd and fnmsub; without FT_FMA, FT_MADD
  // (aux 1) also permits the product rounded, as on the R5000 and R10000
  bool fusable(u8 ty) {
    if (ty == IT_F32 || ty == IT_F64)
      return hasFMA(M.features, ty) || (M.features & FT_MADD);
    return isVecFloat(ty) && (M.vec.caps[ty - IT_V8] & VC_FMA);
  }
  static bool single(Inst* x, Block* b) {
    u32 n = 0;
    for (Inst* u : x->users)
      n += u->op != Op::DbgValue;
    return n == 1 && x->bb == b;
  }
  // x as a product of i's block used only by i, neg when negated
  Inst* product(Inst* x, Block* b, bool& neg) {
    neg = x->op == Op::FNeg;
    if (neg && single(x, b))
      x = x->args[0];
    return x->op == Op::FMul && single(x, b) ? x : nullptr;
  }
  // -x before instruction k of b
  Inst* negate(Inst* x, Block* b, u32& k) {
    if (x->op == Op::FNeg)
      return x->args[0];
    if (isC(x))
      return constBefore(b->insts[k++], x->imm ^ (i64)(1ull << (floatBits(x->ty) - 1)), x->ty);
    Inst* n = insertAt(b, k, Op::FNeg, x->ty, b->insts[k]->loc);
    addArg(n, x);
    k++;
    return n;
  }
  // a scalar accumulator s = s + x * y, i the phi's value from the latch,
  // stays unfused where the CPU model's multiply-add is slower than its add:
  // the loop waits on the add, the product runs ahead (GCC's avoid-fma-max-bits)
  bool carried(Inst* i, Inst* c) {
    if (M.latFMA <= M.latFAdd || isVecTy(i->ty) || c->op != Op::Phi)
      return false;
    for (Inst* a : c->args)
      if (a == i)
        return true;
    return false;
  }
  void contract() {
    for (Block* b : f->blocks)
      for (u32 k = 0; k < b->insts.n; k++) {
        Inst* i = b->insts[k];
        if (i->dead || (i->op != Op::FAdd && i->op != Op::FSub) || !fusable(i->ty))
          continue;
        bool sub = i->op == Op::FSub, neg;
        for (u32 j = 0; j < 2; j++) {
          Inst* m = product(i->args[j], b, neg);
          if (!m)
            continue;
          Inst *x = m->args[0], *y = m->args[1], *c = i->args[1 - j];
          if (carried(i, c))
            break;
          if (neg != (sub && j == 1)) {
            if (isC(y) || y->op == Op::FNeg)
              std::swap(x, y);
            x = negate(x, b, k);
          }
          if (sub && j == 0)
            c = negate(c, b, k);
          for (Inst* a : i->args)
            removeUser(a, i);
          i->args.clear();
          i->op = Op::FMA;
          i->aux = !isVecTy(i->ty) && !hasFMA(M.features, i->ty);
          addArg(i, x);
          addArg(i, y);
          addArg(i, c);
          changed = true;
          break;
        }
      }
  }

  // -Os and -O1 leave out what copies code for speed: vector loops (with their
  // scalar remainders), unrolling that grows, rotation, DFA path copies
  void run() {
    fixpoint();
    if (!lean())
      vectorize(M, f);
    // unrolled code simplified may decide further loops (-Os: those that
    // shrink, unroll())
    for (u32 round = 0; round < 4; round++) {
      bool any = unrollLoops();
      irCleanup(f);
      fixpoint();
      if (!any)
        break;
    }
    if (!lean()) {
      rotateLoops();
      irCleanup(f);
      fixpoint();
      if (promoteLoops()) {
        irCleanup(f);
        fixpoint();
      }
      if (unswitchLoops()) {
        irCleanup(f);
        fixpoint();
      }
      if (unrollRuntime(M, f)) {
        irCleanup(f);
        fixpoint();
      }
    }
    strengthReduce();
    irCleanup(f);
    fixpoint();
    if (reassociateByRank()) {
      irCleanup(f);
      fixpoint();
    }
    if (!lean() && dfaThread()) {
      irCleanup(f);
      fixpoint();
    }
    // branches decided by ranges known on edges, once range compares and
    // the DFA paths have their shape
    if (!lean()) {
      threadBudget = -1;
      changed = false;
      thread();
      if (changed) {
        irCleanup(f);
        fixpoint();
      }
    }
    loads();
    irCleanup(f);
    if (loadPRE()) {
      irCleanup(f);
      fixpoint();
    }
    if (!lean() && replaceArrayRefs()) {
      irCleanup(f);
      fixpoint();
    }
    deadStores();
    for (Block* b : f->blocks) {
      combineLoads(b);
      combineStores(b);
      combineConstStores(b);
    }
    irCleanup(f);
    if (narrowCompares() | narrowDivisions()) {
      narrow();
      irCleanup(f);
    }
    if ((M.features & FT_PREFETCH) && !M.size && M.level >= 3 && prefetchLoops())
      irCleanup(f);
    // as GCC, from -O2 on (its widening_mul pass)
    if (M.contract && M.level >= 2) {
      contract();
      irCleanup(f);
    }
    splitCritical();
    irCleanup(f);
  }
};

}  // namespace

// after the generic expansion (-O1): its shifts, masks and constants
// simplified, shared and narrowed like the optimizer's own code; the
// address induction variables by the target's address modes
void tidyExpanded(IRModule& m, IRFunc* f, u32 level) {
  if (!level)
    return;
  Opt o(m, f);
  o.expanded = true;
  o.tidy();
  irCleanup(f);
  if (o.reduceIVs()) {
    irCleanup(f);
    o.tidy();
    irCleanup(f);
  }
  if ((m.features & FT_CLOOP) && o.countedLoops()) {
    irCleanup(f);
    o.tidy();
    irCleanup(f);
  }
  if (o.lftr()) {
    irCleanup(f);
    o.tidy();
    irCleanup(f);
  }
  if (m.balance && level >= 2 && !m.size && o.balanceSums())
    irCleanup(f);
  if (o.placeSteps())
    irCleanup(f);
  o.sinkFromLoops();
  o.preheaders();
  if (o.hoistInvariants())
    irCleanup(f);
  // the edge blocks kept for slot ends are bypassed where they are empty now
  Vec<u8> emptied;
  if (colorSlots(f, emptied)) {
    o.forward(&emptied);
    irCleanup(f);
  }
  o.layout();
  o.sinkCompares();
}

void optimize(IRModule& m, IRFunc* f, u32 level) {
  if (!level)
    return;
  Opt o(m, f);
  o.run();
}

// Stack slot coloring (LLVM's StackColoring): a slot is live from each use
// of its address (through address arithmetic: a load, store, call, any
// effect) forward to its SlotEnd markers, a dataflow over the CFG; a slot
// whose address only loads and stores use also only up to its last use.
// Slots live at one point interfere (Chaitin et al., "Register allocation
// via coloring", 1981), colored greedily, the largest slot first.
bool colorSlots(IRFunc* f, Vec<u8>& emptied) {
  u32 ns = f->slots.n, nb = f->blocks.n;
  Vec<Inst*> addrs, work, occs;
  for (Block* b : f->blocks)
    for (Inst* i : b->insts)
      if (!i->dead && i->op == Op::Slot && f->slots[(u32)i->imm].size)
        addrs.push(i);
  msort(addrs, [](Inst* a, Inst* b) { return a->imm < b->imm; });
  // candidates by slot (those with uses), whether their address escapes,
  // and by instruction the chain of the candidates whose address it uses,
  // (candidate, next) in link
  Vec<i32> cand;
  cand.resize(ns);
  cand.fill(-1);
  Vec<u32> slot, stamp, head;
  Vec<u8> esc;
  stamp.resize(f->nextId);
  stamp.fill(0);
  head.resize(f->nextId);
  head.fill(0);
  Vec<std::pair<u32, u32>> link;
  link.add();
  for (u32 k = 0; k < addrs.n; k++) {
    u32 s = (u32)addrs[k]->imm, mark = s + 1;
    stamp[addrs[k]->id] = mark;
    work.push(addrs[k]);
    while (work.n) {
      Inst* x = work.back();
      work.pop();
      for (Inst* u : x->users) {
        if (u->dead || u->op == Op::DbgValue || stamp[u->id] == mark)
          continue;
        stamp[u->id] = mark;
        if (isPure(u) && u->op != Op::Load && u->op != Op::VLoad)
          work.push(u);
        else
          occs.push(u);
      }
    }
    if ((k + 1 < addrs.n && addrs[k + 1]->imm == (i64)s) || !occs.n)
      continue;
    cand[s] = (i32)slot.n;
    slot.push(s);
    esc.push((u8)0);
    for (Inst* u : occs) {
      Op o = u->op;
      bool access = o == Op::Load || o == Op::VLoad || o == Op::Prefetch || o == Op::Store || o == Op::VStore;
      for (u32 j = 1; j < u->args.n; j++)
        access &= stamp[u->args[j]->id] != mark;
      esc.back() |= !access;
      link.push(std::make_pair(slot.n - 1, head[u->id]));
      head[u->id] = link.n - 1;
    }
    occs.clear();
  }
  Vec<u32> to;
  to.resize(ns);
  for (u32 s = 0; s < ns; s++)
    to[s] = s;
  // without candidates nothing interferes
  auto color = [&]() {
    u32 n = slot.n, W = (n + 63) / 64;
    auto on = [](u64* v, u32 c) { v[c / 64] |= 1ull << (c % 64); };
    auto off = [](u64* v, u32 c) { v[c / 64] &= ~(1ull << (c % 64)); };
    auto has = [](const u64* v, u32 c) { return (v[c / 64] >> (c % 64) & 1) != 0; };
    auto events = [&](Block* b, auto fn) {
      for (Inst* i : b->insts) {
        if (i->dead)
          continue;
        if (i->op == Op::SlotEnd && cand[(u32)i->imm] >= 0)
          fn((u32)cand[(u32)i->imm], true);
        for (u32 l = head[i->id]; l; l = link[l].second)
          fn(link[l].first, false);
      }
    };
    // per block the candidates it makes live and those it ends; live in and
    // out forward to the fixpoint, and backward the blocks from which a use
    // follows, which limit those that do not escape
    Vec<u64> gen, kill, in, out, use, escs, row, live;
    gen.resize(nb * W);
    kill.resize(nb * W);
    in.resize(nb * W);
    out.resize(nb * W);
    use.resize(nb * W);
    escs.resize(W);
    for (u32 c = 0; c < n; c++)
      if (esc[c])
        on(escs.p, c);
    for (u32 k = 0; k < nb; k++) {
      Block* b = f->blocks[k];
      b->id = k;
      u64 *g = &gen[k * W], *e = &kill[k * W];
      events(b, [&](u32 c, bool end) {
        on(end ? e : g, c);
        off(end ? g : e, c);
        if (!end)
          on(&use[k * W], c);
      });
    }
    for (bool again = true; again;) {
      again = false;
      for (Block* b : f->blocks) {
        u32 at = b->id * W;
        for (u32 w = 0; w < W; w++) {
          for (Block* p : b->preds)
            in[at + w] |= out[p->id * W + w];
          u64 o = gen[at + w] | (in[at + w] & ~kill[at + w]), u = use[at + w];
          for (Block* s : b->succs)
            u |= use[s->id * W + w];
          again |= o != out[at + w] || u != use[at + w];
          out[at + w] = o;
          use[at + w] = u;
        }
      }
    }
    // interference: what is live where a candidate becomes live
    row.resize(n * W);
    live.resize(W);
    for (Block* b : f->blocks) {
      u64* m = &use[b->id * W];
      for (u32 w = 0; w < W; w++) {
        m[w] |= escs[w];
        live[w] = in[b->id * W + w] & m[w];
      }
      for (u32 w = 0; w < W; w++)
        for (u64 x = live[w]; x; x &= x - 1)
          for (u32 v = 0; v < W; v++)
            row[(w * 64 + (u32)__builtin_ctzll(x)) * W + v] |= live[v];
      events(b, [&](u32 c, bool end) {
        if (end) {
          off(live.p, c);
        } else if (!has(live.p, c)) {
          for (u32 w = 0; w < W; w++)
            row[c * W + w] |= live[w];
          on(live.p, c);
        }
      });
    }
    Vec<u32> order, rep;
    for (u32 c = 0; c < n; c++)
      order.push(c);
    msort(order, [&](u32 a, u32 b) { return f->slots[slot[a]].size > f->slots[slot[b]].size; });
    // a color's members and what interferes with them
    Vec<u64> mem, crow;
    for (u32 c : order) {
      u32 k = 0;
      for (; k < rep.n; k++) {
        bool clash = has(&crow[k * W], c);
        for (u32 w = 0; w < W && !clash; w++)
          clash = (row[c * W + w] & mem[k * W + w]) != 0;
        if (!clash)
          break;
      }
      if (k == rep.n) {
        rep.push(slot[c]);
        mem.resize(rep.n * W);
        crow.resize(rep.n * W);
      }
      on(&mem[k * W], c);
      for (u32 w = 0; w < W; w++)
        crow[k * W + w] |= row[c * W + w];
      Slot &r = f->slots[rep[k]], &s = f->slots[slot[c]];
      if (rep[k] == slot[c])
        continue;
      to[slot[c]] = rep[k];
      r.align = r.align > s.align ? r.align : s.align;
      s = Slot{0, 1};
    }
  };
  if (slot.n)
    color();
  // slots nothing uses need no memory
  for (u32 s = 0; s < ns; s++)
    if (cand[s] < 0)
      f->slots[s] = Slot{0, 1};
  for (DbgVar& v : f->dbgVars)
    if (v.slot >= 0)
      v.slot = cand[v.slot] < 0 ? -1 : (i32)to[v.slot];
  // the blocks that lose ends, by id
  bool any = false;
  emptied.resize(nb);
  emptied.fill(0);
  for (u32 j = 0; j < nb; j++) {
    Block* b = f->blocks[j];
    b->id = j;
    u32 k = 0;
    for (Inst* i : b->insts) {
      if (i->op == Op::Slot)
        i->imm = to[(u32)i->imm];
      if (i->op != Op::SlotEnd)
        b->insts[k++] = i;
    }
    emptied[j] = k < b->insts.n;
    any |= k < b->insts.n;
    b->insts.resize(k);
  }
  return any;
}
