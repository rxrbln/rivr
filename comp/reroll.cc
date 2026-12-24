// rivr - re-rolling of loops unrolled by hand, for the loop vectorizer
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// A loop `while i < n { body(i); body(i + 1); ... body(i + K - 1); i += K }`
// of K isomorphic copies (LLVM's LoopReroll; the copies' operations matched
// pairwise as the packs of Larsen and Amarasinghe, "Exploiting superword
// level parallelism with multimedia instruction sets", PLDI 2000) gets a
// rolled copy `while i < n' { body(i); i += 1 }` ahead of it, which the loop
// vectorizer takes. The operations run in the same order as before: copy j
// of a step is element i + j of the rolled loop, memory accesses must stand
// in copy order, and a reduction r = r op x0 op x1 ... op x(K-1) chained
// through the copies keeps its order (no reassociation). n' = i0 + K *
// ceil((n - i0) / K) runs the whole steps of the original (n - d for a test
// `i + d < n`); a guard selects the original where it runs no step or its
// counter would wrap.
#include "fold.h"
#include "scev.h"
#include <algorithm>

namespace {

struct Reroller {
  IRModule& M;
  IRFunc* f;
  Block *H = nullptr, *B = nullptr, *G = nullptr, *X = nullptr;
  Inst *iv = nullptr, *inc = nullptr, *cmp = nullptr, *n = nullptr;
  Inst *next = nullptr, *ext = nullptr;  // iv + K before its extension; an extension of the counter
  i64 d = 0;                             // the test's iv + d
  u32 pb = 0, K = 0, len = 0;
  Vec<u32> roots;    // by id: j of iv + j, also extended as the counter is, else 0
  Vec<Inst*> reds;   // the reduction phis
  Vec<Inst*> chain;  // by reduction k: its K operations, chain[k * K + j]
  Vec<i32> cp;       // by id: the copy of a body value, -1 shared (invariant)
  Vec<u32> pos;      // by id: its index in its copy
  Vec<Inst*> flat;   // copy j's values in order: flat[j * len + t]
  Vec<Inst*> map;    // by id: the rolled loop's value

  Reroller(IRModule& m, IRFunc* fn) : M(m), f(fn) {}

  static bool dbg(Inst* x) { return x->op == Op::DbgValue; }
  static bool isExt(Inst* x) { return x->op == Op::SExt || x->op == Op::ZExt; }
  static bool constLike(Inst* x) { return fixedAddr(x) || x->op == Op::Func; }
  bool inB(Inst* x) { return x->bb == B; }
  i32 redOf(Inst* x) { return find(reds, x); }

  static i32 find(const Vec<Inst*>& v, Inst* x) {
    for (u32 k = 0; k < v.n; k++)
      if (v[k] == x)
        return (i32)k;
    return -1;
  }
  static Inst* onlyUser(Inst* x, Block* in) {
    Inst* r = nullptr;
    for (Inst* u : x->users)
      if (!dbg(u) && (!in || u->bb == in)) {
        if (r)
          return nullptr;
        r = u;
      }
    return r;
  }
  // the chain r op x0 op x1 ... of reduction phi r ending in its latch value,
  // through operand p of each operation
  RIVR_NOINLINE bool reduction(Inst* r) {
    Inst* last = r->args[pb];
    for (u32 p = 0; p < 2; p++) {
      u32 at = chain.n;
      chain.resize(at + K);
      Inst* c = last;
      bool ok = true;
      for (u32 j = K; ok && j-- > 0;) {
        ok = inB(c) && c->args.n == 2 && c->op == last->op && c->ty == last->ty && !c->dead;
        if (ok) {
          chain[at + j] = c;
          c = c->args[p];
        }
      }
      if (ok && c == r) {
        reds.push(r);
        return true;
      }
      chain.resize(at);
    }
    return false;
  }

  // x = (iv + s) + j, s invariant: what iv + s, an operation of copy 0, is in copy j
  RIVR_NOINLINE Inst* shifted(Inst* x, i64& j) {
    Inst* a = x->op == Op::Add && x->args[1]->op == Op::Const ? x->args[0] : nullptr;
    if (!a || !inB(a) || a->op != Op::Add || (a->args[0] == iv) == (a->args[1] == iv) || cp[a->id] != 0)
      return nullptr;
    Inst* s = a->args[a->args[0] == iv];
    if (!constLike(s) && (s->bb == H || (inB(s) && cp[s->id] >= 0)))
      return nullptr;
    j = x->args[1]->imm;
    return j >= 1 && j < (i64)K ? a : nullptr;
  }

  // a operand of copy 0's value, b the same operand of copy j's
  RIVR_NOINLINE bool same(Inst* a, Inst* b, u32 j) {
    if (a == iv)
      return roots[b->id] == j;
    i32 k = redOf(a);
    if (k >= 0)
      return b == chain[(u32)k * K + j - 1];
    if (inB(a) && cp[a->id] == 0)
      return inB(b) && cp[b->id] == (i32)j && pos[b->id] == pos[a->id];
    if (constLike(a) && b->op == a->op)
      return b->ty == a->ty && b->imm == a->imm;
    return a == b;
  }

  RIVR_NOINLINE bool analyze(Block* h) {
    LoopTest lt;
    if (!headerTest(h, lt, &d, &ext) || lt.cmp->imm)
      return false;
    H = h;
    Inst* t = H->term();
    B = t->tgt[0];
    X = lt.X;
    cmp = lt.cmp;
    if (B == H || X == H || B == X || B->preds.n != 1 || B->succs.n != 1 || B->succs[0] != H)
      return false;
    pb = irEdgeFrom(H, B);
    if (pb == ~0u)
      return false;
    iv = lt.a;
    n = lt.b;
    inc = iv->args[pb];
    if (n->bb == H || n->bb == B)
      return false;
    AddRec r;
    if (!inB(inc) || !addRec(iv, inc, r, true) || !inB(r.add))
      return false;
    next = r.add;
    if (r.ext) {
      if ((ext && (ext->op != r.ext->op || ext->imm != r.ext->imm)) || onlyUser(next, nullptr) != inc)
        return false;
      ext = r.ext;
    }
    if ((ext && ext->op == Op::SExt && cmp->op == Op::LtU) || !r.konst() || r.step->imm < 2 || r.step->imm > 1024 ||
        d >= r.step->imm)
      return false;
    K = (u32)r.step->imm;
    roots.assign(f->nextId, 0);
    Vec<bool> rooted;
    rooted.assign(K, false);
    auto root = [&](Inst* x) {
      if (ext && x->op == ext->op && x->imm == ext->imm)
        return (roots[x->id] = roots[x->args[0]->id]) != 0;
      if (x->op != Op::Add || x->args[0] != iv || x->args[1]->op != Op::Const || x->args[1]->imm < 1 || x->args[1]->imm >= (i64)K)
        return false;
      roots[x->id] = (u32)x->args[1]->imm;
      return rooted[roots[x->id]] = true;
    };
    for (Inst* x : H->insts) {
      if (x->dead || dbg(x) || x == cmp || x == t || x == iv || root(x) || x == cmp->args[0] || constLike(x))
        continue;
      if (x->op != Op::Phi)
        return false;
      if (!reduction(x))
        return false;
    }
    cp.assign(f->nextId, -2);
    pos.resize(f->nextId);
    for (u32 k = 0; k < reds.n; k++)
      for (u32 j = 0; j < K; j++)
        cp[chain[k * K + j]->id] = (i32)j;
    // the copies: a value belongs to the copy of its operands (iv + j: copy j)
    Vec<u32> cnt;
    cnt.assign(K, 0);
    Vec<Inst*> order;
    i32 mem = 0;
    for (Inst* x : B->insts) {
      if (x->dead || dbg(x) || x == B->term() || x == inc || x == next || root(x))
        continue;
      if (x->op == Op::Phi || x->vol || (!isPure(x->op) && x->op != Op::Store))
        return false;
      i32 c = cp[x->id] >= 0 ? cp[x->id] : -1;
      i64 sj = 0;
      bool sh = c < 0 && shifted(x, sj);
      if (sh)
        c = (i32)sj;
      for (Inst* a : x->args) {
        if (sh)
          break;
        i32 at = a == iv ? 0 : roots[a->id] ? (i32)roots[a->id]
                                            : -1;
        if (constLike(x) || constLike(a) || (!inB(a) && at < 0 && redOf(a) < 0))
          continue;
        if (redOf(a) >= 0) {
          if (x != chain[(u32)redOf(a) * K])
            return false;
          continue;
        }
        i32 ca = at >= 0 ? at : cp[a->id];
        if (a == inc || a == next || ca == -2)
          return false;
        if (ca < 0)
          continue;
        if (c >= 0 && ca != c) {
          // a chain operation's previous link
          bool link = false;
          for (u32 k = 0; k < reds.n; k++)
            link |= c >= 1 && a == chain[k * K + (u32)c - 1] && x == chain[k * K + (u32)c];
          if (!link)
            return false;
          continue;
        }
        c = ca;
      }
      if (c < 0 && (!isPure(x) || x->op == Op::Load))
        return false;
      // memory accesses in copy order, so the rolled loop keeps their order
      if (x->op == Op::Load || x->op == Op::Store) {
        if (c < mem)
          return false;
        mem = c;
      }
      cp[x->id] = c;
      if (c >= 0)
        pos[x->id] = cnt[(u32)c]++;
      order.push(x);
    }
    for (u32 j = 1; j < K; j++)
      if (!rooted[j] || cnt[j] != cnt[0])
        return false;
    len = cnt[0];
    if (!len)
      return false;
    flat.resize(K * len);
    for (Inst* x : order)
      if (cp[x->id] >= 0)
        flat[(u32)cp[x->id] * len + pos[x->id]] = x;
    // copies isomorphic to copy 0, operation by operation
    for (u32 j = 1; j < K; j++)
      for (u32 q = 0; q < len; q++) {
        Inst *a = flat[q], *b = flat[j * len + q];
        i64 sj;
        if (shifted(b, sj) == a && sj == (i64)j)
          continue;
        if (a->op != b->op || a->ty != b->ty || a->size != b->size || a->sign != b->sign || a->imm != b->imm ||
            a->aux != b->aux || a->tc != b->tc || a->args.n != b->args.n)
          return false;
        for (u32 k = 0; k < a->args.n; k++)
          if (!same(a->args[k], b->args[k], j))
            return false;
      }
    // only the counter and the reductions leave the loop; a copy's value
    // stays in its copy, a link of a chain feeds the next one only
    for (Inst* x : H->insts)
      if (!x->dead && x != iv && redOf(x) < 0 && x->op != Op::Phi)
        for (Inst* u : x->users)
          if (!dbg(u) && u->bb != H && u->bb != B && !constLike(x))
            return false;
    for (Inst* u : inc->users)
      if (!dbg(u) && u != iv)
        return false;
    for (u32 k = 0; k < reds.n; k++) {
      for (Inst* u : reds[k]->users)
        if (!dbg(u) && inB(u) && u != chain[k * K])
          return false;
      for (u32 j = 0; j < K; j++)
        for (Inst* u : chain[k * K + j]->users)
          if (!dbg(u) && u != (j + 1 < K ? chain[k * K + j + 1] : reds[k]))
            return false;
    }
    return true;
  }

  Inst* make(Block* b, Op op, u8 ty, Inst* a = nullptr, Inst* c = nullptr) {
    return f->emitEnd(b, op, ty, cmp->loc, a, c);
  }
  Inst* k(Block* b, i64 v) { return f->emitConstEnd(b, canonW(v, M.wordBits), IT_W, cmp->loc); }
  Block* block() {
    Block* b = f->newBlock(H);
    f->cfgEpoch++;
    return b;
  }
  // a branch to t, or to t and e on c; e's edge is the caller's
  void jump(Block* a, Inst* c, Block* t, Block* e) {
    Inst* x = make(a, c ? Op::CondBr : Op::Br, IT_VOID, c);
    x->tgt[0] = t;
    x->tgt[1] = e;
    irAddEdge(a, t);
  }
  Inst* mapped(Inst* x) { return x->id < map.n && map[x->id] ? map[x->id] : x; }

  // the rolled loop, entered from the guard G before the header; returns its header
  RIVR_NOINLINE Block* transform() {
    Vec<u32> ks;
    for (u32 q = 0; q < H->preds.n; q++)
      if (q != pb)
        ks.push(q);
    G = splitEdges(M, f, H, ks, nullptr, cmp->loc);
    u32 gk = H->preds[0] == G ? 0 : 1;
    Inst* i0 = iv->args[gk];
    G->insts.pop();
    G->succs.clear();
    // hoist header constants into G so they dominate both loops and the exit
    for (u32 q = 0; q < H->insts.n;) {
      Inst* c = H->insts[q];
      if (c->dead || !constLike(c)) {
        q++;
        continue;
      }
      H->insts.erase(q);
      c->bb = G;
      G->insts.push(c);
    }
    bool sign = cmp->op == Op::LtS;
    Op lt = cmp->op, le = sign ? Op::LeS : Op::LeU;
    // x + d as the test reads it
    auto tested = [&](Inst* x) {
      if (d)
        x = make(G, Op::Add, IT_W, x, k(G, d));
      if (ext) {
        x = make(G, ext->op, IT_W, x);
        x->imm = ext->imm;
      }
      return x;
    };
    // n' = i0 + K * (q + (r != 0)), q and r of (n - d - i0) / K; the first
    // test holds, that of n' does not, neither wraps
    Inst *first = tested(i0), *dist = make(G, Op::Sub, IT_W, n, d ? make(G, Op::Add, IT_W, i0, k(G, d)) : i0);
    Inst* end;
    if ((K & (K - 1)) == 0) {
      Inst* m1 = make(G, Op::Sub, IT_W, dist, k(G, 1));
      Inst* hi = make(G, Op::Or, IT_W, m1, k(G, K - 1));
      end = make(G, Op::Add, IT_W, i0, make(G, Op::Add, IT_W, hi, k(G, 1)));
    } else {
      Inst* kk = k(G, K);
      Inst* q = make(G, Op::DivU, IT_W, dist, kk);
      Inst* r = make(G, Op::Sub, IT_W, dist, make(G, Op::Mul, IT_W, q, kk));
      Inst* up = make(G, Op::Add, IT_W, q, make(G, Op::Ne, IT_W, r, k(G, 0)));
      end = make(G, Op::Add, IT_W, i0, make(G, Op::Mul, IT_W, up, kk));
    }
    Inst *some = make(G, lt, IT_W, first, n), *last = tested(end);
    Inst* ok = make(G, Op::And, IT_W, some, make(G, le, IT_W, n, last));
    if (d || ext) {
      Inst* by = ext ? make(G, Op::Sub, IT_W, first, i0) : nullptr;
      ok = make(G, Op::And, IT_W, ok, ext ? make(G, Op::Eq, IT_W, by, k(G, d)) : make(G, le, IT_W, i0, first));
    }
    Block *RH = block(), *RB = block();
    Inst* gb = make(G, Op::CondBr, IT_VOID, ok);
    gb->tgt[0] = RH;
    gb->tgt[1] = H;
    G->succs.push(RH);
    G->succs.push(H);
    RH->preds.push(G);
    map.assign(f->nextId, nullptr);
    Inst* niv = make(RH, Op::Phi, IT_W);
    addArg(niv, i0);
    Vec<Inst*> outs, nred;
    for (Inst* x : reds)
      outs.push(x);
    for (Inst* x : outs) {
      Inst* p = make(RH, Op::Phi, x->ty);
      p->lowBits = x->lowBits;
      addArg(p, x->args[gk]);
      map[x->id] = p;
      nred.push(p);
    }
    map[iv->id] = niv;
    jump(RH, make(RH, lt, IT_W, niv, end), RB, nullptr);
    // the invariants of the body (constants first, they may follow their
    // users), then copy 0, in order
    for (u32 pass = 0; pass < 2; pass++)
      for (Inst* x : B->insts) {
        if (x->dead || dbg(x) || x == B->term() || x == inc || x->id >= cp.n || !(cp[x->id] == 0 || cp[x->id] == -1) ||
            constLike(x) != (pass == 0))
          continue;
        Inst* y = make(RB, x->op, x->ty);
        y->size = x->size;
        y->sign = x->sign;
        y->tc = x->tc;
        y->imm = x->imm;
        y->aux = x->aux;
        y->loc = x->loc;
        for (Inst* a : x->args)
          addArg(y, mapped(a));
        map[x->id] = y;
      }
    Inst* ninc = make(RB, Op::Add, IT_W, niv, k(RB, 1));
    addArg(niv, ninc);
    for (u32 j = 0; j < reds.n; j++)
      addArg(nred[j], map[chain[j * K]->id]);
    jump(RB, nullptr, RH, nullptr);
    // both loops leave through Z; the counter and the reductions merge there
    Vec<u32> xk;
    for (u32 q = 0; q < X->preds.n; q++)
      if (X->preds[q] == H)
        xk.push(q);
    Block* Z = splitEdges(M, f, X, xk, nullptr, cmp->loc);
    RH->insts.back()->tgt[1] = Z;
    irAddEdge(RH, Z);
    Vec<Inst*> users;
    outs.push(iv);
    for (Inst* v : outs) {
      users.clear();
      bool realOut = false;
      for (Inst* w : v->users)
        if (w->bb != H && w->bb != B) {
          realOut |= !dbg(w);
          bool seen = false;
          for (Inst* u : users)
            seen |= u == w;
          if (!seen)
            users.push(w);
        }
      if (!realOut) {
        for (Inst* w : users)
          dropArgs(w);
        continue;
      }
      Inst* p = f->emitAt(Z, 0, Op::Phi, v->ty, v->loc, v, mapped(v));
      irRewriteUsers(v, p, users);
    }
    for (Block* b : {H, B})
      for (Inst* v : b->insts)
        if (!v->dead)
          for (u32 q = v->users.n; q-- > 0;)
            if (q < v->users.n && dbg(v->users[q]) && v->users[q]->bb != H && v->users[q]->bb != B)
              dropArgs(v->users[q]);
    irEpoch++;
    return RH;
  }
};

}  // namespace

bool reroll(IRModule& m, IRFunc* f, Block* h, Rerolled& out) {
  Reroller r(m, f);
  if (!r.analyze(h))
    return false;
  out.head = r.transform();
  out.guard = r.G;
  out.loop = h;
  out.copies = r.K;
  return true;
}

void unreroll(IRFunc* f, Rerolled& r) {
  Inst* t = r.guard->term();
  Block* RH = t->tgt[0];
  Block* RB = RH->term()->tgt[0];
  Block* Z = RH->term()->tgt[1];
  removeEdge(f, r.guard, RH);
  removeEdge(f, RH, Z);
  removeEdge(f, RH, RB);
  removeEdge(f, RB, RH);
  for (Block* b : {RH, RB}) {
    b->reachable = false;
    for (Inst* i : b->insts)
      killInst(i);
    b->insts.clear();
  }
  removeUser(t->args[0], t);
  t->args.clear();
  t->op = Op::Br;
  t->tgt[0] = r.loop;
  t->tgt[1] = nullptr;
}
