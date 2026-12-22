// rivr - affine induction-variable analysis and alias disambiguation helpers
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "scev.h"

#ifndef RIVR_NOINLINE
#if defined(__GNUC__) && !defined(__clang__)
#define RIVR_NOINLINE __attribute__((noinline, noclone))
#elif defined(__GNUC__)
#define RIVR_NOINLINE __attribute__((noinline))
#else
#define RIVR_NOINLINE
#endif
#endif

static bool isConst(const Inst* i) { return i->op == Op::Const; }

bool sameAddr(Inst* a, Inst* b) {
  return a == b || (fixedAddr(a) && a->op == b->op && a->imm == b->imm && a->aux == b->aux && a->ty == b->ty);
}

bool constScale(const Inst* e, Inst*& inner, i64& fac, u32 maxSh, bool commMul, bool maskSh) {
  if ((e->op != Op::Shl && e->op != Op::Mul) || e->args.n != 2)
    return false;
  Inst *a = e->args[0], *b = e->args[1];
  if (commMul && e->op == Op::Mul && isConst(a))
    std::swap(a, b);
  if (!isConst(b) || (!maskSh && e->op == Op::Shl && (u64)b->imm >= maxSh))
    return false;
  inner = a;
  fac = e->op == Op::Shl ? (i64)(1ull << (maskSh ? (b->imm & 31) : b->imm)) : b->imm;
  return true;
}

RIVR_NOINLINE Inst* peelConst(Inst* x, i64& off) {
  for (u32 d = 0; d < 8 && x->op == Op::Add; d++)
    if (isConst(x->args[1])) {
      i64 n;
      if (__builtin_add_overflow(off, x->args[1]->imm, &n))
        break;
      off = n;
      x = x->args[0];
    } else if (isConst(x->args[0])) {
      i64 n;
      if (__builtin_add_overflow(off, x->args[0]->imm, &n))
        break;
      off = n;
      x = x->args[1];
    } else
      break;
  return x;
}

RIVR_NOINLINE ScaledAddr decomposeScaledAddr(Inst* a, bool allowUnscaled) {
  ScaledAddr r;
  a = peelConst(a, r.off);
  if (a->op == Op::Add) {
    u32 s = a->args[0]->op == Op::Shl && a->args[1]->op != Op::Shl ? 1 : 0;
    Inst *b = a->args[s], *ix = a->args[1 - s];
    u32 sh = 0;
    i64 extra = 0;
    bool ok = !allowUnscaled || (r.off >= -(1ll << 28) && r.off <= (1ll << 28));
    for (u32 d = 0; d < 4 && ok; d++)
      if (ix->op == Op::Shl && isConst(ix->args[1]) && ix->args[1]->imm >= 0 && sh + ix->args[1]->imm <= 8) {
        sh += (u32)ix->args[1]->imm;
        i64 c = 0;
        ix = peelConst(ix->args[0], c);
        if (allowUnscaled && (c < -(1ll << 20) || c > (1ll << 20))) {
          ok = false;
          break;
        }
        i64 term = (i64)((u64)c << sh), nextExtra;
        if (__builtin_add_overflow(extra, term, &nextExtra)) {
          ok = false;
          break;
        }
        extra = nextExtra;
      } else
        break;
    if (ok && !sh && allowUnscaled) {
      i64 c = 0;
      ix = peelConst(ix, c);
      if (c < -(1ll << 20) || c > (1ll << 20) || __builtin_add_overflow(extra, c, &extra))
        ok = false;
    }
    if (ok && (sh || allowUnscaled)) {
      i64 totalOff;
      if (!__builtin_add_overflow(r.off, extra, &totalOff)) {
        r.base = b;
        r.idx = ix;
        r.sh = sh;
        r.off = totalOff;
        return r;
      }
    }
  }
  r.base = a;
  return r;
}

namespace {

enum AffineFlags : u8 {
  AF_NONE = 0,
  AF_ALLOW_BASE = 1 << 0,      // allow at most one invariant base with s == 1
  AF_CHECK_OVERFLOW = 1 << 1,  // bound |s| <= 1<<24, |fac| < 1<<16, overflow-check offset
  AF_COMM_MUL = 1 << 2,        // allow Const * x as well as x * Const
  AF_ALLOW_NEG = 1 << 3,       // allow unary Op::Neg
  AF_SINGLE_IV = 1 << 4,       // iv may appear at most once
  AF_INLOOP_ONLY = 1 << 5,     // only descend into in-loop expressions
};

struct AffineSpec {
  Inst* iv = nullptr;
  Inst* step = nullptr;
  const Vec<u8>* inLoop = nullptr;
  bool (*pred)(Inst*, void*) = nullptr;  // inLoop (AF_INLOOP_ONLY) or invariant (!AF_INLOOP_ONLY)
  void* ctx = nullptr;
  Vec<SymTerm>* sym = nullptr;
  Vec<u8>* role = nullptr;
  u32 maxSh = 0;
  u8 flags = AF_NONE;

  RIVR_NOINLINE bool isInvariant(Inst* e) const {
    if (pred)
      return (flags & AF_INLOOP_ONLY) ? !pred(e, ctx) : pred(e, ctx);
    return inLoop && !(*inLoop)[e->bb->id];
  }
};

RIVR_NOINLINE static bool affineRec(const AffineSpec& sp, Inst* e, i64 s, Affine& out, u32 rem) {
  if ((sp.flags & AF_CHECK_OVERFLOW) && (s > (1 << 24) || s < -(1 << 24)))
    return false;
  if (e == sp.iv) {
    if ((sp.flags & AF_SINGLE_IV) && out.scale)
      return false;
    out.scale = (i64)((u64)out.scale + (u64)s);
    return true;
  }
  if (sp.step && e == sp.step) {
    out.scale = (i64)((u64)out.scale + (u64)s);
    if (isConst(sp.step->args[1])) {
      out.offset = (i64)((u64)out.offset + (u64)s * (u64)sp.step->args[1]->imm);
      return true;
    }
    if (!sp.sym)
      return false;
    sp.sym->push(SymTerm{sp.step->args[1], s});
    return true;
  }
  if (isConst(e)) {
    if (isFloatTy(e->ty) || ((sp.flags & AF_CHECK_OVERFLOW) && e->ty != IT_W))
      return false;
    if (sp.flags & AF_CHECK_OVERFLOW) {
      i64 p;
      if (__builtin_mul_overflow(s, e->imm, &p) || __builtin_add_overflow(out.offset, p, &out.offset))
        return false;
    } else
      out.offset = (i64)((u64)out.offset + (u64)s * (u64)e->imm);
    out.extra = true;
    return true;
  }
  if (sp.flags & AF_ALLOW_BASE) {
    bool inv = sp.pred ? sp.isInvariant(e) : (e->ty == IT_W && (fixedAddr(e) || sp.isInvariant(e)));
    if (inv) {
      bool neg = s == -1 && (sp.flags & AF_ALLOW_NEG);
      if ((s != 1 && !neg) || out.base)
        return false;
      out.base = e;
      out.neg = neg;
      return true;
    }
  } else if (sp.sym && e->ty == IT_W && sp.isInvariant(e)) {
    sp.sym->push(SymTerm{e, s});
    out.extra = true;
    return true;
  }
  if (!rem || ((sp.flags & AF_INLOOP_ONLY) && sp.isInvariant(e)))
    return false;
  if (!(sp.flags & AF_SINGLE_IV) && e->ty != IT_W)
    return false;
  bool ok = false;
  if (e->op == Op::Neg && (sp.flags & AF_ALLOW_NEG)) {
    ok = affineRec(sp, e->args[0], (i64)(0 - (u64)s), out, rem - 1);
  } else if (e->args.n == 2 && (e->op == Op::Add || e->op == Op::Sub)) {
    i64 s2 = e->op == Op::Add ? s : (i64)(0 - (u64)s);
    ok = affineRec(sp, e->args[0], s, out, rem - 1) && affineRec(sp, e->args[1], s2, out, rem - 1);
  } else if (sp.maxSh) {
    Inst* inner;
    i64 fac;
    if (constScale(e, inner, fac, sp.maxSh, (sp.flags & AF_COMM_MUL) != 0) &&
        (!(sp.flags & AF_CHECK_OVERFLOW) || e->op == Op::Shl || (fac > -(1 << 16) && fac < (1 << 16))))
      ok = affineRec(sp, inner, (i64)((u64)s * (u64)fac), out, rem - 1);
  }
  if (ok && sp.role && (*sp.role)[e->id] != 3)
    (*sp.role)[e->id] = 2;
  return ok;
}

}  // namespace

bool decomposeAffine(Inst* e, Inst* iv, const Vec<u8>& inLoop, Affine& out, u32 maxDepth) {
  out = Affine{nullptr, iv, 0, 0, 0, false};
  AffineSpec sp;
  sp.iv = iv;
  sp.inLoop = &inLoop;
  sp.maxSh = 16;
  sp.flags = AF_ALLOW_BASE | AF_CHECK_OVERFLOW | AF_COMM_MUL;
  return affineRec(sp, e, 1, out, maxDepth + 1);
}

bool decomposeLinear(Inst* e, Inst* iv, Inst* step, Affine& out, const Vec<u8>* inLoop, Vec<SymTerm>* sym, u32 depth) {
  out = Affine{nullptr, iv, 0, 0, 0, false};
  if (depth > 6)
    return false;
  AffineSpec sp;
  sp.iv = iv;
  sp.step = step;
  sp.inLoop = inLoop;
  sp.sym = sym;
  sp.maxSh = 32;
  return affineRec(sp, e, 1, out, 7 - depth);
}

bool decomposeIVTerm(Inst* e, Inst* iv, Inst* step, const Vec<u8>& inLoop, Affine& out, Vec<SymTerm>& sym) {
  sym.clear();
  if (!decomposeLinear(e, iv, step, out, &inLoop, &sym) || out.scale <= 0)
    return false;
  msort(sym, [](const SymTerm& a, const SymTerm& b) { return a.v->id < b.v->id; });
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

bool decomposeStridedIndex(Inst* t, Inst* iv, bool (*inLoop)(Inst*, void*), void* ctx, Affine& out, Vec<u8>* role, u32 depth) {
  out = Affine{nullptr, iv, 0, 0, 0, false};
  AffineSpec sp;
  sp.iv = iv;
  sp.pred = inLoop;
  sp.ctx = ctx;
  sp.role = role;
  sp.maxSh = 9;
  sp.flags = AF_COMM_MUL | AF_INLOOP_ONLY;
  return affineRec(sp, t, 1, out, depth);
}

bool decomposeUnitIndex(Inst* t, Inst* iv, i32 sign, bool (*isInv)(Inst*, void*), void* ctx, Affine& out, Vec<u8>* role, u32 depth) {
  out = Affine{nullptr, iv, 0, 0, 0, false};
  AffineSpec sp;
  sp.iv = iv;
  sp.pred = isInv;
  sp.ctx = ctx;
  sp.role = role;
  sp.flags = AF_ALLOW_BASE | AF_ALLOW_NEG | AF_SINGLE_IV;
  return affineRec(sp, t, sign, out, depth);
}

static bool isExt(const Inst* x) { return x->op == Op::SExt || x->op == Op::ZExt; }

bool addRec(Inst* iv, Inst* next, AddRec& r, bool exts) {
  Inst* add = exts && isExt(next) ? next->args[0] : next;
  if (iv->dead || iv->op != Op::Phi || iv->ty != IT_W || add->op != Op::Add || add->ty != IT_W || add->args[0] != iv)
    return false;
  r = AddRec{iv, next, add, add == next ? nullptr : next, add->args[1]};
  return true;
}

bool addRec(Inst* iv, u32 pk, AddRec& r, bool exts) {
  if (iv->dead || iv->op != Op::Phi || iv->args.n < 2)
    return false;
  Inst* next = iv->args[!pk];
  for (u32 k = 0; k < iv->args.n; k++)
    if (k != pk && iv->args[k] != next)
      return false;
  return addRec(iv, next, r, exts);
}

bool loopTest(Block* T, bool cont, LoopTest& t) {
  Inst *br = T->term(), *c = br && br->op == Op::CondBr ? br->args[0] : nullptr;
  if (!c || c->args.n != 2 || br->tgt[0] == br->tgt[1])
    return false;
  bool lt = c->op == Op::LtS || c->op == Op::LtU, le = c->op == Op::LeS || c->op == Op::LeU;
  if (!lt && !le && c->op != (cont ? Op::Ne : Op::Eq))
    return false;
  // not a < b: b <= a
  bool swap = !cont && (lt || le);
  t = LoopTest{T, br->tgt[cont], c, c->args[swap], c->args[!swap], lt == cont ? LoopTest::LT : LoopTest::LE, cont};
  if (!lt && !le)
    t.rel = LoopTest::NE;
  return true;
}

bool loopTest(Block* T, const Vec<u8>& in, LoopTest& t) {
  Inst* br = T->term();
  return br && br->op == Op::CondBr && in[br->tgt[0]->id] != in[br->tgt[1]->id] && loopTest(T, in[br->tgt[0]->id] != 0, t);
}

bool headerTest(Block* H, LoopTest& t, i64* off, Inst** ext) {
  if (H->preds.n < 2 || !loopTest(H, true, t) || t.rel != LoopTest::LT || t.cmp->bb != H)
    return false;
  if (off && t.a->bb == H && t.a->op != Op::Phi) {
    if (t.a->op == Op::SExt || t.a->op == Op::ZExt) {
      *ext = t.a;
      t.a = t.a->args[0];
    }
    if (t.a->op == Op::Add && t.a->args[1]->op == Op::Const && t.a->args[1]->imm >= 0) {
      *off = t.a->args[1]->imm;
      t.a = t.a->args[0];
    }
  }
  return !t.a->dead && t.a->bb == H && t.a->op == Op::Phi && t.a->ty == IT_W;
}

bool counted(const LoopTest& t, Block* H, u32 lk, Counted& c, bool exts) {
  c.t = t;
  for (u32 k = 0; k < 2; k++) {
    c.x = k ? t.b : t.a;
    c.n = k ? t.a : t.b;
    c.down = k;
    Inst* x = isExt(c.x) ? c.x->args[0] : c.x;
    c.post = x->op == Op::Add;
    Inst* q = c.post ? x->args[0] : x;
    if (q->op == Op::Phi && q->bb == H && addRec(q, q->args[lk], c.r, exts) && (!c.post || x == c.r.add))
      return true;
  }
  return false;
}

bool constTrips(i64 i0, i64 step, i64 n, LoopTest::Rel rel, bool down, bool sign, u32 bits, bool post, u64& trips) {
  // the order as that of signed values (unsigned ones biased), downwards as upwards from the other end
  u32 sh = 64 - bits;
  u64 bias = sign ? 0 : 1ull << 63;
  i64 a = (i64)((u64)i0 << sh ^ bias) >> sh, b = (i64)((u64)n << sh ^ bias) >> sh, hi = INT64_MAX >> sh;
  if (rel == LoopTest::NE ? step < 0 : down) {
    a = ~a;
    b = ~b;
    step = (i64)(0 - (u64)step);
  }
  if (step <= 0 || (post && a > hi - step) || (rel == LoopTest::LE && b == hi))
    return false;
  a += post ? step : 0;
  b += rel == LoopTest::LE;
  trips = post;
  // no iteration; x != n is reached by steps of one, also around the end (modulo 2^bits)
  if (b < a && (rel != LoopTest::NE || step != 1))
    return rel != LoopTest::NE;
  u64 d = ((u64)b - (u64)a) << sh >> sh, k = d / (u64)step, r = d % (u64)step;
  // the last step goes beyond n
  if (r && (rel == LoopTest::NE || (u64)step - r > (u64)hi - (u64)b))
    return false;
  return !__builtin_add_overflow(k + (r != 0), (u64)post, &trips);
}

i64 loopStride(Inst* x, Block* H, const Vec<u8>& inLoop) {
  i64 scale = 1;
  Inst* t = x;
  if (t->op == Op::Add) {
    Inst *a = t->args[0], *b = t->args[1];
    if (!inLoop[a->bb->id])
      t = b;
    else if (!inLoop[b->bb->id])
      t = a;
    else
      return 0;
    Inst* inner;
    if (constScale(t, inner, scale, 32, false, true))
      t = inner;
    if (isExt(t) && t->imm == 32)
      t = t->args[0];
  }
  if (t->op != Op::Phi || t->bb != H)
    return 0;
  i64 step = 0;
  for (u32 k = 0; k < t->args.n; k++) {
    AddRec r;
    if (!inLoop[t->args[k]->bb->id])
      continue;
    if (!addRec(t, t->args[k], r, true) || (r.ext && r.ext->imm != 32) || !r.konst() || !r.step->imm || (step && step != r.step->imm))
      return 0;
    step = r.step->imm;
  }
  i64 prod = 0;
  return step && !__builtin_mul_overflow(step, scale, &prod) ? prod : 0;
}

RIVR_NOINLINE bool noSlotRef(Inst* x) {
  Vec<Inst*> work, seen;
  work.push(x);
  while (work.n) {
    Inst* v = work.back();
    work.pop();
    if (v->op == Op::Slot || v->op == Op::Load || v->op == Op::VLoad || v->op == Op::CallRes ||
        v->op == Op::Fp || isMemBarrier(v->op))
      return false;
    if (v->op == Op::Const || v->op == Op::Arg || v->op == Op::Global || v->op == Op::Func)
      continue;
    bool dup = false;
    for (Inst* s2 : seen)
      dup |= s2 == v;
    if (dup)
      continue;
    if (seen.n >= 64)
      return false;
    seen.push(v);
    for (Inst* a : v->args)
      work.push(a);
  }
  return true;
}

RIVR_NOINLINE bool derivedFromArg(Inst* a, u32 depth) {
  if (depth >= 16)
    return false;
  if (a->op == Op::Arg)
    return true;
  if (a->op == Op::Phi && a->args.n == 2)
    for (u32 k = 0; k < 2; k++) {
      Inst* step = a->args[k];
      if (step->op == Op::Add && step->args[0] == a && isConst(step->args[1]))
        return derivedFromArg(a->args[1 - k], depth + 1);
    }
  if (a->op == Op::Sub)
    return noSlotRef(a->args[1]) && derivedFromArg(a->args[0], depth + 1);
  if (a->op == Op::Add && a->args[0] != a->args[1])
    return (noSlotRef(a->args[1]) && derivedFromArg(a->args[0], depth + 1)) ||
           (noSlotRef(a->args[0]) && derivedFromArg(a->args[1], depth + 1));
  return false;
}

RIVR_NOINLINE bool mayAliasBase(const IRModule& M, Inst* a, Inst* b, bool bReadOnlyOk) {
  Inst *oa = addrObject(a), *ob = addrObject(b);
  if (bReadOnlyOk && readOnlyObject(M, ob))
    return false;
  if (distinctObjects(oa, ob))
    return false;
  if ((oa && oa->op == Op::Slot && derivedFromArg(b)) || (ob && ob->op == Op::Slot && derivedFromArg(a)))
    return false;
  return !restrictApart(M, a, b);
}

RIVR_NOINLINE u64 pow2Align(Inst* x, u32 depth) {
  if (!depth)
    return 1;
  if (isConst(x)) {
    u64 v = (u64)x->imm;
    u64 a = v ? (v & -v) : 64;
    return a > 64 ? 64 : a;
  }
  if (x->op == Op::Shl && isConst(x->args[1]) && x->args[1]->imm >= 0 && x->args[1]->imm < 64) {
    u64 s = (u32)x->args[1]->imm >= 6 ? 64 : (1ull << (u32)x->args[1]->imm);
    u64 p = s * pow2Align(x->args[0], depth - 1);
    return p > 64 ? 64 : p;
  }
  if (x->op == Op::Mul) {
    u64 p = pow2Align(x->args[0], depth - 1) * pow2Align(x->args[1], depth - 1);
    return p > 64 ? 64 : p;
  }
  if (x->op == Op::Add || x->op == Op::Sub) {
    u64 a = pow2Align(x->args[0], depth - 1), b = pow2Align(x->args[1], depth - 1);
    return a < b ? a : b;
  }
  return 1;
}

RIVR_NOINLINE void modAddrInfo(Inst* p, Block* B, Inst*& root, i64& modOff, u64& align, u32 depth) {
  while (depth--) {
    p = peelConst(p, modOff);
    if (p->op == Op::Add) {
      u64 a0 = pow2Align(p->args[0]), a1 = pow2Align(p->args[1]);
      if (a1 >= 16) {
        if (a1 < align)
          align = a1;
        p = p->args[0];
        continue;
      }
      if (a0 >= 16) {
        if (a0 < align)
          align = a0;
        p = p->args[1];
        continue;
      }
      ScaledAddr ad = decomposeScaledAddr(p);
      if (ad.sh && ad.idx) {
        u64 g = (1ull << ad.sh) * pow2Align(ad.idx);
        if (g >= 16) {
          i64 next;
          if (__builtin_add_overflow(modOff, ad.off, &next))
            break;
          if (g < align)
            align = g;
          modOff = next;
          p = ad.base;
          continue;
        }
      }
    }
    if (B && p->op == Op::Phi && p->bb == B && p->args.n == 2) {
      bool step = false;
      for (u32 k = 0; k < 2; k++) {
        Inst* arg = p->args[k];
        if (arg->op == Op::Add && (arg->args[0] == p || arg->args[1] == p)) {
          Inst* st = arg->args[0] == p ? arg->args[1] : arg->args[0];
          u64 g = pow2Align(st);
          if (g >= 16) {
            if (g < align)
              align = g;
            p = p->args[1 - k];
            step = true;
            break;
          }
        }
      }
      if (step)
        continue;
    }
    break;
  }
  root = p;
}

bool mayAliasBlock(const IRModule& M, Block* B, Inst* a, u32 szA, u8 tcA, Inst* b, u32 szB, u8 tcB) {
  ScaledAddr da = decomposeScaledAddr(a), db = decomposeScaledAddr(b);
  if (sameObject(da.base, db.base) && da.idx == db.idx && da.sh == db.sh)
    return constOffsetsOverlap(M, da.off, szA, db.off, szB);
  Inst *ra = nullptr, *rb = nullptr;
  i64 oa = 0, ob = 0;
  u64 ga = 64, gb = 64;
  modAddrInfo(a, B, ra, oa, ga);
  modAddrInfo(b, B, rb, ob, gb);
  if (isObject(ra) && isObject(rb) && !sameObject(ra, rb))
    return false;
  u64 g = ga < gb ? ga : gb;
  i64 diff = 0;
  if (sameObject(ra, rb) && !__builtin_sub_overflow(oa, ob, &diff) && modDisjoint(diff, g, szA, szB))
    return false;
  if (!mayAliasBase(M, a, b))
    return false;
  return classesAlias(M, tcA, tcB);
}
