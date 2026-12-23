// rivr - loops over pointers as counted loops, for the loop vectorizer
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// A loop whose header or latch compares p, stepping by C up or down, with e
// (<, <=, !=) becomes one of a counter i from 0 below its trip count, tested
// in the header, and every variable q that steps by a constant D in each
// iteration the value q0 + i * D (the closed forms of Wolfe, "Beyond induction
// variables", PLDI 1992). A counter that steps by 1 below a bound stays. The
// rewrite is undone where no vector loop comes of it.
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
  // the loop goes on while p rel e (down: e rel p), p the counter, or its
  // next value where the test ends the loop (post)
  enum Rel : u8 { LT,
                  LE,
                  NE } rel = LT;
  bool down = false, post = false;
  bool endless = false;  // the count is all ones where e is the last value p has
  i64 c = 0;             // p's step
  Inst* ext = nullptr;   // and its extension
  Inst* seen = nullptr;  // or that of the test alone (!=)
  bool keepExt = false;  // p in the loop wraps in it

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
      if (ext && (q != cl.iv || v.d != 1 || rel != LT || post || (cl.lt == Op::LtS) != (ext->op == Op::SExt) || !fits(cl.bound, ext)))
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
  // an access of every iteration at scale * iv + offset (+ an invariant base)
  template <class F>
  bool accessed(F ok) {
    for (Block* b : f->blocks) {
      if (!in[b->id] || !irDominates(f, b, cl.L))
        continue;
      for (Inst* x : b->insts) {
        Affine a;
        if (!x->dead && (x->op == Op::Load || x->op == Op::Store) && decomposeAffine(x->args[0], cl.iv, in, a) && ok(a))
          return true;
      }
    }
    return false;
  }
  // iv is the address of such an access: it steps beyond e without wrapping
  RIVR_NOINLINE bool addressed() {
    return accessed([&](const Affine& a) {
      return !a.base && a.scale == 1 && (down ? a.offset <= END_GAP : a.offset >= -END_GAP);
    });
  }
  // the accesses would reach every page before iv has had all its values
  RIVR_NOINLINE bool swept() {
    return accessed([&](const Affine& a) { return a.scale && a.scale >= -END_GAP && a.scale <= END_GAP; });
  }
  // the test at the end of block b
  RIVR_NOINLINE bool test(Block* b) {
    Inst *t = b->term(), *x = t && t->op == Op::CondBr ? t->args[0] : nullptr;
    cl.iv = seen = nullptr;
    if (!x || x->imm || x->args.n != 2 || t->tgt[0] == t->tgt[1] || (post ? t->tgt[0] != H && t->tgt[1] != H : in[t->tgt[1]->id] != 0))
      return false;
    bool on = !post || t->tgt[0] == H, u = x->op == Op::LtU || x->op == Op::LeU;
    Inst *l = x->args[0], *r = x->args[1];
    switch (x->op) {
    case Op::Eq:
    case Op::Ne:
      if ((x->op == Op::Ne) != on)
        return false;
      rel = NE;
      break;
    case Op::LtS:
    case Op::LtU: rel = on ? LT : LE; break;
    case Op::LeS:
    case Op::LeU: rel = on ? LE : LT; break;
    default: return false;
    }
    // (not a < b: b <= a)
    if (!on && rel != NE)
      std::swap(l, r);
    cl.cmp = x;
    cl.X = t->tgt[on ? 1 : 0];
    cl.lt = u || rel == NE ? Op::LtU : Op::LtS;
    for (Inst* q : H->insts)
      for (Inst* y : {l, r})
        if (!q->dead && q->op == Op::Phi && q->ty == IT_W && !cl.iv) {
          Inst* p = post ? q->args[cl.lk] : q;
          bool low = rel == NE && isExt(y) && y->args[0] == p && irRealUsers(y, 2) == 1;
          if (y != p && !low)
            continue;
          cl.iv = q;
          cl.bound = y == l ? r : l;
          seen = low ? y : nullptr;
        }
    down = cl.iv && rel != NE && cl.bound == l;
    return cl.iv && (post || x->bb == H);
  }
  // the last value p has in its direction, and whether e can be that
  i64 extreme() {
    u32 b = ext ? (u32)ext->imm : M.wordBits;
    bool sg = ext ? ext->op == Op::SExt : cl.lt == Op::LtS;
    i64 top = (i64)lowMask(sg ? b - 1 : b);
    return down ? sg ? canonW(-top - 1, M.wordBits) : 0 : canonW(top, M.wordBits);
  }
  RIVR_NOINLINE bool reaches() {
    Inst* e = cl.bound;
    u32 b = ext ? (u32)ext->imm : M.wordBits;
    bool sg = ext ? ext->op == Op::SExt : cl.lt == Op::LtS;
    if (isC(e))
      return e->imm == extreme();
    if (down && !sg)
      return true;
    return !(isExt(e) && e->imm < b) && !(e->zeroAbove && e->zeroAbove < (sg ? b - 1 : b));
  }
  // whether the trip count is known, by a new counter or cl.iv itself (own)
  RIVR_NOINLINE bool countable() {
    Linear::Var v;
    if (!steps(cl.iv, v) || v.via)
      return false;
    if (seen && v.ext)
      return false;
    c = v.d;
    ext = seen ? seen : v.ext;
    bool one = c == 1 || c == -1, near = c <= END_GAP && c >= -END_GAP;
    if (rel != NE && down != (c < 0))
      return false;
    down = c < 0;
    // values p steps over, not knowing where it wraps
    if (!one && (ext || !near || cl.lt != Op::LtU || (rel == NE && down) || !addressed()))
      return false;
    if (!post && rel == LT && c == 1) {
      R.own = !ext && addressed();
      return !ext && (!R.own || cl.lt == Op::LtU);
    }
    R.own = true;
    if (!one)
      return true;
    if (ext && (!fits(cl.bound, ext) || (rel != NE && ext->op == Op::SExt && cl.lt != Op::LtS)))
      return false;
    if (rel == NE) {
      keepExt = v.ext;
      endless = post && !ext && !swept();
    } else {
      endless = rel == LE && reaches() && (ext || !swept());
      Inst* i0 = cl.iv->args[cl.pk];
      keepExt = ext && (endless || (post && !(isC(i0) && extConst(i0->imm + c, (u32)ext->imm, ext->op == Op::SExt) == i0->imm + c)));
    }
    return !endless || M.wordBits == 64;
  }
  RIVR_NOINLINE bool analyze(Block* h) {
    ensureDominators(f);
    if (!irMatchSingleLatch(h, f->domOrder, f->domIdom, cl) || h->preds.n != 2)
      return false;
    H = h;
    P = cl.P;
    irLoopBody(f, H, cl.L, in);
    post = H == cl.L || !test(H);
    if (post && !test(cl.L))
      return false;
    Block* last = post ? cl.L : H;
    E = post ? nullptr : H->term()->tgt[0];
    if (in[cl.X->id] || in[P->id] || (!post && (E == H || !in[E->id] || E->preds.n != 1 || cl.L->succs.n != 1)))
      return false;
    // left by the test only, without calls
    for (Block* b : f->blocks) {
      if (!in[b->id])
        continue;
      for (Block* s : b->succs)
        if (!in[s->id] && b != last)
          return false;
      for (Inst* x : b->insts)
        if (!x->dead && x->op != Op::Store && isMemBarrier(x->op))
          return false;
    }
    if ((inLoop(cl.bound) && !fixedAddr(cl.bound)) || !countable())
      return false;
    for (Inst* w : cl.cmp->users)
      if (R.own && w != last->term() && !dbg(w))
        return false;
    if (post && !leaves())
      return false;
    Linear::Var v;
    for (Inst* q : H->insts) {
      if (q->dead || q->op != Op::Phi || (q == cl.iv && !R.own) || !steps(q, v))
        continue;
      if (q == cl.iv && !keepExt)
        v.ext = nullptr;
      // uses beside the step
      Inst *u = v.next, *add = isExt(u) ? u->args[0] : u;
      bool used = false, header = false;
      for (Inst* y : {q, v.via, add, u})
        for (u32 k = 0; y && k < y->users.n; k++) {
          Inst* w = y->users[k];
          if (dbg(w) || w == q || w == u || w == add || w == v.via || w == seen)
            continue;
          // a step of the header that stays would use the closed form of E
          header |= !post && y->bb == H && (y == add || y == u);
          if (!inLoop(w))
            continue;
          header |= !post && w->bb == H && w != cl.cmp;
          used |= post || w->bb != H;
        }
      header |= q != cl.iv && (cl.cmp->args[0] == q || cl.cmp->args[1] == q);
      if (header && (q == cl.iv || used))
        return false;
      if (used || q == cl.iv)
        R.vars.push(v);
    }
    return R.vars.n != 0;
  }
  // a loop tested at its end: the values used after it are those its phis
  // take to the next iteration, or constants
  RIVR_NOINLINE bool leaves() {
    for (Block* b : f->blocks)
      for (u32 j = 0; in[b->id] && j < b->insts.n; j++) {
        Inst *x = b->insts[j], *q = nullptr;
        for (Inst* y : H->insts)
          if (!y->dead && y->op == Op::Phi && y->args[cl.lk] == x)
            q = y;
        for (Inst* w : x->users) {
          if (inLoop(w))
            continue;
          if (!q && !fixedAddr(x) && !dbg(w))
            return false;
          for (u32 k = 0; k < w->args.n; k++)
            if (w->args[k] == x)
              R.outs.push(Linear::Out{w, x, q, k});
        }
      }
    return true;
  }

  Inst* pre(Op op, Inst* a, Inst* b) {
    i64 v;
    if (isC(a) && isC(b) && foldBinary(op, IT_W, a->imm, b->imm, M.wordBits, v))
      return preK(v);
    if (isC(b) && (op == Op::Mul ? b->imm == 1 : (op == Op::Add || op == Op::Sub) && !b->imm))
      return a;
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
  Inst* preExt(Op op, Inst* a, i64 bits) {
    if (isC(a))
      return preK(extConst(a->imm, (u32)bits, op == Op::SExt));
    Inst* x = f->emitAt(P, P->insts.n - 1, op, IT_W, loc, a);
    x->imm = bits;
    R.made.push(x);
    return x;
  }
  // max(hi, lo) - lo, or hi - lo (exact): known between places of one object
  RIVR_NOINLINE Inst* gap(Inst* hi, Inst* lo, bool exact, bool sg) {
    i64 a = 0, b = 0;
    Inst *x = addrBase(hi, a), *y = addrBase(lo, b);
    if (sameAddr(x, y) && !isC(x) && (exact || x->op == Op::Slot || x->op == Op::Global))
      return preK(exact || a > b ? a - b : 0);
    return pre(Op::Sub, exact ? hi : pre(sg ? Op::SMax : Op::UMax, hi, lo), lo);
  }
  // the iterations of the loop
  RIVR_NOINLINE Inst* trips() {
    Inst *p = outer(cl.iv->args[cl.pk]), *e = outer(cl.bound), *n;
    i64 step = c < 0 ? -c : c;
    if (rel == NE && step == 1) {
      // modulo p's width; none is all of them where the first test comes later
      n = down ? gap(p, e, true, false) : gap(e, p, true, false);
      if (!ext)
        return endless ? pre(Op::Sub, n, pre(Op::Eq, n, preK(0))) : n;
      n = preExt(Op::ZExt, post ? pre(Op::Add, n, preK(-1)) : n, ext->imm);
      return post ? pre(Op::Add, n, preK(1)) : n;
    }
    if (post) {
      p = pre(Op::Add, p, preK(c));
      if (ext && keepExt)
        p = preExt(ext->op, p, ext->imm);
    }
    // extended values have room below: a <= b is a - 1 < b
    bool sg = ext || cl.lt == Op::LtS;
    Inst *lo = down ? e : p, *hi = down ? p : e, *le = nullptr;
    if (rel == LE && ext)
      lo = pre(Op::Add, lo, preK(-1));
    else if (rel == LE)
      le = pre(sg ? Op::LeS : Op::LeU, lo, hi);
    n = gap(hi, lo, false, sg);
    if (le)
      n = pre(Op::Add, n, le);
    if (step != 1) {
      bool pow2 = !(step & (step - 1));
      n = pre(Op::Add, n, preK(step - 1));
      n = pre(pow2 ? Op::ShrL : Op::DivU, n, preK(pow2 ? (i64)__builtin_ctzll((u64)step) : step));
    }
    if (post)
      n = pre(Op::Add, n, preK(1));
    return endless ? pre(Op::Or, n, pre(Op::Sub, preK(0), pre(Op::Eq, e, preK(extreme())))) : n;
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
    if (d < 0 || !isC(base) || base->imm)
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
  void drop(Inst* x) {
    for (u32 k = x->users.n; k-- > 0;)
      unmark(x->users[k], x);
    take(x);
  }
  // x out of its block, its place there
  static u32 remove(Inst* x) {
    u32 at = 0;
    while (x->bb->insts[at] != x)
      at++;
    x->bb->insts.erase(at);
    return at;
  }

  static void swapBlock(SmallVec<Block*, 2>& v, Block* a, Block* b) {
    for (Block*& x : v)
      if (x == a)
        x = b;
  }
  static void reuse(const Linear::Out& o, Inst* from, Inst* to) {
    removeUser(from, o.w);
    o.w->args[o.k] = to;
    to->users.push(o.w);
  }
  // the body of a loop tested at its end out of the header, the end's test
  // off; the header's comes after
  RIVR_NOINLINE void open() {
    E = R.E = f->newBlock(H);
    R.end = cl.L->term();
    cl.L->insts.pop();
    removeUser(R.cmp, R.end);
    u32 at = 0, n = H->insts.n;
    while (at < n && H->insts[at]->op == Op::Phi)
      at++;
    for (u32 k = at; k < n; k++) {
      E->insts.push(H->insts[k]);
      H->insts[k]->bb = E;
    }
    H->insts.resize(at);
    if (cl.L == H)
      cl.L = E;
    else
      for (Block* s : H->succs) {
        E->succs.push(s);
        swapBlock(s->preds, H, E);
      }
    R.L = cl.L;
    cl.L->succs.clear();
    H->succs.clear();
    H->preds[cl.lk] = cl.L;
    f->emitEnd(cl.L, Op::Br, IT_VOID, loc)->tgt[0] = H;
    cl.L->succs.push(H);
    for (Block* s : {E, cl.X})
      H->succs.push(s);
    E->preds.push(H);
    swapBlock(cl.X->preds, R.end->bb, H);
    f->cfgEpoch++;
    in.resize(f->blocks.n);
    in[E->id] = 1;
    for (Linear::Out& o : R.outs) {
      if (o.w->args.n <= o.k || o.w->args[o.k] != o.x)
        continue;
      if (!o.q && !fixedAddr(o.x))
        unmark(o.w, o.x);
      else
        reuse(o, o.x, o.q ? o.q : o.q = outer(o.x));
    }
  }

  // whether w only steps v, and leaves with it
  bool steppingOnly(const Linear::Var& v, Inst* w) {
    Inst *u = v.next, *add = isExt(u) ? u->args[0] : u;
    if (w != u && w != add)
      return false;
    for (Inst* y : {u, add})
      for (Inst* z : y->users)
        if (!dbg(z) && z != v.phi && z != u && z != seen && z != R.cmp)
          return false;
    return true;
  }
  // whether q, v's phi or via, has uses the closed form takes: in the loop, or after it
  RIVR_NOINLINE bool used(const Linear::Var& v, Inst* q, bool inside) {
    for (u32 k = 0; q && k < q->users.n; k++) {
      Inst* w = q->users[k];
      if (!dbg(w) && w != v.via && inLoop(w) == inside && (w->bb != H || w->op != Op::Phi) && !steppingOnly(v, w))
        return true;
    }
    return false;
  }
  static void close(IRFunc* f, Linear& r) {
    Block *H = r.H, *E = r.E, *L = r.L == E ? H : r.L;
    H->insts.pop();
    r.L->insts.pop();
    H->succs.clear();
    r.L->succs.clear();
    for (Inst* x : E->insts) {
      H->insts.push(x);
      x->bb = H;
    }
    for (Block* s : E->succs) {
      H->succs.push(s);
      swapBlock(s->preds, E, H);
    }
    L->insts.push(r.end);
    for (Block* s : r.end->tgt)
      L->succs.push(s);
    swapBlock(H->preds, r.L, L);
    swapBlock(r.X->preds, H, L);
    f->blocks.pop();
    f->cfgEpoch++;
  }

  RIVR_NOINLINE void transform() {
    loc = (post ? cl.L : H)->term()->loc;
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
      Inst *n = trips(), *z = preK(0);
      if (post)
        open();
      i = f->emitAt(H, 0, Op::Phi, IT_W, loc);
      u32 at = cl.L->insts.n - 1;
      Inst* one = f->emitConstAt(cl.L, at, 1, IT_W, loc);
      Inst* inc = f->emitAt(cl.L, at + 1, Op::Add, IT_W, loc, i, one);
      addArg(i, cl.pk ? inc : z);
      addArg(i, cl.pk ? z : inc);
      Inst* t = post ? f->emitEnd(H, Op::CondBr, IT_VOID, loc, z) : H->term();
      if (post) {
        t->tgt[0] = E;
        t->tgt[1] = cl.X;
      }
      Inst* x = f->emitAt(H, H->insts.n - 1, Op::LtU, IT_W, loc, i, n);
      for (Inst* y : {one, inc, i, x})
        R.made.push(y);
      removeUser(t->args[0], t);
      t->args[0] = x;
      x->users.push(t);
    }
    bool out = false;
    for (Linear::Var& v : R.vars)
      out |= used(v, v.phi, false) || used(v, v.via, false);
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
      Inst* base = outer(v.init);
      if (!R.own)
        base = pre(Op::Sub, base, pre(Op::Mul, outer(cl.iv->args[cl.pk]), preK(v.d)));
      if (used(v, v.phi, true) || used(v, v.via, true))
        v.val = closed(E, atE, base, i, v.d, v.ext);
      for (u32 k = 0; k < (R.Z ? v.via ? 2u : 1u : 0u); k++)
        if (used(v, k ? v.via : v.phi, false))
          v.last[k] = closed(R.Z, atZ, base, i, v.d, v.ext);
    }
    // nothing is made from here on: unlinearize puts back what is taken
    if (R.own)
      drop(R.cmp);
    if (R.own && seen)
      drop(seen);
    for (Linear::Var& v : R.vars) {
      for (u32 j = 0; j < (v.via ? 2u : 1u); j++) {
        Inst* q = j ? v.via : v.phi;
        Vec<Inst*> body, after;
        for (u32 k = q->users.n; k-- > 0;) {
          Inst* w = q->users[k];
          if (dbg(w) && (w->bb == H || (inLoop(w) ? !v.val : !v.last[j]) || (v.via && !j)))
            unmark(w, q);
          else if (w != v.via && (w->bb != H || w->op != Op::Phi) && !steppingOnly(v, w))
            (inLoop(w) ? body : after).push(w);
        }
        if (body.n)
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
        Inst* a = isExt(u) ? u->args[0] : nullptr;
        drop(u);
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
    if (v.val)
      replaceAllUses(v.val, v.via ? v.via : v.phi);
    if (v.last[0])
      replaceAllUses(v.last[0], v.phi);
    if (v.last[1])
      replaceAllUses(v.last[1], v.via);
  }
  for (auto& m : r.marks)
    addArg(m.first, m.second);
  for (Linear::Out& o : r.outs)
    if (o.q)
      Linearizer::reuse(o, o.q, o.x);
  Inst *t = r.H->term(), *back = r.end ? r.end : t;
  if (t->args[0] != r.cmp) {
    removeUser(t->args[0], t);
    back->args[0] = r.cmp;
    r.cmp->users.push(back);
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
  if (r.E)
    Linearizer::close(f, r);
  irEpoch++;
}
