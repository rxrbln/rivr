// rivr - loops over pointers as counted loops, for the loop vectorizer
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// A loop whose header tests `p < e`, or `p != e`, with p stepping by C becomes
// one of a counter i from 0 below n = ceil((e - p0) / C), and every variable q that
// steps by a constant D in each iteration the value q0 + i * D (the closed
// forms of Wolfe, "Beyond induction variables", PLDI 1992). A counter that
// steps by 1 stays. The rewrite is undone where no vector loop comes of it.
#include "fold.h"
#include "scev.h"

namespace {
// an accessed object ends this far below the end of the address space (its
// last page is not mapped): a pointer into it steps by less without wrapping
constexpr i64 END_GAP = 1024;

struct Linearizer {
  IRModule& M;
  IRFunc* f;
  Linear& R;
  CountedLoop cl;
  Block *H = nullptr, *P = nullptr, *E = nullptr;
  Vec<u8> in;
  Loc loc;

  Linearizer(IRModule& m, IRFunc* fn, Linear& r) : M(m), f(fn), R(r) {}

  static bool dbg(Inst* x) { return x->op == Op::DbgValue; }
  static bool isC(Inst* x) { return x->op == Op::Const; }
  bool inLoop(Inst* x) { return in[x->bb->id]; }
  static bool isExt(Inst* x) { return x->op == Op::SExt || x->op == Op::ZExt; }
  static bool sameExt(Inst* a, Inst* b) { return a->op == b->op && a->imm == b->imm; }
  bool fits(Inst* x, Inst* ext) {
    return isC(x) ? canonW(extConst(x->imm, (u32)ext->imm, ext->op == Op::SExt), M.wordBits) == x->imm
                  : isExt(x) && x->op == ext->op && x->imm <= ext->imm;
  }
  // phi v.phi steps by the constant v.d: its next value is q + d, the
  // extension of q + d, or x + d where x, the extension of q, is the only use
  RIVR_NOINLINE bool steps(Inst* q, Linear::Var& v) {
    v = Linear::Var{};
    v.phi = q;
    v.init = q->args[cl.pk];
    v.next = q->args[cl.lk];
    if (q->ty != IT_W)
      return false;
    Inst *u = v.next, *ext = nullptr;
    if (isExt(u)) {
      if (!fits(v.init, u))
        return false;
      ext = u;
      u = u->args[0];
    }
    if (irMatchConstStep(u, q, v.d)) {
      // a unit-step counter below a bound that fits needs no extension
      if (ext && (q != cl.iv || v.d != 1 || (cl.lt == Op::LtS) != (ext->op == Op::SExt) || !fits(cl.bound, ext)))
        v.ext = ext;
      return v.d != 0;
    }
    if (ext || u->op != Op::Add || !isExt(u->args[0]) || !irMatchConstStep(u, u->args[0], v.d))
      return false;
    v.ext = v.via = u->args[0];
    for (Inst* w : q->users) {
      bool low = !inLoop(w) && ((w->op == Op::Store && w->args[1] == q && w->args[0] != q && w->size * 8 <= v.ext->imm) ||
                                (isExt(w) && sameExt(w, v.ext)));
      if (!dbg(w) && w != v.via && !low)
        return false;
    }
    return v.via->args[0] == q && inLoop(v.via) && v.d;
  }
  // iv is the address of an access in every iteration
  RIVR_NOINLINE bool addressed() {
    for (Block* b : f->blocks) {
      if (!in[b->id] || !irDominates(f, b, cl.L))
        continue;
      for (Inst* x : b->insts) {
        if (x->dead || (x->op != Op::Load && x->op != Op::Store))
          continue;
        i64 off = 0;
        if (peelConst(x->args[0], off) == cl.iv && off >= -END_GAP)
          return true;
      }
    }
    return false;
  }
  // `p != e` of a pointer: only an e that p reaches ends the loop
  RIVR_NOINLINE bool untilEqual(Block* h) {
    Inst *t = h->term(), *c = t ? t->args.n ? t->args[0] : nullptr : nullptr;
    if (!c || t->op != Op::CondBr || c->op != Op::Ne || c->bb != h || c->imm)
      return false;
    u32 k = c->args[0]->op == Op::Phi && c->args[0]->bb == h ? 0 : 1;
    cl = CountedLoop{};
    cl.H = h;
    cl.X = t->tgt[1];
    cl.cmp = c;
    cl.iv = c->args[k];
    cl.bound = c->args[1 - k];
    cl.lt = Op::LtU;
    return cl.iv->op == Op::Phi && cl.iv->bb == h && cl.iv->ty == IT_W;
  }
  RIVR_NOINLINE bool analyze(Block* h) {
    CountedLoop t;
    ensureDominators(f);
    if (!irMatchSingleLatch(h, f->domOrder, f->domIdom, t) || h->preds.n != 2 || (!irMatchHeaderTest(h, cl) && !untilEqual(h)))
      return false;
    cl.L = t.L;
    if (!irFindLatchEdge(cl))
      return false;
    H = h;
    P = cl.P;
    E = H->term()->tgt[0];
    irLoopBody(f, H, cl.L, in);
    if (E == H || !in[E->id] || in[cl.X->id] || in[P->id] || E->preds.n != 1 || cl.L->succs.n != 1)
      return false;
    // left by the header only, without calls
    for (Block* b : f->blocks) {
      if (!in[b->id])
        continue;
      for (Block* s : b->succs)
        if (!in[s->id] && b != H)
          return false;
      for (Inst* x : b->insts)
        if (!x->dead && x->op != Op::Store && isMemBarrier(x->op))
          return false;
    }
    if (inLoop(cl.bound) && !fixedAddr(cl.bound))
      return false;
    Linear::Var v;
    if (!steps(cl.iv, v) || v.ext)
      return false;
    i64 c = v.d;
    R.own = c != 1 || cl.cmp->op == Op::Ne || addressed();
    if (R.own && (cl.lt != Op::LtU || c < 0 || c > END_GAP || !addressed()))
      return false;
    for (Inst* w : cl.cmp->users)
      if (R.own && w != H->term())
        return false;
    for (Inst* q : H->insts) {
      if (q->dead || q->op != Op::Phi || (q == cl.iv && !R.own) || !steps(q, v))
        continue;
      // uses beside the step
      Inst *u = v.next, *add = isExt(u) ? u->args[0] : u;
      bool used = false, header = false;
      for (Inst* y : {q, v.via, add, u})
        for (u32 k = 0; y && k < y->users.n; k++) {
          Inst* w = y->users[k];
          if (dbg(w) || w == q || w == u || w == add || w == v.via)
            continue;
          // a step of the header that stays would use the closed form of E
          header |= y->bb == H && (y == add || y == u);
          if (!inLoop(w))
            continue;
          header |= w->bb == H && w != cl.cmp;
          used |= w->bb != H;
        }
      header |= q != cl.iv && (cl.cmp->args[0] == q || cl.cmp->args[1] == q);
      if (header && (q == cl.iv || used))
        return false;
      if (used || q == cl.iv)
        R.vars.push(v);
    }
    return R.vars.n != 0;
  }

  Inst* pre(Op op, Inst* a, Inst* b) {
    Inst* x = f->emitAt(P, P->insts.n - 1, op, IT_W, loc, a, b);
    R.made.push(x);
    return x;
  }
  Inst* preK(i64 v) {
    Inst* x = f->emitConstAt(P, P->insts.n - 1, canonW(v, M.wordBits), IT_W, loc);
    R.made.push(x);
    return x;
  }
  // a value of before the loop: constants and addresses of the loop are copied
  Inst* outer(Inst* x) {
    if (!inLoop(x))
      return x;
    Inst* y = f->emitAt(P, P->insts.n - 1, x->op, x->ty, loc);
    y->imm = x->imm;
    y->aux = x->aux;
    R.made.push(y);
    return y;
  }
  // base + i * d, extended as ext, at position at of b
  RIVR_NOINLINE Inst* closed(Block* b, u32& at, Inst* base, Inst* i, i64 d, Inst* ext) {
    auto put = [&](Inst* x) {
      at++;
      R.made.push(x);
      return x;
    };
    u64 m = d < 0 ? 0 - (u64)d : (u64)d;
    if (m != 1) {
      bool pow2 = !(m & (m - 1));
      Inst* k = put(f->emitConstAt(b, at, pow2 ? (i64)__builtin_ctzll(m) : (i64)m, IT_W, loc));
      i = put(f->emitAt(b, at, pow2 ? Op::Shl : Op::Mul, IT_W, loc, i, k));
    }
    i = put(f->emitAt(b, at, d < 0 ? Op::Sub : Op::Add, IT_W, loc, base, i));
    if (ext) {
      i = put(f->emitAt(b, at, ext->op, IT_W, loc, i));
      i->imm = ext->imm;
    }
    return i;
  }

  void unmark(Inst* w, Inst* x) {
    R.marks.push(makePair(w, x));
    dropArgs(w);
  }
  // x out of the loop until unlinearize
  void take(Inst* x) {
    R.taken.push(Linear::Taken{x, x->bb, remove(x), {x->args[0], x->args.n > 1 ? x->args[1] : nullptr}});
    dropArgs(x);
  }
  // x out of its block, its place there
  static u32 remove(Inst* x) {
    u32 at = 0;
    while (x->bb->insts[at] != x)
      at++;
    x->bb->insts.erase(at);
    return at;
  }

  RIVR_NOINLINE void transform() {
    Inst* t = H->term();
    loc = t->loc;
    R.H = H;
    if (P->succs.n != 1) {
      Vec<u32> ks;
      ks.push(cl.pk);
      P = splitEdges(M, f, H, ks, nullptr, loc);
      in.resize(f->blocks.n);
    }
    R.X = cl.X;
    R.cmp = cl.cmp;
    Inst* i = cl.iv;
    if (R.own) {
      Linear::Var* v = nullptr;
      for (Linear::Var& w : R.vars)
        if (w.phi == cl.iv)
          v = &w;
      Inst *p0 = outer(v->init), *z = preK(0);
      Inst* n = pre(Op::Sub, pre(Op::UMax, outer(cl.bound), p0), p0);
      if (v->d != 1) {
        bool pow2 = !(v->d & (v->d - 1));
        n = pre(Op::Add, n, preK(v->d - 1));
        n = pre(pow2 ? Op::ShrL : Op::DivU, n, preK(pow2 ? (i64)__builtin_ctzll((u64)v->d) : v->d));
      }
      i = f->emitAt(H, 0, Op::Phi, IT_W, loc);
      u32 at = cl.L->insts.n - 1;
      Inst* one = f->emitConstAt(cl.L, at, 1, IT_W, loc);
      Inst* inc = f->emitAt(cl.L, at + 1, Op::Add, IT_W, loc, i, one);
      addArg(i, cl.pk ? inc : z);
      addArg(i, cl.pk ? z : inc);
      Inst* c = f->emitAt(H, H->insts.n - 1, Op::LtU, IT_W, loc, i, n);
      for (Inst* x : {one, inc, i, c})
        R.made.push(x);
      removeUser(R.cmp, t);
      t->args[0] = c;
      c->users.push(t);
      take(R.cmp);
    }
    bool out = false;
    for (Linear::Var& v : R.vars)
      for (Inst* q : {v.phi, v.via})
        for (u32 k = 0; q && k < q->users.n; k++)
          out |= !dbg(q->users[k]) && !inLoop(q->users[k]);
    if (out) {
      Vec<u32> ks;
      for (u32 k = 0; k < cl.X->preds.n; k++)
        if (cl.X->preds[k] == H)
          ks.push(k);
      R.Z = splitEdges(M, f, cl.X, ks, nullptr, loc);
      in.resize(f->blocks.n);
    }
    u32 atE = 0, atZ = 0;
    for (Linear::Var& v : R.vars) {
      Inst *base = outer(v.init), *i0 = cl.iv->args[cl.pk];
      if (!R.own && !(isC(i0) && !i0->imm))
        base = pre(Op::Sub, base, pre(Op::Mul, outer(i0), preK(v.d)));
      v.val = closed(E, atE, base, i, v.d, v.ext);
      for (u32 k = 0; k < (R.Z ? v.via ? 2u : 1u : 0u); k++)
        v.last[k] = closed(R.Z, atZ, base, i, v.d, v.ext);
    }
    for (Linear::Var& v : R.vars) {
      for (u32 j = 0; j < (v.via ? 2u : 1u); j++) {
        Inst* q = j ? v.via : v.phi;
        Vec<Inst*> body, after;
        for (u32 k = q->users.n; k-- > 0;) {
          Inst* w = q->users[k];
          if (dbg(w) && (w->bb == H || (!inLoop(w) && !R.Z) || (v.via && !j)))
            unmark(w, q);
          else if (w != v.via && (w->bb != H || w->op != Op::Phi))
            (inLoop(w) ? body : after).push(w);
        }
        irRewriteUsers(q, v.val, body);
        if (after.n)
          irRewriteUsers(q, v.last[j], after);
      }
      // the phi leaves the loop, its step too without other users
      if (v.via)
        take(v.via);
      take(v.phi);
      for (Inst* u = v.next; u;) {
        bool live = false;
        for (Inst* w : u->users)
          live |= !dbg(w);
        if (live)
          break;
        for (u32 k = u->users.n; k-- > 0;)
          unmark(u->users[k], u);
        Inst* a = isExt(u) ? u->args[0] : nullptr;
        take(u);
        u = a;
      }
    }
    irEpoch++;
  }
};

}  // namespace

bool linearize(IRModule& m, IRFunc* f, Block* h, Linear& out) {
  Linearizer l(m, f, out);
  if (!l.analyze(h))
    return false;
  l.transform();
  return true;
}

void unlinearize(IRFunc* f, Linear& r) {
  for (u32 k = r.taken.n; k-- > 0;) {
    Linear::Taken& s = r.taken[k];
    s.b->insts.insert(s.at, s.inst);
    for (Inst* a : s.args)
      if (a)
        addArg(s.inst, a);
  }
  for (u32 k = r.vars.n; k-- > 0;) {
    Linear::Var& v = r.vars[k];
    replaceAllUses(v.val, v.via ? v.via : v.phi);
    if (v.last[0])
      replaceAllUses(v.last[0], v.phi);
    if (v.last[1])
      replaceAllUses(v.last[1], v.via);
  }
  for (auto& m : r.marks)
    addArg(m.first, m.second);
  Inst* t = r.H->term();
  if (t->args[0] != r.cmp) {
    removeUser(t->args[0], t);
    t->args[0] = r.cmp;
    r.cmp->users.push(t);
  }
  for (u32 k = r.made.n; k-- > 0;) {
    Linearizer::remove(r.made[k]);
    killInst(r.made[k]);
  }
  // the block on the edge out again
  if (Block* Z = r.Z) {
    for (Block*& s : r.H->succs)
      if (s == Z)
        s = r.X;
    for (Block*& s : t->tgt)
      if (s == Z)
        s = r.X;
    for (Block*& p : r.X->preds)
      if (p == Z)
        p = r.H;
    for (Inst* x : Z->insts)
      killInst(x);
    f->blocks.pop();  // the last one made
    f->cfgEpoch++;
  }
  irEpoch++;
}
