// rivr - SSA optimizations: loops, unrolling, rotation, LICM, IVs and promotion
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "opt.h"

namespace {
struct GenMark {
  Vec<u32> mark;
  u32 gen = 0;
  u32 bump(u32 n) {
    if (mark.n < n)
      mark.resize(n);
    if (++gen == 0) {
      mark.fill(0);
      gen = 1;
    }
    return gen;
  }
  bool has(u32 id) const { return id < mark.n && mark[id] == gen; }
  void trim() {
    if ((size_t)mark.cap * sizeof(u32) > 16384) {
      mark.reset();
      gen = 0;
    }
  }
  template <class F>
  bool collectLoop(u32 nblocks, Block* H, const Vec<Block*>& latches, Vec<Block*>& work, Vec<Block*>* out, F&& check) {
    bump(nblocks);
    mark[H->id] = gen;
    if (out) {
      out->clear();
      out->push(H);
    }
    work.clear();
    for (Block* l : latches)
      if (mark[l->id] != gen) {
        mark[l->id] = gen;
        work.push(l);
      }
    while (work.n) {
      Block* b = work.back();
      work.pop();
      if (!check(b))
        return false;
      if (out)
        out->push(b);
      for (Block* p : b->preds)
        if (mark[p->id] != gen) {
          mark[p->id] = gen;
          work.push(p);
        }
    }
    return true;
  }
};

template <class F>
struct ScopeExit {
  F fn;
  ~ScopeExit() { fn(); }
};
template <class F>
ScopeExit(F) -> ScopeExit<F>;

static bool hasInnerLoop(Opt& O, const Opt::Loop& L) {
  for (Block* b : L.blocks)
    if (b != L.H)
      for (Block* p : b->preds)
        if (L.in[p->id] && O.order[p->id] >= 0 && O.dominates(b, p))
          return true;
  return false;
}
}  // namespace

RIVR_NOINLINE bool Opt::extendedFrom(Inst* x, u32 b, bool sign, u32 depth) {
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
  case Op::And:
    if (depth && !sign && (extendedFrom(x->args[0], b, sign, depth - 1) || extendedFrom(x->args[1], b, sign, depth - 1)))
      return true;
    [[fallthrough]];
  case Op::Or:
  case Op::Xor: return depth && extendedFrom(x->args[0], b, sign, depth - 1) && extendedFrom(x->args[1], b, sign, depth - 1);
  case Op::Add:
  case Op::Sub: return depth && fitsIncrement(x, b, sign, depth - 1);
  default: return false;
  }
}

RIVR_NOINLINE bool Opt::below(Inst* c, bool truth, Inst* v, u32 b, bool sign, bool dec, u32 depth) {
  u32 nd = depth ? std::min(depth - 1, 2u) : 0;
  if (dec) {
    i64 minV = sign ? -(1ll << (b - 1)) : 0;
    if (truth) {
      bool okS = c->op == Op::LtS && (!c->imm || (sign ? (u32)c->imm >= b : (u32)c->imm > b));
      bool okU = c->op == Op::LtU && !sign && (!c->imm || (u32)c->imm >= b);
      if ((okS || okU) && c->args[1] == v && extendedFrom(c->args[0], b, sign, nd))
        return true;
      if (sign && c->op == Op::LeS && (!c->imm || (u32)c->imm >= b) && c->args[1] == v &&
          isC(c->args[0]) && c->args[0]->imm > minV && c->args[0]->imm < (1ll << (b - 1)))
        return true;
      if (!sign && c->op == Op::LeU && (!c->imm || (u32)c->imm >= b) && c->args[1] == v &&
          isC(c->args[0]) && c->args[0]->imm > 0)
        return true;
    } else {
      bool okS = c->op == Op::LeS && (!c->imm || (sign ? (u32)c->imm >= b : (u32)c->imm > b));
      bool okU = c->op == Op::LeU && !sign && (!c->imm || (u32)c->imm >= b);
      if ((okS || okU) && c->args[0] == v && extendedFrom(c->args[1], b, sign, nd))
        return true;
      if (sign && c->op == Op::LtS && (!c->imm || (u32)c->imm >= b) && c->args[0] == v &&
          isC(c->args[1]) && c->args[1]->imm > minV && c->args[1]->imm < (1ll << (b - 1)))
        return true;
      if (!sign && c->op == Op::LtU && (!c->imm || (u32)c->imm >= b) && c->args[0] == v &&
          isC(c->args[1]) && c->args[1]->imm > 0)
        return true;
    }
    if ((truth ? c->op == Op::Ne : c->op == Op::Eq) && isK(c->args[1], minV)) {
      Inst* x = c->args[0];
      if (x == v || ((u32)c->imm == b && v->op == (sign ? Op::SExt : Op::ZExt) && (u32)v->imm == b && x == v->args[0]))
        return true;
    }
    return false;
  }
  if (truth) {
    bool ok = c->op == Op::LtS ? (!c->imm || sign || (u32)c->imm > b) : (c->op == Op::LtU && !sign);
    if (ok && c->args[0] == v && extendedFrom(c->args[1], b, sign, nd))
      return true;
  }
  // An already extended counter can only overflow on increment at its maximum.
  if ((truth ? c->op == Op::Ne : c->op == Op::Eq) && isK(c->args[1], (i64)lowMask(b - sign))) {
    Inst* x = c->args[0];
    if (x == v || ((u32)c->imm == b && v->op == (sign ? Op::SExt : Op::ZExt) && (u32)v->imm == b && x == v->args[0]))
      return true;
  }
  if (!sign && isK(v, 0) && c->args.n == 2 && (truth ? c->op == Op::Ne : c->op == Op::Eq)) {
    Inst* n = isK(c->args[1], 0) ? c->args[0] : isK(c->args[0], 0) ? c->args[1]
                                                                   : nullptr;
    if (n && ((u32)c->imm == b || extendedFrom(n, b, false, nd)))
      return true;
  }
  return false;
}

// a branch on p < n (or p > lo when dec) with a b-bit bound dominates B:
// among the compares of p, or of what p extends
RIVR_NOINLINE bool Opt::guardedBelowBlk(Block* B, Inst* p, u32 b, bool sign, bool dec, u32 depth) {
  bool ext = (p->op == Op::SExt || p->op == Op::ZExt) && p->imm == b;
  for (Inst* v : {p, ext ? p->args[0] : nullptr})
    for (u32 k = 0; v && k < v->users.n; k++) {
      Inst* c = v->users[k];
      if (c->op != Op::LtS && c->op != Op::LtU && c->op != Op::LeS && c->op != Op::LeU && c->op != Op::Eq && c->op != Op::Ne)
        continue;
      for (Inst* t : c->users)
        for (u32 q = 0; q < 2 && t->op == Op::CondBr && t->tgt[0] != t->tgt[1]; q++)
          if (t->tgt[q]->preds.n == 1 && dominates(t->tgt[q], B) && below(c, !q, p, b, sign, dec, depth))
            return true;
    }
  return false;
}

RIVR_NOINLINE bool Opt::guardedBelow(Inst* x, Inst* p, u32 b, bool sign, bool dec, u32 depth) {
  return guardedBelowBlk(x->bb, p, b, sign, dec, depth);
}

// The branch controlling the edge, through single-predecessor blocks.
RIVR_NOINLINE static Inst* edgeTest(Block* blk, u32 k, bool& truth) {
  Block *to = blk, *p = blk->preds[k];
  for (;;) {
    Inst* t = p->term();
    if (!t)
      return nullptr;
    if (t->op == Op::CondBr && (t->tgt[0] == to) != (t->tgt[1] == to)) {
      truth = t->tgt[0] == to;
      return t->args[0];
    }
    if (p == blk || t->op != Op::Br || p->preds.n != 1)
      return nullptr;
    to = p;
    p = p->preds[0];
  }
}

RIVR_NOINLINE bool Opt::edgeBelow(Block* blk, u32 k, Inst* v, u32 b, bool sign, bool dec, u32 depth) {
  bool truth;
  Inst* c = edgeTest(blk, k, truth);
  return c && below(c, truth, v, b, sign, dec, depth);
}

// If p < limit guards p + 1, or p + 1 < limit guards the backedge,
// the phi stays within max(seed, limit). Leave room for the increment
// even when the test or the update is narrower than a word.
RIVR_NOINLINE u32 Opt::inductionWidth(Inst* p) {
  u32 W = M.wordBits;
  if (p->args.n != 2 || p->bb->preds.n != 2)
    return W;
  auto bound = [&](Inst* v) { return boundsOf(v).u; };
  for (u32 k = 0; k < 2; k++) {
    u32 room = W;
    auto peel = [&](Inst* v) {
      if (v->op != Op::ZExt && v->op != Op::SExt)
        return v;
      room = std::min(room, (u32)v->imm - (v->op == Op::SExt));
      return v->args[0];
    };
    Inst *next = p->args[k], *add = peel(next);
    if (add->op != Op::Add || add->args[0] != p || !isK(add->args[1], 1))
      continue;
    bool truth;
    Inst* c = edgeTest(p->bb, k, truth);
    if (!c || !truth || (c->op != Op::LtU && c->op != Op::LtS))
      continue;
    Inst* v = peel(c->args[0]);
    if (v != p && v != next && v != add)
      continue;
    u32 cmp = c->imm ? (u32)c->imm : W;
    Inst* limit = c->args[1];
    // A negative offset can only lower a nonnegative signed bound. In
    // an unsigned comparison the same subtraction can wrap above it.
    if (c->op == Op::LtS && limit->op == Op::Add && isC(limit->args[1]) && canonW(limit->args[1]->imm, cmp) < 0)
      limit = limit->args[0];
    u8 lb = bound(limit);
    u32 bits = std::max(bound(p->args[1 - k]), lb);
    if (bits < room && bits < cmp - (c->op == Op::LtS))
      return bits;
  }
  return W;
}

// x = p + 1 for a b-bit p is a b-bit value where p < n for a b-bit n: a
// branch on it dominates x, or every value entering the phi p is below
// such an n (x itself, or its extension, by induction). Then p is below
// the largest b-bit value, which x is at most.
RIVR_NOINLINE bool Opt::fitsIncrement(Inst* x, u32 b, bool sign, u32 depth) {
  bool inc = x->op == Op::Add && x->ty == IT_W && isK(x->args[1], 1);
  bool dec = !inc && x->ty == IT_W &&
             ((x->op == Op::Add && isK(x->args[1], -1)) || (x->op == Op::Sub && isK(x->args[1], 1)));
  if (!inc && !dec)
    return false;
  Inst* p = x->args[0];
  auto own = [&](Inst* v) { return v == x || (v->op == (sign ? Op::SExt : Op::ZExt) && v->args[0] == x && v->imm == b); };
  if (p->op == Op::Phi) {
    for (Inst* a : p->args)
      if (a != p && !own(a) && !extendedFrom(a, b, sign, depth))
        return false;
  } else if (!extendedFrom(p, b, sign, depth)) {
    return false;
  }
  if (guardedBelow(x, p, b, sign, dec, depth))
    return true;
  if (p->op != Op::Phi || p->args.n != p->bb->preds.n)
    return false;
  for (u32 k = 0; k < p->args.n; k++)
    if (!edgeBelow(p->bb, k, p->args[k], b, sign, dec, depth))
      return false;
  return true;
}

// The steps of C's signed induction variables do not overflow: their
// extensions go. Only as lowered is noOvf true of an extension's operands.
void Opt::signedSteps() {
  Vec<Inst*> steps;
  bool dom = false;
  for (Block* bb : f->blocks)
    for (Inst* i : bb->insts) {
      if (i->dead || i->op != Op::SExt || !i->noOvf)
        continue;
      i->noOvf = false;
      Inst *x = i->args[0], *p = x->args.n ? x->args[0] : nullptr;
      if ((x->op != Op::Add && x->op != Op::Sub) || x->ty != IT_W || p->op != Op::Phi || !isC(x->args[1]))
        continue;
      if (!dom) {
        dominators();
        dom = true;
      }
      bool own = false, ext = true;
      for (Inst* a : p->args) {
        own |= a == i;
        ext &= a == i || a == p || extendedFrom(a, (u32)i->imm, true);
      }
      if (own && ext)
        steps.push(i);
    }
  for (Inst* i : steps)
    replace(i, i->args[0]);
  if (steps.n)
    irCleanup(f, false);
}

// An extension from b bits of an increment that fits b bits is the
// increment itself (induction counters of narrow types).
void Opt::boundedIncrements() {
  dominators();
  for (Block* bb : f->blocks)
    for (Inst* i : bb->insts) {
      if (i->dead || (i->op != Op::SExt && i->op != Op::ZExt) || i->imm >= M.wordBits)
        continue;
      u32 b = (u32)i->imm;
      bool sign = i->op == Op::SExt;
      Inst* x = i->args[0];
      if (!fitsIncrement(x, b, sign, 4)) {
        // Also unwrap when x = p +/- 1 is guarded at every real use of i
        // (e.g. countdown loop computing p - 1 before testing p != 0).
        bool inc = x->op == Op::Add && x->ty == IT_W && isK(x->args[1], 1);
        bool dec = !inc && x->ty == IT_W &&
                   ((x->op == Op::Add && isK(x->args[1], -1)) || (x->op == Op::Sub && isK(x->args[1], 1)));
        if (!inc && !dec)
          continue;
        Inst* p = x->args[0];
        auto own = [&](Inst* v) { return v == x || v == i; };
        bool pOk = true;
        if (p->op == Op::Phi) {
          for (Inst* a : p->args)
            if (a != p && !own(a) && !extendedFrom(a, b, sign, 4)) {
              pOk = false;
              break;
            }
        } else if (!extendedFrom(p, b, sign, 4)) {
          pOk = false;
        }
        if (!pOk)
          continue;
        bool hasUse = false, allGuarded = true;
        for (Inst* u : i->users) {
          if (u->dead || u->op == Op::DbgValue)
            continue;
          hasUse = true;
          if (u->op == Op::Phi) {
            for (u32 k = 0; k < u->args.n && allGuarded; k++)
              if (u->args[k] == i)
                allGuarded = edgeBelow(u->bb, k, p, b, sign, dec, 4) ||
                             guardedBelowBlk(u->bb->preds[k], p, b, sign, dec, 4);
          } else {
            allGuarded = guardedBelow(u, p, b, sign, dec, 4);
          }
          if (!allGuarded)
            break;
        }
        if (!hasUse || !allGuarded)
          continue;
      }
      replace(i, x);
      changed = true;
    }
}

// v * s (an invariant, or the constant c) in D before its terminator
RIVR_NOINLINE Inst* Opt::mulAt(Block* D, Inst* v, Inst* s, i64 c) {
  if (!s && c == 1)
    return v;
  Inst* t = D->insts.back();
  Inst* m = insertAt(D, D->insts.n - 1, Op::Mul, IT_W, t->loc, v);
  addArg(m, s ? s : constBefore(m, canonW(c, M.wordBits), IT_W));
  return m;
}

bool Opt::strengthReduce() {
  bool any = false;
  if (!hasLoops())
    return false;
  Vec<u8>& body = scrByte;
  Vec<Block*>& latches = scrBlocks2;
  Vec<SrUse> cand;
  for (u32 hi = 0; hi < loopHeaders.n; hi++) {
    Block* H = loopHeaders[hi];
    latches.clear();
    for (Block* p : H->preds)
      if (order[p->id] >= 0 && dominates(H, p))
        latches.push(p);
    if (!latches.n || idom[H->id] < 0)
      continue;
    irLoopBody(f, H, latches, body);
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
        Inst *v = cand[j].v, *g = v;
        // products only subtracted from one invariant e: e + p * -v steps
        Inst* e0 = nullptr;
        bool diff = true;
        for (u32 q = j; q < cand.n && cand[q].v == g && diff; q++) {
          Inst* d = nullptr;
          for (Inst* u : cand[q].u->users)
            if (u->op != Op::DbgValue)
              d = d ? cand[q].u : u;
          diff = d && d->op == Op::Sub && d->args[1] == cand[q].u && d->args[0] != cand[q].u && body[d->bb->id] &&
                 (!e0 || e0 == d->args[0]) && entry(d->args[0]);
          e0 = diff ? d->args[0] : nullptr;
        }
        if (diff)
          v = insertAt(D, D->insts.n - 1, Op::Neg, IT_W, p->loc, v);
        Inst* sv = isC(s) ? mulAt(D, v, nullptr, s->imm) : mulAt(D, v, s, 0);
        Inst* q = insertAt(H, 0, Op::Phi, IT_W, p->loc);
        pi++;
        for (u32 k = 0; k < H->preds.n; k++) {
          Block* e = H->preds[k];
          Inst* a = p->args[k];
          Inst* val;
          if (!body[e->id]) {
            val = insertAt(e, e->insts.n - 1, Op::Mul, IT_W, cand[j].u->loc, a, v);
            if (diff)
              val = insertAt(e, e->insts.n - 1, Op::Add, IT_W, cand[j].u->loc, e0, val);
          } else if (a == p)
            val = q;
          else
            val = insertAt(e, e->insts.n - 1, Op::Add, IT_W, cand[j].u->loc, q, sv);
          addArg(q, val);
        }
        for (; j < cand.n && cand[j].v == g; j++) {
          Inst* u = cand[j].u;
          for (Inst* d : u->users)
            if (diff && d->op != Op::DbgValue) {
              u = d;
              break;
            }
          if (!cand[j].c) {
            replace(u, q);
            continue;
          }
          Inst* cv = mulAt(D, v, nullptr, cand[j].c);
          Inst* x = insertAt(u->bb, indexOf(u->bb, u), Op::Add, IT_W, u->loc, q, cv);
          replace(u, x);
        }
        any = true;
      }
    }
  }
  return any;
}

// --- loop rotation ---

RIVR_NOINLINE Inst* Opt::clone(Inst* i, Block* b) { return irCloneInst(f, i, b, nullptr, true); }

static bool sameBaseOff(Inst* a, Inst* b) {
  if (sameAddr(a, b))
    return true;
  i64 oa = 0, ob = 0;
  Inst *ba = addrBase(a, oa), *bb = addrBase(b, ob);
  return oa == ob && sameAddr(ba, bb);
}

// the predecessors ps of H jump to a new block after the last of them
RIVR_NOINLINE Block* Opt::funnel(Block* H, const Vec<Block*>& ps) {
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

// x's value, from env for loop values (inMark[block id] == inGen) and from its
// operands outside; depth bounds the walk over invariant address arithmetic
RIVR_NOINLINE Opt::EVal Opt::evalOf(Inst* x, const Vec<u32>& inMark, u32 inGen, const Vec<EVal>& env, u32 depth) {
  if (inMark[x->bb->id] == inGen)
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
    EVal a = evalOf(x->args[0], inMark, inGen, env, depth + 1), b = evalOf(x->args[1], inMark, inGen, env, depth + 1);
    return add(a, b);
  }
  // a phi before the loop whose operands all have one value
  if (x->op == Op::Phi && depth < 8 && x->args.n) {
    EVal a = evalOf(x->args[0], inMark, inGen, env, depth + 1);
    for (u32 k = 1; k < x->args.n && a.k; k++) {
      EVal b = evalOf(x->args[k], inMark, inGen, env, depth + 1);
      if (b.k != a.k || b.slot != a.slot || b.g != a.g || b.v != a.v)
        a = EVal();
    }
    return a;
  }
  return r;
}

// sums wrap around as the machine's (two's complement)
RIVR_NOINLINE Opt::EVal Opt::add(EVal a, EVal b) {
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
RIVR_NOINLINE Opt::EVal Opt::evalInst(Inst* i, const Vec<u32>& inMark, u32 inGen, const Vec<EVal>& env) {
  EVal r;
  auto arg = [&](u32 k) { return evalOf(i->args[k], inMark, inGen, env); };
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
  if (i->op == Op::Add) {
    EVal b = arg(1);
    return add(arg(0), b);
  }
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
      r.v = canonW(extConst((i64)v, i->size * 8, i->sign), M.wordBits);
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

bool Opt::isMainEntry() {
  if (!M.hasMain || f->index != M.mainIdx)
    return false;
  if (M.mainCalled >= 0)
    return !M.mainCalled;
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

RIVR_NOINLINE bool Opt::known(const EVal& a, u32 n, u64& v) {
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
RIVR_NOINLINE bool Opt::writes(Inst* i, bool slot, u32 obj, i64& off) {
  off = -1;
  if (isMemEffect(i->op))
    return !slot || (objAt == OBJ_ANALYSIS ? !slotPrivateAt(obj, i->bb) : objAt == OBJ_MARK ? objMark[i->bb->id] != 0
                                                                                            : objAt == OBJ_NONE);
  if (i->op != Op::Store && i->op != Op::VStore)
    return false;
  Inst* o = addrObj(i->args[0]);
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
bool Opt::privateAtLoop(u32 slot) {
  if (!slotPrivateAt(slot, evalP))
    return false;
  for (Block* b : *evalLoop)
    if (!slotPrivateAt(slot, b))
      return false;
  return true;
}

// the instructions that may write any object and each slot's and global's
// addresses, found again only when f made such instructions
void Opt::writerIndex() {
  if (writersAt == f->writerGen + 1)
    return;
  sideInsts.clear();
  objAddrs.clear();
  for (Block* b : f->blocks)
    for (Inst* i : b->insts) {
      if (i->dead)
        continue;
      if (isMemEffect(i->op))
        sideInsts.push(i);
      else if (i->op == Op::Slot || i->op == Op::Global)
        objAddrs.push(ObjAddr{(u64)(i->op == Op::Global) << 32 | (u32)i->imm, i});
    }
  msort(objAddrs, [](const ObjAddr& a, const ObjAddr& b) { return a.key < b.key; });
  writersAt = f->writerGen + 1;
}

// the Slot or Global instructions of an object (n of them)
Inst* const* Opt::objectAddrs(bool slot, u32 obj, u32& n) {
  writerIndex();
  u64 key = (u64)!slot << 32 | obj;
  u32 lo = 0, hi = objAddrs.n;
  while (lo < hi) {
    u32 mid = lo + (hi - lo) / 2;
    if (objAddrs[mid].key < key)
      lo = mid + 1;
    else
      hi = mid;
  }
  static Vec<Inst*> found;
  found.clear();
  for (u32 k = lo; k < objAddrs.n && objAddrs[k].key == key; k++)
    found.push(objAddrs[k].i);
  n = found.n;
  return found.p;
}

// privateAtLoop or globalPrivate of one object by its own address uses
// where slotEscapeAnalysis is out of date (it would look at every object);
// objAt keeps where the slot is private for writes()
bool Opt::objectPrivateAtLoop(bool slot, u32 obj) {
  if (escEpoch == memEpoch && escCfgEpoch == f->cfgEpoch) {
    objAt = OBJ_ANALYSIS;
    return slot ? obj < slotEscapes.n && (!slotEscapes[obj] || privateAtLoop(obj)) : globalPrivate(obj);
  }
  objAt = OBJ_NONE;
  if (slot ? obj >= f->slots.n : obj >= M.escapes.n || M.escapes[obj])
    return false;
  static Vec<Inst*> esc;
  esc.clear();
  u32 n;
  for (Inst* const* a = objectAddrs(slot, obj, n); n--; a++)
    if (!(*a)->dead) {
      if (!slot && addressEscapes(*a))
        return false;
      if (slot)
        addressEscapes(*a, &esc);
    }
  objAt = OBJ_ALL;
  if (!esc.n)
    return true;
  // 2: reached from an escape, 1: a block with a transient call of the slot
  objMark.assign(f->blocks.n, 0);
  static Vec<Block*> work;
  work.clear();
  for (Inst* u : esc)
    if (transientUse(u, obj))
      objMark[u->bb->id] |= 1;
    else if (u->bb == f->blocks[0]) {
      objAt = OBJ_NONE;
      return false;
    } else if (!(objMark[u->bb->id] & 2)) {
      objMark[u->bb->id] |= 2;
      work.push(u->bb);
    }
  while (work.n) {
    Block* b = work.back();
    work.pop();
    for (Block* s : b->succs)
      if (!(objMark[s->id] & 2)) {
        objMark[s->id] |= 2;
        work.push(s);
      }
  }
  objAt = OBJ_MARK;
  if (objMark[evalP->id])
    return false;
  for (Block* b : *evalLoop)
    if (objMark[b->id])
      return false;
  return true;
}

RIVR_NOINLINE bool Opt::memoryAt(KnownMem& km) {
  writerIndex();
  for (u32 k = 0; k < f->blocks.n; k++)
    f->blocks[k]->id = k;
  bool priv = objectPrivateAtLoop(km.slot, km.obj);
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
  init.assign((u32)size, -1);
  bool mainEntry = !km.slot && isMainEntry();
  if (mainEntry) {
    const Global& gl = M.globals[km.obj];
    for (u32 k = 0; k < (u32)size; k++)
      init[k] = (gl.sect == Global::BSS || gl.sect == Global::TBSS) ? 0 : k < gl.data.n ? gl.data[k]
                                                                                        : 0;
    // addresses are known after linking
    for (const GlobalRef& r : gl.refs)
      for (u32 k = 0; k < M.ptrBits / 8; k++)
        init[r.off + k] = -1;
  }
  // a dataflow over the blocks that reach the preheader; a block without
  // writes whose predecessors agree shares their state (an index into pool)
  u32 nb = f->blocks.n, sz = (u32)size;
  static Vec<u8> anc;
  static Vec<Block*> work;
  anc.assign(nb, 0);
  work.clear();
  anc[evalP->id] = 1;
  work.push(evalP);
  while (work.n) {
    Block* b = work.back();
    work.pop();
    for (Block* p : b->preds)
      if (!anc[p->id]) {
        anc[p->id] = 1;
        work.push(p);
      }
  }
  // anc: 1 reaches the preheader, 2 also writes the object: by a call or the
  // like (the index), or a store to an address of the object (its uses)
  auto mark = [&](Inst* i) {
    if (!i->dead && anc[i->bb->id] == 1 && writes(i, km.slot, km.obj, off))
      anc[i->bb->id] = 2;
  };
  for (Inst* i : sideInsts)
    mark(i);
  static Vec<Inst*> addrs;
  addrs.clear();
  if (++addrGen == 0) {
    addrSeen.fill(0);
    addrGen = 1;
  }
  auto add = [&](Inst* a) {
    if (addrSeen.n < f->nextId)
      addrSeen.resize(f->nextId);
    if (addrSeen[a->id] != addrGen) {
      addrSeen[a->id] = addrGen;
      addrs.push(a);
    }
  };
  u32 na;
  for (Inst* const* a = objectAddrs(km.slot, km.obj, na); na--; a++)
    if (!(*a)->dead)
      add(*a);
  for (u32 k = 0; k < addrs.n; k++)
    for (Inst* u : addrs[k]->users)
      if (u->op == Op::Add || u->op == Op::Sub || u->op == Op::Phi)
        add(u);
      else if (u->op == Op::Store || u->op == Op::VStore)
        mark(u);
  Vec<i16> pool;
  pool.assign(sz, -1);  // state 0: no byte known
  u32 initId = 0;
  if (mainEntry) {
    initId = 1;
    for (i16 x : init)
      pool.push(x);
  }
  const u32 NONE = ~0u;
  Vec<u32> out;
  out.assign(nb, NONE);
  Vec<i16> st;
  st.resize(sz);
  const Vec<Block*>& po = irRPO(f);
  for (bool changed = true; changed;) {
    changed = false;
    for (Block* b : po) {
      if (!anc[b->id])
        continue;
      // the predecessors' states: one shared index, or a join in st
      u32 id = b == f->blocks[0] ? initId : NONE;
      bool own = false;
      for (Block* p : b->preds) {
        u32 q = out[p->id];
        if (q == NONE || q == id)
          continue;
        if (id == NONE) {
          id = q;
          continue;
        }
        if (!own) {
          memcpy(st.p, pool.p + (size_t)id * sz, (size_t)sz * sizeof(i16));
          own = true;
        }
        const i16* o = pool.p + (size_t)q * sz;
        for (u32 k = 0; k < sz; k++)
          if (st[k] != o[k])
            st[k] = -1;
      }
      if (id == NONE)
        id = 0;
      if (anc[b->id] == 2) {
        if (!own)
          memcpy(st.p, pool.p + (size_t)id * sz, (size_t)sz * sizeof(i16));
        own = true;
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
      }
      if (own) {
        u32 prev = out[b->id];
        if (prev != NONE && !memcmp(st.p, pool.p + (size_t)prev * sz, (size_t)sz * sizeof(i16)))
          continue;
        id = pool.n / sz;
        for (i16 x : st)
          pool.push(x);
      }
      if (out[b->id] != id) {
        out[b->id] = id;
        changed = true;
      }
    }
  }
  if (out[evalP->id] == NONE)
    return true;
  const i16* r = pool.p + (size_t)out[evalP->id] * sz;
  for (u32 k = 0; k < sz; k++)
    km.bytes.push(r[k]);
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
// A branch out of the loop on an unknown value stays as an exit of each copy
// (few iterations and instructions then).
static GenMark unrollMark;

RIVR_NOINLINE bool Opt::unroll(Block* H) {
  const u32 MAXIT = 128, MAXINSTS = M.level >= 3 ? 1200 : 600;
  const u32 SIDEIT = 8, SIDEINSTS = M.level >= 3 ? 128 : 64;
  bool driven = false, side = false;
  static Vec<Block*> latches, outside, work, loop, path;
  Vec<u32>& inMark = unrollMark.mark;
  u32& inGen = unrollMark.gen;
  static Vec<EVal> phis;
  static Vec<u32> starts;
  static Vec<i8> stay;  // per path block: the target an undecided branch stays in the loop by, or -1
  ScopeExit trim{[&] {
    trimScratchVec(latches);
    trimScratchVec(outside);
    trimScratchVec(work);
    trimScratchVec(loop);
    trimScratchVec(path);
    trimScratchVec(phis);
    trimScratchVec(starts);
    trimScratchVec(stay);
  }};
  splitPreds(H, latches, outside);
  if (!latches.n || !outside.n)
    return false;
  auto hasDisq = [](Block* b) {
    for (Inst* i : b->insts) {
      if (i->dead || i->op == Op::DbgValue || i->op == Op::Phi)
        continue;
      if (isMemEffect(i->op) || i->op == Op::VLen || isVecTy(i->ty))
        return true;
    }
    Inst* t = b->term();
    return !t || t->op == Op::Ret || t->op == Op::JumpTable;
  };
  if (hasDisq(H))
    return false;
  auto noDisq = [&](Block* b) { return !hasDisq(b); };
  // one entry and one latch, funneled
  if (outside.n > 1 || latches.n > 1) {
    // skip un-unrollable loops before funnel() bumps cfgEpoch
    if (!unrollMark.collectLoop(f->blocks.n, H, latches, work, &loop, noDisq))
      return false;
    // pre-check that the loop has a constant-evolvable exit condition before funnel() + dominators()
    Vec<u8>& ev = scrByte;
    if (ev.n < f->nextId)
      ev.resize(f->nextId);
    for (Block* b : loop)
      for (Inst* i : b->insts)
        ev[i->id] = 0;
    Vec<EVal> emptyEnv;
    auto canVal = [&](Inst* x) -> bool {
      if (inMark[x->bb->id] == inGen)
        return ev[x->id] != 0;
      return evalOf(x, inMark, inGen, emptyEnv).k != EV_NONE;
    };
    auto outsideSame = [&](Inst* phi) -> bool {
      EVal first;
      bool have = false;
      for (u32 k = 0; k < H->preds.n; k++) {
        if (inMark[H->preds[k]->id] == inGen)
          continue;
        EVal v = evalOf(phi->args[k], inMark, inGen, emptyEnv);
        if (!v.k)
          return false;
        if (!have) {
          first = v;
          have = true;
        } else if (v.k != first.k || v.slot != first.slot || v.g != first.g || v.v != first.v)
          return false;
      }
      return have;
    };
    for (bool more = true; more;) {
      more = false;
      for (Block* b : loop)
        for (Inst* i : b->insts) {
          if (i->dead || i->op == Op::DbgValue || ev[i->id])
            continue;
          bool ok = false;
          if (i->op == Op::Phi) {
            if (b == H) {
              ok = outsideSame(i);
              for (u32 k = 0; !ok && k < H->preds.n; k++)
                if (inMark[H->preds[k]->id] == inGen && canVal(i->args[k]))
                  ok = true;
            } else {
              for (Inst* a : i->args)
                if (canVal(a)) {
                  ok = true;
                  break;
                }
            }
          } else if ((isC(i) && !isFloatTy(i->ty)) || i->op == Op::Global || i->op == Op::Slot) {
            ok = true;
          } else if (i->op == Op::Add) {
            ok = canVal(i->args[0]) && canVal(i->args[1]);
          } else if (i->op == Op::Select) {
            ok = canVal(i->args[0]) && (canVal(i->args[1]) || canVal(i->args[2]));
          } else if (i->op == Op::Load) {
            ok = i->ty == IT_W && !i->vol && canVal(i->args[0]);
          } else if (binary(i->op) && i->op != Op::RotL && i->op != Op::RotR && !isFloatTy(i->args[0]->ty)) {
            ok = canVal(i->args[0]) && canVal(i->args[1]);
          } else if (unary(i->op) && !isFloatTy(i->ty) && !isFloatTy(i->args[0]->ty)) {
            ok = canVal(i->args[0]);
          }
          if (ok) {
            ev[i->id] = 1;
            more = true;
          }
        }
    }
    Inst* ht = H->term();
    if ((ht->op == Op::CondBr || ht->op == Op::Switch) && !canVal(ht->args[0]))
      return false;
    bool hasExitCond = false;
    for (Block* b : loop) {
      Inst* t = b->term();
      if ((t->op == Op::CondBr || t->op == Op::Switch) && canVal(t->args[0])) {
        hasExitCond = true;
        break;
      }
    }
    if (!hasExitCond)
      return false;
    if (outside.n > 1)
      funnel(H, outside);
    if (latches.n > 1)
      funnel(H, latches);
    dominators();
    stale = false;
    splitPreds(H, latches, outside);
    if (latches.n != 1 || outside.n != 1)
      return false;
  }
  Block *P = outside[0], *L = latches[0];
  if (!unrollMark.collectLoop(f->blocks.n, H, latches, work, &loop, noDisq))
    return false;
  knownMem.clear();
  evalP = P;
  evalLoop = &loop;
  // the iterations' paths: blocks and the block each one came from
  Vec<EVal>& env = unrollEnv;
  if (env.n < f->nextId)
    env.resize(f->nextId);
  for (Block* b : loop)
    for (Inst* i : b->insts)
      env[i->id] = EVal();
  phis.clear();
  path.clear();
  starts.clear();
  stay.clear();
  Block *exitFrom = nullptr, *exitTo = nullptr;
  u32 insts = 0, residual = 0;  // residual: copied operations of unknown value
  for (u32 it = 0; it < MAXIT && !exitTo; it++) {
    starts.push(path.n);
    Block *from = it ? L : P, *b = H;
    for (;;) {
      if (path.n > (driven ? 16 * MAXINSTS : MAXINSTS))
        return false;
      path.push(b);
      stay.push(-1);
      u32 pk = 0;
      while (b->preds[pk] != from)
        pk++;
      phis.clear();
      for (Inst* i : b->insts)
        if (!i->dead && i->op == Op::Phi)
          phis.push(evalOf(i->args[pk], inMark, inGen, env));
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
        if (isMemEffect(i->op) || i->op == Op::VLen || isVecTy(i->ty))
          return false;
        env[i->id] = evalInst(i, inMark, inGen, env);
        residual += i != b->term() && !isC(i) && env[i->id].k == EV_NONE;
        if (residual > (side ? SIDEINSTS : MAXINSTS))
          return false;
      }
      Inst* t = b->term();
      if (!t || t->op == Op::Ret || t->op == Op::JumpTable)
        return false;
      Block* next = t->tgt[0];
      if (t->op == Op::CondBr || t->op == Op::Switch) {
        EVal c = evalOf(t->args[0], inMark, inGen, env);
        if (c.k == EV_CONST) {
          driven |= c.data;
          next = decided(t, c.v);
        } else {
          auto in = [&](Block* x) { return inMark[x->id] == inGen; };
          if (t->op != Op::CondBr || in(t->tgt[0]) == in(t->tgt[1]) || it >= SIDEIT)
            return false;
          side = true;
          residual++;
          stay.back() = in(t->tgt[0]) ? 0 : 1;
          next = t->tgt[(u32)stay.back()];
        }
      }
      if (next == H) {
        if (b != L)
          return false;
        break;
      }
      if (inMark[next->id] != inGen) {
        exitFrom = b;
        exitTo = next;
        break;
      }
      from = b;
      b = next;
    }
  }
  if (!exitTo || (side && (starts.n > SIDEIT || residual > SIDEINSTS)))
    return false;
  // -Os, -Oz, -O1: only where the copies are no larger than the loop (its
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
  for (Block* b : loop) {
    for (Inst* i : b->insts) {
      if (i->dead || i->op == Op::DbgValue || i == b->term())
        continue;
      bool out = false;
      for (Inst* u : i->users)
        out |= u->op != Op::DbgValue && inMark[u->bb->id] != inGen;
      if (out)
        outsideUsed.push(i);
      else
        for (u32 q = i->users.n; q-- > 0;)
          if (i->users[q]->op == Op::DbgValue && inMark[i->users[q]->bb->id] != inGen)
            dropArgs(i->users[q]);
    }
  }
  Vec<Vec<Pair<Block*, Inst*>>> defs;
  defs.resize(outsideUsed.n);
  Vec<i32>& slotOf = unrollSlotOf;
  if (slotOf.n < f->nextId)
    slotOf.resize(f->nextId);
  Vec<Inst*>& map = unrollMap;
  if (map.n < f->nextId)
    map.resize(f->nextId);
  for (Block* b : loop)
    for (Inst* i : b->insts) {
      slotOf[i->id] = -1;
      map[i->id] = nullptr;
    }
  for (u32 k = 0; k < outsideUsed.n; k++)
    slotOf[outsideUsed[k]->id] = (i32)k;
  auto mapped = [&](Inst* a) { return a->bb->id < inMark.n && inMark[a->bb->id] == inGen && map[a->id] ? map[a->id] : a; };
  Block* prev = P;
  u32 way = 0;  // prev's target that continues
  auto link = [&](Block* to) {
    prev->term()->tgt[way] = to;
    prev->succs[way] = to;
    to->preds.push(prev);
  };
  Vec<Inst*> vals;
  for (u32 it = 0; it + 1 < starts.n; it++) {
    Block* from = it ? L : P;
    for (u32 j = starts[it]; j < starts[it + 1]; j++) {
      Block* b = path[j];
      Block* nb = f->newBlock(b);
      f->cfgEpoch++;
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
        }
        map[i->id] = c;
        if (slotOf[i->id] >= 0)
          defs[(u32)slotOf[i->id]].push(makePair(nb, c));
      }
      // the jump from the previous copy
      if (prev == P)
        moveEdge(f, P, H, nb);
      else
        link(nb);
      Inst* t = b->term();
      if (stay[j] < 0) {
        f->emitEnd(nb, Op::Br, IT_VOID, t->loc);
        nb->succs.push(nullptr);
        way = 0;
      } else {
        way = (u32)stay[j];
        Block* out = t->tgt[way ^ 1];
        Inst* nt = clone(t, nb);
        addArg(nt, mapped(t->args[0]));
        nb->succs.push(out);
        nb->succs.push(out);
        u32 ok = 0;
        while (out->preds[ok] != b)
          ok++;
        out->preds.push(nb);
        for (Inst* x : out->insts)
          if (!x->dead && x->op == Op::Phi)
            addArg(x, mapped(x->args[ok]));
      }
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
  link(exitTo);
  // the original loop has no way in left; its edges out go, and so do
  // those of outside blocks left unreachable (an exit the copies do not
  // take, also cycles behind it), before the repair walks predecessors
  bool otherExit = false;
  for (Block* b : loop)
    for (u32 s = b->succs.n; s-- > 0;) {
      Block* t = b->succs[s];
      if (t->id >= inMark.n || inMark[t->id] != inGen) {
        if (t != exitTo)
          otherExit = true;
        removeEdge(f, b, t);
      }
    }
  if (otherExit) {
    cutUnreachable(f);
  } else {
    for (Block* b : loop) {
      b->reachable = false;
      while (b->succs.n)
        removeEdge(f, b, b->succs[0]);
    }
  }
  if (outsideUsed.n) {
    Repair r(*this);
    Vec<u8> skip;
    for (u32 k = 0; k < outsideUsed.n; k++) {
      Inst* v = outsideUsed[k];
      r.reset(v->ty);
      if (!k) {
        skip.resize(f->blocks.n);
        for (Block* b : loop)
          skip[b->id] = 1;
      }
      r.dead = v;  // uses in exits the copies left unreachable
      for (auto& d : defs[k])
        r.define(d.first, d.second);
      r.rewrite(v, &skip);
    }
  }
  changed = true;
  return true;
}

// A counted loop of a few steps with branches in its body, which unroll's
// single paths do not follow, runs as copies of the whole body ahead of the
// loop, which is left with its last test, decided.
RIVR_NOINLINE bool Opt::peelShort(Block* H) {
  const u32 MAXTRIPS = 4, MAXOPS = M.level >= 3 ? 160 : 64;
  if (lean() || !M.unroll)
    return false;
  if (stale) {
    dominators();
    stale = false;
  }
  Loop L;
  if (!loopAt(H, L) || !L.P || L.latches.n != 1)
    return false;
  Block *T = nullptr, *latch = L.latches[0];
  u32 ops = 0;
  for (Block* b : L.blocks) {
    Inst* t = b->term();
    if (b->rem || !t || (t->op != Op::Br && t->op != Op::CondBr) || (b != H && irLoopHeader(f, b)))
      return false;
    for (Block* s : b->succs)
      if (!L.in[s->id]) {
        if (T)
          return false;
        T = b;
      }
    for (Inst* i : b->insts) {
      if (i->dead || i->op == Op::Phi || i->op == Op::DbgValue || isC(i))
        continue;
      if (isMemEffect(i->op) || i->op == Op::VLen || i->op == Op::VStore || isVecTy(i->ty))
        return false;
      ops++;
    }
  }
  if (!T || !dominates(T, latch))
    return false;
  // the test compares a counter from a constant, or its next value, with a constant
  Inst *t = T->term(), *c = t->args[0];
  if (!isCmp(c->op) || c->args[0]->ty != IT_W)
    return false;
  u32 s = isC(c->args[0]);
  Inst *v = c->args[s], *ext = v->op == Op::SExt || v->op == Op::ZExt ? v : nullptr;
  Inst* iv = ext ? v->args[0] : v;
  if (iv->op != Op::Phi)
    iv = iv->args.n ? iv->args[0] : iv;
  if (!isC(c->args[1 - s]) || iv->op != Op::Phi || iv->bb != H || !isC(iv->args[L.pk]))
    return false;
  Inst *next = iv->args[1 - L.pk], *wrap = next->op == Op::SExt || next->op == Op::ZExt ? next : nullptr;
  Inst* add = wrap ? wrap->args[0] : next;
  AddRec r;
  if (H->preds.n != 2 || !addRec(iv, add, r) || !r.konst() ||
      (v != iv && v != add && v != wrap && (!ext || (ext->args[0] != iv && ext->args[0] != add))))
    return false;
  i64 step = r.step->imm;
  auto extend = [](Inst* e, i64 x) { return e ? extConst(x, (u32)e->imm, e->op == Op::SExt) : x; };
  u32 trips = 0;
  i64 leave = 0;
  for (i64 x = iv->args[L.pk]->imm;; trips++) {
    i64 y = canonW((i64)((u64)x + (u64)step), M.wordBits), r;
    i64 z = extend(ext, v == iv || (ext && ext->args[0] == iv) ? x : y), k = c->args[1 - s]->imm;
    if (!foldBinary(c->op, IT_W, s ? k : z, s ? z : k, M.wordBits, r, (u32)c->imm))
      return false;
    leave = r;
    if (!L.in[decided(t, r)->id])
      break;
    if (trips == MAXTRIPS)
      return false;
    x = extend(wrap, y);
  }
  if (ops * (trips + (T == latch)) > MAXOPS)
    return false;
  for (u32 n = 0; n < trips; n++) {
    Block *P = L.P, *P2 = blockAfter(P);
    f->emitEnd(P2, Op::Br, IT_VOID, P->term()->loc);
    Vec<Block*> cb;
    cloneLoop(L.blocks, H, L.pk, P2, cb);
    moveEdge(f, P, H, P2);
    Block *H2 = nullptr, *last = nullptr;
    for (u32 q = 0; q < cb.n; q++) {
      H2 = L.blocks[q] == H ? cb[q] : H2;
      last = L.blocks[q] == latch ? cb[q] : last;
    }
    // the copy goes on to the loop
    Vec<Inst*> vals;
    for (Inst* x : H2->insts)
      if (!x->dead && x->op == Op::Phi)
        vals.push(x->args[H2->preds[0] == last ? 0 : 1]);
    moveEdge(f, last, H2, H);
    u32 q = 0;
    for (Inst* x : H->insts)
      if (!x->dead && x->op == Op::Phi)
        addArg(x, vals[q++]);
    L.P = last;
    L.pk = H->preds.n - 1;
  }
  // the loop left takes its last test
  setArg(t, 0, constBefore(t, leave, IT_W));
  f->cfgEpoch++;
  stale = changed = true;
  return true;
}

// The bound of a short counted loop is a phi of constants in J, a join
// before it: the blocks J dominates are copied per predecessor of J, where
// the loop's trips and the tests of J's other constants are decided. Their
// values leave the region through phis only, so there is no SSA repair.
RIVR_NOINLINE bool Opt::splitTrips() {
  const u32 MAXTRIPS = 8, MAXWAYS = 4, MAXINSTS = M.level >= 3 ? 400 : 160;
  ensureLoopHeaders();
  // x = h's counter or the counter plus a constant, from a constant up: its start
  auto counter = [&](Inst* x, Block* h, i64& i0) {
    i64 off = 0;
    if (x->op == Op::Add && isC(x->args[1])) {
      off = x->args[1]->imm;
      x = x->args[0];
    }
    if (x->op != Op::Phi || x->bb != h || x->args.n != 2)
      return false;
    u32 k = isC(x->args[0]);
    AddRec r;
    i0 = x->args[1 - k]->imm + off;
    return isC(x->args[1 - k]) && addRec(x, x->args[k], r) && r.konst() && r.step->imm > 0;
  };
  // a constant, or a phi of such (nested joins, split in turn), at most hi
  auto atMost = [](auto& self, Inst* x, i64 hi, u32 depth) -> bool {
    if (isC(x))
      return x->imm >= 0 && x->imm <= hi;
    if (x->op != Op::Phi || !depth)
      return false;
    for (Inst* a : x->args)
      if (!self(self, a, hi, depth - 1))
        return false;
    return true;
  };
  Block* J = nullptr;
  for (Block* h : loopHeaders) {
    Inst* t = h->term();
    Inst* c = t && t->op == Op::CondBr ? t->args[0] : nullptr;
    if (!c || (c->op != Op::LtS && c->op != Op::LtU) || c->args[1]->op != Op::Phi)
      continue;
    Inst* n = c->args[1];
    i64 i0;
    if (n->bb == h || !dominates(n->bb, h) || !counter(c->args[0], h, i0) || i0 < 0)
      continue;
    if (n->bb->preds.n >= 2 && n->bb->preds.n <= MAXWAYS && atMost(atMost, n, i0 + MAXTRIPS, MAXWAYS)) {
      J = n->bb;
      break;
    }
  }
  if (!J)
    return false;
  for (u32 k = 0; k < J->preds.n; k++) {
    Block* p = J->preds[k];
    Inst* t = p->term();
    if (order[p->id] < 0 || dominates(J, p) || !t || !hasTgt(t->op))
      return false;
    for (u32 q = 0; q < k; q++)
      if (J->preds[q] == p)
        return false;
  }
  Vec<Block*> region;
  Vec<i32> at;
  at.assign(f->blocks.n, -1);
  u32 ops = 0;
  for (Block* b : rpo) {
    if (!dominates(J, b))
      continue;
    Inst* t = b->term();
    if (!t || (t->op != Op::Br && t->op != Op::CondBr && t->op != Op::Ret) || (b->succs.n == 2 && b->succs[0] == b->succs[1]))
      return false;
    for (Block* p : b->preds)
      if (order[p->id] < 0)
        return false;
    for (Inst* i : b->insts) {
      if (i->dead || i->op == Op::DbgValue)
        continue;
      if (isMemEffect(i->op) || i->op == Op::CallRes)
        return false;
      ops += i->op != Op::Phi && !isC(i);
    }
    at[b->id] = (i32)region.n;
    region.push(b);
  }
  if (ops * (J->preds.n - 1) > MAXINSTS)
    return false;
  while (J->preds.n > 1) {
    Block* from = J->preds.back();
    Vec<Block*> copy;
    Vec<Inst*> map;
    map.resize(f->nextId);
    for (u32 r = 0; r < region.n; r++)
      copy.push(f->newBlock(region[r]));
    auto mapped = [&](Inst* x) { return x->id < map.n && map[x->id] ? map[x->id] : x; };
    auto in = [&](Block* b) { return b->id < at.n && at[b->id] >= 0; };
    for (u32 r = 0; r < region.n; r++)
      for (Inst* i : region[r]->insts) {
        if (i->dead)
          continue;
        Inst* c = !r && i->op == Op::Phi ? i->args.back() : clone(i, copy[r]);
        map[i->id] = c;
      }
    for (u32 r = 0; r < region.n; r++) {
      Block *b = region[r], *d = copy[r];
      for (Inst* i : b->insts) {
        if (i->dead || (!r && i->op == Op::Phi))
          continue;
        Inst* c = map[i->id];
        for (Inst* a : i->args)
          addArg(c, mapped(a));
        if (hasTgt(c->op))
          for (Block*& x : c->tgt)
            if (x && in(x))
              x = copy[(u32)at[x->id]];
      }
      if (r)
        for (Block* p : b->preds)
          d->preds.push(copy[(u32)at[p->id]]);
      for (Block* x : b->succs) {
        if (in(x)) {
          d->succs.push(copy[(u32)at[x->id]]);
          continue;
        }
        d->succs.push(x);
        u32 k = 0;
        while (x->preds[k] != b)
          k++;
        x->preds.push(d);
        for (Inst* i : x->insts)
          if (!i->dead && i->op == Op::Phi)
            addArg(i, mapped(i->args[k]));
      }
    }
    moveEdge(f, from, J, copy[0]);
  }
  changed = true;
  return true;
}

bool Opt::unrollLoops(bool onlyShort) {
  if (!hasLoops())
    return false;
  bool any = false;
  Vec<Block*> heads;
  for (u32 pass = 0; pass < 16; pass++) {
    dominators();
    heads.clear();
    for (Block* b : loopHeaders)
      if (b->preds.n >= 2)
        heads.push(b);
    if (!heads.n)
      break;
    msort(heads, [](Block* a, Block* b) { return a->id < b->id; });
    bool roundAny = false, domReady = true;
    stale = false;
    for (Block* h : heads) {
      if (!h->reachable || h->preds.n < 2)
        continue;
      if (domReady && !stale)
        for (Block* p : h->preds)
          if (p->id >= order.n) {
            stale = true;
            break;
          }
      if (!domReady || stale) {
        dominators();
        domReady = true;
        stale = false;
      }
      if (h->id >= order.n || order[h->id] < 0)
        continue;
      bool back = false;
      for (Block* p : h->preds)
        if (order[p->id] >= 0 && dominates(h, p)) {
          back = true;
          break;
        }
      if (!back)
        continue;
      if ((!onlyShort && unroll(h)) || peelShort(h)) {
        roundAny = true;
        any = true;
      }
    }
    if (!roundAny)
      break;
    simplify();
    foldBranches();
    irCleanup(f, false);
  }
  trimScratchVec(unrollEnv);
  unrollMark.trim();
  return any;
}

// the block whose branch closes a loop at latch L: L, or its predecessor
// where L only passes the edge on (splitCritical)
static Block* latchEnd(Block* L) {
  for (Inst* i : L->insts)
    if (!i->dead && i != L->term() && i->op != Op::DbgValue)
      return L;
  return L->preds.n == 1 && L->term()->op == Op::Br ? L->preds[0] : L;
}

// A loop tested at its top, header H of phis and a few operations that
// branches into the loop or out of it, gets a copy H2 of the test at its
// end: H runs once as the guard, H2 branches back into the loop, so an
// iteration takes one branch instead of a branch and a jump. For a count
// register that counts at the latch only (CL_LATCH), a latch that leaves the
// loop itself stays the test at its end: rotating again would save no branch
// and take a counted test off the latch.
static GenMark rotMark;

RIVR_NOINLINE bool Opt::rotate(Block* H) {
  Inst* t = H->term();
  if (!t || t->op != Op::CondBr || t->tgt[0] == t->tgt[1] || H == f->blocks[0] || H->preds.n < 2)
    return false;
  static Vec<Block*> latches, outside, work;
  ScopeExit trim{[&] {
    trimScratchVec(latches);
    trimScratchVec(outside);
    trimScratchVec(work);
  }};
  splitPreds(H, latches, outside);
  if (!latches.n || !outside.n)
    return false;
  // the loop: blocks that reach a latch without passing H
  rotMark.collectLoop(f->blocks.n, H, latches, work, nullptr, [](Block*) { return true; });
  u32 bk = rotMark.has(t->tgt[0]->id) ? 0 : 1;
  Block *B = t->tgt[bk], *X = t->tgt[1 - bk];
  if (!rotMark.has(B->id) || rotMark.has(X->id) || B == H)
    return false;
  Inst* lt = latchEnd(latches[0])->term();
  if ((M.features & FT_CLOOP) && (M.cloop & CL_LATCH) && latches.n == 1 && lt->op == Op::CondBr &&
      !(rotMark.has(lt->tgt[0]->id) && rotMark.has(lt->tgt[1]->id)))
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
      inv = inv && (a->bb == H ? shared[a->id] != 0 : !rotMark.has(a->bb->id));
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
  moveEdge(f, L, H, H2);
  Repair r(*this);
  for (Inst* i : H->insts) {
    if (i->dead || i == t || i->op == Op::DbgValue || shared[i->id])
      continue;
    bool outsideUse = false;
    for (Inst* u : i->users)
      outsideUse |= u->op != Op::DbgValue && u->bb != H && (u->bb != H2 || u->op == Op::Phi);
    if (!outsideUse) {
      for (u32 q = i->users.n; q-- > 0;)
        if (i->users[q]->op == Op::DbgValue && i->users[q]->bb != H && i->users[q]->bb != H2)
          dropArgs(i->users[q]);
      continue;
    }
    r.reset(i->ty);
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
RIVR_NOINLINE Block* Opt::splitEdge(Block* S, u32 k) {
  u32 at = 0, j = 0;
  while (f->blocks[at] != S)
    at++;
  while (S->preds[k]->succs[j] != S)
    j++;
  Block* E = edgeBlock(S, k, j);
  f->blocks.insert(at, E);
  E->id = f->blocks.n - 1;
  return E;
}

// that block, not in f->blocks yet; the edge is the predecessor's j-th
Block* Opt::edgeBlock(Block* S, u32 k, u32 j) {
  Block* p = S->preds[k];
  Inst* pt = p->term();
  Block* E = f->newBlock(p, true, false);
  f->cfgEpoch++;
  f->emitEnd(E, Op::Br, IT_VOID, pt->loc)->tgt[0] = S;
  for (u32 q = 0; q < countof(pt->tgt); q++)
    if (pt->tgt[q] == S) {
      pt->tgt[q] = E;
      break;
    }
  p->succs[j] = E;
  S->preds[k] = E;
  E->preds.push(p);
  E->succs.push(S);
  return E;
}

// x = a + (b << k)
static bool scaledSum(Inst* x, Inst*& a, Inst*& b, u32& k) {
  if (x->op != Op::Add)
    return false;
  for (u32 q = 0; q < 2; q++) {
    Inst* s = x->args[1 - q];
    if (s->op == Op::Shl && s->args[1]->op == Op::Const) {
      a = x->args[q];
      b = s->args[0];
      k = (u32)s->args[1]->imm;
      return true;
    }
  }
  return false;
}

// After an unrolled loop the remainder starts at E = phi(i0, i0 + passes * d)
// and addresses base + (E << k): where the loop's own pointer has that value
// at its exit, the join takes it and the start, and E goes.
//   S (from PE): p0 = base + (i0 << k);  H: p = phi(p0, p + (d << k)), passes
//   times by its exit test;  R: from H's latch;  J: from PE and R
bool Opt::remainderPointers() {
  struct Ptr {
    Inst *add, *init, *next;
  };
  // the split edges' empty blocks are looked through
  auto empty = [](Block* b) { return b->insts.n == 1 && b->preds.n == 1 && b->succs.n == 1; };
  auto from = [&](Block* b) { return empty(b) ? b->preds[0] : b; };
  auto toEnd = [&](Inst* i, Block* B, Block* to) {
    B->insts.erase(indexOf(B, i));
    moveToEnd(i, to);
  };
  bool any = false;
  Vec<Ptr> ptrs;
  auto constAdd = [](Inst* x, Inst* p, i64& c) {
    if (x->op != Op::Add || x->args[0] != p || x->args[1]->op != Op::Const)
      return false;
    c = x->args[1]->imm;
    return true;
  };
  for (u32 bi = 0; bi < f->blocks.n; bi++) {
    Block* J = f->blocks[bi];
    if (J->preds.n != 2)
      continue;
    for (u32 e = 0; e < J->insts.n && J->insts[e]->op == Op::Phi; e++) {
      Inst* E = J->insts[e];
      if (E->ty != IT_W || E->dead)
        continue;
      for (u32 side = 0; side < 2; side++) {
        Block *R = J->preds[side], *PE = from(J->preds[1 - side]);
        if (R->preds.n != 1)
          continue;
        Block* L = R->preds[0];
        Inst* t = L->term();
        if (t->op != Op::CondBr || t->tgt[0] == t->tgt[1])
          continue;
        u32 in = t->tgt[0] == R;  // the edge that stays in the loop
        Block* H = empty(t->tgt[in]) ? t->tgt[in]->succs[0] : t->tgt[in];
        if (H->preds.n != 2 || (from(H->preds[0]) != L && from(H->preds[1]) != L))
          continue;
        u32 lk = from(H->preds[1]) == L;
        Block* S = H->preds[1 - lk];
        if (from(S) == L || (S != PE && (S->preds.n != 1 || S->preds[0] != PE)))
          continue;
        // E's advance: tc & -d in tc >> log2(d) passes, or passes << log2(d)
        Inst *i0 = E->args[1 - side], *D = E->args[side], *m = nullptr, *tc = nullptr;
        if (!isK(i0, 0)) {
          if (D->op != Op::Add || (D->args[0] != i0 && D->args[1] != i0))
            continue;
          D = D->args[D->args[0] == i0];
        }
        if (D->args.n != 2 || !isC(D->args[1]))
          continue;
        i64 d = 0, v = D->args[1]->imm;
        if (D->op == Op::And && v < 0 && !(-v & (-v - 1)))
          d = -v, tc = D->args[0];
        else if (D->op == Op::Shl && v > 0 && v < 32)
          d = 1ll << v, m = D->args[0];
        else
          continue;
        auto passes = [&](Inst* x) {
          return m ? x == m : x->op == Op::ShrL && x->args[0] == tc && isC(x->args[1]) && (u64)x->args[1]->imm < 32 && 1ll << x->args[1]->imm == d;
        };
        // the exit test: x != x0 + (passes << s), x stepping by 1 << s
        Inst* c = t->args[0];
        i64 ran = 0;
        if (c->args.n == 2)
          for (Inst* q : H->insts) {
            if (q->op != Op::Phi)
              break;
            i64 st;
            Inst *x = q->args[lk], *q0 = q->args[1 - lk], *a, *b;
            u32 s;
            if (!constAdd(x, q, st))
              continue;
            Inst* end = c->args[0] == x ? c->args[1] : c->args[1] == x ? c->args[0]
                                                                       : nullptr;
            if (end && (c->op == (in ? Op::Eq : Op::Ne)) && scaledSum(end, a, b, s) &&
                a == q0 && passes(b) && s < 63 && st == 1ll << s)
              ran = st;
          }
        if (!ran)
          continue;
        // every use of E is an address the loop has a pointer for; one of at
        // least the test's step is exact also where the arithmetic wraps
        ptrs.clear();
        bool ok = true;
        auto match = [&](Inst* add, u32 k) {
          for (Inst* q : H->insts) {
            if (q->op != Op::Phi)
              break;
            i64 st;
            Inst *q0 = q->args[1 - lk], *a = nullptr, *b = nullptr, *base = nullptr;
            u32 s = 0;
            if (q->ty != IT_W || !constAdd(q->args[lk], q, st) || st != d << k || st < ran)
              continue;
            if (isK(i0, 0))
              base = q0;
            else if (k ? scaledSum(q0, a, b, s) && b == i0 && s == k : q0->op == Op::Add && q0->args[1] == i0)
              base = k ? a : q0->args[0];
            if (!base || (q0->bb == S && S != PE && (q0->op != Op::Add || base->bb == S)))
              continue;
            Inst* o = add->args[0] == base ? add->args[1] : add->args[1] == base ? add->args[0]
                                                                                 : nullptr;
            if (o && (o == E || (o->op == Op::Shl && o->args[0] == E))) {
              ptrs.push(Ptr{add, q0, q->args[lk]});
              return true;
            }
          }
          return false;
        };
        for (Inst* u : E->users) {
          if (u->op == Op::DbgValue)
            continue;
          if (u->op == Op::Shl && u->args[0] == E && isC(u->args[1]) && (u64)u->args[1]->imm < 8)
            for (Inst* w : u->users)
              ok = ok && (w->op == Op::DbgValue || (w->op == Op::Add && match(w, (u32)u->args[1]->imm)));
          else
            ok = ok && u->op == Op::Add && match(u, 0);
        }
        if (!ok || !ptrs.n)
          continue;
        for (Ptr& p : ptrs) {
          if (p.init->bb == S && S != PE) {
            for (Inst* a : p.init->args)
              if (a->bb == S) {
                for (Inst* z : a->args)
                  if (z->bb == S)
                    toEnd(z, S, PE);
                toEnd(a, S, PE);
              }
            toEnd(p.init, S, PE);
          }
          Inst* j = insertAt(J, 0, Op::Phi, IT_W, E->loc);
          e++;
          for (Block* q : J->preds)
            addArg(j, q == R ? p.next : p.init);
          replace(p.add, j);
        }
        any = true;
        break;
      }
    }
  }
  if (any)
    memEpoch++;
  return any;
}

bool Opt::splitCritical() {
  struct Edge {
    Block* p;
    u32 j;
  };
  u32 n = f->blocks.n;
  Vec<u8> phis;
  phis.assign(n, 0);
  for (Block* S : f->blocks)
    if (S->preds.n >= 2)
      for (Inst* i : S->insts) {
        if (i->op != Op::Phi || !i->dead) {
          phis[S->id] = i->op == Op::Phi;
          break;
        }
      }
  auto branches = [](Block* p) { return p->succs.n > 1 && !(p->term()->op == Op::CondBr && p->term()->tgt[0] == p->term()->tgt[1]); };
  auto edges = [&](auto take) {
    for (Block* p : f->blocks)
      if (branches(p))
        for (u32 j = 0; j < p->succs.n; j++)
          if (phis[p->succs[j]->id])
            take(p->succs[j]->id, p, j);
  };
  // sorted by the block they enter, then the one they leave
  Vec<u32> end, next;
  end.assign(n + 1, 0);
  edges([&](u32 to, Block*, u32) { end[to + 1]++; });
  for (u32 k = 0; k < n; k++)
    end[k + 1] += end[k];
  if (!end[n])
    return false;
  Vec<Edge> in;
  in.resize(end[n]);
  edges([&](u32 to, Block* p, u32 j) { in[end[to]++] = Edge{p, j}; });
  next.resize(n);
  Vec<Block*> blocks;
  for (Block* S : f->blocks) {
    if (phis[S->id]) {
      for (u32 k = end[S->id]; k-- > (S->id ? end[S->id - 1] : 0);)
        next[in[k].p->id] = k;
      for (u32 k = 0; k < S->preds.n; k++)
        if (Block* p = S->preds[k]; branches(p)) {
          Block* E = edgeBlock(S, k, in[next[p->id]++].j);
          E->id = n++;
          blocks.push(E);
        }
    }
    blocks.push(S);
  }
  f->blocks = std::move(blocks);
  return true;
}

void splitCriticalEdges(IRModule& m, IRFunc* f) {
  // a branch whose ways all lead to one block is a jump: code placed on its
  // edge has no block of its own
  bool any = false;
  for (Block* b : f->blocks) {
    bool one = b->succs.n > 1;
    for (Block* s : b->succs)
      one &= s == b->succs[0];
    if (one)
      Opt(m, f).foldBranch(b);
    any |= one;
  }
  if (any)
    irCleanup(f);
  for (Block* s : f->blocks) {
    if (s->preds.n < 2 || !s->insts.n || s->insts[0]->op != Op::Phi)
      continue;
    for (Block* p : s->preds) {
      Inst* pt = p->term();
      if (p->succs.n > 1 && !(pt->op == Op::CondBr && pt->tgt[0] == pt->tgt[1])) {
        Opt(m, f).splitCritical();
        irCleanup(f);
        return;
      }
    }
  }
}

// A header of two nested loops (the inner one's preheader empty) has
// back edges that pass a phi its own value: those are the inner loop's,
// the other edges get a header of their own, the outer loop's (LLVM's
// LoopSimplify, separateNestedLoop). The inner loop's own headers may
// pass it on through phis not yet simplified.
RIVR_NOINLINE bool Opt::passes(Inst* v, Inst* x, u32 depth) {
  if (v == x)
    return true;
  if (v->op != Op::Phi || depth > 8)
    return false;
  for (Inst* a : v->args)
    if (a != v && !passes(a, x, depth + 1))
      return false;
  return true;
}

RIVR_NOINLINE bool Opt::separateNested(Block* H) {
  if (H->preds.n < 2)
    return false;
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
  Vec<Block*> outer;
  for (Inst* x : H->insts) {
    if (x->dead || x->op != Op::Phi)
      continue;
    outer.clear();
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

bool Opt::rotateLoops() {
  if (!hasLoops())
    return false;
  Vec<Block*> heads, orig;
  for (Block* b : loopHeaders)
    heads.push(b);
  msort(heads, [](Block* a, Block* b) { return a->id < b->id; });
  bool fresh = true, any = false, haveOrig = false;
  auto saveOrig = [&]() {
    if (haveOrig)
      return;
    orig.resize(f->blocks.n);
    for (u32 i = 0; i < f->blocks.n; i++)
      orig[i] = f->blocks[i];
    haveOrig = true;
  };
  for (u32 hi = 0; hi < heads.n; hi++) {
    Block* h = heads[hi];
    if (h->preds.n < 2)
      continue;
    if (!fresh) {
      dominators();
      fresh = true;
    }
    if (order[h->id] < 0)
      continue;
    saveOrig();
    if (separateNested(h)) {
      dominators();
      any = true;
    }
    if (rotate(h)) {
      fresh = false;
      any = true;
      Inst* t = h->term();
      if (t && t->op == Op::CondBr)
        for (Block* b : {t->tgt[0], t->tgt[1]})
          if (b->id > h->id && b->preds.n >= 2) {
            bool isOrig = false;
            for (Block* o : orig)
              if (o == b) {
                isOrig = true;
                break;
              }
            if (!isOrig)
              continue;
            bool seen = false;
            for (u32 k = hi + 1; k < heads.n; k++)
              if (heads[k] == b) {
                seen = true;
                break;
              }
            if (!seen) {
              u32 pos = heads.n;
              heads.push(b);
              while (pos > hi + 1 && heads[pos - 1]->id > b->id) {
                heads[pos] = heads[pos - 1];
                pos--;
              }
              heads[pos] = b;
            }
          }
    }
  }
  rotMark.trim();
  return any;
}

// --- address induction variables: strength reduction (Allen, Cocke and
// Kennedy, "Reduction of Operator Strength", 1981) by the target's
// address modes and costs (LLVM's LoopStrengthReduce, its formulae
// reduced to the choices below), linear function test replacement and
// the placement of the steps ---
RIVR_NOINLINE Inst* Opt::make(Op op, Inst* a, Inst* b, Block* bb, const Loc& loc) {
  return f->newInst(op, IT_W, bb, loc, a, b);
}

u32 Opt::indexOf(Block* b, Inst* x) {
  for (u32 j = 0; j < b->insts.n; j++)
    if (b->insts[j] == x)
      return j;
  return b->insts.n;
}

// only addresses of accesses (fp: of floats) and prefetches, or of
// constant offsets from it
RIVR_NOINLINE bool Opt::addressOnly(Inst* a, bool fp, bool vec) {
  for (Inst* u : a->users) {
    if (u->op == Op::DbgValue || u->op == Op::Prefetch)
      continue;
    bool fl = isFloatTy((u->op == Op::Store ? u->args[1] : u)->ty);
    if ((u->op == Op::Load || u->op == Op::Store) && u->args[0] == a && !(u->args.n > 1 && u->args[1] == a) && (fl || !fp))
      continue;
    if (vec && (u->op == Op::VLoad || u->op == Op::VStore) && u->args[0] == a && !fp) {
      bool other = false;
      for (u32 k = 1; k < u->args.n; k++)
        other |= u->args[k] == a;
      if (!other)
        continue;
    }
    if (u->op == Op::Add && isC(u->args[1]) && addressOnly(u, fp, vec))
      continue;
    return false;
  }
  return true;
}

// x + k (canonical constant) before instruction j of b
RIVR_NOINLINE Inst* Opt::addK(Inst* x, i64 k, Block* b, u32& j, const Loc& loc) {
  k = canonW(k, M.wordBits);
  if (!k)
    return x;
  Inst* c = f->emitConstAt(b, j++, k, IT_W, loc);
  return insertAt(b, j++, Op::Add, IT_W, loc, x, c);
}

Inst* Opt::op2(Op op, Inst* x, Inst* y, Block* b, u32& j, const Loc& loc) {
  return insertAt(b, j++, op, IT_W, loc, x, y);
}

// the leaves of the word sum at x: its operands that are no sums of one user in its block
RIVR_NOINLINE void Opt::sumLeaves(Inst* x, Vec<Inst*>& out, u32& depth, u32 d) {
  depth = d > depth ? d : depth;
  for (Inst* a : x->args)
    if (a->op == Op::Add && a->ty == IT_W && a->bb == x->bb && irRealUsers(a, 2) == 1)
      sumLeaves(a, out, depth, d + 1);
    else
      out.push(a);
}

// sums as balanced trees for wide in-order issue (tree-height reduction,
// Baer and Bovet, "Compilation of arithmetic expressions for parallel
// computations", IFIP 1968), level by level a shift that fuses (shAdd) with another term
bool Opt::balanceSums() {
  bool any = false;
  Vec<Inst*> items, next, fuse, rest;
  for (Block* b : f->blocks)
    for (u32 k = 0; k < b->insts.n; k++) {
      Inst* r = b->insts[k];
      if (r->dead || r->op != Op::Add || r->ty != IT_W)
        continue;
      bool inner = irRealUsers(r, 2) == 1;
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
          bool sh = x->op == Op::Shl && isC(x->args[1]) && (u64)x->args[1]->imm < 64 && (M.shAdd >> x->args[1]->imm & 1) && irRealUsers(x, 2) == 1;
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
      if (r->ptr && items[0]->op == Op::Add)
        items[0]->ptr = true;
      replace(r, items[0]);
      k = j;
      any = true;
    }
  return any;
}

// x * m: a shift for a power of two
RIVR_NOINLINE Inst* Opt::scaleK(Inst* x, i64 m, Block* b, u32& j, const Loc& loc) {
  if (m == 1)
    return x;
  u32 s = exactLog2(m);
  // a shift of a shift by constants: one shift
  if (s < 64 && x->op == Op::Shl && x->ty == IT_W && !x->imm && isC(x->args[1]) && (u64)x->args[1]->imm + s < M.wordBits) {
    s += (u32)x->args[1]->imm;
    x = x->args[0];
  }
  Inst* c = f->emitConstAt(b, j++, s < 64 ? (i64)s : m, IT_W, loc);
  return op2(s < 64 ? Op::Shl : Op::Mul, x, c, b, j, loc);
}

// log2 of a power of two m > 0, else 64
u32 Opt::exactLog2(i64 m) {
  if (m <= 0 || (m & (m - 1)))
    return 64;
  u32 s = 0;
  while ((1ll << s) < m)
    s++;
  return s;
}

RIVR_NOINLINE bool Opt::loopAt(Block* H, Loop& L) {
  L.H = H;
  if (!irMatchLoopHeader(f, H, L.P, L.pk, L.latches))
    return false;
  if (L.in.n == f->blocks.n && L.cfgEpoch == f->cfgEpoch) {
    for (Block* b : L.blocks)
      L.in[b->id] = 0;
  } else {
    L.in.assign(f->blocks.n, 0);
    L.cfgEpoch = f->cfgEpoch;
  }
  L.blocks.clear();
  L.in[H->id] = 1;
  L.blocks.push(H);
  for (Block* l : L.latches)
    if (!L.in[l->id]) {
      L.in[l->id] = 1;
      L.blocks.push(l);
    }
  for (u32 q = 1; q < L.blocks.n; q++) {
    Block* b = L.blocks[q];
    for (Block* p : b->preds)
      if (!L.in[p->id]) {
        L.in[p->id] = 1;
        L.blocks.push(p);
      }
  }
  u32 n = L.blocks.n;
  if (n <= 16) {
    Block** bp = L.blocks.p;
    for (u32 i = 1; i < n; i++) {
      Block* v = bp[i];
      u32 id = v->id, j = i;
      while (j > 0 && bp[j - 1]->id > id) {
        bp[j] = bp[j - 1];
        j--;
      }
      bp[j] = v;
    }
  } else {
    u32 minId = L.blocks[0]->id, maxId = minId;
    for (u32 i = 1; i < n; i++) {
      u32 id = L.blocks[i]->id;
      if (id < minId)
        minId = id;
      if (id > maxId)
        maxId = id;
    }
    if (maxId - minId <= n * 8) {
      u32 k = 0;
      const u8* inp = L.in.p;
      Block* const* fp = f->blocks.p;
      Block** bp = L.blocks.p;
      for (u32 id = minId; id <= maxId; id++)
        if (inp[id])
          bp[k++] = fp[id];
    } else
      msort(L.blocks, [](Block* a, Block* b) { return a->id < b->id; });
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
RIVR_NOINLINE bool Opt::invariantOp(const Loop& L, Inst* x, bool uncond) {
  Op o = x->op;
  bool vecOp = o == Op::VSplat || o == Op::VPack;
  bool constCall = isConstCall(M, x);
  if ((!numberable(x) && !vecOp && !constCall) || (!constCall && !x->args.n))
    return false;
  if (constCall && !uncond)
    return false;
  if (isVecTy(x->ty) && !M.vec.bytes) {
    if (!vecOp)
      return false;
    for (Block* b : L.blocks)
      for (Inst* y : b->insts)
        if (!y->dead && (y->op == Op::VLen || isCall(y->op) || y->op == Op::Syscall || y->op == Op::Asm))
          return false;
  }
  if (o >= Op::DivS && o <= Op::RemU) {
    Inst* b = x->args[1];
    u32 w = x->imm ? (u32)x->imm : M.wordBits;
    u64 m = lowMask(w), bv = (u64)b->imm & m;
    if (!isC(b) || !bv || ((o == Op::DivS || o == Op::RemS) && bv == m))
      return false;
  }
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
RIVR_NOINLINE Inst* Opt::hoistExpr(const Loop& L, Inst* x, Block* P) {
  for (Inst* a : x->args)
    if (L.in[a->bb->id])
      hoistExpr(L, a, P);
  Block* b = x->bb;
  for (u32 j = 0; j < b->insts.n; j++)
    if (b->insts[j] == x) {
      b->insts.erase(j);
      break;
    }
  P->insts.insert(P->insts.n - 1, x);
  x->bb = P;
  irEpoch++;
  if (isMemOrAddrOp(x->op))
    memEpoch++;
  changed = true;
  for (Inst* y : P->insts)
    if (y != x && !y->dead && (numberable(y) || y->op == Op::VSplat || y->op == Op::VPack || isConstCall(M, y)) &&
        valueEqual(x, y)) {
      replace(x, y);
      return y;
    }
  return x;
}

// x computed in L only from invariants and constants (moveToEnd lifts it)
RIVR_NOINLINE bool Opt::liftable(const Loop& L, Inst* x, u32 depth) {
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

// whether i may change what the load x of object obj (if known) reads
bool Opt::overwrites(Inst* i, Inst* x, Inst* obj) {
  if (i->dead)
    return false;
  if (i->op == Op::SlotEnd)
    return obj && obj->op == Op::Slot && i->imm == obj->imm;
  if (isMemBarrier(i->op) || i->vol)
    return !readOnlyObject(M, obj) && !(obj && obj->op == Op::Slot && slotPrivateAt((u32)obj->imm, i->bb));
  return (i->op == Op::Store || i->op == Op::VStore) &&
         mayAlias(i->args[0], irAccessBytes(i), x->args[0], x->size, i->bb, i->tc, x->tc);
}

bool Opt::hoistInvariants(bool pureOnly) {
  struct Edge {
    Block* H;
    u32 k;
  };
  bool any = false;
  Loop L;
  // delete single-exit finite counted loops with no side effects and no live-out uses
  for (bool del = true; del;) {
    del = false;
    dominators();
    if (!loopHeaders.n)
      return any;
    for (u32 r = rpo.n; r-- > 0;) {
      Block* H = rpo[r];
      if (H == f->blocks[0] || !loopAt(H, L) || L.latches.n != 1)
        continue;
      Block *exiting = nullptr, *exitBlock = nullptr;
      bool ok = true;
      for (Block* b : L.blocks) {
        for (Block* s : b->succs) {
          if (L.in[s->id]) {
            if (s != H && order[s->id] <= order[b->id]) {
              ok = false;
              break;
            }
          } else {
            if ((exiting && exiting != b) || (exitBlock && exitBlock != s)) {
              ok = false;
              break;
            }
            exiting = b;
            exitBlock = s;
          }
        }
        if (!ok)
          break;
        for (Inst* i : b->insts) {
          if (i->dead || i->op == Op::DbgValue)
            continue;
          bool pure = i->op == Op::Phi || i->op == Op::Br || i->op == Op::CondBr || i->op == Op::Switch ||
                      (numberable(i) && !(i->op >= Op::DivS && i->op <= Op::RemU));
          if (!pure || i->vol) {
            ok = false;
            break;
          }
          for (Inst* u : i->users)
            if (!u->dead && u->op != Op::DbgValue && !L.in[u->bb->id]) {
              ok = false;
              break;
            }
          if (!ok)
            break;
        }
        if (!ok)
          break;
      }
      if (!ok || !exiting || !exitBlock || !dominates(exiting, L.latches[0]))
        continue;
      Inst* t = exiting->term();
      if (!t || t->op != Op::CondBr || t->tgt[0] == t->tgt[1])
        continue;
      bool stayTrue = L.in[t->tgt[0]->id];
      if (stayTrue == L.in[t->tgt[1]->id])
        continue;
      Inst* c = t->args[0];
      if ((c->imm && c->imm != 32) || c->args.n != 2)
        continue;
      bool finite = false;
      for (Inst* iv : H->insts) {
        if (iv->op != Op::Phi)
          break;
        Inst* x = ivStep(L, iv);
        if (!x)
          continue;
        i64 step = x->args[1]->imm;
        for (Inst* v : {x, iv}) {
          if (c->args[0] != v && c->args[1] != v)
            continue;
          Inst* n = c->args[c->args[0] == v ? 1 : 0];
          if (L.in[n->bb->id])
            continue;
          if (stayTrue) {
            if ((c->op == Op::Ne && (step & 1)) ||
                ((c->op == Op::LtS || c->op == Op::LtU) &&
                 ((c->args[0] == v && step == 1) || (c->args[1] == v && step == -1))))
              finite = true;
          } else {
            if ((c->op == Op::Eq && (step & 1)) ||
                ((c->op == Op::LeS || c->op == Op::LeU) &&
                 ((c->args[1] == v && step == 1) || (c->args[0] == v && step == -1))))
              finite = true;
          }
        }
        if (finite)
          break;
      }
      if (!finite)
        continue;
      for (Block* b : L.blocks)
        for (Inst* i : b->insts)
          for (u32 k = i->users.n; k-- > 0;)
            if (!L.in[i->users[k]->bb->id])
              kill(i->users[k]);
      Loc loc = t->loc;
      for (Inst* i : H->insts)
        kill(i);
      H->insts.clear();
      Inst* br = make(Op::Br, nullptr, nullptr, H, loc);
      br->ty = IT_VOID;
      br->tgt[0] = exitBlock;
      H->insts.push(br);
      H->preds.clear();
      H->preds.push(L.P);
      H->succs.clear();
      H->succs.push(exitBlock);
      if (exiting != H) {
        for (Block*& p : exitBlock->preds)
          if (p == exiting)
            p = H;
        for (u32 k = 0; k < exiting->succs.n; k++)
          if (exiting->succs[k] == exitBlock) {
            exiting->succs[k] = exiting->succs.back();
            exiting->succs.pop();
            break;
          }
      }
      f->cfgEpoch++;
      irEpoch++;
      irCleanup(f);
      any = true;
      del = true;
      break;
    }
  }
  // a preheader for loops entered by a branch (the vectorizer runs before
  // their rotation) that compute invariants or load them in their test
  if (pureOnly) {
    Vec<Edge> entries;
    for (Block* H : rpo) {
      if (!loopAt(H, L) || L.P->succs.n == 1)
        continue;
      bool lift = false;
      for (Block* b : L.blocks)
        for (Inst* i : b->insts)
          lift |= !i->dead && !isC(i) && !isCmp(i->op) && i->args.n &&
                  liftable(L, i->op == Op::Load && b == H ? i->args[0] : i);
      if (lift)
        entries.push(Edge{H, L.pk});
    }
    for (Edge& e : entries)
      splitEdge(e.H, e.k);
    if (entries.n) {
      any = true;
      dominators();
    }
  }
  slotEscapeAnalysis();
  Vec<Inst*> xs, clobbers;
  Vec<Block*> rpoBlocks, exiting;
  u32 loadCap = std::max(2u, std::min(8u, M.addr.intRegs / 2u));
  auto deref = [&](Inst* ad, u32 sz) -> bool {
    i64 off = 0;
    Inst* base = addrBase(ad, off);
    if (base->op == Op::Slot)
      return off >= 0 && (u64)off + sz <= f->slots[(u32)base->imm].size;
    if (base->op == Op::Global)
      return off >= 0 && (u64)off + sz <= M.globals[(u32)base->imm].size;
    return false;
  };
  auto mayTrap = [&](Inst* i) -> bool {
    if (i->dead || i->op == Op::DbgValue)
      return false;
    Op o = i->op;
    if (isMemBarrier(o) || i->vol)
      return true;
    if (o >= Op::DivS && o <= Op::RemU) {
      Inst* b = i->args[1];
      u32 w = i->imm ? (u32)i->imm : M.wordBits;
      u64 m = lowMask(w), bv = (u64)b->imm & m;
      return !isC(b) || !bv || ((o == Op::DivS || o == Op::RemS) && bv == m);
    }
    if (o == Op::Load || o == Op::Store)
      return !i->size || !deref(i->args[0], i->size);
    return o == Op::VLoad || o == Op::VStore;
  };
  for (u32 r = rpo.n; r-- > 0;) {
    if (!loopAt(rpo[r], L) || L.P->succs.n != 1)
      continue;
    rpoBlocks.clear();
    for (Block* b : L.blocks)
      if (order[b->id] >= 0)
        rpoBlocks.push(b);
    msort(rpoBlocks, [&](Block* a, Block* b) { return order[a->id] < order[b->id]; });
    clobbers.clear();
    exiting.clear();
    bool hasLoad = false, hasConstCall = false;
    for (Block* b : rpoBlocks) {
      bool ex = b->succs.n == 0;
      for (Block* s : b->succs)
        if (!L.in[s->id])
          ex = true;
      if (ex)
        exiting.push(b);
      for (Inst* i : b->insts) {
        if (i->dead || i->op == Op::DbgValue)
          continue;
        if (i->op == Op::Load && !i->vol && i->size && !isVecTy(i->ty))
          hasLoad = true;
        if (isConstCall(M, i))
          hasConstCall = true;
        if (i->op == Op::Store || i->op == Op::VStore || isMemBarrier(i->op) || i->vol || i->op == Op::SlotEnd)
          clobbers.push(i);
      }
    }
    u32 hoistedLoads = 0;
    auto invAddr = [&](Inst* a) -> bool {
      if (!L.in[a->bb->id] || isC(a))
        return true;
      return a->op == Op::Add && a->args.n == 2 && isC(a->args[1]) &&
             (!L.in[a->args[0]->bb->id] || isC(a->args[0]));
    };
    auto canHoistLoad = [&](Inst* ld, bool uncond) -> bool {
      if (ld->vol || !ld->size || isVecTy(ld->ty) || hoistedLoads >= loadCap)
        return false;
      Inst* ad = ld->args[0];
      if (!invAddr(ad))
        return false;
      if (!deref(ad, ld->size) && !uncond)
        return false;
      Inst* obj = addrObj(ad);
      for (Inst* cl : clobbers)
        if (overwrites(cl, ld, obj))
          return false;
      return true;
    };
    Vec<u8> blkMayTrap, blkHasBackedge;
    if (hasLoad || hasConstCall) {
      blkMayTrap.assign(rpoBlocks.n, 0);
      blkHasBackedge.assign(rpoBlocks.n, 0);
      for (u32 yi = 0; yi < rpoBlocks.n; yi++) {
        Block* y = rpoBlocks[yi];
        for (Block* s : y->succs)
          if (L.in[s->id] && order[s->id] <= order[y->id]) {
            blkHasBackedge[yi] = 1;
            break;
          }
        for (Inst* i : y->insts)
          if (mayTrap(i)) {
            blkMayTrap[yi] = 1;
            break;
          }
      }
    }
    for (u32 bi = 0; bi < rpoBlocks.n; bi++) {
      Block* b = rpoBlocks[bi];
      bool uncondBlock = false;
      if ((hasLoad && hoistedLoads < loadCap) || hasConstCall) {
        bool domAll = true;
        for (Block* lt : L.latches)
          if (!dominates(b, lt)) {
            domAll = false;
            break;
          }
        for (Block* ex : exiting)
          if (domAll && !dominates(b, ex)) {
            domAll = false;
            break;
          }
        if (domAll) {
          uncondBlock = true;
          for (u32 yi = 0; yi < rpoBlocks.n; yi++) {
            if (dominates(b, rpoBlocks[yi]))
              continue;
            if (blkHasBackedge[yi] || blkMayTrap[yi]) {
              uncondBlock = false;
              break;
            }
          }
        }
      }
      xs.clear();
      for (Inst* x : b->insts)
        xs.push(x);
      bool trapped = false, hoistedInB = false;
      for (Inst* x : xs) {
        if (x->dead)
          continue;
        if (invariantOp(L, x, uncondBlock && !trapped)) {
          hoistExpr(L, x, L.P);
          any = hoistedInB = true;
        } else if ((!pureOnly || b == L.H) && x->op == Op::Load && canHoistLoad(x, uncondBlock && !trapped)) {
          hoistExpr(L, x, L.P);
          hoistedLoads++;
          any = hoistedInB = true;
        } else if (uncondBlock && !trapped) {
          trapped |= mayTrap(x);
        }
      }
      if (hoistedInB && blkMayTrap.n) {
        u8 mt = 0;
        for (Inst* i : b->insts)
          if (mayTrap(i)) {
            mt = 1;
            break;
          }
        blkMayTrap[bi] = mt;
      }
    }
    // Sink loop-exit-only narrow/extend ops to a single loop-dominated exit block.
    if (!pureOnly) {
      Block* exitB = nullptr;
      bool oneExit = true;
      for (Block* ex : exiting)
        for (Block* s : ex->succs)
          if (!L.in[s->id]) {
            if (!exitB)
              exitB = s;
            else if (exitB != s)
              oneExit = false;
          }
      if (oneExit && exitB) {
        bool domExit = true;
        for (Block* p : exitB->preds)
          if (!L.in[p->id]) {
            domExit = false;
            break;
          }
        if (domExit) {
          for (Block* b : rpoBlocks) {
            if (!dominates(b, exitB))
              continue;
            for (u32 j = b->insts.n; j-- > 0;) {
              Inst* x = b->insts[j];
              if (x->dead || (x->op != Op::ZExt && x->op != Op::SExt && x->op != Op::Trunc64))
                continue;
              bool hasUse = false, allOut = true;
              for (Inst* u : x->users) {
                if (u->op == Op::DbgValue)
                  continue;
                hasUse = true;
                if (L.in[u->bb->id]) {
                  allOut = false;
                  break;
                }
                if (u->op == Op::Phi) {
                  for (u32 k = 0; k < u->args.n; k++)
                    if (u->args[k] == x && !dominates(exitB, u->bb->preds[k])) {
                      allOut = false;
                      break;
                    }
                } else if (!dominates(exitB, u->bb)) {
                  allOut = false;
                }
                if (!allOut)
                  break;
              }
              if (!hasUse || !allOut)
                continue;
              xs.clear();
              for (Inst* u : x->users)
                if (u->op == Op::DbgValue && !dominates(exitB, u->bb))
                  xs.push(u);
              for (Inst* u : xs)
                dropArgs(u);
              b->insts.erase(j);
              u32 at = 0;
              while (at < exitB->insts.n && exitB->insts[at]->op == Op::Phi)
                at++;
              exitB->insts.insert(at, x);
              x->bb = exitB;
              any = changed = true;
            }
          }
        }
      }
    }
  }
  return any;
}

// a loop the count register may count (FT_CLOOP): innermost (no other
// block of it heads a loop), one latch, no calls or jumps through tables
// where the register does not survive them
RIVR_NOINLINE bool Opt::countable(const Loop& L) {
  if (!(M.features & FT_CLOOP) || L.latches.n != 1 || hasInnerLoop(*this, L))
    return false;
  for (Block* b : L.blocks) {
    for (Inst* i : b->insts) {
      if (i->dead)
        continue;
      if ((M.cloop & CL_NOCALL) && (isMemEffect(i->op) || expandCalls(M, i)))
        return false;
      if ((M.cloop & CL_NOJUMP) && (i->op == Op::Switch || i->op == Op::JumpTable))
        return false;
    }
  }
  return true;
}

// the step of a basic induction variable: a header phi's recurrence (addRec) by a constant
RIVR_NOINLINE Inst* Opt::ivStep(const Loop& L, Inst* iv) {
  AddRec r;
  return addRec(iv, L.pk, r) && r.konst() ? r.add : nullptr;
}

// or by a loop invariant register: an induction variable for the address
// induction variables only
RIVR_NOINLINE Inst* Opt::ivStepReg(const Loop& L, Inst* iv) {
  AddRec r;
  if (!addRec(iv, L.pk, r))
    return nullptr;
  Inst* s = r.step;
  return isC(s) || (s->ty == IT_W && (!L.in[s->bb->id] || invOp(L, s))) ? r.add : nullptr;
}

// an operation of the loop on invariants or constants only (an invariant
// step the loop computes), copied before instruction j of P by invCopy
RIVR_NOINLINE bool Opt::invOp(const Loop& L, Inst* s) {
  bool arith = s->op == Op::Add || s->op == Op::Sub || s->op == Op::Shl || s->op == Op::Mul;
  if (!arith || s->args.n != 2)
    return false;
  for (Inst* a : s->args)
    if (!isC(a) && L.in[a->bb->id])
      return false;
  return true;
}

RIVR_NOINLINE Inst* Opt::invCopy(const Loop& L, Inst* s, Block* P, u32& j) {
  if (!L.in[s->bb->id])
    return s;
  Inst* c = clone(s, P);
  P->insts.pop();
  for (u32 k = 0; k < s->args.n; k++)
    addArg(c, invCopy(L, s->args[k], P, j));
  putAt(P, j++, c);
  return c;
}

// b's branch on each iteration's path (b dominates the only latch) as a test of a
// recurrence against an invariant: the loop goes on where its compare holds
RIVR_NOINLINE bool Opt::countedAt(const Loop& L, Block* b, Counted& c) {
  return L.in[b->id] && L.latches.n == 1 && dominates(b, L.latches[0]) && loopTest(b, L.in, c.t) && c.t.cont &&
         counted(c.t, L.H, !L.pk, c) && !L.in[c.n->bb->id];
}

// the exit test of a loop with one latch: such a branch (of T) on the step x: x < n for a
// step of +1, n < x for -1 (down), with multi for any step of that sign, a register (up)
// or x != n (of the phi too) for a constant one; its compare, nullptr if none
RIVR_NOINLINE Inst* Opt::exitTest(const Loop& L, Inst* x, Inst*& n, bool& down, Block*& T, bool multi) {
  bool reg = !isC(x->args[1]);
  i64 step = reg ? 0 : x->args[1]->imm;
  Counted c;
  for (Block* b : L.blocks) {
    if (!countedAt(L, b, c) || c.r.add != x || c.t.rel == LoopTest::LE || irRealUsers(c.t.cmp, 2) != 1)
      continue;
    bool ne = c.t.rel == LoopTest::NE, dn = ne ? step < 0 : c.down;
    if (ne ? !multi || !step || (c.x != x && c.x != c.r.iv)
           : c.x != x || (reg ? !multi || dn : multi ? (dn ? step >= 0 : step <= 0)
                                                     : step != (dn ? -1 : 1)))
      continue;
    down = dn;
    n = c.n;
    T = b;
    return c.t.cmp;
  }
  return nullptr;
}

// the exit test compares words: a 32-bit compare of i0 and n extended
// from 32 bits as it compares (the counter runs between them)
RIVR_NOINLINE bool Opt::wordTest(Inst* c, Inst* i0, Inst* n) {
  bool sign = c->op == Op::LtS;
  return !c->imm || (c->imm == 32 && extendedFrom(i0, 32, sign) && extendedFrom(n, 32, sign));
}

// P is entered only where a < b holds (compare c's kind): the branch of
// its only predecessor on a < b, or the other way on b <= a (with to: P's
// own branch into to); with ranges (current dominators) also the facts at
// P's entry (factsAt) that hold either or decide it (unsigned 0 < b: b != 0)
RIVR_NOINLINE bool Opt::guarded(Block* P, Inst* c, Inst* a, Inst* b, Block* to, bool ranges) {
  // or constants that hold it, a constant below every constant of phis
  u32 sh = 64 - (c->imm ? (u32)c->imm : M.wordBits);
  auto holds = [&](auto& self, Inst* y, u32 depth) -> bool {
    if (y->op == Op::Phi && depth) {
      for (Inst* z : y->args)
        if (!self(self, z, depth - 1))
          return false;
      return true;
    }
    return isC(y) && (c->op == Op::LtS ? (i64)((u64)a->imm << sh) < (i64)((u64)y->imm << sh) : (u64)a->imm << sh < (u64)y->imm << sh);
  };
  if (isC(a) && holds(holds, b, 4))
    return true;
  if (isC(a) && isC(b))
    return false;
  Inst* gt = to ? P->term() : P->preds.n == 1 ? P->preds[0]->term()
                                              : nullptr;
  to = to ? to : P;
  Inst* g = gt && gt->op == Op::CondBr && gt->tgt[0] != gt->tgt[1] ? gt->args[0] : nullptr;
  Op le = c->op == Op::LtS ? Op::LeS : Op::LeU;
  if (g && g->imm == c->imm &&
      ((g->op == c->op && g->args[0] == a && g->args[1] == b && gt->tgt[0] == to) ||
       (g->op == le && g->args[0] == b && g->args[1] == a && gt->tgt[1] == to) ||
       (c->op == Op::LtU && isK(a, 0) &&
        ((g->op == Op::Ne && gt->tgt[0] == to) || (g->op == Op::Eq && gt->tgt[1] == to)) &&
        ((g->args[0] == b && isK(g->args[1], 0)) || (g->args[1] == b && isK(g->args[0], 0))))))
    return true;
  // d >=u (1 << s) implies 0 <u (d >> s); a 32-bit unsigned lower bound on d
  // also lower-bounds the full word since upper bits can only add >= 0
  if (g && (g->imm == c->imm || (!c->imm && g->imm == 32)) && c->op == Op::LtU && isK(a, 0) && b->op == Op::ShrL &&
      isC(b->args[1])) {
    u32 w = g->imm ? (u32)g->imm : M.wordBits;
    if ((u64)b->args[1]->imm < w) {
      u64 thr = 1ull << (u64)b->args[1]->imm;
      u64 mask = ~0ull >> (64 - w);
      Inst* x = b->args[0];
      if (g->args[0] != x && g->args[1] != x && x->op == Op::Add && isC(x->args[1]) && x->args[1]->imm < 0) {
        u64 k = 0ull - (u64)x->args[1]->imm;
        if (k <= mask - thr) {
          x = x->args[0];
          thr += k;
        }
      }
      if (gt->tgt[1] == to && g->args[0] == x && isC(g->args[1]) &&
          ((g->op == Op::LtU && ((u64)g->args[1]->imm & mask) >= thr) ||
           (g->op == Op::LeU && ((u64)g->args[1]->imm & mask) >= thr - 1)))
        return true;
      if (gt->tgt[0] == to && g->args[1] == x && isC(g->args[0]) &&
          ((g->op == Op::LeU && ((u64)g->args[0]->imm & mask) >= thr) ||
           (g->op == Op::LtU && ((u64)g->args[0]->imm & mask) >= thr - 1)))
        return true;
    }
  }
  Vec<Fact> fs;
  i64 v;
  if (!ranges || to != P)
    return false;
  factsAt(P, fs);
  // cl <=u n0 - a with a <= n0 and cl >= 1 implies a < n0 - (cl - 1)
  if (g && g->imm == c->imm && g->op == Op::LeU && gt->tgt[0] == to && b->op == Op::Sub &&
      ((g->args[1]->op == Op::Sub && g->args[1]->args[1] == a && b->args[0] == g->args[1]->args[0]) ||
       (isK(a, 0) && g->args[1] == b->args[0]))) {
    Inst *cl = g->args[0], *d = b->args[1];
    bool dIsClM1 = (d->op == Op::Sub && d->args[0] == cl && isK(d->args[1], 1)) ||
                   (d->op == Op::Add && d->args[0] == cl && isK(d->args[1], -1));
    bool clPos = cl->op == Op::VLen ||
                 (cl->op == Op::Add && cl->args[0]->op == Op::VLen && isC(cl->args[1]) && cl->args[1]->imm >= 0);
    if (dIsClM1 && clPos && decides(fs, le, a, b->args[0], (u32)c->imm, v) && v)
      return true;
  }
  // a + min_u(lim - a, span) with a < lim and span > 0 implies a < b
  if (b->op == Op::Add && (b->args[0] == a || b->args[1] == a)) {
    Inst* take = b->args[0] == a ? b->args[1] : b->args[0];
    Inst *rem = nullptr, *span = nullptr;
    if (take->op == Op::UMin) {
      rem = take->args[0];
      span = take->args[1];
      if (span->op == Op::Sub && span->args[1] == a)
        std::swap(rem, span);
    } else if (take->op == Op::Select && take->args[0]->op == Op::LtU &&
               take->args[0]->args[0] == take->args[1] && take->args[0]->args[1] == take->args[2]) {
      rem = take->args[1];
      span = take->args[2];
    }
    auto posSpan = [](Inst* s) {
      if (isC(s) && s->imm > 0)
        return true;
      if (s->op == Op::VLen)
        return true;
      if (s->op == Op::Shl && s->args[0]->op == Op::VLen && isC(s->args[1]) && s->args[1]->imm > 0 && s->args[1]->imm < 16)
        return true;
      if ((s->op == Op::Sub || s->op == Op::Add) && s->args[0]->op == Op::Shl && s->args[0]->args[0]->op == Op::VLen &&
          s->args[1] == s->args[0]->args[0] && isC(s->args[0]->args[1]) && s->args[0]->args[1]->imm > 0 && s->args[0]->args[1]->imm < 16)
        return true;
      return s->op == Op::Mul && s->args[0]->op == Op::VLen && isC(s->args[1]) && s->args[1]->imm > 0 && s->args[1]->imm <= 65536;
    };
    if (rem && rem->op == Op::Sub && rem->args[1] == a && posSpan(span)) {
      Inst* lim = rem->args[0];
      if (decides(fs, c->op, a, lim, (u32)c->imm, v) && v)
        return true;
      if (a->op == Op::Phi && a->bb == P && P->preds.n == 2) {
        bool all = true;
        for (u32 k = 0; k < P->preds.n && all; k++) {
          Block* pr = P->preds[k];
          all &= guarded(pr, c, a->args[k], lim, P, false) || guarded(pr, c, a->args[k], lim, nullptr, true);
        }
        if (all)
          return true;
      }
    }
  }
  for (const Fact& F : fs)
    if (F.c->op == le && !F.v && F.c->imm == c->imm && F.c->args.n == 2 && F.c->args[0] == b && F.c->args[1] == a)
      return true;
  if (decides(fs, c->op, a, b, (u32)c->imm, v))
    return v;
  // a phi whose every incoming value holds it on its edge, b defined above
  // the phi's block (the same value on each)
  if (a->op != Op::Phi || guardDepth >= 2)
    return false;
  Block* Q = a->bb;
  bool above = isC(b);
  for (Block* d = Q; !above && d->id < idom.n && idom[d->id] >= 0 && idom[d->id] != (i32)d->id;)
    above = (d = f->blocks[(u32)idom[d->id]]) == b->bb;
  if (!above)
    return false;
  bool all = true;
  guardDepth++;
  for (u32 k = 0; k < Q->preds.n && all; k++)
    all &= guarded(Q->preds[k], c, a->args[k], b, Q, false) || guarded(Q->preds[k], c, a->args[k], b, nullptr, true);
  guardDepth--;
  return all;
}

// a memory access at p (plus constants, shifts or an invariant) in a block that
// runs on every iteration (dominating the latches): p stays in one object
RIVR_NOINLINE bool Opt::everyIteration(const Loop& L, Inst* p) {
  for (Inst* u : p->users) {
    bool mem = (u->op == Op::Load || u->op == Op::Store || u->op == Op::VLoad || u->op == Op::VStore) && u->args[0] == p;
    if (mem) {
      bool all = true;
      for (Block* l : L.latches)
        all &= dominates(u->bb, l);
      if (all)
        return true;
    } else if (L.in[u->bb->id] &&
               ((u->op == Op::Add && (isC(u->args[1]) || !L.in[u->args[u->args[0] == p]->bb->id])) ||
                (u->op == Op::Shl && u->args[0] == p && isC(u->args[1]) && u->args[1]->imm > 0 && u->args[1]->imm < M.wordBits)) &&
               everyIteration(L, u)) {
      return true;
    }
  }
  return false;
}

bool Opt::sameSym(const Vec<Sym>& a, const Vec<Sym>& b) {
  if (a.n != b.n)
    return false;
  for (u32 j = 0; j < a.n; j++)
    if (a[j].v != b[j].v || a[j].f != b[j].f)
      return false;
  return true;
}

RIVR_NOINLINE void Opt::accessesAt(Inst* a, i64 d, bool plain, Vec<Acc>& out) {
  for (Inst* u : a->users)
    if (u->op == Op::Load || u->op == Op::Store || u->op == Op::VLoad || u->op == Op::VStore || u->op == Op::Prefetch)
      out.push(Acc{u, d, plain});
    else if (u->op == Op::Add)
      accessesAt(u, d + u->args[1]->imm, false, out);
}

// the cost model of one group, for iv stepped by c (or by a register:
// reg) in block X, the exit test in T (null: none)
RIVR_NOINLINE void Opt::costs(Group& g, const Loop& L, i64 c, bool reg, Block* X, const Vec<Group>& gs, Block* T) {
  const AddrModes& am = M.addr;
  bool indexed = M.features & FT_INDEXED, none = false, shift = false, disp = false, fitDisp = false;
  u32 idxMiss = 0;
  for (Acc& a : g.acc) {
    // prefetches without an index form
    bool isSt = a.m->op == Op::Store || a.m->op == Op::VStore;
    u32 sz = (a.m->op == Op::VLoad || a.m->op == Op::VStore) ? 16 : a.m->size;
    u32 sh = indexed && a.m->op != Op::Prefetch
                 ? am.shiftsOf(sz, (isSt ? a.m->args[1] : a.m)->ty, isSt)
                 : 0;
    if (!(sh & 1))
      none = true;
    else if (g.s >= 8 || !(sh >> g.s & 1))
      shift = true;
    disp |= a.d && !a.plain && !am.indexDisp;
    if (!am.indexDisp && !am.dispFits(a.d, isFloatTy((isSt ? a.m->args[1] : a.m)->ty)))
      idxMiss++;
    else
      fitDisp = true;
  }
  // the invariant terms: one more sum; without index+disp, each out-of-range
  // displacement costs its own add (and shladd/add when unindexed)
  g.idx = (fitDisp && (none || disp)) + idxMiss * (1 + (u32)none) + (g.sym.n > 0);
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
    if (m->bb != X || m->op == Op::Prefetch || m->op == Op::VLoad || m->op == Op::VStore)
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
RIVR_NOINLINE bool Opt::dies(Inst* v, Inst* iv, Inst* cmp, const Vec<u8>& gone, u32 depth, const Loop* L, const Loop* X,
                             Inst* xs) {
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
RIVR_NOINLINE bool Opt::testMoves(const Loop& L, Block* T, Inst* x, i64 c, u32 mask, bool sc, const Vec<Group>& gs,
                                  bool testPre) {
  for (u32 k = 0; k < gs.n; k++) {
    const Group& g = gs[k];
    bool p = mask >> k & 1;
    if (!p && !(sc && g.shift && !g.sym.n))
      continue;
    u64 a = (u64)(g.m < 0 ? -g.m : g.m);
    if (!a || (a & (a - 1)) || (!testPre && !dominates(p ? g.at : x->bb, T)))
      continue;
    if (c && a == 1)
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

static bool posRegStep(Inst* s) {
  if (s->op == Op::VLen)
    return true;
  if (s->op == Op::Shl && s->args[0]->op == Op::VLen && Opt::isC(s->args[1]) && s->args[1]->imm > 0 && s->args[1]->imm < 16)
    return true;
  return s->op == Op::Mul && s->args[0]->op == Op::VLen && Opt::isC(s->args[1]) && s->args[1]->imm > 0 && s->args[1]->imm <= 64;
}

RIVR_NOINLINE static bool collectIVGroups(Opt& O, const Opt::Loop& L, Inst* iv, Inst* x, Vec<Opt::Group>& gs, Vec<Opt::Sym>& sym) {
  gs.clear();
  for (Block* b : L.blocks) {
    for (Inst* a : b->insts) {
      if (a->dead || a->op != Op::Add || a->ty != IT_W || !O.addressOnly(a, false, true))
        continue;
      for (u32 k = 0; k < 2; k++) {
        Inst* base = a->args[1 - k];
        Affine af;
        if (Opt::isC(base) || (L.in[base->bb->id] && !O.symbolic(base)) || !decomposeIVTerm(a->args[k], iv, x, L.in, af, sym))
          continue;
        i64 m = af.scale, d = af.offset;
        bool plain = !af.extra;
        Opt::Group* g = nullptr;
        i64 dd;
        for (Opt::Group& e : gs)
          if (e.b == base && e.m == m && !__builtin_sub_overflow(d, e.ks[0], &dd) && O.M.addr.dispFits(dd) && Opt::sameSym(e.sym, sym))
            g = &e;
        if (!g) {
          g = &gs.add();
          g->b = base;
          g->m = m;
          g->s = Opt::exactLog2(m);
          g->sym.clear();
          for (Opt::Sym& t : sym)
            g->sym.push(t);
        }
        g->uses.push(a);
        g->ks.push(d);
        O.accessesAt(a, d, plain, g->acc);
        break;
      }
    }
  }
  if (gs.n > 12 && !O.M.addr.dispLo && !O.M.addr.dispHi) {
    u32 n = 0;
    for (u32 k = 0; k < gs.n; k++) {
      Opt::Group* dst = nullptr;
      for (u32 e = 0; e < n; e++)
        if (gs[e].b == gs[k].b && gs[e].m == gs[k].m && Opt::sameSym(gs[e].sym, gs[k].sym)) {
          dst = &gs[e];
          break;
        }
      if (dst) {
        for (Inst* a : gs[k].uses)
          dst->uses.push(a);
        for (i64 d : gs[k].ks)
          dst->ks.push(d);
        for (const Opt::Acc& a : gs[k].acc)
          dst->acc.push(a);
      } else {
        if (n != k)
          gs[n] = std::move(gs[k]);
        n++;
      }
    }
    gs.resize(n);
  }
  return gs.n && gs.n <= 12;
}

RIVR_NOINLINE static bool pickIVPlan(Opt& O, const Opt::Loop& L, Inst* iv, Inst* x, Inst* sr, i64 c, Inst* cmp, Inst* n,
                                     bool down, Block* T, Vec<Opt::Group>& gs, Vec<u8>& rwMode, Vec<u8>& gone, Vec<i64>& ms,
                                     Vec<Inst*>& syms, u32& bestMask, bool& bestScaled, bool& bestRw) {
  for (Opt::Group& g : gs)
    O.costs(g, L, c, sr, x->bb, gs, T);
  // exit values (LLVM IndVarSimplify's rewriteLoopExitValues): the
  // uses of iv and x after the loop, phis of exit edges leaving the
  // loop or others, become (q - b) >> s of a pointer q = b + iv << s
  // of the loop, so iv may die
  bool exitRw = !sr || posRegStep(sr);
  Inst* i0 = iv->args[L.pk];
  bool counted = cmp && !sr && !down && cmp->op != Op::Ne && O.countable(L);
  bool exitBound = cmp && cmp->op != Op::Ne && O.wordTest(cmp, i0, n) &&
                   O.guarded(L.P, cmp, down ? n : i0, down ? i0 : n, nullptr, true);
  bool neSafe = cmp && cmp->op == Op::Ne && !sr && O.wordTest(cmp, i0, n) &&
                (!down || !cmp->imm || (c == -1 && Opt::isK(n, 0)));
  bool testPre = neSafe && (cmp->args[0] == iv || cmp->args[1] == iv);
  bool exitOk = cmp && (counted || exitBound || neSafe);
  // 0: cannot rewrite exit values, 1: exact or ShrL, 2: ShrA
  auto fitsBits = [&](Inst* v, u32 b, bool sign) {
    if (!b)
      return Opt::isC(v) && !v->imm;
    if (b >= O.M.wordBits)
      return true;
    if (O.extendedFrom(v, b, sign, 4))
      return true;
    return v->zeroAbove && v->zeroAbove <= (sign ? b - 1 : b);
  };
  rwMode.assign(gs.n, 0);
  if (exitRw) {
    for (u32 k = 0; k < gs.n; k++) {
      Opt::Group& g = gs[k];
      if (g.back || g.s >= O.M.wordBits)
        continue;
      if (!g.s) {
        rwMode[k] = 1;
        continue;
      }
      if (sr)
        continue;
      u32 bits = O.M.wordBits - g.s;
      if (exitBound && (c == 1 || c == -1)) {
        if (fitsBits(i0, bits, false) && fitsBits(n, bits, false))
          rwMode[k] = 1;
        else if (cmp->op == Op::LtS && fitsBits(i0, bits, true) && fitsBits(n, bits, true))
          rwMode[k] = 2;
      }
      if (!rwMode[k] && neSafe && c == -1 && Opt::isK(n, 0) && bits > 1 && fitsBits(i0, bits - 1, false))
        rwMode[k] = 2;
      if (!rwMode[k] && O.M.wordBits == 64 && bits > 2 && c > 0 && (u64)c < (1ull << (bits - 2)) &&
          fitsBits(i0, bits - 1, false)) {
        bool every = false;
        for (const Opt::Acc& a : g.acc) {
          bool dom = true;
          for (Block* l : L.latches)
            dom &= O.dominates(a.m->bb, l);
          every |= dom;
        }
        if (every)
          rwMode[k] = 1;
      }
    }
  }
  gone.resize(O.f->nextId);
  // every choice: groups as pointers (mask), the scaled index of the
  // other ones as induction variables of their own (sc); per
  // iteration the instructions, and the registers beside the ones
  // they free (a margin of one where there are 24 or more)
  bestMask = 0;
  bestScaled = false;
  bestRw = false;
  i64 bestCost = -1;
  i32 bestRegs = 0;
  // beyond the old margin what the loop's register pressure leaves
  i32 slack = O.M.addr.intRegs >= 24 ? 1 : 0, room = (i32)O.M.addr.intRegs - loopValues(O.f, L.in);
  slack = room > slack ? room : slack;
  for (u32 mask = 0; mask < 1u << gs.n; mask++)
    for (u32 sc = 0; sc < 2; sc++) {
      i64 cost = 0;
      i32 regs = 0;
      bool scaledOk = true;
      ms.clear();
      gone.fill(0);
      for (u32 k = 0; k < gs.n; k++) {
        Opt::Group& g = gs[k];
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
          for (Opt::Sym& t : gs[k].sym) {
            bool seen = false;
            for (Inst* v : syms)
              seen |= v == t.v;
            if (!seen) {
              syms.push(t.v);
              regs -= !Opt::isC(t.v) && t.v != sr && O.dies(t.v, iv, nullptr, gone, 0, &L);
            }
          }
      if (sc && (sr || !scaledOk || !ms.n))
        continue;
      cost += ms.n;
      regs += sc ? (i32)ms.n : 0;
      bool rwOk = false;
      for (u32 k = 0; k < gs.n; k++)
        rwOk |= exitRw && (mask >> k & 1) && rwMode[k];
      bool plain = O.dies(iv, iv, cmp, gone), rw = !plain && rwOk && O.dies(iv, iv, cmp, gone, 0, nullptr, &L, x);
      bool dead = (cmp ? exitOk : true) && (mask || sc) && (plain || rw) &&
                  (!cmp || counted || O.testMoves(L, T, x, c, mask, sc, gs, testPre));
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
        muls += !sc && Opt::exactLog2(e) == 64 && O.M.addr.intRegs > 8;
      cost = cost * 16 + muls;
      if (regs > slack || (bestCost >= 0 && (cost > bestCost || (cost == bestCost && regs >= bestRegs))))
        continue;
      bestCost = cost;
      bestRegs = regs;
      bestMask = mask;
      bestScaled = sc;
      bestRw = rw;
    }
  return bestCost >= 0;
}

RIVR_NOINLINE static bool applyIVPlan(Opt& O, const Opt::Loop& L, Block* H, Inst* iv, Inst* x, Inst*& sr, i64 c,
                                      Vec<Opt::Group>& gs, const Vec<u8>& rwMode, u32 bestMask, bool bestScaled, bool bestRw,
                                      Vec<i64>& ms, Vec<Inst*>& scaled, Inst*& rwQ, Inst*& rwBase, u32& rwS, bool& rwSign) {
  Loc loc = x->loc;
  Block* P = L.P;
  Inst* i0 = iv->args[L.pk];
  bool did = false;
  // pointers and scaled induction variables: i0 * m on entry, stepped
  // after x by c * m, or at the end of its accesses' block B
  // (a register step rs: at the end of B, or before at)
  auto newIV = [&](Inst* start, i64 step, Block* B, Inst* rs = nullptr, Inst* before = nullptr) {
    Inst* q = O.insertAt(H, 0, Op::Phi, IT_W, loc);
    u32 at = before ? Opt::indexOf(B, before) : B == x->bb && !rs ? Opt::indexOf(B, x) + 1
                                                                  : B->insts.n - 1;
    Inst* next = rs ? O.op2(Op::Add, q, rs, B, at, loc) : O.addK(q, step, B, at, loc);
    for (u32 e = 0; e < H->preds.n; e++)
      addArg(q, e == L.pk ? start : next);
    return q;
  };
  ms.clear();
  scaled.clear();
  rwQ = rwBase = nullptr;
  rwS = 0;
  rwSign = false;
  if (sr) {
    u32 j = P->insts.n - 1;
    sr = O.invCopy(L, sr, P, j);
  }
  for (u32 k = 0; k < gs.n; k++) {
    Opt::Group& g = gs[k];
    i64 cm = (i64)((u64)c * (u64)g.m);
    if (bestMask >> k & 1) {
      u32 j = P->insts.n - 1;
      Inst* b = g.b;
      if (L.in[b->bb->id]) {
        b = O.clone(b, P);
        P->insts.pop();
        Opt::putAt(P, j++, b);
      }
      bool inb = g.uses.n > 0;
      for (Inst* a : g.uses)
        inb &= a->ptr;
      Inst* st = b;
      for (Opt::Sym& t : g.sym) {
        Inst* prev = st;
        st = t.f < 0 && t.f != INT64_MIN ? O.op2(Op::Sub, st, O.scaleK(t.v, -t.f, P, j, loc), P, j, loc)
                                         : O.op2(Op::Add, st, O.scaleK(t.v, t.f, P, j, loc), P, j, loc);
        if (inb && st != prev && st->op == Op::Add)
          st->ptr = true;
      }
      bool rwg = bestRw && !rwQ && rwMode[k];
      Inst* base = rwg ? O.addK(st, g.d0, P, j, loc) : nullptr;
      Inst* prev = st;
      st = O.op2(Op::Add, st, O.scaleK(i0, g.m, P, j, loc), P, j, loc);
      if (inb && st != prev && st->op == Op::Add)
        st->ptr = true;
      st = O.addK(st, g.d0, P, j, loc);
      Inst* rs = sr ? O.scaleK(sr, g.m, P, j, loc) : nullptr;
      // a pre form of a register step: the step before the first address, which the addresses take
      Inst* first = nullptr;
      if (g.back) {
        st = O.op2(Op::Sub, st, rs, P, j, loc);
        u32 firstPos = ~0u;
        for (Inst* a : g.uses) {
          u32 p = Opt::indexOf(g.at, a);
          if (!first || p < firstPos) {
            first = a;
            firstPos = p;
          }
        }
      }
      Inst* q = newIV(st, cm, g.at, rs, first);
      if (rwg) {
        rwQ = q;
        rwBase = base;
        rwS = g.s;
        rwSign = rwMode[k] == 2;
      }
      Inst* next = q->args[L.pk == 0 ? 1 : 0];
      // stepped after x: addresses after the step take it, q dies there
      bool after = !g.back && !rs && g.at == x->bb;
      if (after) {
        u32 nextPos = Opt::indexOf(g.at, next);
        for (Inst* a : g.uses) {
          after &= a->bb == g.at ? Opt::indexOf(g.at, a) > nextPos : O.dominates(g.at, a->bb);
          if (!after)
            break;
        }
      }
      Inst* from = g.back || after ? next : q;
      for (u32 u = 0; u < g.uses.n; u++) {
        Inst* a = g.uses[u];
        u32 ja = Opt::indexOf(a->bb, a);
        O.replace(a, O.addK(from, (i64)((u64)g.ks[u] - (u64)g.d0 - (after ? (u64)cm : 0)), a->bb, ja, a->loc));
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
      j0 = newIV(O.scaleK(i0, g.m, P, j, loc), cm, x->bb);
      ms.push(g.m);
      scaled.push(j0);
    }
    bool inb = g.uses.n > 0;
    for (Inst* a : g.uses)
      inb &= a->ptr;
    Inst* t = nullptr;
    if (one) {
      u32 j = Opt::indexOf(B, g.uses[0]);
      for (u32 u = 1; u < g.uses.n; u++) {
        u32 p = Opt::indexOf(B, g.uses[u]);
        if (p < j)
          j = p;
      }
      t = O.op2(Op::Add, g.b, sc ? j0 : O.scaleK(iv, g.m, B, j, loc), B, j, loc);
      if (inb && t != g.b && t->op == Op::Add)
        t->ptr = true;
    }
    for (u32 u = 0; u < g.uses.n; u++) {
      Inst* a = g.uses[u];
      u32 ja = Opt::indexOf(a->bb, a);
      Inst* ta = t ? t : O.op2(Op::Add, g.b, j0, a->bb, ja, a->loc);
      if (!t && a->ptr && ta != g.b && ta->op == Op::Add)
        ta->ptr = true;
      O.replace(a, O.addK(ta, g.ks[u], a->bb, ja, a->loc));
    }
    did = true;
  }
  return did;
}

RIVR_NOINLINE static void rewriteIVExits(Opt& O, const Opt::Loop& L, Inst* iv, Inst* x, Inst* sr, i64 c, Inst* rwQ,
                                         Inst* rwBase, u32 rwS, bool rwSign) {
  Loc loc = x->loc;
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
        if (u->op == Op::Phi && E->id < L.in.n && L.in[E->id])
          E = O.splitEdge(u->bb, k);
        u32 j = u->op == Op::Phi ? E->insts.n - 1 : Opt::indexOf(E, u);
        bool nx = O.dominates(qn->bb, E->id < L.in.n ? E : E->preds[0]);
        Inst* d = O.op2(Op::Sub, nx ? qn : rwQ, rwBase, E, j, loc);
        if (rwS) {
          Inst* sh = O.f->emitConstAt(E, j++, rwS, IT_W, loc);
          d = O.op2(rwSign ? Op::ShrA : Op::ShrL, d, sh, E, j, loc);
        }
        Inst* val = d;
        if (sr) {
          if (e != nx)
            val = O.op2(e ? Op::Add : Op::Sub, d, sr, E, j, loc);
        } else {
          val = O.addK(d, (i64)((e ? (u64)c : 0) - (nx ? (u64)c : 0)), E, j, loc);
        }
        O.setArg(u, k, val);
      }
  }
}

namespace {
struct IVWork {
  static constexpr bool relocatable = true;
  Block* H;
  Vec<Inst*> phis;
  u32 next = 0;
};
}  // namespace

// The loops change in rounds: one induction variable of each loop of
// separate nests, then the function is cleaned up once for all of them.
bool Opt::reduceIVs() {
  if (!hasLoops())
    return false;
  Vec<Block*> heads;
  for (Block* b : loopHeaders)
    heads.push(b);
  msort(heads, [](Block* a, Block* b) { return a->id < b->id; });
  Vec<IVWork> work;
  for (Block* b : heads)
    work.add().H = b;
  bool any = false;
  Loop L;
  Vec<Group> gs;
  Vec<u8> gone, rwMode;
  Vec<i64> ms;
  Vec<Inst*> scaled, syms;
  Vec<Sym> sym;
  Vec<u8> busy;  // by block, this round: 1 in a loop that changed or waits, 2 its header
  while (work.n) {
    bool changed = false, bounds = false;
    u32 left = 0;
    busy.assign(f->blocks.n, 0);
    for (u32 w = 0; w < work.n; w++) {
      Block* H = work[w].H;
      // (new blocks renumber them: the other loops wait too)
      bool wait = busy.n != f->blocks.n;
      if (!wait && !loopAt(H, L))
        continue;
      wait = wait || (busy[H->id] & 1);
      for (u32 k = 0; k < L.blocks.n && !wait; k++)
        wait = busy[L.blocks[k]->id] & 2;
      Vec<Inst*>& phis = work[w].phis;
      if (!wait && !phis.n)
        for (Inst* x : H->insts) {
          if (x->op != Op::Phi)
            break;
          phis.push(x);
        }
      // one round over the loop each: not for many times the registers' number
      if (phis.n > 8 * M.addr.intRegs)
        continue;
      bool did = false;
      while (!wait && !did && work[w].next < phis.n) {
        Inst *iv = phis[work[w].next++], *x = ivStepReg(L, iv);
        if (!x)
          continue;
        // a register step: pointers stepped by its multiples
        Inst* sr = isC(x->args[1]) ? nullptr : x->args[1];
        i64 c = sr ? 0 : x->args[1]->imm;
        if (!collectIVGroups(*this, L, iv, x, gs, sym))
          continue;
        // the exit: a counted loop's register (FT_CLOOP), or a test of
        // another induction variable (linear function test replacement)
        Inst* n = nullptr;
        bool down = false;
        Block* T = nullptr;
        Inst* cmp = (!sr || posRegStep(sr)) ? exitTest(L, x, n, down, T, true) : nullptr;
        u32 bestMask = 0;
        bool bestScaled = false, bestRw = false;
        // the round's changes keep every value, and so its zeroAbove
        if (!bounds)
          setZeroAbove();
        bounds = true;
        if (!pickIVPlan(*this, L, iv, x, sr, c, cmp, n, down, T, gs, rwMode, gone, ms, syms, bestMask, bestScaled, bestRw))
          continue;
        Inst *rwQ = nullptr, *rwBase = nullptr;
        u32 rwS = 0;
        bool rwSign = false;
        did = applyIVPlan(*this, L, H, iv, x, sr, c, gs, rwMode, bestMask, bestScaled, bestRw, ms, scaled, rwQ, rwBase, rwS, rwSign);
        if (rwQ)
          rewriteIVExits(*this, L, iv, x, sr, c, rwQ, rwBase, rwS, rwSign);
      }
      if (!did && !wait)
        continue;
      changed |= did;
      dominators();
      if (busy.n == f->blocks.n) {
        for (Block* b : L.blocks)
          busy[b->id] |= 1;
        busy[H->id] |= 2;
      }
      if (left != w)
        work[left] = std::move(work[w]);
      left++;
    }
    work.resize(left);
    if (changed) {
      irCleanup(f);
      dominators();
    }
    any |= changed;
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
bool Opt::lftr() {
  if (!hasLoops())
    return false;
  bool any = false;
  Vec<Block*> heads;
  for (Block* b : loopHeaders)
    heads.push(b);
  msort(heads, [](Block* a, Block* b) { return a->id < b->id; });
  Loop L;
  for (Block* H : heads) {
    if (!loopAt(H, L))
      continue;
    for (Inst* iv : H->insts) {
      if (iv->op != Op::Phi)
        break;
      Inst* x = ivStepReg(L, iv);
      Inst* sr = x && !isC(x->args[1]) ? x->args[1] : nullptr;
      if (sr && !posRegStep(sr))
        continue;
      Inst* n = nullptr;
      bool down = false;
      Block* T = nullptr;
      Inst* cmp = x ? exitTest(L, x, n, down, T, true) : nullptr;
      if (!cmp)
        continue;
      bool only = true;
      for (Inst* u : iv->users)
        only &= u == x || u == cmp || u->op == Op::DbgValue;
      for (Inst* u : x->users)
        only &= u == iv || u == cmp || u->op == Op::DbgValue;
      Inst* i0 = iv->args[L.pk];
      bool neSafe = cmp->op == Op::Ne && !sr && wordTest(cmp, i0, n) &&
                    (!down || !cmp->imm || (x->args[1]->imm == -1 && isK(n, 0)));
      if (!only || !wordTest(cmp, i0, n) ||
          (cmp->op != Op::Ne ? !guarded(L.P, cmp, down ? n : i0, down ? i0 : n, nullptr, true) : !neSafe))
        continue;
      bool testPre = neSafe && (cmp->args[0] == iv || cmp->args[1] == iv);
      i64 step = sr ? 0 : x->args[1]->imm;
      u64 astep = step < 0 ? 0 - (u64)step : (u64)step;
      u64 wmask = lowMask(M.wordBits);
      auto isMult = [&](Inst* y, u64 s) {
        bool p2 = (s & (s - 1)) == 0;
        if (isC(y) && ((u64)y->imm & wmask) % s == 0)
          return true;
        if (p2 && y->op == Op::And && isC(y->args[1]) && ((u64)y->args[1]->imm & (s - 1)) == 0)
          return true;
        if (p2 && y->op == Op::Mul && isC(y->args[1]) && ((u64)y->args[1]->imm & (s - 1)) == 0)
          return true;
        return p2 && y->op == Op::Shl && isC(y->args[1]) && (u64)y->args[1]->imm < M.wordBits &&
               ((1ull << y->args[1]->imm) & (s - 1)) == 0;
      };
      auto diffMult = [&](Inst* a, Inst* b, u64 s) {
        if (s == 1)
          return true;
        bool p2 = (s & (s - 1)) == 0;
        if (isC(a) && isC(b) && (((u64)a->imm - (u64)b->imm) & wmask) % s == 0)
          return true;
        if ((b->op == Op::RemS || b->op == Op::RemU) && b->args[0] == a && isC(b->args[1]) &&
            b->args[1]->imm > 0 && (u64)b->args[1]->imm == s)
          return true;
        if (p2 && b->op == Op::And &&
            ((b->args[0] == a && isC(b->args[1]) && (u64)b->args[1]->imm == s - 1) ||
             (b->args[1] == a && isC(b->args[0]) && (u64)b->args[0]->imm == s - 1)))
          return true;
        if (b->op == Op::Sub && b->args[0] == a && isMult(b->args[1], s))
          return true;
        return isC(b) && !b->imm && isMult(a, s);
      };
      if (!sr && cmp->op != Op::Ne && !diffMult(down ? i0 : n, down ? n : i0, astep))
        continue;
      auto ptrAccess = [&](auto& self, Inst* p) -> bool {
        for (Inst* u : p->users) {
          bool mem = (u->op == Op::Load || u->op == Op::Store || u->op == Op::VLoad || u->op == Op::VStore) && u->args[0] == p;
          if (mem) {
            bool all = true;
            for (Block* l : L.latches)
              all &= dominates(u->bb, l);
            if (all)
              return true;
          } else if (L.in[u->bb->id] && u->op == Op::Add && isC(u->args[1]) && self(self, u)) {
            return true;
          }
        }
        return false;
      };
      Inst *q = nullptr, *y = nullptr;
      bool qUnsigned = false;
      u32 k = 64;
      for (Inst* p : H->insts) {
        if (p->op != Op::Phi)
          break;
        Inst* s = p == iv ? nullptr : (sr ? ivStepReg(L, p) : ivStep(L, p));
        if (!s || (!testPre && !dominates(s->bb, T)))
          continue;
        u32 e = 64;
        bool pUnsigned = false;
        if (sr) {
          if (isC(s->args[1]))
            continue;
          Inst* st = s->args[1];
          if (st == sr)
            e = 0;
          else if (st->op == Op::Shl && st->args[0] == sr && isC(st->args[1]) && st->args[1]->imm > 0 && st->args[1]->imm < 63)
            e = (u32)st->args[1]->imm;
          else if (st->op == Op::Mul && st->args[0] == sr && isC(st->args[1]))
            e = exactLog2(st->args[1]->imm);
          if (e >= 63 || e >= k || (!everyIteration(L, p) && !everyIteration(L, s)))
            continue;
          Inst* p0 = p->args[L.pk];
          bool isPtr = ptrAccess(ptrAccess, p) || ptrAccess(ptrAccess, s) || p0->ptr || p0->op == Op::Slot || p0->op == Op::Global;
          bool nonNeg = (isC(p0) && p0->imm >= 0) ||
                        (cmp->op == Op::LtU && ((p0 == i0 && !e) || (e && p0->op == Op::Shl && p0->args[0] == i0 &&
                                                                     isC(p0->args[1]) && p0->args[1]->imm == (i64)e)));
          if (cmp->op == Op::LtU && !isPtr && !nonNeg)
            continue;
          pUnsigned = cmp->op == Op::LtU || isPtr || nonNeg;
        } else {
          i64 st = s->args[1]->imm;
          u64 a = st < 0 ? 0 - (u64)st : (u64)st;
          if (!a || a % astep)
            continue;
          a /= astep;
          e = 0;
          while (e < 63 && (1ull << e) < a)
            e++;
          Inst *lo = down ? n : i0, *hi = down ? i0 : n;
          bool fits = cmp->op != Op::Ne && isC(lo) && !lo->imm && hi->op == Op::ShrL && isC(hi->args[1]) &&
                      hi->args[1]->imm >= (i64)e && hi->args[1]->imm < M.wordBits;
          if (e >= 63 || (1ull << e) != a || e >= k || (e && !fits && !everyIteration(L, p) && !everyIteration(L, s)))
            continue;
        }
        q = p;
        y = s;
        qUnsigned = pUnsigned;
        k = e;
      }
      if (!q)
        continue;
      Loc loc = cmp->loc;
      Block* P = L.P;
      u32 j = P->insts.n - 1;
      Inst* q0 = q->args[L.pk];
      bool up = sr ? true : (y->args[1]->imm > 0) == !down;
      Inst* end;
      auto isScaledI0 = [&](Inst* v) {
        return (k && v->op == Op::Shl && v->args[0] == i0 && isK(v->args[1], (i64)k)) ||
               (k && v->op == Op::Mul && v->args[0] == i0 && isK(v->args[1], (i64)(1ull << k))) ||
               (!k && v == i0);
      };
      if (up && isK(n, 0) && q0->op == Op::Add && (isScaledI0(q0->args[0]) || isScaledI0(q0->args[1]))) {
        end = isScaledI0(q0->args[0]) ? q0->args[1] : q0->args[0];
      } else if (up && !down && k && q0->op == Op::Shl && q0->args[0] == i0 && isC(q0->args[1]) && q0->args[1]->imm == (i64)k) {
        end = scaleK(n, (i64)(1ull << k), P, j, loc);
      } else {
        Inst* span;
        if (!sr && !down && k && isC(i0) && !i0->imm && n->op == Op::ShrL && isC(n->args[1]) && n->args[1]->imm == (i64)k &&
            dominates(n->args[0]->bb, P)) {
          Inst* mask = f->emitConstAt(P, j++, -(i64)(1ull << k), IT_W, loc);
          span = op2(Op::And, n->args[0], mask, P, j, loc);
        } else
          span = scaleK(op2(Op::Sub, n, i0, P, j, loc), (i64)(1ull << k), P, j, loc);
        end = op2(up ? Op::Add : Op::Sub, q0, span, P, j, loc);
      }
      Inst* t = T->term();
      u32 jt = T->insts.n - 1;
      Inst* ne = op2(sr ? (qUnsigned ? Op::LtU : cmp->op) : Op::Ne, testPre ? q : y, end, T, jt, loc);
      setArg(t, 0, ne);
      any = true;
      break;
    }
  }
  return any;
}

// a copy of v (fixedAddr) before instruction j of b
RIVR_NOINLINE Inst* Opt::fixedCopy(Inst* v, Block* b, u32& j) {
  Inst* c = op2(v->op, nullptr, nullptr, b, j, v->loc);
  c->ty = v->ty;
  c->imm = v->imm;
  c->aux = v->aux;
  return c;
}

// x in iteration t of L as a + t * s, a and s invariant (s null: 0); with
// emit computed before instruction j of G (constants of the loop copied)
RIVR_NOINLINE Inst* Opt::affineOp(Op o, Inst* p, Inst* q, Inst* x, bool emit, Block* G, u32& j) {
  if (!emit)
    return x;
  // constant strides fold, so their sign is known
  i64 r;
  bool k = p && isC(p) &&
           (q ? isC(q) && foldBinary(o, IT_W, p->imm, q->imm, M.wordBits, r)
              : foldUnary(o, IT_W, IT_W, p->imm, 0, false, M.wordBits, r));
  Inst* y = op2(k ? Op::Const : o, k ? nullptr : p, k ? nullptr : q, G, j, x->loc);
  y->imm = k ? r : 0;
  return y;
}

// the loads of X in blocks bs become the value reaching them, its stores
// define it: loaded at the end of pre, stored on every edge leaving bs
RIVR_NOINLINE void Opt::promoteIn(const Vec<Block*>& bs, Block* pre, Inst* X, u32 sz, u8 ty, u8 tc, u8 aux, const Vec<u8>* flush, bool packed) {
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
      exits.push(s->preds.n == 1 ? s : splitEdge(s, k));
    }
  u32 j = pre->insts.n - 1;
  i64 xOff = 0;
  Inst* xBase = addrBase(X, xOff);
  Inst* A = fixedAddr(X) ? fixedCopy(X, pre, j) : X;
  if (A->bb->id < in.n && in[A->bb->id]) {
    A = fixedAddr(xBase) ? fixedCopy(xBase, pre, j) : xBase;
    if (xOff) {
      Inst* k = op2(Op::Const, nullptr, nullptr, pre, j, X->loc);
      k->imm = xOff;
      A = op2(Op::Add, A, k, pre, j, X->loc);
    }
  }
  Op load = isVecTy(ty) ? Op::VLoad : Op::Load, store = isVecTy(ty) ? Op::VStore : Op::Store;
  Inst* v0 = insertAt(pre, j, load, ty, pre->term()->loc);
  v0->size = (u8)(packed ? 2 * sz : sz);
  v0->tc = packed ? (u8)TC_ANY : tc;
  v0->aux = aux;
  addArg(v0, A);
  Inst* vl = isVecTy(ty) ? constBefore(v0, M.vec.width(ty) / sz, IT_W) : nullptr;
  if (vl)
    addArg(v0, vl);
  Repair r(*this, ty);
  r.define(pre, v0);
  auto at = [&](Inst* i) {
    return !i->dead && (i->op == load || i->op == store) && sameBaseOff(i->args[0], X);
  };
  for (Block* b : bs)
    for (Inst* i : b->insts)
      if (at(i) && i->op == store)
        r.define(b, i->args[1]);
  // The first field of a packed word is its high half on big endian.
  auto head = [&](Inst* before, Inst* v) {
    if (!packed || !M.bigEndian)
      return v;
    Inst* bits = constBefore(before, sz * 8, IT_W);
    u32 j = indexOf(before->bb, before);
    return op2(Op::ShrL, v, bits, before->bb, j, before->loc);
  };
  for (Block* E : exits) {
    u32 p = 0;
    while (p < E->insts.n && E->insts[p]->op == Op::Phi)
      p++;
    Inst* st = insertAt(E, p, store, IT_VOID, E->term()->loc);
    st->size = (u8)sz;
    st->tc = tc;
    st->aux = aux;
    addArg(st, A);
    addArg(st, head(st, r.atEnd(E)));
    if (vl)
      addArg(st, vl);
  }
  for (Block* b : bs) {
    Inst* cur = nullptr;
    // a phi the repair inserts here shifts the instructions
    for (u32 k = 0; k < b->insts.n; k++) {
      Inst* i = b->insts[k];
      if (i->dead || i->op == Op::DbgValue)
        continue;
      if (at(i)) {
        if (i->op == store) {
          cur = i->args[1];
          kill(i);
          continue;
        }
        Inst* v = cur ? cur : r.atEntry(b);
        if (vl || i->size * 8u >= M.wordBits || isFloatTy(ty)) {
          r.subst(i, v);
          replace(i, v);
        } else
          toExt(i, head(i, v));
        k = indexOf(b, i);
        continue;
      }
      if (flush && i->id < flush->n && (*flush)[i->id]) {
        Inst* v = cur ? cur : r.atEntry(b);
        u32 p = indexOf(b, i);
        Inst* st = insertAt(b, p, Op::Store, IT_VOID, i->loc);
        st->size = (u8)sz;
        st->tc = tc;
        st->aux = aux;
        addArg(st, A);
        addArg(st, v);
        k = p + 1;
      }
    }
  }
}

// a copy cb of the loop body (header H, entered from outside by its pk-th
// predecessor) entered from P2; the loop's values used after it come from
// either
RIVR_NOINLINE void Opt::cloneLoop(const Vec<Block*>& body, Block* H, u32 pk, Block* P2, Vec<Block*>& cb) {
  Block* after = body[body.n - 1];
  for (u32 q = 0; q < body.n; q++)
    cb.push(after = blockAfter(after, body[q]));
  for (u32 k = 0; k < f->blocks.n; k++)
    f->blocks[k]->id = k;
  Vec<i32> idx;
  idx.assign(f->blocks.n, -1);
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
          outside |= u->op != Op::DbgValue && idx[u->bb->id] < 0;
        if (outside)
          out.push(x);
        else
          for (u32 q = x->users.n; q-- > 0;)
            if (x->users[q]->op == Op::DbgValue && idx[x->users[q]->bb->id] < 0)
              dropArgs(x->users[q]);
      }
  auto mapped = [&](Inst* a) { return a->id < map.n && map[a->id] ? map[a->id] : a; };
  for (u32 q = 0; q < body.n; q++) {
    Block *b = body[q], *c = cb[q];
    for (Inst* x : b->insts)
      if (!x->dead) {
        Inst* y = map[x->id];
        for (Inst* a : x->args)
          addArg(y, mapped(a));
        if (hasTgt(y->op))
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
  if (out.n) {
    Repair r(*this);
    Vec<u8> skip;
    for (u32 i = 0; i < out.n; i++) {
      Inst* x = out[i];
      r.reset(x->ty);
      if (!i) {
        skip.resize(f->blocks.n);
        for (u32 q = 0; q < body.n; q++)
          skip[body[q]->id] = skip[cb[q]->id] = 1;
      }
      r.dead = x;
      r.define(x->bb, x);
      r.define(map[x->id]->bb, map[x->id]);
      r.rewrite(x, &skip);
    }
  }
}

// L's preheader (of one successor) branches on c to the loop (P1) or to
// a copy cb of its body (P2)
RIVR_NOINLINE void Opt::versionLoop(const Loop& L, const Vec<Block*>& body, Inst* c, Block*& P1, Block*& P2, Vec<Block*>& cb) {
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
// 128), the copies at most doubling the function (-O2) and paying for
// their operations by the tests they decide (copyPays).
bool Opt::unswitchLoops(i32& budget, bool early) {
  if (!hasLoops())
    return false;
  auto mixed = [](Inst* x) {
    return (x->op == Op::And || x->op == Op::Or) && x->ty == IT_W &&
           isCmp(x->args[0]->op) && isCmp(x->args[1]->op);
  };
  u32 limit = M.level >= 3 ? 128 : 64;
  bool any = false;
  Loop L;
  Vec<Inst*> brCands;
  Vec<double> freq;
  for (bool again = true; again;) {
    again = false;
    dominators();
    for (Block* H : loopHeaders) {
      if (early) {
        Inst* t = H->term();
        if (!t || t->op != Op::CondBr || (t->args[0]->op != Op::LtS && t->args[0]->op != Op::LtU))
          continue;
      }
      if (!loopAt(H, L))
        continue;
      const Vec<Block*>& body = L.blocks;
      Inst *c = nullptr, *cs = nullptr, *part = nullptr;
      brCands.clear();
      bool memory = false;
      i32 ops = 0;
      for (Block* b : body)
        for (Inst* i : b->insts) {
          if (i->dead || i->op == Op::Phi || i->op == Op::DbgValue || isC(i))
            continue;
          ops++;
          memory |= i->op == Op::Load || i->op == Op::Store;
          if (i->op == Op::CondBr && i->tgt[0] != i->tgt[1] && !isC(i->args[0]) &&
              (!early || (L.in[i->tgt[0]->id] && L.in[i->tgt[1]->id])) && liftable(L, i->args[0]))
            brCands.push(i);
          else if (!early && !cs && i->op == Op::Select && i->args[0]->ty == IT_W && !isC(i->args[0]) &&
                   liftable(L, i->args[0]) && (!liftable(L, i->args[1]) || !liftable(L, i->args[2])))
            cs = i->args[0];
          // Unswitch an invariant comparison in a mixed condition. One arm can
          // discard the whole test, the other still tests the varying operand.
          if (!early && !brCands.n && !part && i->op == Op::CondBr) {
            Inst* test = i->args[0];
            if (mixed(test))
              for (Inst* a : test->args)
                if (liftable(L, a)) {
                  part = a;
                  break;
                }
          }
        }
      i32 netGrowth = ops;
      if (brCands.n) {
        auto exclusiveOps = [&](Inst* br, Block* tgt) -> i32 {
          if (tgt == H || tgt == br->bb || !L.in[tgt->id])
            return 0;
          for (Block* p : tgt->preds)
            if (p != br->bb && !dominates(tgt, p))
              return 0;
          i32 n = 0;
          for (Block* b : body)
            if (dominates(tgt, b))
              for (Inst* i : b->insts)
                n += !i->dead && i->op != Op::Phi && i->op != Op::DbgValue && !isC(i);
          return n;
        };
        i32 bestGrowth = ops + 1;
        for (Inst* br : brCands) {
          i32 g = ops - exclusiveOps(br, br->tgt[0]) - exclusiveOps(br, br->tgt[1]);
          if (g < 1)
            g = 1;
          if (g < bestGrowth) {
            bestGrowth = g;
            c = br->args[0];
          }
        }
        netGrowth = bestGrowth;
      }
      if (!c)
        c = cs ? cs : part;
      if (!c || netGrowth > (i32)limit || (early && !memory))
        continue;
      // Both passes spend the same function-wide growth budget.
      if (budget < 0) {
        budget = 0;
        for (Block* b : f->blocks)
          for (Inst* i : b->insts)
            budget += !i->dead && i->op != Op::Phi && i->op != Op::DbgValue && !isC(i);
      }
      if (netGrowth > budget)
        continue;
      // the copies decide these tests per run of the function, a mixed one by half
      frequencies(freq);
      double decided = 0;
      for (Block* b : body)
        for (Inst* i : b->insts)
          if (!i->dead && (i->op == Op::CondBr || i->op == Op::Select)) {
            Inst* test = i->args[0];
            if (test == c)
              decided += freq[b->id];
            else if (mixed(test) && (test->args[0] == c || test->args[1] == c))
              decided += freq[b->id] / 2;
          }
      if (!copyPays(decided, netGrowth))
        continue;
      budget -= netGrowth;
      if (L.P->succs.n != 1) {
        L.P = splitEdge(H, L.pk);
        L.in.resize(f->blocks.n + 1);
      }
      if (L.in[c->bb->id])
        c = hoistExpr(L, c, L.P);
      Block *P1, *P2;
      Vec<Block*> cb;
      versionLoop(L, body, c, P1, P2, cb);
      // the copies' tests of c decided
      for (u32 side = 0; side < 2; side++)
        for (Block* b : side ? cb : body)
          for (u32 j = 0; j < b->insts.n; j++) {
            Inst* i = b->insts[j];
            if (i->dead || (i->op != Op::CondBr && i->op != Op::Select))
              continue;
            Inst* test = i->args[0];
            if (test != c) {
              if (!mixed(test) || (test->args[0] != c && test->args[1] != c))
                continue;
              bool useOther = test->op == Op::And ? side == 0 : side == 1;
              if (useOther) {
                setArg(i, 0, test->args[test->args[0] == c ? 1 : 0]);
                continue;
              }
            }
            setArg(i, 0, constBefore(i, side ? 0 : 1, IT_W));
            j++;
          }
      any = again = changed = true;
      break;
    }
  }
  return any;
}

// a loop's counted exit test as its only exit (see exitTest), entered
// where i0 < n (n < i0 down): n - i0 iterations
RIVR_NOINLINE bool Opt::countedTest(const Loop& L, Inst*& i0, Inst*& n, bool& down) {
  u32 exits = 0;
  for (Block* b : L.blocks)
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

RIVR_NOINLINE void Opt::nest(Loop& L, Inst* i0, Inst* n, bool down, Vec<Level>& ls) {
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

// x as a + the sum of s[l] times the iteration of ls[l] (or *single) for l < m,
// a and s[l] invariant in the outermost loop; with emit computed before j of G
RIVR_NOINLINE bool Opt::affineOf(const Loop* single, const Vec<Level>* ls, u32 m, Inst* x, Inst*& a, Vec<Inst*>& s, bool emit, Block* G, u32& j, u32 depth) {
  const Loop& top = single ? *single : (*ls)[m - 1].L;
  auto inv = [&](Inst* v) { return emit && (single ? top.in[v->bb->id] : fixedAddr(v)) ? fixedCopy(v, G, j) : v; };
  s.assign(m, nullptr);
  if (x->ty != IT_W)
    return false;
  if (invariant(top, x)) {
    a = inv(x);
    return true;
  }
  if (!single && depth > 8)
    return false;
  if (x->op == Op::Phi) {
    for (u32 l = 0; l < m; l++) {
      const Loop& L = single ? *single : (*ls)[l].L;
      if (x->bb != L.H)
        continue;
      AddRec r;
      if (L.H->preds.n != 2 || !addRec(x, x->args[!L.pk], r) || !invariant(top, r.step))
        return false;
      if (single)
        a = x->args[L.pk];
      else if (!affineOf(nullptr, ls, m, x->args[L.pk], a, s, emit, G, j, depth + 1) || s[l])
        return false;
      s[l] = inv(r.step);
      return true;
    }
    return false;
  }
  if (depth > 8 || x->args.n != 2)
    return false;
  Inst *e = x->args[0], *b = x->args[1], *a2;
  if (x->op == Op::Mul && invariant(top, e)) {
    e = b;
    b = x->args[0];
  }
  if ((x->op == Op::Mul && !invariant(top, b)) || (x->op == Op::Shl && (!isC(b) || (u64)b->imm >= M.wordBits)) ||
      !affineOf(single, ls, m, e, a, s, emit, G, j, depth + 1))
    return false;
  switch (x->op) {
  case Op::Add:
  case Op::Sub: {
    Vec<Inst*> s2;
    if (!affineOf(single, ls, m, b, a2, s2, emit, G, j, depth + 1))
      return false;
    a = affineOp(x->op, a, a2, x, emit, G, j);
    for (u32 l = 0; l < m; l++)
      if (s2[l])
        s[l] = s[l]               ? affineOp(x->op, s[l], s2[l], x, emit, G, j)
               : x->op == Op::Add ? s2[l]
                                  : affineOp(Op::Neg, s2[l], nullptr, x, emit, G, j);
    return true;
  }
  case Op::Shl:
  case Op::Mul:
    b = inv(b);
    a = affineOp(x->op, a, b, x, emit, G, j);
    for (u32 l = 0; l < m; l++)
      s[l] = s[l] ? affineOp(x->op, s[l], b, x, emit, G, j) : nullptr;
    return true;
  default: return false;
  }
}

// over the iterations of ls[0 .. m) the bytes of no promoted X overlap
// those of an access that may alias it: the check (bad where some may),
// with emit computed before instruction j of G; false if not affine
RIVR_NOINLINE bool Opt::nestCheck(const Vec<Level>& ls, u32 m, const Vec<Promo>& ps, const Vec<Inst*>& chk, bool emit, Block* G, u32& j, Inst*& bad) {
  const Loop& top = ls[m - 1].L;
  Loc loc = emit ? G->term()->loc : Loc();
  auto K = [&](i64 v) {
    Inst* c = op2(Op::Const, nullptr, nullptr, G, j, loc);
    c->imm = canonW(v, M.wordBits);
    return c;
  };
  auto sub = [&](Inst* x, Inst* y) { return op2(Op::Sub, x, y, G, j, loc); };
  auto add = [&](Inst* x, Inst* y) { return op2(Op::Add, x, y, G, j, loc); };
  // a difference of addresses modulo 2^ptrBits
  auto apart = [&](Inst* x) {
    if (M.ptrBits == M.wordBits)
      return x;
    Inst* z = op2(Op::ZExt, x, nullptr, G, j, loc);
    z->imm = M.ptrBits;
    return z;
  };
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
    if (emit) {
      Inst* _h0 = K(1);
      tm1.push(sub(ls[l].down ? sub(i0, n) : sub(n, i0), _h0));
    }
  }
  u64 wm = lowMask(M.wordBits);
  bad = nullptr;
  auto addBad = [&](Inst* c) { bad = bad ? op2(Op::Or, bad, c, G, j, loc) : c; };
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
        Inst* ad;
        if (isC(s[l])) {
          bool neg = s[l]->imm < 0;
          u64 uas = (neg ? 0 - (u64)s[l]->imm : (u64)s[l]->imm) & wm;
          ad = uas == 1 ? tm1[l] : op2(Op::Mul, tm1[l], K((i64)uas), G, j, loc);
          if (uas > 1)
            addBad(op2(Op::LtU, K((i64)(wm / uas)), tm1[l], G, j, loc));
          if (neg)
            lo = sub(lo, ad);
        } else {
          Inst* ks = op2(Op::ShrA, s[l], K(M.wordBits - 1), G, j, loc);
          Inst* as = sub(op2(Op::Xor, s[l], ks, G, j, loc), ks);
          ad = op2(Op::Mul, tm1[l], as, G, j, loc);
          Inst* _h1 = K(0);
          addBad(op2(Op::Ne, op2(Op::MulHU, tm1[l], as, G, j, loc), _h1, G, j, loc));
          lo = sub(lo, op2(Op::And, ad, ks, G, j, loc));
        }
        Inst* nlen = add(len, ad);
        addBad(op2(Op::LtU, nlen, len, G, j, loc));
        len = nlen;
      }
    return true;
  };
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
      Inst* sum = add(na, nx1);
      addBad(op2(Op::LtU, sum, na, G, j, loc));
      addBad(op2(Op::LtU, apart(add(sub(lx, la), nx1)), sum, G, j, loc));
    }
  }
  return true;
}

// load s of every iteration, from an address the loop does not store to:
// one load before it, stores that may overlap checked
RIVR_NOINLINE void Opt::readIn(const Loop& L, Inst* s, Block* latch, const Vec<Inst*>& acc, Vec<Promo>& ps, Vec<Inst*>& chk) {
  Inst* X = s->args[0];
  Promo p{X, s->size, s->ty, chk.n, 0, s->tc, (u8)s->aux, s};
  bool ok = dominates(s->bb, latch);
  u32 j = 0;
  Vec<Inst*> st;
  for (Inst* i : acc) {
    Inst *a = i->args[0], *lo;
    if (sameAddr(a, X)) {
      ok &= i->op == Op::Load && i->size == s->size && i->ty == s->ty && i->sign == s->sign && i->tc == s->tc && i->aux == s->aux;
    } else if (i->op == Op::Store && mayAlias(a, i->size, X, s->size, nullptr, i->tc, s->tc)) {
      ok &= dominates(i->bb, latch) && affineOf(&L, nullptr, 1, a, lo, st, false, nullptr, j);
      chk.push(i);
    }
  }
  p.cn = chk.n - p.c0;
  if (ok && chk.n <= 8)
    ps.push(p);
  else
    while (chk.n > p.c0)
      chk.pop();
}

// with G, a loop tested in its header (before rotation): G, the only
// predecessor of its preheader, enters it where nothing overlaps and an
// iteration runs, else other
RIVR_NOINLINE bool Opt::promoteLoop(Loop& L, Block* G, Block* other) {
  Block* H = L.H;
  const Vec<Block*>& body = L.blocks;
  Vec<Inst*> acc;
  bool vectors = false;
  u32 ops = 0;
  if (hasInnerLoop(*this, L))
    return false;
  for (Block* b : body) {
    for (Inst* i : b->insts) {
      if (i->dead || i->op == Op::DbgValue)
        continue;
      ops += i->op != Op::Phi && !isC(i);
      if (isMemBarrier(i->op) || i->op == Op::SlotEnd || i->vol)
        return false;
      bool vec = i->op == Op::VLoad || i->op == Op::VStore;
      vectors |= vec;
      if (vec || i->op == Op::Load || i->op == Op::Store)
        acc.push(i);
    }
  }
  if (ops > (M.level >= 3 ? 128u : 64u))
    return false;
  // the counted exit test as the only exit: checks over T iterations
  Inst *i0 = nullptr, *n = nullptr;
  bool down = false, counted, sign = true;
  if (G) {
    LoopTest t;
    Counted c;
    counted = L.latches.n == 1 && H->preds.n == 2 && headerTest(H, t) && !t.cmp->imm && ::counted(t, H, 1 - L.pk, c) &&
              c.x == c.r.iv && !c.down && invariant(L, c.n) && isK(c.r.step, 1);
    for (Block* b : body)
      for (Block* x : b->succs)
        counted &= L.in[x->id] || b == H;
    if (!counted)
      return false;
    i0 = c.r.iv->args[L.pk];
    n = c.n;
    sign = t.sign();
  } else
    counted = countedTest(L, i0, n, down);
  Vec<Promo> ps;
  Vec<Inst*> chk;
  for (Inst* s : acc) {
    Inst* X = s->args[0];
    bool seen = false, sure = false;
    for (Promo& p : ps)
      seen |= sameAddr(p.X, X);
    if (G && s->op == Op::Load && !seen && invariant(L, X)) {
      readIn(L, s, L.latches[0], acc, ps, chk);
      continue;
    }
    if (s->op != (vectors ? Op::VStore : Op::Store) || !invariant(L, X) || seen)
      continue;
    Promo p{X, s->size, s->args[1]->ty, chk.n, 0, s->tc, (u8)s->aux};
    // A full private slot can carry a vector across either arm of an unswitched loop.
    // Writing its original value on paths without a store is unobservable.
    if (vectors) {
      u32 bytes = M.vec.width(p.ty);
      if (!bytes || X->op != Op::Slot || !privateObject(X) || f->slots[X->imm].size != bytes || p.sz != laneBytes(p.ty))
        continue;
      bool ok = true, reads = false;
      for (Inst* i : acc) {
        if (!sameAddr(i->args[0], X)) {
          ok &= !mayAlias(X, 0, i->args[0], 0);
          continue;
        }
        reads |= i->op == Op::VLoad;
        ok &= (i->op == Op::VLoad ? i->ty == p.ty : i->op == Op::VStore && i->args[1]->ty == p.ty) &&
              !i->imm && !i->aux && i->size == p.sz && isK(i->args.back(), bytes / p.sz);
      }
      p.tc = TC_ANY;
      if (ok && reads)
        ps.push(p);
      continue;
    }
    for (Inst* i : acc)
      if (sameAddr(i->args[0], X)) {
        if (i->tc != p.tc)
          p.tc = TC_ANY;
        p.aux |= (u8)i->aux;
      }
    bool ok = isFloatTy(p.ty) ? floatBits(p.ty) == p.sz * 8 : p.ty == IT_W && p.sz * 8 <= M.wordBits;
    for (Inst* i : acc) {
      Inst* a = i->args[0];
      if (!sameAddr(a, X)) {
        if (mayAlias(X, p.sz, a, i->size, i->bb, p.tc, i->op == Op::Store ? (u8)TC_ANY : i->tc))
          chk.push(i);
        continue;
      }
      Inst* v = i->op == Op::Store ? i->args[1] : i;
      ok &= i->size == p.sz && v->ty == p.ty && v != X;
      bool all = i->op == Op::Store && (!G || dominates(i->bb, L.latches[0]));
      for (Block* b : body)
        for (Block* x : b->succs)
          all &= G || L.in[x->id] || dominates(i->bb, b);
      sure |= all;
    }
    // affine accesses of every iteration, at most 8 checks (LLVM's
    // runtime-memory-check-threshold)
    u32 j = 0;
    Vec<Inst*> st;
    for (u32 k = p.c0; k < chk.n; k++) {
      Inst *i = chk[k], *a;
      ok &= counted && dominates(i->bb, L.latches[0]) && affineOf(&L, nullptr, 1, i->args[0], a, st, false, nullptr, j);
    }
    p.cn = chk.n - p.c0;
    if (ok && sure && chk.n <= 8 && !(p.cn && H->rem))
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
  if (G) {
    Level& z = ls.add();
    loopAt(H, z.L);
    z.i0 = i0;
    z.n = n;
    z.g = nullptr;
    z.down = false;
    if (vectors || !nestCheck(ls, 1, ps, chk, false, nullptr, j, bad))
      return false;
    Inst* t = G->term();
    j = G->insts.n - 1;
    nestCheck(ls, 1, ps, chk, true, G, j, bad);
    // the bounds' copies for constants and addresses of the loop
    auto at = [&](Inst* x) { return L.in[x->bb->id] ? fixedCopy(x, G, j) : x; };
    Inst *hi = at(n), *lo = at(i0);
    Inst* none = op2(sign ? Op::LeS : Op::LeU, hi, lo, G, j, t->loc);
    bad = bad ? op2(Op::Or, bad, none, G, j, t->loc) : none;
    t->op = Op::CondBr;
    addArg(t, bad);
    t->tgt[1] = t->tgt[0];
    t->tgt[0] = other;
    G->succs.clear();
    G->succs.push(other);
    G->succs.push(L.P);
    other->preds.push(G);
    f->cfgEpoch++;
    for (Promo& p : ps)
      if (!p.load)
        promoteIn(body, L.P, p.X, p.sz, p.ty, p.tc, p.aux);
    // promoteIn numbers the blocks anew
    L.in.assign(f->blocks.n, 0);
    for (Block* b : body)
      L.in[b->id] = 1;
    for (Promo& p : ps)
      if (p.load) {
        Inst* x = hoistExpr(L, p.load, L.P);
        for (Inst* i : acc)
          if (i != x && !i->dead && sameAddr(i->args[0], x->args[0]))
            replace(i, x);
      }
    return true;
  }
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
      promoteIn(body, L.P, p.X, p.sz, p.ty, p.tc, p.aux);
    return true;
  }
  // the checks before that loop (or P), then P enters the loop (P1) or
  // the copy that promotes (P2)
  G = m > 1 ? ls[m - 1].L.P : L.P;
  if (G->succs.n != 1)
    G = splitEdge(ls[m - 1].L.H, ls[m - 1].L.pk);
  j = G->insts.n - 1;
  nestCheck(ls, m, ps, chk, true, G, j, bad);
  Block *P1, *P2;
  Vec<Block*> cb;
  versionLoop(L, body, bad, P1, P2, cb);
  for (Promo& p : ps) {
    if (!p.cn)
      promoteIn(body, P1, p.X, p.sz, p.ty, p.tc, p.aux);
    promoteIn(cb, P2, p.X, p.sz, p.ty, p.tc, p.aux);
  }
  return true;
}

// The vectorizer's view of a loop that keeps a value in memory: a copy of
// the counted loop at H with the value in a register, not entered as long
// as the constant test in enter is not cleared; its header, nullptr if none
RIVR_NOINLINE Block* Opt::promotedCopy(Block* H, Inst*& enter) {
  Loop L;
  dominators();
  if (H->rem || order[H->id] < 0 || !loopAt(H, L) || L.latches.n != 1 || hasInnerLoop(*this, L))
    return nullptr;
  bool cand = false;
  u32 ops = 0;
  for (Block* b : L.blocks)
    for (Inst* i : b->insts) {
      if (i->dead || i->op == Op::DbgValue)
        continue;
      ops += i->op != Op::Phi && !isC(i);
      if (i->vol || i->op == Op::VLoad || i->op == Op::VStore || (i->op != Op::Store && isMemBarrier(i->op)))
        return nullptr;
      cand |= (i->op == Op::Store || i->op == Op::Load) && (invariant(L, i->args[0]) || invOp(L, i->args[0])) &&
              dominates(b, L.latches[0]);
    }
  if (!cand || ops > 64)
    return nullptr;
  Vec<Block*> cb, body;
  for (Block* b : L.blocks)
    body.push(b);
  if (L.P->succs.n != 1)
    L.P = splitEdge(H, L.pk);
  Block *P = L.P, *P1, *P2;
  enter = constBefore(P->term(), 1, IT_W);
  versionLoop(L, body, enter, P1, P2, cb);
  f->cfgEpoch++;
  Block* C = P2->succs[0];
  dominators();
  if (loopAt(C, L))
    for (Block* b : L.blocks)
      for (Inst* i : b->insts)
        if (!i->dead && i->op == Op::Add && invOp(L, i)) {
          u32 j = P2->insts.n - 1;
          replace(i, invCopy(L, i, P2, j));
        }
  Linear ln;
  linearize(M, f, C, ln);
  u32 k = 0;
  while (C->preds[k] != P2)
    k++;
  splitEdge(C, k);
  dominators();
  slotEscapeAnalysis();
  return loopAt(C, L) && promoteLoop(L, P2, P1) ? C : nullptr;
}

// A loop tested in its header that loads from invariant addresses: loaded
// before it, for the vectorizer, where it runs at all; if its stores may
// alias them checks that their bytes are apart choose that loop or a copy.
RIVR_NOINLINE bool Opt::versionLoads(Loop& L) {
  Block* H = L.H;
  LoopTest lt;
  if (hasInnerLoop(*this, L) || !headerTest(H, lt) || !L.in[H->term()->tgt[0]->id] || L.in[lt.X->id])
    return false;
  Inst *c = lt.cmp, *iv = lt.a, *n = lt.b, *x = ivStep(L, iv);
  Inst* i0 = iv->args[L.pk];
  if (!x || x->args[1]->imm != 1 || !invariant(L, n) || !wordTest(c, i0, n))
    return false;
  Vec<Inst*> loads, stores, st;
  u32 ops = 0, j = 0;
  for (Block* b : L.blocks) {
    for (Block* s : b->succs)
      if (!L.in[s->id] && b != H)
        return false;
    for (Inst* i : b->insts) {
      if (i->dead || i->op == Op::DbgValue)
        continue;
      ops += i->op != Op::Phi && !isC(i);
      bool ld = i->op == Op::Load;
      if (isMemBarrier(i->op) || i->op == Op::SlotEnd || i->vol)
        return false;
      if (!ld && i->op != Op::Store)
        continue;
      Inst* a;
      i64 o = 0;
      bool each = dominates(b, L.latches[0]);
      if (ld && each && invariant(L, addrBase(i->args[0], o)))
        loads.push(i);
      else if ((!ld && (!each || b == H)) || !affineOf(&L, nullptr, 1, i->args[0], a, st, false, nullptr, j))
        return false;
      else if (!ld)
        stores.push(i);
    }
  }
  if (!loads.n || ops > (M.level >= 3 ? 128u : 64u))
    return false;
  // the loads off one base as one range, unless they are far apart
  const u64 MAX_RANGE = 1u << 30;
  Vec<Promo> ps;
  Vec<Inst*> chk;
  for (Inst* l : loads) {
    i64 o = 0, po = 0;
    Inst* base = addrBase(l->args[0], o);
    Promo* q = nullptr;
    u64 sz = 0;
    for (Promo& p : ps) {
      if (q || addrBase(p.X, po) != base)
        continue;
      u64 far = (u64)std::max(o, po) - (u64)std::min(o, po);
      sz = o < po ? std::max(far + p.sz, (u64)l->size) : std::max((u64)p.sz, far + l->size);
      if (far < MAX_RANGE && sz < MAX_RANGE)
        q = &p;
    }
    if (!q) {
      ps.push(Promo{l->args[0], l->size, l->ty, 0, 0, l->tc, 0});
      continue;
    }
    if (o < po)
      q->X = l->args[0];
    q->sz = (u32)sz;
    if (q->tc != l->tc)
      q->tc = TC_ANY;
  }
  for (Promo& p : ps) {
    p.c0 = chk.n;
    for (Inst* s : stores)
      if (mayAlias(p.X, p.sz, s->args[0], s->size, nullptr, p.tc, s->tc))
        chk.push(s);
    p.cn = chk.n - p.c0;
  }
  Vec<Level> ls;
  Level& z = ls.add();
  loopAt(H, z.L);
  z.i0 = i0;
  z.n = n;
  z.g = nullptr;
  z.down = false;
  Inst* bad = nullptr;
  j = 0;
  if (chk.n > 8 || !nestCheck(ls, 1, ps, chk, false, nullptr, j, bad))
    return false;
  // only where the vectorizer takes the loop without them
  struct Place {
    Block* b;
    Inst* a;
    u32 k;
  };
  Vec<Place> was;
  for (Inst* l : loads) {
    i64 o;
    was.push(Place{l->bb, l->args[0], indexOf(l->bb, l)});
    l->bb->insts.erase(was.back().k);
    l->bb = L.P;
    setArg(l, 0, addrBase(l->args[0], o));
  }
  bool ok = vectorizable(H);
  for (u32 k = loads.n; k-- > 0;) {
    loads[k]->bb = was[k].b;
    was[k].b->insts.insert(was[k].k, loads[k]);
    setArg(loads[k], 0, was[k].a);
  }
  if (!ok)
    return false;
  if (L.P->succs.n != 1)
    L.P = splitEdge(H, L.pk);
  Block* G = L.P;
  j = G->insts.n - 1;
  nestCheck(ls, 1, ps, chk, true, G, j, bad);
  Loc loc = G->term()->loc;
  auto at = [&](Inst* v) { return L.in[v->bb->id] ? fixedCopy(v, G, j) : v; };
  Inst* _h0 = at(n);
  Inst* runs = op2(c->op, at(i0), _h0, G, j, loc);
  runs->imm = c->imm;
  Block *P1, *P2;
  if (chk.n) {
    Vec<Block*> cb;
    versionLoop(L, L.blocks, op2(Op::LtU, bad, runs, G, j, loc), P1, P2, cb);
    for (Block* b : cb)
      b->rem = true;
  } else {
    // G -> P1 -> P2 -> H, G -> P2
    Inst* t = G->term();
    P1 = blockAfter(G);
    P2 = blockAfter(P1);
    clone(t, P1)->tgt[0] = P2;
    clone(t, P2);
    t->op = Op::CondBr;
    addArg(t, runs);
    t->tgt[0] = P1;
    t->tgt[1] = P2;
    G->succs[0] = P1;
    G->succs.push(P2);
    P1->preds.push(G);
    P1->succs.push(P2);
    P2->preds.push(P1);
    P2->preds.push(G);
    P2->succs.push(H);
    H->preds[L.pk] = P2;
  }
  G->term()->aux = 951;
  j = P1->insts.n - 1;
  for (Inst* l : loads) {
    i64 o = 0;
    Inst *A = addrBase(l->args[0], o), *k;
    // the header runs even where the body does not
    bool once = !chk.n && l->bb == H;
    u32 g = G->insts.n - 1, &at = once ? g : j;
    Block* B = once ? G : P1;
    if (fixedAddr(A))
      A = fixedCopy(A, B, at);
    if (o) {
      k = op2(Op::Const, nullptr, nullptr, B, at, l->loc);
      k->imm = o;
      A = op2(Op::Add, A, k, B, at, l->loc);
    }
    l->bb->insts.erase(indexOf(l->bb, l));
    setArg(l, 0, A);
    putAt(B, at++, l);
    l->bb = B;
    if (!chk.n && !once) {
      Inst* v = insertAt(P2, 0, Op::Phi, l->ty, l->loc);
      replaceAllUses(l, v);
      u32 e = G->insts.n - 1;
      Inst* zero = op2(Op::Const, nullptr, nullptr, G, e, l->loc);
      zero->ty = l->ty;
      addArg(v, l);
      addArg(v, zero);
    }
  }
  return true;
}

bool Opt::promoteLoops(bool loads) {
  if (!hasLoops())
    return false;
  Vec<Block*> heads;
  for (Block* b : loopHeaders)
    if (b->preds.n >= 2)
      heads.push(b);
  if (!heads.n)
    return false;
  msort(heads, [](Block* a, Block* b) { return a->id < b->id; });
  bool any = false, fresh = true, escFresh = false;
  Loop L;
  for (Block* H : heads) {
    if (!fresh)
      dominators();
    fresh = true;
    if (order[H->id] < 0 || !loopAt(H, L))
      continue;
    if (!escFresh) {
      slotEscapeAnalysis();
      escFresh = true;
    }
    if (!(loads ? versionLoads(L) : promoteLoop(L)))
      continue;
    any = changed = true;
    fresh = false;
  }
  return any;
}

// Loop store sinking: for an invariant writable global or slot address X
// stored in one size and value type in an innermost single-entry loop,
// keep X's stored value in SSA and flush right before aliasing barriers in
// the loop and on exit edges; sound when every may-write barrier is killed
// by an exact store in the same block, profitable when flushes < stores.
bool Opt::sinkLoopStores() {
  if (f->hasEh || !hasLoops())
    return false;
  Vec<Block*> heads;
  for (Block* b : loopHeaders)
    if (b->preds.n >= 2)
      heads.push(b);
  if (!heads.n)
    return false;
  msort(heads, [](Block* a, Block* b) { return a->id < b->id; });
  bool any = false, fresh = true, escFresh = false;
  Loop L;
  for (u32 hi = 0; hi < heads.n; hi++) {
    Block* H = heads[hi];
    if (!fresh) {
      dominators();
      fresh = true;
      escFresh = false;
    }
    if (order[H->id] < 0 || !loopAt(H, L))
      continue;
    if (!escFresh) {
      slotEscapeAnalysis();
      escFresh = true;
    }
    const Vec<Block*>& body = L.blocks;
    bool inner = !hasInnerLoop(*this, L);
    for (Block* b : body)
      if (inner && b != H)
        for (Block* p : b->preds)
          if (!L.in[p->id])
            inner = false;
    if (!inner)
      continue;
    Vec<Inst*> cands;
    for (Block* b : body)
      for (Inst* s : b->insts) {
        if (s->dead || s->op != Op::Store || s->vol)
          continue;
        Inst* X = s->args[0];
        i64 off = 0;
        Inst* base = addrBase(X, off);
        if (!invariant(L, X) && !invariant(L, base))
          continue;
        bool seen = false;
        for (Inst* c : cands)
          seen |= sameBaseOff(c->args[0], X);
        if (seen)
          continue;
        bool writable = false;
        if (base->op == Op::Global) {
          const Global& gl = M.globals[(u32)base->imm];
          writable = (gl.sect == Global::DATA || gl.sect == Global::BSS || gl.sect == Global::TDATA || gl.sect == Global::TBSS) &&
                     off >= 0 && (u64)off + s->size <= gl.size;
        } else if (base->op == Op::Slot) {
          writable = off >= 0 && (u64)off + s->size <= f->slots[(u32)base->imm].size;
        }
        u8 ty = s->args[1]->ty;
        if (writable && (isFloatTy(ty) ? floatBits(ty) == s->size * 8 : ty == IT_W && s->size * 8 <= M.wordBits))
          cands.push(s);
      }
    for (Inst* s : cands) {
      Inst* X = s->args[0];
      u32 sz = s->size;
      u8 ty = s->args[1]->ty, tc = s->tc, aux = (u8)s->aux;
      i64 off = 0;
      Inst* base = addrBase(X, off);
      for (Block* b : body)
        for (Inst* i : b->insts)
          if (!i->dead && (i->op == Op::Load || i->op == Op::Store) && sameBaseOff(i->args[0], X)) {
            if (i->tc != tc)
              tc = TC_ANY;
            aux |= (u8)i->aux;
          }
      Vec<Inst*> flushes, wide;
      u32 nStores = 0;
      bool ok = true;
      for (Block* b : body) {
        bool dirty = true, needKill = false;
        u32 nLoads = 0, firstWide = wide.n;
        for (Inst* i : b->insts) {
          if (i->dead || i->op == Op::DbgValue)
            continue;
          if (base->op == Op::Slot && i->op == Op::SlotEnd && i->imm == base->imm) {
            ok = false;
            break;
          }
          bool exact = (i->op == Op::Load || i->op == Op::Store) && sameBaseOff(i->args[0], X);
          if (exact) {
            Inst* v = i->op == Op::Store ? i->args[1] : i;
            if (i->vol || v->ty != ty || (i->op == Op::Store && v == X))
              ok = false;
            if (i->op == Op::Load && ty == IT_W && i->size == 2 * sz && i->size * 8u == M.wordBits &&
                base->op == Op::Slot && (u64)off + i->size <= f->slots[base->imm].size)
              wide.push(i);
            else if (i->size != sz)
              ok = false;
            else
              nLoads += i->op == Op::Load;
            if (i->op == Op::Store) {
              nStores++;
              dirty = true;
              needKill = false;
            } else if (needKill) {
              ok = false;
            }
            continue;
          }
          bool mr = false, mw = false;
          if (isMemBarrier(i->op) || i->vol) {
            if (!(base->op == Op::Slot && slotPrivateAt((u32)base->imm, b)))
              mr = mw = true;
          } else if (i->op == Op::SlotEnd && base->op == Op::Slot && i->imm == base->imm) {
            mr = mw = true;
          } else if (i->op == Op::Load || i->op == Op::VLoad) {
            mr = mayAlias(X, sz, i->args[0], irAccessBytes(i), b, tc, i->tc);
          } else if (i->op == Op::Store || i->op == Op::VStore) {
            mw = mayAlias(i->args[0], irAccessBytes(i), X, sz, b);
          }
          if (mr || mw) {
            if (needKill)
              ok = false;
            if (dirty) {
              flushes.push(i);
              dirty = false;
            }
            if (mw)
              needKill = true;
          } else if (needKill && (i->op == Op::DivS || i->op == Op::DivU || i->op == Op::RemS || i->op == Op::RemU)) {
            ok = false;
          }
        }
        // Pay for rebuilding a word only where a narrow load also goes away.
        if (needKill || !ok || wide.n - firstWide > nLoads) {
          ok = false;
          break;
        }
      }
      if (!ok || flushes.n >= nStores)
        continue;
      // A word copied one field forward shifts its first half into the
      // second. Keep both in one register if nothing else writes there.
      auto shiftsWord = [&](Inst* l) {
        if (l->bb != s->bb || indexOf(s->bb, l) >= indexOf(s->bb, s))
          return false;
        bool found = false;
        for (Block* b : body)
          for (Inst* i : b->insts) {
            if (i->dead || i == s)
              continue;
            if (isMemBarrier(i->op) || i->op == Op::SlotEnd || i->vol)
              return false;
            if (i->op != Op::Store && i->op != Op::VStore)
              continue;
            i64 dst = 0;
            if (i->op == Op::Store && i->args[1] == l && i->bb == l->bb && i->size == l->size &&
                sameAddr(addrBase(i->args[0], dst), base) && dst == off + sz)
              found = true;
            else if (mayAlias(i->args[0], irAccessBytes(i), X, l->size, b))
              return false;
          }
        return found;
      };
      bool packed = wide.n == 1 && nStores == 1 && !flushes.n && shiftsWord(wide[0]);
      if (packed) {
        Inst* l = wide[0];
        Inst *bits = constBefore(s, sz * 8, IT_W), *next = s->args[1];
        u32 j = indexOf(s->bb, s);
        Inst* lo;
        if (M.bigEndian)
          lo = op2(Op::ShrL, l, bits, s->bb, j, s->loc);
        else {
          lo = op2(Op::ZExt, next, nullptr, s->bb, j, s->loc);
          lo->imm = sz * 8;
        }
        Inst* hi = op2(Op::Shl, M.bigEndian ? next : l, bits, s->bb, j, s->loc);
        setArg(s, 1, op2(Op::Or, hi, lo, s->bb, j, s->loc));
        wide.clear();
      }
      // Split a word read that also covers the next field. Promotion
      // supplies the first half, leaving only the other half in memory.
      for (Inst* l : wide) {
        Block* b = l->bb;
        Inst *delta = constBefore(l, sz, IT_W), *bits = constBefore(l, sz * 8, IT_W);
        u32 j = indexOf(b, l);
        Inst* addr = op2(Op::Add, l->args[0], delta, b, j, l->loc);
        Inst* a = op2(Op::Load, l->args[0], nullptr, b, j, l->loc);
        Inst* z = op2(Op::Load, addr, nullptr, b, j, l->loc);
        a->size = z->size = sz;
        a->aux = z->aux = l->aux;
        if (M.bigEndian)
          std::swap(a, z);
        Inst* hi = op2(Op::Shl, z, bits, b, j, l->loc);
        replace(l, op2(Op::Or, a, hi, b, j, l->loc));
      }
      Vec<u8> isFlush;
      isFlush.resize(f->nextId);
      for (Inst* fl : flushes)
        isFlush[fl->id] = 1;
      if (L.P->succs.n != 1)
        L.P = splitEdge(H, L.pk);
      promoteIn(body, L.P, X, sz, ty, tc, aux, &isFlush, packed);
      any = changed = true;
      fresh = false;
      hi--;
      break;
    }
  }
  return any;
}

// the value type of a word (or narrow integer load) or full-width float access, else IT_VOID
u8 Opt::accessTy(Inst* i) {
  u8 ty = i->op == Op::Load ? i->ty : i->args[1]->ty;
  bool ok = isFloatTy(ty) ? floatBits(ty) == i->size * 8u
                          : ty == IT_W && i->size && (i->op == Op::Load ? i->size * 8u <= M.wordBits : i->size * 8u == M.wordBits);
  return ok ? ty : (u8)IT_VOID;
}

// Predictive commoning beyond affine addresses (Callahan, Carr and Kennedy,
// PLDI 1990). In a read-only loop, find the header expressions that already
// compute next iteration's value, including operations on a loaded word.
RIVR_NOINLINE bool Opt::carryLoads(Loop& L, const Vec<Inst*>& ivs, u32 budget) {
  Block* H = L.H;
  u32 loads = 0, work = 0;
  for (Inst* i : H->insts)
    if (!i->dead && i->op != Op::DbgValue) {
      work += 4;
      loads += i->op == Op::Load && i->ty == IT_W;
    }
  if (loads < 2 || !ivs.n || (L.P->succs.n != 1 && L.P->term()->op != Op::CondBr))
    return false;

  Vec<Inst*>&next = scrInsts, &seed = scrInsts2;
  next.resize(f->nextId);
  seed.resize(f->nextId);
  for (Inst* i : H->insts)
    next[i->id] = seed[i->id] = nullptr;
  for (Inst* iv : ivs)
    next[iv->id] = ivStep(L, iv);

  // Translate operands in definition order. Look up a match among users
  // of a translated operand, bounding the work for high fanout values.
  Inst key;
  for (Inst* i : H->insts) {
    if (i->dead || i->op == Op::DbgValue)
      continue;
    if ((ordered(i) && i->op != Op::Load) || effect(i))
      break;
    if (i->ty != IT_W || !i->args.n || i->args.n > 2 || (i->op != Op::Load && !numberable(i)))
      continue;
    key.args.clear();
    Inst* pivot = nullptr;
    for (Inst* a : i->args) {
      if (a->bb == H && !leaf(a)) {
        a = next[a->id];
        if (!a)
          break;
        pivot = a;
      }
      key.args.push(a);
    }
    if (!pivot || key.args.n != i->args.n)
      continue;
    key.op = i->op;
    key.ty = i->ty;
    key.imm = i->imm;
    key.aux = i->aux;
    key.size = i->size;
    key.sign = i->sign;
    for (Inst* u : pivot->users) {
      if (u->dead || u->op == Op::DbgValue)
        continue;
      if (!work--)
        return false;
      if (u->bb == H && u != i && i->ptr == u->ptr && i->tc == u->tc && sameOp(&key, u)) {
        next[i->id] = u;
        break;
      }
    }
  }

  Vec<Inst*> roots;
  for (Inst* i : H->insts) {
    if (i->dead || i->op != Op::Load || !next[i->id])
      continue;
    // Carry the last single-use transformation, saving its inputs too.
    Inst* x = i;
    while (Inst* u = irSoleUser(x)) {
      if (u->bb != H || u->op == Op::Phi || !next[u->id])
        break;
      x = u;
    }
    if (!seed[x->id]) {
      roots.push(x);
      seed[x->id] = x;
    }
    if (roots.n == budget)
      break;
  }
  if (!roots.n)
    return false;

  // Seed only on the entry edge. Copy each required instruction once.
  for (u32 j = H->insts.n; j--;) {
    Inst* i = H->insts[j];
    if (seed[i->id] && i->op != Op::Phi)
      for (Inst* a : i->args)
        if (a->bb == H)
          seed[a->id] = a;
  }
  Block* P = L.P->succs.n == 1 ? L.P : splitEdge(H, L.pk);
  Inst* t = P->term();
  P->insts.pop();
  for (Inst* i : H->insts)
    if (seed[i->id]) {
      if (i->op == Op::Phi) {
        seed[i->id] = i->args[L.pk];
        continue;
      }
      Inst* c = seed[i->id] = clone(i, P);
      for (Inst* a : i->args)
        addArg(c, a->bb == H ? seed[a->id] : a);
    }
  P->insts.push(t);
  for (Inst* x : roots) {
    Inst* p = insertAt(H, 0, Op::Phi, IT_W, x->loc);
    for (u32 k = 0; k < H->preds.n; k++)
      addArg(p, k == L.pk ? seed[x->id] : next[x->id]);
    seed[x->id] = p;
  }
  for (Inst* x : roots)
    replace(x, seed[x->id]);
  return true;
}

RIVR_NOINLINE bool Opt::replaceRefs(Loop& L, const u32* budget) {
  Block* H = L.H;
  if (L.latches.n != 1 || H->preds.n != 2)
    return false;
  Vec<Block*> exits;
  Vec<Inst*> st, ivs, repl, phis;
  Vec<u8> inner;
  inner.resize(f->blocks.n);
  bool hasInner = false;
  for (Block* b : L.blocks) {
    for (Block* p : b->preds)
      if (b != H && L.in[p->id] && order[p->id] >= 0 && dominates(b, p)) {
        hasInner = true;
        Vec<u8> sub;
        irLoopBody(f, b, p, sub);
        for (u32 id = 0; id < sub.n; id++)
          if (sub[id])
            inner[id] = 1;
      }
    for (Block* s : b->succs)
      if (!L.in[s->id]) {
        exits.push(b);
        break;
      }
    for (Inst* i : b->insts) {
      if (i->dead)
        continue;
      if (isMemBarrier(i->op) || i->op == Op::VStore || i->op == Op::SlotEnd || i->vol)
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
    for (Block* b : L.blocks) {
      if (inner[b->id] || !every(b))
        continue;
      for (u32 q = 0; q < b->insts.n; q++) {
        Inst* i = b->insts[q];
        Affine af;
        if (!i->dead && (i->op == Op::Load || i->op == Op::Store) && accessTy(i) != IT_VOID &&
            decomposeAffine(i->args[0], iv, L.in, af) && af.scale)
          refs.push(Ref{i, af.base, af.scale, af.offset, order[b->id], q});
      }
    }
    for (u32 a = 0; a < refs.n; a++) {
      Ref r = refs[a];
      i64 mc;
      if (!r.i || __builtin_mul_overflow(r.m, c, &mc) || mc == 0 || mc == INT64_MIN || (mc < 0 ? -mc : mc) < r.i->size)
        continue;
      // a chain: the accesses of the same bytes in some iteration
      ch.clear();
      Inst* tl = nullptr;
      u8 ty = accessTy(r.i);
      bool ok = true;
      for (u32 q = a; q < refs.n; q++) {
        Ref& o = refs[q];
        i64 dk;
        if (!o.i || !sameBase(o.B, r.B) || o.m != r.m || __builtin_sub_overflow(o.k, r.k, &dk) || (dk == INT64_MIN && mc == -1) || dk % mc)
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
        Affine sa;
        i64 dk;
        if (decomposeAffine(s->args[0], iv, L.in, sa) && sameBase(sa.base, r.B) && sa.scale == r.m &&
            !__builtin_sub_overflow(sa.offset, r.k, &dk)) {
          ok &= modDisjoint(dk, (u64)(mc < 0 ? -mc : mc), s->size, r.i->size);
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
          i64 dk;
          if (o.i == l.i || __builtin_sub_overflow(o.k, l.k, &dk) || (dk == INT64_MIN && mc == -1))
            continue;
          i64 d = dk / mc;
          if (d < 0 || (d == 0 && !o.before(l)))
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
        i64 maxDm = hasInner ? std::min((i64)budget[isFloatTy(ty)], (i64)1) : (i64)budget[isFloatTy(ty)];
        if (!dm || dm > maxDm)
          continue;
        // every preloaded distance 1..dm must be accessed on iteration 0, or
        // lie strictly within one 4 KiB page of the iteration-0 endpoints
        bool contig = true;
        for (i64 d = 1; d <= dm && contig; d++) {
          bool hit = false;
          for (u32 q = 0; q < ch.n && !hit; q++)
            hit = gen[q] == g && dist[q] == d;
          contig = hit;
        }
        u64 amc = mc < 0 ? 0 - (u64)mc : (u64)mc;
        if (!contig && ((amc && (u64)dm > 4095 / amc) || (!tl->aux && amc % tl->size)))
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
        inner.resize(f->blocks.n + 1);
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
  if (!any && !hasInner && !st.n)
    return carryLoads(L, ivs, budget[0]);
  return any;
}

bool Opt::replaceArrayRefs() {
  if (!hasLoops())
    return false;
  Vec<Block*> heads;
  for (Block* b : loopHeaders)
    heads.push(b);
  msort(heads, [](Block* a, Block* b) { return a->id < b->id; });
  bool any = false, fresh = true, escDone = false;
  Loop L;
  // the carried values per loop: at most a third of the registers of their class
  u32 budget[2] = {std::max(1u, M.addr.intRegs / 3u), std::max(1u, M.addr.fpRegs / 3u)};
  for (Block* H : heads) {
    if (!fresh)
      dominators();
    fresh = true;
    if (order[H->id] < 0 || !loopAt(H, L))
      continue;
    if (!escDone) {
      slotEscapeAnalysis();
      escDone = true;
    }
    if (!replaceRefs(L, budget))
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
RIVR_NOINLINE bool Opt::foldOp(Inst* u, Inst* v) {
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
  return u->op == Op::Add && addressOnly(u, M.addr.fpIndex, true);
}

RIVR_NOINLINE void Opt::endUses(Inst* v, Inst* stop, Vec<Inst*>& out) {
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
RIVR_NOINLINE bool Opt::within(Inst* v, Block* b, u32 last) {
  for (Inst* u : v->users) {
    if (u->dead || u->op == Op::DbgValue)
      continue;
    if (foldOp(u, v) ? !within(u, b, last) : u->bb != b || indexOf(b, u) > last)
      return false;
  }
  return true;
}

RIVR_NOINLINE bool Opt::dependsOn(Inst* v, Inst* from, u32 depth) {
  if (v == from)
    return true;
  if (depth > 8 || (v->op != Op::Add && v->op != Op::Shl))
    return false;
  return dependsOn(v->args[0], from, depth + 1) || dependsOn(v->args[1], from, depth + 1);
}

// access u's address with `from` as from' + k folds k
RIVR_NOINLINE bool Opt::foldsRebased(Inst* u, Inst* from, i64 k) {
  if ((u->op != Op::Load && u->op != Op::Store) || (u->op == Op::Store && dependsOn(u->args[1], from)))
    return false;
  bool scaled = false;
  for (Inst* v = u->args[0]; v != from;) {
    if (v->op != Op::Add && v->op != Op::Shl)
      return false;
    bool d0 = dependsOn(v->args[0], from), d1 = dependsOn(v->args[1], from);
    if (d0 && d1)
      return false;
    u32 ai = d0 ? 0 : 1;
    scaled |= v->op == Op::Shl || !isC(v->args[1 - ai]);
    v = v->args[ai];
  }
  return scaled ? (M.features & FT_INDEXED) && M.addr.indexDisp : M.addr.dispFits(k);
}

// the address chain v again, `from` as to + k, before instruction j of b
RIVR_NOINLINE Inst* Opt::rebase(Inst* v, Inst* from, Inst* to, i64 k, Block* b, u32& j) {
  if (v == from)
    return addK(to, k, b, j, v->loc);
  u32 ai = dependsOn(v->args[0], from) ? 0 : 1;
  Inst* r = rebase(v->args[ai], from, to, k, b, j);
  return op2(v->op, ai ? v->args[0] : r, ai ? r : v->args[1], b, j, v->loc);
}

void Opt::rebaseAccess(Inst* u, Inst* from, Inst* to, i64 k) {
  u32 j = indexOf(u->bb, u);
  setArg(u, 0, rebase(u->args[0], from, to, k, u->bb, j));
}

// x after a in its block, its debug markers following it
RIVR_NOINLINE void Opt::moveAfter(Block* B, Inst* x, Inst* a) {
  B->insts.erase(indexOf(B, x));
  u32 xPos = indexOf(B, a) + 1;
  putAt(B, xPos, x);
  for (Inst* u : x->users)
    if (u->op == Op::DbgValue && u->bb == B) {
      u32 uPos = indexOf(B, u);
      if (uPos < xPos) {
        B->insts.erase(uPos);
        xPos--;
        putAt(B, xPos + 1, u);
      }
    }
}

bool Opt::placeSteps() {
  if (!hasLoops())
    return false;
  bool any = false;
  Loop L;
  Vec<Block*> heads;
  for (Block* b : loopHeaders)
    heads.push(b);
  msort(heads, [](Block* a, Block* b) { return a->id < b->id; });
  Vec<Inst*> ps, xs, rs, phis;
  bool preOnly = M.addr.pre && !M.addr.post;
  for (Block* H : heads) {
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
      auto effUse = [&](Inst* u) -> Inst* {
        if (!M.addr.memOps || u->op != Op::Load || u->bb != B)
          return u;
        Inst* c = nullptr;
        for (Inst* v : u->users) {
          if (v->dead || v->op == Op::DbgValue)
            continue;
          if (c)
            return u;
          c = v;
        }
        return c && c->bb == B && c->op != Op::Phi && c != x && c != B->term() ? c : u;
      };
      ps.clear();
      endUses(p, x, ps);
      for (Inst* u : ps) {
        if (u->bb != B || u->op == Op::Phi) {
          other |= u->op == Op::Phi || dominates(B, u->bb);
        } else {
          Inst* e = effUse(u);
          if (indexOf(B, e) > px && indexOf(B, e) >= last) {
            last = indexOf(B, e);
            lastUse = e;
          }
        }
      }
      if (!lastUse && !other) {
        // no use after x: x right after p's last use, as far as can be
        // from the next iteration's address (address generation interlocks)
        Inst* a = nullptr;
        for (Inst* u : ps) {
          if (u->bb != B)
            continue;
          Inst* e = effUse(u);
          if (indexOf(B, e) < px && (!a || indexOf(B, e) > indexOf(B, a)))
            a = e;
        }
        bool between = false;
        for (u32 k = a ? indexOf(B, a) + 1 : px; k < px; k++)
          between |= B->insts[k]->op != Op::DbgValue;
        if (between) {
          Inst* k = x->args[1];
          if (k->bb == B && indexOf(B, k) > indexOf(B, a)) {
            moveAfter(B, k, a);
            a = k;
          }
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
bool Opt::prefetchLoops() {
  if (!hasLoops())
    return false;
  bool any = false;
  struct Stream {
    Inst* base;
    i64 stride, lead;
    Inst* at;
    bool store;
  };
  Vec<Stream> streams;
  Loop lp;
  for (Block* H : loopHeaders) {
    if (!loopAt(H, lp) || lp.latches.n != 1 || hasInnerLoop(*this, lp))
      continue;
    streams.clear();
    for (Block* b : lp.blocks) {
      for (Inst* i : b->insts) {
        bool st = i->op == Op::Store || i->op == Op::VStore;
        if (i->dead || i->vol || !(st || i->op == Op::Load || i->op == Op::VLoad))
          continue;
        Inst* x = i->args[0];
        i64 disp = 0;
        while (x->op == Op::Add && isC(x->args[1]) && lp.in[x->bb->id]) {
          disp += x->args[1]->imm;
          x = x->args[0];
        }
        i64 s = loopStride(x, H, lp.in);
        if (!s || s == INT64_MIN || (u64)(s < 0 ? -s : s) * 4 < M.prefetchLine)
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
      Inst* c = f->emitConstAt(b, j, e.lead + (e.stride < 0 ? -a : a), IT_W, e.at->loc);
      Inst* ad = insertAt(b, j + 1, Op::Add, IT_W, e.at->loc, e.base, c);
      insertAt(b, j + 2, Op::Prefetch, IT_VOID, e.at->loc, ad)->imm = e.store;
      any = true;
    }
  }
  return any;
}

// x as a W-bit unsigned value is below 2^b
bool Opt::below(Inst* x, u32 b, u32 W) {
  if (isC(x))
    return ((u64)x->imm << (64 - W) >> (64 - W)) < (1ull << b);
  return x->zeroAbove && x->zeroAbove <= b;
}

bool Opt::countedLoops() {
  if (!hasLoops())
    return false;
  bool any = false;
  Loop lp;
  Vec<Block*> heads;
  for (Block* b : loopHeaders)
    heads.push(b);
  msort(heads, [](Block* a, Block* b) { return a->id < b->id; });
  for (Block* H : heads) {
    if (any)
      dominators();
    if (!loopAt(H, lp) || !countable(lp))
      continue;
    Block* P = lp.P;
    // the test: the branch of a block on each iteration's path (one that
    // dominates the latch) staying while i + 1 < n; other exits of the
    // loop leave the count register behind
    u32 pk = 0, lk = 0;
    for (u32 k = 0; k < H->preds.n; k++)
      (H->preds[k] == P ? pk : lk) = k;
    Block* T = nullptr;
    Counted cc;
    for (Block* b : lp.blocks)
      if (countedAt(lp, b, cc) && cc.t.rel == LoopTest::LT && !cc.down && cc.x == cc.r.add && isK(cc.r.step, 1)) {
        T = b;
        break;
      }
    if (!T || ((M.cloop & CL_LATCH) && T != latchEnd(H->preds[lk])))
      continue;
    Inst *t = T->term(), *c = cc.t.cmp, *n = cc.n, *i0 = cc.r.iv->args[pk];
    bool w32 = c->imm == 32;
    bool split = false;
    if (M.cloop & CL_SIGNED) {
      u32 W = w32 ? 32 : M.wordBits;
      i64 s0 = (i64)((u64)i0->imm << (64 - W)) >> (64 - W);
      split = W >= M.wordBits && !(c->op == Op::LtU ? below(n, W - 1, W)
                                                    : (isC(i0) && s0 >= -1 && s0 <= (i64)((1ull << (W - 1)) - 2)) || below(i0, W - 2, W));
    }
    if (split && T != H->preds[lk])
      continue;
    Loc loc = t->loc;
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
    Block* X = blockAfter(T);
    Block* Xr = blockAfter(f->blocks.back());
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

// Recognize reflected CRC-32 (IEEE 0xedb88320, Castagnoli 0x82f63b78) 8-bit
// loops into hardware Op::Crc32(1) or (for IEEE without FT_CRC32) a 256-entry
// rodata table lookup, reflected CRC-16 (8-bit or 16-bit) loops into a
// 256-entry u16 rodata table lookup, and widen hardware byte loops into
// 8-byte Op::Crc32(8) + tail.
static constexpr u32 CRC_POLY_IEEE = 0xedb88320u, CRC_POLY_C = 0x82f63b78u;

static Inst* stripCrcExt(Inst* x, u32 minW, bool allowSExt = false) {
  while ((x->op == Op::ZExt || (allowSExt && x->op == Op::SExt)) &&
         (x->imm == 8 || x->imm == 16 || x->imm == 32) && x->imm >= (i64)minW)
    x = x->args[0];
  return x;
}

RIVR_NOINLINE static u32 crcTable(IRModule& M, u32 poly, u32 es) {
  char buf[32];
  if (es == 4)
    snprintf(buf, sizeof(buf), ".Lcrc32_ieee");
  else
    snprintf(buf, sizeof(buf), ".Lcrc16_%04x", poly);
  ::Sym nm = strtab.intern(buf);
  u32 gi = findGlobal(M, nm);
  if (gi != ~0u)
    return gi;
  Global& g = M.globals.add();
  g.name = nm;
  g.align = es;
  g.size = 256 * es;
  for (u32 i = 0; i < 256; i++) {
    u32 c = i;
    for (u32 b = 0; b < 8; b++)
      c = (c >> 1) ^ ((c & 1) ? poly : 0u);
    for (u32 k = 0; k < es; k++)
      g.data.push((u8)(c >> (8 * (M.bigEndian ? es - 1 - k : k))));
  }
  if (M.escapes.n)
    M.escapes.push((u8)0);
  return M.globals.n - 1;
}

static bool crcHasCycle(Block* H, const Vec<u8>& in, Vec<u8>& color, Block* b) {
  color[b->id] = 1;
  for (Block* s : b->succs) {
    if (s == H || !in[s->id])
      continue;
    if (color[s->id] == 1 || (color[s->id] == 0 && crcHasCycle(H, in, color, s)))
      return true;
  }
  color[b->id] = 2;
  return false;
}

RIVR_NOINLINE static bool crcMatchPoly(Inst* x, u32 iters, bool can16, u32 mw, u32& p, bool& p16) {
  if (!Opt::isC(x))
    return false;
  u64 v = mw ? (u64)(u32)x->imm : (u64)x->imm;
  if (iters == 8 && (v == CRC_POLY_IEEE || v == CRC_POLY_C)) {
    p = (u32)v;
    p16 = false;
    return true;
  }
  if (!can16)
    return false;
  if (mw) {
    if (mw <= 16 && (u16)x->imm > 0) {
      p = (u16)x->imm;
      p16 = true;
      return true;
    }
  } else if (v > 0 && v <= 0xffffu) {
    p = (u32)v;
    p16 = true;
    return true;
  }
  return false;
}

RIVR_NOINLINE static bool crcIsBit0(Inst* x, Inst* cPhi, Inst* dPhi, bool& inv) {
  inv = false;
  auto and1Of = [](Inst* y, Inst* target) {
    return y->op == Op::And &&
           ((stripCrcExt(y->args[0], 8) == target && Opt::isK(y->args[1], 1)) ||
            (stripCrcExt(y->args[1], 8) == target && Opt::isK(y->args[0], 1)));
  };
  auto and1 = [&](Inst* y) {
    if (!dPhi)
      return and1Of(y, cPhi);
    if (y->op == Op::And) {
      for (u32 k = 0; k < 2; k++)
        if (Opt::isK(y->args[k], 1)) {
          Inst* xr = stripCrcExt(y->args[1 - k], 8);
          if (xr->op == Op::Xor) {
            Inst *sa = stripCrcExt(xr->args[0], 8), *sb = stripCrcExt(xr->args[1], 8);
            if ((sa == cPhi && sb == dPhi) || (sa == dPhi && sb == cPhi))
              return true;
          }
        }
      return false;
    }
    if (y->op == Op::Xor)
      return (and1Of(y->args[0], cPhi) && and1Of(y->args[1], dPhi)) ||
             (and1Of(y->args[0], dPhi) && and1Of(y->args[1], cPhi));
    return false;
  };
  if (and1(x))
    return true;
  if (x->op == Op::Ne || x->op == Op::Eq) {
    for (u32 k = 0; k < 2; k++) {
      if ((and1(x->args[0]) && Opt::isK(x->args[1], k)) || (and1(x->args[1]) && Opt::isK(x->args[0], k))) {
        inv = (x->op == Op::Eq) ^ (k != 0);
        return true;
      }
    }
  }
  return false;
}

RIVR_NOINLINE static bool crcMatchDiamond(Inst* phi, Inst* cPhi, Inst* dPhi, Inst*& tVal, Inst*& fVal) {
  if (phi->op != Op::Phi || phi->args.n != 2)
    return false;
  Block* J = phi->bb;
  auto climb = [](Block* p) {
    return p->preds.n == 1 && p->preds[0]->term() && p->preds[0]->term()->op == Op::CondBr ? p->preds[0] : p;
  };
  Block *p0 = J->preds[0], *p1 = J->preds[1];
  Block* brB = climb(p0);
  if (brB != climb(p1))
    return false;
  Inst* bt = brB->term();
  if (!bt || bt->op != Op::CondBr)
    return false;
  bool inv = false;
  if (!crcIsBit0(bt->args[0], cPhi, dPhi, inv))
    return false;
  bool p0True = p0 == bt->tgt[0];
  bool p1True = p1 == bt->tgt[0];
  if (p0True == p1True)
    return false;
  tVal = (p0True ^ inv) ? phi->args[0] : phi->args[1];
  fVal = (p0True ^ inv) ? phi->args[1] : phi->args[0];
  return true;
}

struct SimpleHeaderLoop {
  Block *H = nullptr, *P = nullptr, *L = nullptr, *B = nullptr, *Exit = nullptr;
  Inst* term = nullptr;
  u32 lk = 0, pk = 0, bk = 0;
  Vec<u8> in;
  Vec<Block*> body;
  Vec<Inst*> phis;
};

RIVR_NOINLINE static bool matchSimpleHeaderLoop(Opt& opt, Block* H, SimpleHeaderLoop& lp, u32 maxBody, u32 minPhis, u32 maxPhis,
                                                bool skipRem, bool allowSelf) {
  if (!H->reachable || (skipRem && H->rem) || H->preds.n != 2)
    return false;
  bool d0 = opt.dominates(H, H->preds[0]), d1 = opt.dominates(H, H->preds[1]);
  if (d0 == d1)
    return false;
  lp.H = H;
  lp.lk = d0 ? 0 : 1;
  lp.pk = 1 - lp.lk;
  lp.L = H->preds[lp.lk];
  lp.P = H->preds[lp.pk];
  lp.term = H->term();
  if (!lp.term || lp.term->op != Op::CondBr || lp.term->tgt[0] == lp.term->tgt[1])
    return false;
  for (Inst* i : H->insts)
    if (!i->dead && i->op == Op::Phi)
      lp.phis.push(i);
  if (lp.phis.n < minPhis || lp.phis.n > maxPhis)
    return false;
  irLoopBody(opt.f, H, lp.L, lp.in, &lp.body);
  if (lp.body.n > maxBody)
    return false;
  lp.bk = lp.in[lp.term->tgt[0]->id] ? 0 : 1;
  lp.B = lp.term->tgt[lp.bk];
  lp.Exit = lp.term->tgt[1 - lp.bk];
  return lp.in[lp.B->id] && !lp.in[lp.Exit->id] && (allowSelf || lp.B != H);
}

RIVR_NOINLINE static bool loopHasEscape(const Vec<Block*>& body, const Vec<u8>& in, Block* H, Inst* allow) {
  for (Block* b : body)
    for (Inst* i : b->insts) {
      if (i->dead || i == allow || i->op == Op::DbgValue || (H && b == H && i->op == Op::Const))
        continue;
      for (Inst* u : i->users)
        if (!u->dead && u->op != Op::DbgValue && !in[u->bb->id])
          return true;
    }
  return false;
}

RIVR_NOINLINE static Inst* emitLoopInst(Opt& opt, Block* blk, bool beforeTerm, Op o, Inst* a, Inst* b, i64 imm, const Loc& loc) {
  Inst* x = opt.make(o, a, b, blk, loc);
  x->imm = imm;
  if (beforeTerm)
    blk->insts.insert(blk->insts.n - 1, x);
  else
    blk->insts.push(x);
  return x;
}

RIVR_NOINLINE static void emitLoopBr(Opt& opt, Block* blk, Inst* c, Block* t0, Block* t1, const Loc& loc) {
  Inst* br = emitLoopInst(opt, blk, false, c ? Op::CondBr : Op::Br, c, nullptr, 0, loc);
  br->ty = IT_VOID;
  br->tgt[0] = t0;
  br->tgt[1] = t1;
  blk->succs.push(t0);
  if (t1)
    blk->succs.push(t1);
}

RIVR_NOINLINE static bool crcIsShr1(Inst* x, Inst* cPhi, u32 cMin) {
  x = stripCrcExt(x, cMin);
  return x->op == Op::ShrL && stripCrcExt(x->args[0], cMin) == cPhi && Opt::isK(x->args[1], 1);
}

RIVR_NOINLINE static bool crcMatchBranch(Inst* x, Inst* cPhi, Inst* dPhi, Inst*& tv, Inst*& fv) {
  bool inv = false;
  if (x->op == Op::Select) {
    if (!crcIsBit0(x->args[0], cPhi, dPhi, inv))
      return false;
    tv = inv ? x->args[2] : x->args[1];
    fv = inv ? x->args[1] : x->args[2];
    return true;
  }
  return crcMatchDiamond(x, cPhi, dPhi, tv, fv);
}

RIVR_NOINLINE bool Opt::recognizeCrc32Bit(bool& hasCrc) {
  bool anyBit = false;
  for (bool progress = true; progress;) {
    progress = false;
    dominators();
    for (u32 bi = 1; bi < f->blocks.n; bi++) {
      SimpleHeaderLoop lp;
      if (!matchSimpleHeaderLoop(*this, f->blocks[bi], lp, 6, 2, 3, false, false))
        continue;
      Block *H = lp.H, *B = lp.B, *Exit = lp.Exit;
      Inst* t = lp.term;
      u32 lk = lp.lk, pk = lp.pk;
      Vec<u8>& in = lp.in;
      Vec<Block*>& body = lp.body;
      Vec<Inst*>& phis = lp.phis;

      bool pure = true;
      for (Block* b : body) {
        if (b != H)
          for (Block* s : b->succs)
            if (!in[s->id])
              pure = false;
        for (Inst* i : b->insts) {
          if (i->dead || i == b->term() || i->op == Op::Phi || i->op == Op::DbgValue)
            continue;
          if (!isPure(i) || i->op == Op::Load || isVecTy(i->ty))
            pure = false;
        }
      }
      if (!pure)
        continue;
      // reject internal control-flow cycles (body minus back-edges to H must be a DAG)
      Vec<u8> color;
      color.resize(f->blocks.n);
      for (Block* b : body)
        if (b != H && color[b->id] == 0 && crcHasCycle(H, in, color, b)) {
          pure = false;
          break;
        }
      if (!pure)
        continue;

      u32 iters = 0, ivIdx = ~0u;
      // 8 or 16 iterations by the header's test of a counter between constants, which its extension keeps
      LoopTest lt;
      Counted c;
      u64 n = 0;
      Inst* i0;
      if (!::loopTest(H, in, lt) || !counted(lt, H, lk, c, true) || c.x != c.r.iv || !c.r.konst() || !isC(c.n) ||
          !isC(i0 = c.r.iv->args[pk]))
        continue;
      u32 bits = lt.cmp->imm ? (u32)lt.cmp->imm : M.wordBits;
      bool sign = lt.sign();
      // a narrower counter wraps as its extension does, between values of it in the test's order
      if (Inst* e = c.r.ext; e && e->imm < bits) {
        bits = (u32)e->imm;
        bool es = e->op == Op::SExt;
        if ((es && !sign && lt.rel != LoopTest::NE) || canonW(extConst(i0->imm, bits, es), M.wordBits) != i0->imm ||
            canonW(extConst(c.n->imm, bits, es), M.wordBits) != c.n->imm)
          continue;
        sign = es;
      }
      if (!constTrips(i0->imm, c.r.step->imm, c.n->imm, lt.rel, c.down, sign, bits, false, n) || (n != 8 && n != 16))
        continue;
      iters = (u32)n;
      for (ivIdx = 0; phis[ivIdx] != c.r.iv;)
        ivIdx++;

      Inst *cPhi = nullptr, *dPhi = nullptr;
      if (phis.n == 2) {
        cPhi = phis[1 - ivIdx];
      } else {
        Inst *p0 = phis[ivIdx == 0 ? 1 : 0], *p1 = phis[ivIdx == 2 ? 1 : 2];
        u32 dMin = iters == 16 ? 16 : 8;
        auto isDataPhi = [&](Inst* p) {
          if (width(p->args[pk]) > iters)
            return false;
          Inst* nx = stripCrcExt(p->args[lk], dMin);
          return nx->op == Op::ShrL && stripCrcExt(nx->args[0], dMin) == p && isK(nx->args[1], 1);
        };
        if (isDataPhi(p0)) {
          dPhi = p0;
          cPhi = p1;
        } else if (isDataPhi(p1)) {
          dPhi = p1;
          cPhi = p0;
        } else
          continue;
      }
      if (cPhi->ty != IT_W || (dPhi && dPhi->ty != IT_W))
        continue;

      // only cPhi (and constants in H, which is kept) may escape the loop
      if (loopHasEscape(body, in, H, cPhi))
        continue;

      Inst* cIn = cPhi->args[pk];
      bool can16 = width(cIn) <= 16;
      if (width(cIn) > 32 || (iters == 16 && !can16))
        continue;
      u32 cMin = can16 ? 16 : 32;
      Inst* cNext = stripCrcExt(cPhi->args[lk], cMin);

      auto isShr1 = [&](Inst* x) { return crcIsShr1(x, cPhi, cMin); };
      auto isXorPoly = [&](Inst* x, u32& p, bool& p16) {
        x = stripCrcExt(x, cMin);
        return x->op == Op::Xor &&
               ((isShr1(x->args[0]) && crcMatchPoly(x->args[1], iters, can16, 0, p, p16)) ||
                (isShr1(x->args[1]) && crcMatchPoly(x->args[0], iters, can16, 0, p, p16)));
      };

      u32 poly = 0;
      bool p16 = false, matched = false;
      if (cNext->op == Op::Xor) {
        for (u32 s = 0; s < 2 && !matched; s++) {
          if (!isShr1(cNext->args[s]))
            continue;
          Inst* m = stripCrcExt(cNext->args[1 - s], cMin);
          bool inv = false;
          if (m->op == Op::And && width(m) <= 32) {
            u32 mw = width(m);
            for (u32 k = 0; k < 2; k++) {
              if (!crcMatchPoly(m->args[k], iters, can16, mw, poly, p16))
                continue;
              Inst* neg = stripCrcExt(m->args[1 - k], 32, true);
              Inst* b0 = neg->op == Op::Neg ? neg->args[0] : (neg->op == Op::Sub && isK(neg->args[0], 0) ? neg->args[1] : nullptr);
              if (b0 && crcIsBit0(b0, cPhi, dPhi, inv) && !inv)
                matched = true;
            }
          } else if (m->op == Op::Mul) {
            for (u32 k = 0; k < 2; k++)
              if (crcMatchPoly(m->args[k], iters, can16, 0, poly, p16) && crcIsBit0(m->args[1 - k], cPhi, dPhi, inv) && !inv)
                matched = true;
          } else {
            Inst *tv = nullptr, *fv = nullptr;
            if (crcMatchBranch(m, cPhi, dPhi, tv, fv))
              matched = crcMatchPoly(tv, iters, can16, 0, poly, p16) && isK(fv, 0);
          }
        }
      } else {
        Inst *tv = nullptr, *fv = nullptr;
        if (crcMatchBranch(cNext, cPhi, dPhi, tv, fv))
          matched = isXorPoly(tv, poly, p16) && isShr1(fv);
      }
      if (!matched)
        continue;

      bool castagnoli = !p16 && poly == CRC_POLY_C;
      bool hasHw = !p16 && (M.features & (castagnoli ? FT_CRC32C : FT_CRC32)) != 0;
      if (p16 && (lean() || M.level < 2))
        continue;
      if (!p16 && !hasHw && (castagnoli || lean() || M.level < 2))
        continue;

      auto emitH = [&](Op o, Inst* a, Inst* b, i64 imm = 0) { return emitLoopInst(*this, H, true, o, a, b, imm, t->loc); };
      Inst* res = nullptr;
      if (hasHw) {
        Inst *crcArg = cIn, *byteArg = dPhi ? dPhi->args[pk] : nullptr;
        if (!byteArg) {
          if (cIn->op == Op::Xor && width(cIn->args[1]) <= 8) {
            crcArg = cIn->args[0];
            byteArg = cIn->args[1];
          } else if (cIn->op == Op::Xor && width(cIn->args[0]) <= 8) {
            crcArg = cIn->args[1];
            byteArg = cIn->args[0];
          } else
            byteArg = emitH(Op::Const, nullptr, nullptr, 0);
        }
        res = emitH(Op::Crc32, crcArg, byteArg);
        res->size = 1;
        res->aux = castagnoli ? 1 : 0;
        hasCrc = true;
      } else {
        // Software 256-entry rodata table lookup (u16 for CRC-16, u32 for CRC-32)
        Inst* cur = dPhi ? emitH(Op::Xor, cIn, dPhi->args[pk]) : cIn;
        u32 es = p16 ? 2 : 4;
        u32 gi = crcTable(M, p16 ? poly : CRC_POLY_IEEE, es);
        Inst* kff = emitH(Op::Const, nullptr, nullptr, 255);
        Inst* ksh = emitH(Op::Const, nullptr, nullptr, p16 ? 1 : 2);
        Inst* k8 = emitH(Op::Const, nullptr, nullptr, 8);
        Inst* tab = emitH(Op::Global, nullptr, nullptr, gi);
        for (u32 step = 0; step < iters / 8; step++) {
          Inst* idx = emitH(Op::And, cur, kff);
          Inst* off = emitH(Op::Shl, idx, ksh);
          Inst* addr = emitH(Op::Add, tab, off);
          Inst* ent = emitH(Op::Load, addr, nullptr);
          ent->size = (u8)es;
          ent->tc = TC_ANY;
          Inst* hi = emitH(Op::ShrL, cur, k8);
          cur = emitH(Op::Xor, hi, ent);
        }
        res = cur;
      }

      Vec<Inst*> outUsers;
      for (Inst* u : cPhi->users)
        if (!u->dead && !in[u->bb->id])
          outUsers.push(u);
      for (Inst* u : outUsers)
        for (u32 k = 0; k < u->args.n; k++)
          if (u->args[k] == cPhi)
            setArg(u, k, res);

      removeEdge(f, H, B);
      removeUser(t->args[0], t);
      t->args.clear();
      t->op = Op::Br;
      t->tgt[0] = Exit;
      t->tgt[1] = nullptr;
      t->aux = 0;
      cutUnreachable(f);
      anyBit = true;
      progress = true;
      break;
    }
  }
  return anyBit;
}

RIVR_NOINLINE bool Opt::widenCrc32Loops() {
  bool anyWide = false;
  dominators();
  u32 nb0 = f->blocks.n;
  for (u32 bi = 1; bi < nb0; bi++) {
    SimpleHeaderLoop lp;
    if (!matchSimpleHeaderLoop(*this, f->blocks[bi], lp, 2, 2, 2, true, false))
      continue;
    Block *H = lp.H, *P = lp.P, *B = lp.B;
    u32 lk = lp.lk, pk = lp.pk;
    Inst* t = lp.term;
    Inst* pt = P->term();
    if (!pt || (pt->op != Op::Br && pt->op != Op::CondBr))
      continue;
    u32 phEdges = 0;
    for (Block* s : P->succs)
      phEdges += s == H;
    if (phEdges != 1 || lp.bk != 0 || B != lp.L || B->preds.n != 1 || B->preds[0] != H || B->succs.n != 1 || B->succs[0] != H)
      continue;
    Inst* cond = t->args[0];
    if ((cond->op != Op::LtU && cond->op != Op::LtS) || cond->imm != 0)
      continue;

    bool hOk = true;
    for (Inst* i : H->insts)
      if (!i->dead && i != t && i != cond && i->op != Op::Const && i->op != Op::DbgValue && i->op != Op::Phi)
        hOk = false;
    if (!hOk)
      continue;
    Vec<Inst*>& phis = lp.phis;

    Inst *iPhi = nullptr, *cPhi = nullptr;
    if (cond->args[0] == phis[0]) {
      iPhi = phis[0];
      cPhi = phis[1];
    } else if (cond->args[0] == phis[1]) {
      iPhi = phis[1];
      cPhi = phis[0];
    } else
      continue;
    Inst* n = cond->args[1];
    if (n->bb == H || n->bb == B)
      continue;

    Inst *iNext = iPhi->args[lk], *cNext = cPhi->args[lk];
    if (iNext->bb != B || iNext->op != Op::Add || iNext->args[0] != iPhi || !isK(iNext->args[1], 1))
      continue;
    if (cNext->bb != B || cNext->op != Op::Crc32 || cNext->size != 1 || cNext->args[0] != cPhi)
      continue;
    Inst* ld = cNext->args[1];
    if (ld->bb != B || ld->op != Op::Load || ld->size != 1 || ld->sign || ld->vol)
      continue;
    Inst *addr = ld->args[0], *base = nullptr;
    if (addr != iPhi) {
      if (addr->bb != B || addr->op != Op::Add)
        continue;
      if (addr->args[0] == iPhi)
        base = addr->args[1];
      else if (addr->args[1] == iPhi)
        base = addr->args[0];
      else
        continue;
      if (base->bb == H || base->bb == B)
        continue;
    }

    bool bOk = true;
    for (Inst* i : B->insts) {
      if (i->dead || i == B->term() || i->op == Op::DbgValue)
        continue;
      if (!isPure(i))
        bOk = false;
      for (Inst* u : i->users)
        if (!u->dead && u->op != Op::DbgValue && u->bb != H && u->bb != B)
          bOk = false;
    }
    if (!bOk)
      continue;

    Inst *i0 = iPhi->args[pk], *c0 = cPhi->args[pk];
    Loc loc = cNext->loc;
    Block* E8 = blockAfter(P);
    Block* G8 = blockAfter(E8);
    Block* H8 = blockAfter(G8);
    Block* B8 = blockAfter(H8);

    if (pt->tgt[0] == H)
      pt->tgt[0] = E8;
    if (pt->tgt[1] == H)
      pt->tgt[1] = E8;
    for (Block*& s : P->succs)
      if (s == H)
        s = E8;
    E8->preds.push(P);
    H->preds[pk] = E8;

    auto emit = [&](Block* blk, Op o, Inst* a, Inst* b, i64 imm = 0) { return emitLoopInst(*this, blk, false, o, a, b, imm, loc); };
    auto emitBr = [&](Block* blk, Inst* c, Block* t0, Block* t1) { emitLoopBr(*this, blk, c, t0, t1, loc); };

    Inst* enter = emit(E8, cond->op, i0, n);
    emitBr(E8, enter, G8, H);

    G8->preds.push(E8);
    Inst* avail = emit(G8, Op::Sub, n, i0);
    Inst* m8 = emit(G8, Op::Const, nullptr, nullptr, -8);
    Inst* bytes8 = emit(G8, Op::And, avail, m8);
    Inst* end8 = emit(G8, Op::Add, i0, bytes8);
    emitBr(G8, nullptr, H8, nullptr);

    H8->preds.push(G8);
    H8->preds.push(B8);
    Inst* i8 = emit(H8, Op::Phi, i0, nullptr);
    Inst* c8 = emit(H8, Op::Phi, c0, nullptr);
    Inst* cond8 = emit(H8, Op::Ne, i8, end8);
    emitBr(H8, cond8, B8, H);

    B8->preds.push(H8);
    Inst* addr8 = base ? emit(B8, Op::Add, base, i8) : i8;
    Inst* val8 = emit(B8, Op::Load, addr8, nullptr);
    val8->size = 8;
    val8->tc = TC_ANY;
    Inst* c8n = emit(B8, Op::Crc32, c8, val8);
    c8n->size = 8;
    c8n->aux = cNext->aux;
    Inst* k8 = emit(B8, Op::Const, nullptr, nullptr, 8);
    Inst* i8n = emit(B8, Op::Add, i8, k8);
    emitBr(B8, nullptr, H8, nullptr);

    addArg(i8, i8n);
    addArg(c8, c8n);
    H->preds.push(H8);
    addArg(iPhi, i8);
    addArg(cPhi, c8);
    H->rem = true;
    B->rem = true;
    f->cfgEpoch++;
    irEpoch++;
    anyWide = true;
    dominators();
  }
  return anyWide;
}

bool Opt::recognizeCrc32() {
  if (!hasLoops())
    return false;
  bool hasShr1 = false, hasXor = false, hasCrc = false;
  for (Block* b : f->blocks)
    for (Inst* i : b->insts) {
      if (i->dead)
        continue;
      if (i->op == Op::ShrL && isC(i->args[1]) && i->args[1]->imm == 1)
        hasShr1 = true;
      else if (i->op == Op::Xor)
        hasXor = true;
      else if (i->op == Op::Crc32)
        hasCrc = true;
    }
  bool hasBit = hasShr1 && hasXor;
  if (!hasBit && !hasCrc)
    return false;
  bool anyBit = hasBit ? recognizeCrc32Bit(hasCrc) : false;
  if (anyBit) {
    irCleanup(f);
    fixpoint();
  }
  if (!hasCrc || lean() || M.wordBits != 64 || M.bigEndian || !(M.features & FT_MISALIGNED))
    return anyBit;
  return widenCrc32Loops() || anyBit;
}

RIVR_NOINLINE static Inst* memMkInst(Opt& opt, Block* blk, u32 at, Op op, u8 ty, const Loc& loc, Inst* a = nullptr, Inst* b = nullptr,
                                     Inst* c = nullptr) {
  Inst* ins = opt.insertAt(blk, at, op, ty, loc);
  if (a)
    addArg(ins, a);
  if (b)
    addArg(ins, b);
  if (c)
    addArg(ins, c);
  return ins;
}

RIVR_NOINLINE static Inst* memMkConst(Opt& opt, Block* blk, u32 at, i64 v, const Loc& loc) {
  Inst* c = opt.insertAt(blk, at, Op::Const, IT_W, loc);
  c->imm = canonW(v, opt.M.wordBits);
  return c;
}

RIVR_NOINLINE static Inst* memMat(Opt& opt, Block* blk, u32& at, Inst* x, const Loc& loc) {
  if (x->op != Op::Const)
    return x;
  Inst* c = opt.insertAt(blk, at++, Op::Const, x->ty, loc);
  c->imm = x->imm;
  return c;
}

RIVR_NOINLINE static Inst* memScale(Opt& opt, Block* blk, u32& at, Inst* x, u32 sz, const Loc& loc) {
  if (sz == 1)
    return x;
  Inst* sh = memMkConst(opt, blk, at++, __builtin_ctz(sz), loc);
  return memMkInst(opt, blk, at++, Op::Shl, IT_W, loc, x, sh);
}

// an access's address as a value: it counts modulo 2^ptrBits only
RIVR_NOINLINE static Inst* addrExt(Opt& opt, Block* blk, u32& at, Inst* x, bool sign, const Loc& loc) {
  if (opt.M.ptrBits == opt.M.wordBits)
    return x;
  Inst* e = memMkInst(opt, blk, at++, sign ? Op::SExt : Op::ZExt, IT_W, loc, x);
  e->imm = opt.M.ptrBits;
  return e;
}

RIVR_NOINLINE static void addExitPred(Block* from, Block* H, Block* X) {
  u32 hx = 0;
  while (hx < X->preds.n && X->preds[hx] != H)
    hx++;
  X->preds.push(from);
  for (Inst* i : X->insts)
    if (!i->dead && i->op == Op::Phi)
      addArg(i, i->args[hx]);
}

bool Opt::recognizeMemLoops() {
  bool wantRep = (M.features & FT_REP_MEM) && (M.size || (M.level >= 2 && (M.features & (FT_ERMS | FT_FSRM))));
  if (M.level >= 2 && memmoveFn == -2) {
    memmoveFn = -1;
    ::Sym sMemmove = strtab.intern("memmove");
    for (u32 i = 0; i < M.funcs.n; i++) {
      IRFunc* g = M.funcs[i];
      if (g->name != sMemmove || g->variadic || g->sret || g->dropped)
        continue;
      bool okSig = false;
      if (g->blocks.n)
        okSig = g->nparams == 3 && (g->retTy == IT_W || g->retTy == IT_VOID) && g->paramTy.n == 3 &&
                g->paramTy[0] == IT_W && g->paramTy[1] == IT_W && g->paramTy[2] == IT_W;
      else
        okSig = g->abi.locs.n == 3 && !g->abi.locs[0].fp && !g->abi.locs[1].fp && !g->abi.locs[2].fp &&
                g->abi.retTy.n <= 1 && (!g->abi.retTy.n || g->abi.retTy[0] == IT_W);
      if (okSig) {
        memmoveFn = (i32)i;
        break;
      }
    }
  }
  i32 memmoveIdx = (M.level >= 2 && memmoveFn >= 0 && M.funcs[(u32)memmoveFn] != f) ? memmoveFn : -1;
  if ((!wantRep && memmoveIdx < 0) || !hasLoops())
    return false;
  bool any = false;
  auto mkInst = [&](Block* blk, u32 at, Op op, u8 ty, const Loc& loc, Inst* a = nullptr, Inst* b = nullptr, Inst* c = nullptr) {
    return memMkInst(*this, blk, at, op, ty, loc, a, b, c);
  };
  auto mat = [&](Block* blk, u32& at, Inst* x, const Loc& loc) { return memMat(*this, blk, at, x, loc); };
  auto isInv = [&](Inst* x, const Vec<u8>& in) { return x->op == Op::Const || !in[x->bb->id]; };
  // Matches addr == base + (iv + k) * sz (+ const), returning base and setting extraOff
  auto matchIndexed = [&](Inst* addr, Inst* iv, u32 sz, const Vec<u8>& in, i64& extraOff) -> Inst* {
    extraOff = 0;
    if (addr->op == Op::Add && addr->ty == IT_W && isC(addr->args[1])) {
      extraOff = addr->args[1]->imm;
      addr = addr->args[0];
    }
    if (addr->op != Op::Add || addr->ty != IT_W)
      return nullptr;
    auto isScaled = [&](Inst* x, i64& idxOff) -> bool {
      idxOff = 0;
      Inst* inner = x;
      if (sz != 1) {
        if (x->op == Op::Shl && x->args[1]->op == Op::Const && x->args[1]->imm >= 1 && x->args[1]->imm <= 3 &&
            (1ull << x->args[1]->imm) == sz)
          inner = x->args[0];
        else if (x->op == Op::Mul && isK(x->args[1], sz))
          inner = x->args[0];
        else if (x->op == Op::Mul && isK(x->args[0], sz))
          inner = x->args[1];
        else
          return false;
      }
      if (inner == iv)
        return true;
      if (inner->op == Op::Add && inner->ty == IT_W && inner->args[0] == iv && isC(inner->args[1])) {
        if (__builtin_mul_overflow(inner->args[1]->imm, (i64)sz, &idxOff))
          return false;
        return true;
      }
      return false;
    };
    i64 idxOff = 0;
    if (isScaled(addr->args[1], idxOff) && isInv(addr->args[0], in) && !__builtin_add_overflow(extraOff, idxOff, &extraOff))
      return addr->args[0];
    if (isScaled(addr->args[0], idxOff) && isInv(addr->args[1], in) && !__builtin_add_overflow(extraOff, idxOff, &extraOff))
      return addr->args[1];
    return nullptr;
  };

  for (bool progress = true; progress;) {
    progress = false;
    ensureLoopHeaders();
    for (u32 hi = 0; hi < loopHeaders.n; hi++) {
      SimpleHeaderLoop lp;
      if (!matchSimpleHeaderLoop(*this, loopHeaders[hi], lp, 2, 1, 3, true, true))
        continue;
      Block *H = lp.H, *L = lp.L, *P = lp.P, *B = lp.B, *X = lp.Exit;
      u32 lk = lp.lk, pk = lp.pk;
      Vec<u8>& in = lp.in;
      Vec<Block*>& body = lp.body;
      Vec<Inst*>& phis = lp.phis;
      if (body.n == 2 && (B != L || B->preds.n != 1 || B->preds[0] != H || B->succs.n != 1 || B->succs[0] != H))
        continue;

      // Scan loop body for loads, stores, and side effects
      Inst *ld = nullptr, *st = nullptr;
      bool ok = true;
      for (Block* blk : body) {
        for (Inst* i : blk->insts) {
          if (i->dead || i == blk->term() || i->op == Op::Phi || i->op == Op::DbgValue)
            continue;
          if (i->vol || isVecTy(i->ty)) {
            ok = false;
            break;
          }
          if (i->op == Op::Load) {
            if (ld) {
              ok = false;
              break;
            }
            ld = i;
          } else if (i->op == Op::Store) {
            if (st) {
              ok = false;
              break;
            }
            st = i;
          } else if (!isPure(i)) {
            ok = false;
            break;
          }
        }
      }
      if (!ok)
        continue;

      // Counted MemSet / MemCopy loop (2-block header-tested loop: H -> B -> H)
      if (body.n != 2 || !st || st->bb != B || (ld && ld->bb != B))
        continue;
      u32 sz = st->size;
      if (sz != 1 && sz != 2 && sz != 4 && sz != 8)
        continue;
      bool isCopy = ld != nullptr;
      if (isCopy) {
        if (ld->size != sz || ld->ty != IT_W || st->args[1]->ty != IT_W)
          continue;
        Inst* sv = st->args[1];
        while ((sv->op == Op::ZExt || sv->op == Op::SExt) && sv->imm >= sz * 8)
          sv = sv->args[0];
        if (sv != ld)
          continue;
      } else {
        Inst* sv = st->args[1];
        if (sv->ty != IT_W || !isInv(sv, in))
          continue;
        if (sz != 1 && !isK(sv, 0))
          continue;
      }

      // No loop-defined value may be used outside the loop
      if (loopHasEscape(body, in, nullptr, nullptr))
        continue;

      // the header's test: iv < bound (ascending), or lo < iv / iv != 0 (descending copy)
      LoopTest t;
      Counted cl;
      if (!::loopTest(H, in, t) || t.cmp->bb != H || t.cmp->imm || !counted(t, H, lk, cl) || cl.x != cl.r.iv || !cl.r.konst())
        continue;
      bool ne = t.rel == LoopTest::NE, down = cl.down || ne;
      if (down ? !isCopy || memmoveIdx < 0 || (ne ? cl.down || !isK(cl.n, 0) : t.rel != LoopTest::LT) : t.rel != LoopTest::LT || !t.cont)
        continue;
      Inst *iv = cl.r.iv, *inc = cl.r.add, *init = iv->args[pk], *bound = cl.n;
      Op lt = t.lt();
      if (!isInv(bound, in))
        continue;
      i64 step = cl.r.step->imm;

      Inst *dst0 = nullptr, *src0 = nullptr;
      i64 dstOff = 0, srcOff = 0;
      bool ptrBound = false, downPre = false;
      if (!down && step == 1) {
        // Index-driven: addr is base + iv * sz, or companion pointer phi stepping by sz
        auto matchPtr = [&](Inst* addr, i64& off) -> Inst* {
          if (Inst* b = matchIndexed(addr, iv, sz, in, off))
            return b;
          off = 0;
          AddRec r;
          if (addr->op == Op::Phi && addr->bb == H && addRec(addr, addr->args[lk], r) && isK(r.step, (i64)sz))
            return addr->args[pk];
          return nullptr;
        };
        bool dIsPhi = st->args[0]->op == Op::Phi && st->args[0]->bb == H;
        bool sIsPhi = isCopy && ld->args[0]->op == Op::Phi && ld->args[0]->bb == H;
        dst0 = matchPtr(st->args[0], dstOff);
        if (!dst0)
          continue;
        if (isCopy) {
          src0 = matchPtr(ld->args[0], srcOff);
          if (!src0)
            continue;
        }
        // Only handle init != 0 when companion phis aren't mixed (or offset base by init * sz)
        if (!isK(init, 0) && (dIsPhi || sIsPhi))
          continue;
      } else if (down && step == -1 && isCopy) {
        dst0 = matchIndexed(st->args[0], iv, sz, in, dstOff);
        src0 = dst0 ? matchIndexed(ld->args[0], iv, sz, in, srcOff) : nullptr;
        if (!dst0 || !src0) {
          dst0 = matchIndexed(st->args[0], inc, sz, in, dstOff);
          src0 = dst0 ? matchIndexed(ld->args[0], inc, sz, in, srcOff) : nullptr;
          if (!dst0 || !src0)
            continue;
          downPre = true;
        }
      } else if (!down && step == (i64)sz && lt == Op::LtU && st->args[0] == iv && !isCopy && sz == 1) {
        // Pointer-driven byte fill: for (p = dst; p < end; p++) *p = val
        dst0 = init;
        ptrBound = true;
      } else {
        continue;
      }

      i64 constBytes = -1;
      if (!ptrBound && init->op == Op::Const && bound->op == Op::Const) {
        i64 loV = down ? bound->imm : init->imm;
        i64 hiV = down ? init->imm : bound->imm;
        if (lt == Op::LtS ? hiV <= loV : (u64)hiV <= (u64)loV)
          continue;
        u64 n = (u64)hiV - (u64)loV;
        if (n <= (1ull << 30))
          constBytes = (i64)n * (i64)sz;
      }

      // For copy loops, check whether dst and src are statically disjoint or memmove-safe
      bool disjoint = true;
      bool useMemmove = false;
      if (isCopy) {
        Inst *od = addrObject(dst0), *os = addrObject(src0);
        disjoint = (od && os && (od->op != os->op || od->imm != os->imm)) || readOnlyObject(M, os) || restrictApart(M, dst0, src0);
        i64 dd = 0, ds = 0;
        Inst *bd = addrBase(dst0, dd), *bs = addrBase(src0, ds);
        bool same = bd == bs && !__builtin_add_overflow(dd, dstOff, &dd) && !__builtin_add_overflow(ds, srcOff, &ds);
        if (!disjoint && constBytes > 0 && same) {
          i64 dEnd = 0, sEnd = 0;
          if ((!__builtin_add_overflow(dd, constBytes, &dEnd) && dEnd <= ds) ||
              (!__builtin_add_overflow(ds, constBytes, &sEnd) && sEnd <= dd))
            disjoint = true;
        }
        bool mmDir = same && (down ? dd > ds : dd < ds);
        if (memmoveIdx >= 0 && (mmDir || (down && disjoint)) && (constBytes < 0 || constBytes >= 32))
          useMemmove = true;
      }
      Op memOp = isCopy ? Op::MemCopy : Op::MemSet;
      if (!useMemmove) {
        if (down || !wantMemOp(M, memOp, constBytes))
          continue;
        if (isCopy && !disjoint && M.size)
          continue;
      }

      Loc loc = st->loc;
      SmallVec<Inst*, 4> phiInits;
      for (Inst* p : phis)
        phiInits.push(p->args[pk]);
      if (disjoint || useMemmove) {
        // Replace loop body B with a single MemSet/MemCopy/memmove -> Br X,
        // keeping H's entry test to guard n <= 0 cleanly.
        removeEdge(f, B, H);
        // Replace all phi uses in H with their preheader values
        for (u32 k = 0; k < phis.n; k++) {
          replace(phis[k], phiInits[k]);
          kill(phis[k]);
        }
        // Clear B's instructions (keep its terminator to rewrite to Br X)
        Inst* bt = B->term();
        for (Inst* i : B->insts)
          if (i != bt && !i->dead)
            kill(i);
        B->insts.clear();
        B->insts.push(bt);
        u32 at = 0;
        Inst* len = nullptr;
        Inst* bnd = mat(B, at, bound, loc);
        Inst* dstStart = mat(B, at, dst0, loc);
        Inst* srcStart = isCopy ? mat(B, at, src0, loc) : nullptr;
        if (dstOff) {
          Inst* k = memMkConst(*this, B, at++, dstOff, loc);
          dstStart = mkInst(B, at++, Op::Add, IT_W, loc, dstStart, k);
        }
        if (isCopy && srcOff) {
          Inst* k = memMkConst(*this, B, at++, srcOff, loc);
          srcStart = mkInst(B, at++, Op::Add, IT_W, loc, srcStart, k);
        }
        if (ptrBound) {
          len = mkInst(B, at++, Op::Sub, IT_W, loc, bnd, dstStart);
        } else if (down) {
          Inst* hi = mat(B, at, init, loc);
          Inst* cnt = isK(bound, 0) ? hi : mkInst(B, at++, Op::Sub, IT_W, loc, hi, bnd);
          len = memScale(*this, B, at, cnt, sz, loc);
          Inst* startIdx = nullptr;
          if (!downPre) {
            Inst* one = memMkConst(*this, B, at++, 1, loc);
            startIdx = isK(bound, 0) ? one : mkInst(B, at++, Op::Add, IT_W, loc, bnd, one);
          } else if (!isK(bound, 0)) {
            startIdx = bnd;
          }
          if (startIdx) {
            Inst* off = memScale(*this, B, at, startIdx, sz, loc);
            dstStart = mkInst(B, at++, Op::Add, IT_W, loc, dstStart, off);
            srcStart = mkInst(B, at++, Op::Add, IT_W, loc, srcStart, off);
          }
        } else {
          Inst* ini = isK(init, 0) ? nullptr : mat(B, at, init, loc);
          Inst* cnt = ini ? mkInst(B, at++, Op::Sub, IT_W, loc, bnd, ini) : bnd;
          len = memScale(*this, B, at, cnt, sz, loc);
          if (ini) {
            Inst* off = memScale(*this, B, at, ini, sz, loc);
            dstStart = mkInst(B, at++, Op::Add, IT_W, loc, dstStart, off);
            if (isCopy)
              srcStart = mkInst(B, at++, Op::Add, IT_W, loc, srcStart, off);
          }
        }
        dstStart = addrExt(*this, B, at, dstStart, M.ptrSigned, loc);
        srcStart = isCopy ? addrExt(*this, B, at, srcStart, M.ptrSigned, loc) : srcStart;
        if (useMemmove) {
          IRFunc* mmf = M.funcs[(u32)memmoveIdx];
          u8 rty = mmf->blocks.n ? mmf->retTy : (mmf->abi.retTy.n ? mmf->abi.retTy[0] : (u8)IT_VOID);
          Inst* call = mkInst(B, at++, Op::Call, rty, loc, dstStart, srcStart, len);
          call->imm = memmoveIdx;
        } else if (isCopy) {
          mkInst(B, at++, Op::MemCopy, IT_VOID, loc, dstStart, srcStart, len);
        } else {
          Inst* val = mat(B, at, st->args[1], loc);
          mkInst(B, at++, Op::MemSet, IT_VOID, loc, dstStart, val, len);
        }
        // Redirect B -> X (adding phi args in X matching H -> X)
        bt->op = Op::Br;
        bt->tgt[0] = X;
        bt->tgt[1] = nullptr;
        B->succs.clear();
        B->succs.push(X);
        addExitPred(B, H, X);
        f->cfgEpoch++;
        irEpoch++;
        any = true;
        progress = true;
        break;
      } else {
        // Runtime non-overlap guard on entry P -> G -> (Fast -> X | H)
        Block* G = f->newBlock(P);
        Block* Fast = f->newBlock(P);
        // Reroute P -> H to P -> G
        moveEdge(f, P, H, G);
        // Build guard in G
        u32 at = 0;
        Inst* bnd = mat(G, at, bound, loc);
        Inst* ini = mat(G, at, init, loc);
        Inst* dstStart = mat(G, at, dst0, loc);
        Inst* srcStart = mat(G, at, src0, loc);
        if (!isK(init, 0)) {
          Inst* off = memScale(*this, G, at, ini, sz, loc);
          dstStart = mkInst(G, at++, Op::Add, IT_W, loc, dstStart, off);
          srcStart = mkInst(G, at++, Op::Add, IT_W, loc, srcStart, off);
        }
        dstStart = addrExt(*this, G, at, dstStart, M.ptrSigned, loc);
        srcStart = addrExt(*this, G, at, srcStart, M.ptrSigned, loc);
        Inst* cnt = isK(init, 0) ? bnd : mkInst(G, at++, Op::Sub, IT_W, loc, bnd, ini);
        Inst* len = memScale(*this, G, at, cnt, sz, loc);
        Inst* pos = mkInst(G, at++, lt, IT_W, loc, ini, bnd);
        Inst* d1 = mkInst(G, at++, Op::Sub, IT_W, loc, dstStart, srcStart);
        Inst* d2 = mkInst(G, at++, Op::Sub, IT_W, loc, srcStart, dstStart);
        d1 = addrExt(*this, G, at, d1, false, loc);
        d2 = addrExt(*this, G, at, d2, false, loc);
        Inst* ok1 = mkInst(G, at++, Op::LeU, IT_W, loc, len, d1);
        Inst* ok2 = mkInst(G, at++, Op::LeU, IT_W, loc, len, d2);
        Inst* ok12 = mkInst(G, at++, Op::And, IT_W, loc, ok1, ok2);
        Inst* cond = mkInst(G, at++, Op::And, IT_W, loc, pos, ok12);
        Inst* gbr = mkInst(G, at++, Op::CondBr, IT_VOID, loc, cond);
        gbr->tgt[0] = Fast;
        gbr->tgt[1] = H;
        G->succs.push(Fast);
        G->succs.push(H);
        Fast->preds.push(G);
        // Re-add G as predecessor of H with the same phi values P had
        H->preds.push(G);
        for (u32 k = 0; k < phis.n; k++)
          addArg(phis[k], phiInits[k]);
        // Build Fast block: MemCopy -> Br X
        u32 fat = 0;
        mkInst(Fast, fat++, Op::MemCopy, IT_VOID, loc, dstStart, srcStart, len);
        Inst* fbr = mkInst(Fast, fat++, Op::Br, IT_VOID, loc);
        fbr->tgt[0] = X;
        Fast->succs.push(X);
        addExitPred(Fast, H, X);
        H->rem = true;
        B->rem = true;
        f->cfgEpoch++;
        irEpoch++;
        any = true;
        progress = true;
        break;
      }
    }
  }
  return any;
}
