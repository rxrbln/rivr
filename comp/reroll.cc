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
// through the copies keeps its order (no reassociation). n' = i0 + K * ceil((n
// - i0) / K) runs the whole steps of the original; a guard selects the
// original where i0 >= n or n' would wrap. A counter narrower than the word
// is extended by each step (i = ext(i + K), copies at ext(i + j) or i + j);
// the guard then also asks that i0 and n' are values of its width: so are all
// between them, and the rolled loop counts without extensions.
#include "fold.h"
#include "scev.h"
#include <algorithm>

namespace {

struct Reroller {
  IRModule& M;
  IRFunc* f;
  Block *H = nullptr, *B = nullptr, *G = nullptr, *X = nullptr;
  Inst *iv = nullptr, *inc = nullptr, *cmp = nullptr, *n = nullptr;
  Inst* wide = nullptr;  // the step's extension, the counter is narrower than the word
  u32 pb = 0, K = 0, len = 0;
  Vec<u8> roots;     // by copy j: iv + j found (roots[0] unused)
  Vec<Inst*> reds;   // the reduction phis
  Vec<Inst*> chain;  // by reduction k: its K operations, chain[k * K + j]
  Vec<i32> cp;       // by id: the copy of a body value, -1 shared (invariant)
  Vec<u32> pos;      // by id: its index in its copy
  Vec<Inst*> flat;   // copy j's values in order: flat[j * len + t]
  Vec<Inst*> map;    // by id: the rolled loop's value

  Reroller(IRModule& m, IRFunc* fn) : M(m), f(fn) {}

  static bool dbg(Inst* x) { return x->op == Op::DbgValue; }
  static bool constLike(Inst* x) { return fixedAddr(x) || x->op == Op::Func; }
  bool inB(Inst* x) { return x->bb == B; }
  RIVR_NOINLINE i32 redOf(Inst* x) {
    for (u32 k = 0; k < reds.n; k++)
      if (reds[k] == x)
        return (i32)k;
    return -1;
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

  // iv + j, also extended as the step is
  bool isRoot(Inst* x) { return inB(x) && cp[x->id] == -3; }
  bool stepExt(Inst* x) { return wide && x->op == wide->op && x->imm == wide->imm; }
  // a operand of copy 0's value, b the same operand of copy j's
  RIVR_NOINLINE bool same(Inst* a, Inst* b, u32 j) {
    if (a == iv)
      return isRoot(b) && pos[b->id] == j;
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
    if (!headerTest(h, lt) || lt.cmp->imm)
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
    // (unsigned order splits the values of a sign extension)
    if (!inB(inc) || !addRec(iv, inc, r, true) || !inB(r.add) || (r.ext && r.ext->op == Op::SExt && cmp->op == Op::LtU) ||
        !r.konst() || r.step->imm < 2 || r.step->imm > 1024)
      return false;
    wide = r.ext;
    Inst* step = r.add;
    K = (u32)r.step->imm;
    for (Inst* x : H->insts) {
      if (x->dead || dbg(x) || x == cmp || x == t || x == iv || constLike(x))
        continue;
      if (x->op != Op::Phi || !reduction(x))
        return false;
    }
    cp.assign(f->nextId, -2);
    pos.resize(f->nextId);
    roots.assign(K, 0);
    for (u32 k = 0; k < reds.n; k++)
      for (u32 j = 0; j < K; j++)
        cp[chain[k * K + j]->id] = (i32)j;
    // the copies: a value belongs to the copy of its operands (iv + j: copy j)
    Vec<u32> cnt;
    cnt.assign(K, 0);
    Vec<Inst*> order;
    i32 mem = 0;
    for (Inst* x : B->insts) {
      if (x->dead || dbg(x) || x == B->term() || x == inc || x == step)
        continue;
      if (x->op == Op::Phi || x->vol || (!isPure(x->op) && x->op != Op::Store))
        return false;
      if (x->op == Op::Add && x->args[0] == iv && x->args[1]->op == Op::Const && x->args[1]->imm >= 1 &&
          x->args[1]->imm < (i64)K) {
        roots[(u32)x->args[1]->imm] = 1;
        cp[x->id] = -3;
        pos[x->id] = (u32)x->args[1]->imm;
        continue;
      }
      if (stepExt(x) && isRoot(x->args[0])) {
        cp[x->id] = -3;
        pos[x->id] = pos[x->args[0]->id];
        continue;
      }
      i32 c = cp[x->id] >= 0 ? cp[x->id] : -1;
      for (Inst* a : x->args) {
        if (constLike(x) || constLike(a) || (!inB(a) && a != iv && redOf(a) < 0))
          continue;
        if (redOf(a) >= 0) {
          if (x != chain[(u32)redOf(a) * K])
            return false;
          continue;
        }
        i32 ca = a == iv ? 0 : cp[a->id] == -3 ? (i32)pos[a->id]
                                               : cp[a->id];
        if (a == inc || ca == -2)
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
      if (!roots[j] || cnt[j] != cnt[0])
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
    for (Inst* u : step->users)
      if (!dbg(u) && u != inc && u != iv)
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
    // n' = i0 + K * (q + (r != 0)), q and r of (n - i0) / K; i0 < n and n <= n'
    Inst* d = make(G, Op::Sub, IT_W, n, i0);
    Inst* end;
    if ((K & (K - 1)) == 0) {
      Inst* m1 = make(G, Op::Sub, IT_W, d, k(G, 1));
      Inst* hi = make(G, Op::Or, IT_W, m1, k(G, K - 1));
      end = make(G, Op::Add, IT_W, i0, make(G, Op::Add, IT_W, hi, k(G, 1)));
    } else {
      Inst* kk = k(G, K);
      Inst* q = make(G, Op::DivU, IT_W, d, kk);
      Inst* r = make(G, Op::Sub, IT_W, d, make(G, Op::Mul, IT_W, q, kk));
      Inst* up = make(G, Op::Add, IT_W, q, make(G, Op::Ne, IT_W, r, k(G, 0)));
      end = make(G, Op::Add, IT_W, i0, make(G, Op::Mul, IT_W, up, kk));
    }
    Inst* ok = make(G, Op::And, IT_W, make(G, lt, IT_W, i0, n), make(G, le, IT_W, n, end));
    for (Inst* v : {i0, end}) {
      if (!wide)
        break;
      Inst* e = make(G, wide->op, IT_W, v);
      e->imm = wide->imm;
      ok = make(G, Op::And, IT_W, ok, make(G, Op::Eq, IT_W, v, e));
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
    Vec<Inst*> nred;
    for (Inst* x : reds) {
      Inst* p = make(RH, Op::Phi, x->ty);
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
    Vec<Inst*> outs, users;
    outs.push(iv);
    for (Inst* x : reds)
      outs.push(x);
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

// A sum r + x(0) + x(1) + ... + x(K-1) written out in block B, x(j) the same
// operations on elements j of consecutive loads, becomes the loop
// `for (i = 0; i < K; i++) s += x(i)` (integers: any order of the terms). The
// loop stands where the sum does, nothing writes between the loads and there.
struct SumRoller {
  static constexpr u32 minTerms = 4, maxNodes = 64;
  struct Term {
    Inst *x, *base;
    i64 off;
    u32 size;
  };
  IRModule& M;
  IRFunc* f;
  Block* B;
  u32 known;  // ids from here on are of rolled sums
  u32 slots;  // slots from here on are the vectorizer's, whose sums of lanes stay
  Inst* root = nullptr;
  Vec<Term> terms;
  Vec<Inst*> rest, cloned, clones;
  Vec<u32>& seg;
  Vec<Inst*>& load;
  Vec<u32>& varies;
  u32& mark;
  Vec<u64> rejected;  // the shapes of sums the vectorizer did not take
  u64 tried = 0;
  u32 nodes = 0;
  u32 pos = 0;  // the sums from here on in B are done

  SumRoller(IRModule& m, IRFunc* fn, Block* b, u32 slots, SumIds& ids)
      : M(m), f(fn), B(b), known(fn->nextId), slots(slots), seg(ids.seg), load(ids.load), varies(ids.varies), mark(ids.mark) {
    u32 adds = 0;
    for (Inst* x : B->insts)
      adds += link(x, B);
    if (adds + 1 < minTerms)
      return;
    seg.resize(f->nextId);
    varies.resize(f->nextId);
    load.resize(f->nextId);
    u32& w = ids.segs;
    w++;
    for (Inst* x : B->insts) {
      w += !x->dead && !isPure(x) && x->op != Op::DbgValue;
      seg[x->id] = w;
      Inst*& l = load[x->id];
      l = x->op == Op::Load ? x : nullptr;
      if (isPure(x))
        for (u32 k = 0; k < x->args.n && !l; k++)
          l = x->args[k]->bb == B ? load[x->args[k]->id] : nullptr;
    }
    pos = B->insts.n;
  }

  static bool link(Inst* x, Block* b) { return x->op == Op::Add && x->ty == IT_W && x->bb == b && !x->dead; }
  // whether b is a with every load j elements further
  RIVR_NOINLINE bool same(Inst* a, Inst* b, i64 j) {
    if (++nodes > maxNodes || a->op != b->op || a->ty != b->ty || a->id >= known || b->id >= known)
      return false;
    if (fixedAddr(a))
      return a->imm == b->imm;
    u32 v = mark + (a != b);
    if (varies[a->id] >= mark && varies[a->id] != v)
      return false;
    varies[a->id] = v;
    if (a == b)
      return true;
    if (!isPure(a) || !isPure(b) || a->op == Op::Phi || a->size != b->size || a->sign != b->sign || a->imm != b->imm ||
        a->aux != b->aux || a->tc != b->tc || a->args.n != b->args.n || !a->args.n)
      return false;
    if (a->op == Op::Load) {
      i64 oa = 0, ob = 0;
      Inst *pa = peelConst(a->args[0], oa), *pb = peelConst(b->args[0], ob);
      return seg[a->id] == seg[root->id] && seg[b->id] == seg[root->id] && sameBase(pa, pb) && ob - oa == j * a->size;
    }
    for (u32 k = 0; k < a->args.n; k++)
      if (!same(a->args[k], b->args[k], j))
        return false;
    return true;
  }
  // the terms of root: those with a load first by its address, the rest as they come
  RIVR_NOINLINE void split() {
    terms.clear();
    rest.clear();
    Vec<Inst*> work;
    work.push(root);
    while (work.n) {
      Inst* x = work[work.n - 1];
      work.pop();
      if (x == root || (link(x, B) && irSoleUser(x))) {
        work.push(x->args[1]);
        work.push(x->args[0]);
        continue;
      }
      Inst* l = x->bb == B && irSoleUser(x) && x->id < known ? load[x->id] : nullptr;
      if (!l || seg[l->id] != seg[root->id]) {
        rest.push(x);
        continue;
      }
      i64 off = 0;
      Inst* base = peelConst(l->args[0], off);
      if (base->op == Op::Slot && (u32)base->imm >= slots) {
        rest.push(x);
        continue;
      }
      terms.push(Term{x, base, off, l->size});
    }
    std::sort(terms.p, terms.p + terms.n, [](const Term& a, const Term& b) {
      return a.base != b.base ? a.base->id < b.base->id : a.size != b.size ? a.size < b.size
                                                      : a.off != b.off     ? a.off < b.off
                                                                           : a.x->id < b.x->id;
    });
  }
  RIVR_NOINLINE u32 run(u32 at) {
    mark += 2;
    u32 n = 1;
    for (; at + n < terms.n; n++) {
      nodes = 0;
      if (terms[at + n].base != terms[at].base || !same(terms[at].x, terms[at + n].x, n))
        break;
    }
    return n >= 8 ? n & ~7u : n & ~(minTerms - 1);
  }

  // the operations of the term x that differ from term to term, as a hash
  RIVR_NOINLINE u64 shape(Inst* x, u64 h) {
    bool own = !fixedAddr(x) && varies[x->id] == mark + 1;
    h = (h ^ ((u64)x->op << 24 | (u64)x->ty << 16 | (u64)x->size << 8 | (u64)x->sign << 1 | own)) * 0x9e3779b97f4a7c15;
    h ^= h >> 32;
    if (own && x->op != Op::Load)
      for (Inst* a : x->args)
        h = shape(a, h);
    return h;
  }

  Inst* make(Block* b, Op op, u8 ty, Inst* a = nullptr, Inst* c = nullptr) {
    return f->emitEnd(b, op, ty, root->loc, a, c);
  }
  Inst* k(Block* b, i64 v) { return f->emitConstEnd(b, v, IT_W, root->loc); }
  // the first term's value for element iv
  RIVR_NOINLINE Inst* clone(Inst* x, Block* b, Inst* iv) {
    if (!fixedAddr(x) && varies[x->id] != mark + 1)
      return x;
    for (u32 q = 0; q < cloned.n; q++)
      if (cloned[q] == x)
        return clones[q];
    Vec<Inst*> args;
    if (x->op == Op::Load) {
      Inst* i = x->size == 1 ? iv : make(b, Op::Shl, IT_W, iv, k(b, __builtin_ctz(x->size)));
      args.push(make(b, Op::Add, IT_W, x->args[0], i));
      args[0]->ptr = x->args[0]->ptr;
    } else
      for (Inst* a : x->args)
        args.push(clone(a, b, iv));
    Inst* y = irCloneInst(f, x, b, nullptr, true);
    for (Inst* a : args)
      addArg(y, a);
    cloned.push(x);
    clones.push(y);
    return y;
  }

  RIVR_NOINLINE void transform(u32 at, u32 K, Rerolled& out) {
    Block *H = f->newBlock(B), *L = f->newBlock(B), *Z = f->newBlock(B);
    f->cfgEpoch++;
    irEpoch++;
    // what follows the sum and its block's successors move to Z
    u32 q = 0;
    while (B->insts[q] != root)
      q++;
    q++;
    for (u32 i = q; i < B->insts.n; i++) {
      B->insts[i]->bb = Z;
      Z->insts.push(B->insts[i]);
    }
    B->insts.resize(q);
    move(B, Z);
    Inst* init = rest.n ? rest[0] : k(B, 0);
    for (u32 i = 1; i < rest.n; i++)
      init = make(B, Op::Add, IT_W, init, rest[i]);
    for (u32 i = 0; i < terms.n; i++)
      if (i < at || i >= at + K)
        init = make(B, Op::Add, IT_W, init, terms[i].x);
    Inst *zero = k(B, 0), *end = k(B, K), *one = k(B, 1);
    make(B, Op::Br, IT_VOID)->tgt[0] = H;
    irAddEdge(B, H);
    Inst *iv = make(H, Op::Phi, IT_W, zero), *s = make(H, Op::Phi, IT_W, init);
    Inst* t = make(H, Op::CondBr, IT_VOID, make(H, Op::LtS, IT_W, iv, end));
    t->tgt[0] = L;
    t->tgt[1] = Z;
    irAddEdge(H, L);
    irAddEdge(H, Z);
    cloned.clear();
    clones.clear();
    Inst* x = clone(terms[at].x, L, iv);
    addArg(s, make(L, Op::Add, IT_W, s, x));
    addArg(iv, make(L, Op::Add, IT_W, iv, one));
    make(L, Op::Br, IT_VOID)->tgt[0] = H;
    irAddEdge(L, H);
    replaceAllUses(root, s);
    out = Rerolled{H, B, Z, K};
  }
  static void move(Block* from, Block* to) {
    for (Block* s : from->succs) {
      to->succs.push(s);
      for (Block*& p : s->preds)
        if (p == from)
          p = to;
    }
    from->succs.clear();
  }

  RIVR_NOINLINE bool next(Rerolled& out) {
    while (pos > 0) {
      Inst* x = B->insts[--pos];
      Inst* u = link(x, B) ? irSoleUser(x) : nullptr;
      if (!link(x, B) || x->id >= known || (u && link(u, B)) || !hasRealUser(x))
        continue;
      root = x;
      split();
      if (terms.n >= minTerms)
        for (u32 at = 0; at < terms.n; at++)
          if (u32 K = run(at)) {
            tried = shape(terms[at].x, K);
            bool seen = false;
            for (u64 h : rejected)
              seen |= h == tried;
            if (seen)
              break;
            transform(at, K, out);
            return true;
          }
    }
    return false;
  }
  // the vectorizer did not take the loop: the block as it was
  RIVR_NOINLINE void undo(const Rerolled& r) {
    rejected.push(tried);
    Inst* s = r.head->insts[1];
    replaceAllUses(s, root);
    Block *H = r.head, *L = H->term()->tgt[0], *Z = r.loop;
    for (Block* b : {H, L}) {
      b->reachable = false;
      for (Inst* i : b->insts)
        killInst(i);
      b->insts.clear();
      b->preds.clear();
      b->succs.clear();
    }
    while (B->insts.back() != root) {
      killInst(B->insts.back());
      B->insts.pop();
    }
    B->succs.clear();
    for (Inst* i : Z->insts) {
      i->bb = B;
      B->insts.push(i);
    }
    Z->insts.clear();
    Z->preds.clear();
    Z->reachable = false;
    move(Z, B);
    f->cfgEpoch++;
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

// the vectorizer's analysis of each loop is linear in the function: so many
// instructions of it for all sums
static constexpr u64 MAX_WORK = 1 << 18;

bool rollSums(IRModule& m, IRFunc* f, Block* b, u32 slots, SumIds& ids, bool (*vectorize)(IRModule&, IRFunc*, const Rerolled&)) {
  SumRoller s(m, f, b, slots, ids);
  Rerolled r;
  bool any = false;
  while (ids.work < MAX_WORK && s.next(r)) {
    ids.work += ids.insts;
    any = true;
    if (!vectorize(m, f, r))
      s.undo(r);
  }
  return any;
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
