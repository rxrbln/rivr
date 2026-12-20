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
// original where i0 >= n or n' would wrap.
#include "fold.h"
#include "scev.h"

namespace {

struct Reroller {
  IRModule& M;
  IRFunc* f;
  Block *H = nullptr, *B = nullptr, *G = nullptr, *X = nullptr, *fallback = nullptr;
  Inst *iv = nullptr, *inc = nullptr, *cmp = nullptr, *n = nullptr;
  u32 pb = 0, K = 0, len = 0;
  Vec<Inst*> roots;  // add(iv, j) by copy j (roots[0] unused)
  Vec<Inst*> reds;   // the reduction phis
  Vec<Inst*> chain;  // by reduction k: its K operations, chain[k * K + j]
  Vec<i32> cp;       // by id: the copy of a body value, -1 shared (invariant)
  Vec<u32> pos;      // by id: its index in its copy
  Vec<Inst*> flat;   // copy j's values in order: flat[j * len + t]
  Vec<Inst*> map;    // by id: the rolled loop's value

  struct Prefix {
    Block *P0 = nullptr, *ent = nullptr, *PH = nullptr, *PB = nullptr, *PX = nullptr, *R = nullptr;
    Inst *m = nullptr, *earlyCond = nullptr;
    bool earlyFlip = false, ok = false;
    Vec<Inst*> reds, inits;
  } pre;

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
  static bool constInt(Inst* x, i64 v) { return x->op == Op::Const && x->ty == IT_W && x->imm == v; }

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

  // a operand of copy 0's value, b the same operand of copy j's
  RIVR_NOINLINE bool same(Inst* a, Inst* b, u32 j) {
    if (a == iv)
      return b == roots[j];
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
    CountedLoop cl;
    if (!irMatchHeaderTest(h, cl, false))
      return false;
    H = cl.H;
    Inst* t = H->term();
    B = t->tgt[0];
    X = cl.X;
    cmp = cl.cmp;
    if (B == H || X == H || B == X || B->preds.n != 1 || B->succs.n != 1 || B->succs[0] != H)
      return false;
    cl.L = B;
    if (!irFindLatchEdge(cl))
      return false;
    pb = cl.lk;
    iv = cl.iv;
    n = cl.bound;
    inc = cl.inc;
    if (n->bb == H || n->bb == B)
      return false;
    i64 stride = 0;
    if (!inB(inc) || !irMatchConstStep(inc, iv, stride) || stride < 2 || stride > 1024)
      return false;
    K = (u32)stride;
    for (Inst* x : H->insts) {
      if (x->dead || dbg(x) || x == cmp || x == t || x == iv || constLike(x))
        continue;
      if (x->op != Op::Phi || !reduction(x))
        return false;
    }
    cp.assign(f->nextId, -2);
    pos.resize(f->nextId);
    roots.assign(K, nullptr);
    for (u32 k = 0; k < reds.n; k++)
      for (u32 j = 0; j < K; j++)
        cp[chain[k * K + j]->id] = (i32)j;
    // the copies: a value belongs to the copy of its operands (iv + j: copy j)
    Vec<u32> cnt;
    cnt.assign(K, 0);
    Vec<Inst*> order;
    i32 mem = 0;
    for (Inst* x : B->insts) {
      if (x->dead || dbg(x) || x == B->term() || x == inc)
        continue;
      if (x->op == Op::Phi || x->vol || (!isPure(x->op) && x->op != Op::Store))
        return false;
      if (x->op == Op::Add && x->args[0] == iv && x->args[1]->op == Op::Const && x->args[1]->imm >= 1 &&
          x->args[1]->imm < (i64)K && !roots[x->args[1]->imm]) {
        roots[x->args[1]->imm] = x;
        cp[x->id] = -3;
        pos[x->id] = (u32)x->args[1]->imm;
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

  static bool isBareRet(Block* b) {
    Inst* t = b->term();
    if (!t || t->op != Op::Ret)
      return false;
    for (Inst* x : b->insts)
      if (!x->dead && !dbg(x) && x != t && !constLike(x))
        return false;
    return true;
  }

  static bool isEmptyBr(Block* b, Block*& to) {
    Inst* t = b->term();
    if (!t || t->op != Op::Br || b->preds.n != 1)
      return false;
    for (Inst* x : b->insts)
      if (!x->dead && !dbg(x) && x != t)
        return false;
    to = t->tgt[0];
    return true;
  }

  bool outsideLoops(Inst* x) const {
    return x->bb != pre.PH && x->bb != pre.PB && x->bb != pre.PX && x->bb != H && x->bb != B;
  }

  bool isModK(Inst* m, bool sign) const {
    if ((K & (K - 1)) == 0 && m->op == Op::And && m->args.n == 2) {
      Inst *a = m->args[0], *b = m->args[1];
      if ((a == n && constInt(b, (i64)K - 1)) || (b == n && constInt(a, (i64)K - 1)))
        return true;
    }
    if (sign && m->op == Op::RemS && m->args.n == 2 && m->args[0] == n && constInt(m->args[1], (i64)K))
      return true;
    if (m->op == Op::RemU && m->args.n == 2 && m->args[0] == n && constInt(m->args[1], (i64)K))
      return true;
    return false;
  }

  // try to match an immediate predecessor scalar loop `for (i = 0; i < m; i++)`
  // with identical body/reductions that can be fused with the rerolled loop
  RIVR_NOINLINE bool matchPrefix() {
    // fusion requires no non-const loop-invariant insts inside B
    for (Inst* x : B->insts)
      if (!x->dead && !dbg(x) && x != B->term() && x != inc && x->id < cp.n && cp[x->id] == -1 && !constLike(x))
        return false;
    Vec<u32> preds;
    for (u32 q = 0; q < H->preds.n; q++)
      if (q != pb)
        preds.push(q);
    if (preds.n < 1 || preds.n > 2)
      return false;
    bool sign = cmp->op == Op::LtS;
    for (u32 attempt = 0; attempt < preds.n; attempt++) {
      pre = Prefix{};
      u32 pxk = preds[attempt], p0k = preds.n == 2 ? preds[1 - attempt] : ~0u;
      Block *PX = H->preds[pxk], *P0 = preds.n == 2 ? H->preds[p0k] : nullptr;
      if (PX->preds.n != 1)
        continue;
      Block* PH = PX->preds[0];
      if (PH == H || PH == B || PH == PX || PH == P0)
        continue;
      Block* ent = PH;
      if (P0) {
        Inst* t0 = P0->term();
        if (!t0 || t0->op != Op::CondBr)
          continue;
        if (t0->tgt[0] == H)
          ent = t0->tgt[1];
        else if (t0->tgt[1] == H)
          ent = t0->tgt[0];
        else
          continue;
        Block* cur = ent;
        if (cur != PH) {
          Block* nxt = nullptr;
          if (!isEmptyBr(cur, nxt) || nxt != PH)
            continue;
        }
        if (PH->preds.n != 2)
          continue;
      }
      CountedLoop pcl;
      if (!irMatchHeaderTest(PH, pcl, false))
        continue;
      Block* PB = PH->term()->tgt[0];
      if (pcl.X != PX || PB == PH || PX == PH || PB == PX || PB->preds.n != 1 || PB->succs.n != 1 || PB->succs[0] != PH)
        continue;
      pcl.L = PB;
      if (!irFindLatchEdge(pcl) || pcl.cmp->op != cmp->op)
        continue;
      i64 pstride = 0;
      if (!pcl.inc || pcl.inc->bb != PB || !irMatchConstStep(pcl.inc, pcl.iv, pstride) || pstride != 1)
        continue;
      Inst* m = pcl.bound;
      pre.P0 = P0;
      pre.ent = ent;
      pre.PH = PH;
      pre.PB = PB;
      pre.PX = PX;
      pre.m = m;
      if (!outsideLoops(m) || !outsideLoops(n))
        continue;
      bool initZero = true;
      for (u32 q = 0; q < PH->preds.n && initZero; q++)
        if (q != pcl.lk)
          initZero = constInt(pcl.iv->args[q], 0);
      if (!initZero)
        continue;
      // check P0 guard: skipping PH to H must imply 0 prefix iterations (m == 0 or m <= 0)
      if (P0) {
        Inst* t0 = P0->term();
        Inst* c0 = t0->args[0];
        bool toPH = t0->tgt[0] == ent;
        bool guardOk = false;
        if (c0->args.n == 2) {
          Inst *a = c0->args[0], *b = c0->args[1];
          bool m0 = (a == m && constInt(b, 0)) || (b == m && constInt(a, 0));
          if (c0->op == Op::Ne && toPH && m0)
            guardOk = true;
          else if (c0->op == Op::Eq && !toPH && m0)
            guardOk = true;
          else if (c0->op == Op::LtS && sign && toPH && constInt(a, 0) && b == m)
            guardOk = true;
          else if (c0->op == Op::LeS && sign && !toPH && a == m && constInt(b, 0))
            guardOk = true;
          else if (c0->op == Op::LtU && toPH && constInt(a, 0) && b == m)
            guardOk = true;
        }
        if (!guardOk)
          continue;
      }
      // check H's iv incoming values from PX (and P0)
      if (iv->args[pxk] != m && iv->args[pxk] != pcl.iv)
        continue;
      if (P0 && iv->args[p0k] != m && !constInt(iv->args[p0k], 0))
        continue;
      // match PH's reduction phis 1-to-1 with H's reds
      u32 nPPhis = 0;
      bool phOk = true;
      for (Inst* x : PH->insts) {
        if (x->dead || dbg(x) || x == pcl.iv || x == pcl.cmp || x == PH->term() || constLike(x))
          continue;
        if (x->op != Op::Phi) {
          phOk = false;
          break;
        }
        nPPhis++;
      }
      if (!phOk || nPPhis != reds.n)
        continue;
      bool redsOk = true;
      for (u32 k = 0; k < reds.n && redsOk; k++) {
        Inst* pr = reds[k]->args[pxk];
        if (pr->bb != PH || pr->op != Op::Phi || pr == pcl.iv || pr->ty != reds[k]->ty) {
          redsOk = false;
          break;
        }
        for (u32 j = 0; j < k && redsOk; j++)
          if (pre.reds[j] == pr)
            redsOk = false;
        Inst* r0 = nullptr;
        for (u32 q = 0; q < PH->preds.n && redsOk; q++)
          if (q != pcl.lk) {
            if (!r0)
              r0 = pr->args[q];
            else if (pr->args[q] != r0)
              redsOk = false;
          }
        if (!r0 || !outsideLoops(r0) || (P0 && reds[k]->args[p0k] != r0))
          redsOk = false;
        pre.reds.push(pr);
        pre.inits.push(r0);
      }
      if (!redsOk)
        continue;
      // check PX: either unconditional Br H, or early exit CondBr to R equivalent to X
      Inst* tpx = PX->term();
      if (!tpx)
        continue;
      if (tpx->op == Op::Br) {
        if (tpx->tgt[0] != H)
          continue;
        bool pxPure = true;
        for (Inst* x : PX->insts)
          if (!x->dead && !dbg(x) && x != tpx && !constLike(x))
            pxPure = false;
        if (!pxPure)
          continue;
      } else if (tpx->op == Op::CondBr) {
        Block* R = nullptr;
        bool flip = false;
        if (tpx->tgt[0] == H) {
          R = tpx->tgt[1];
          flip = true;
        } else if (tpx->tgt[1] == H) {
          R = tpx->tgt[0];
          flip = false;
        } else {
          continue;
        }
        if (R == H || R == PH || R == PB || R == PX)
          continue;
        Inst* ec = tpx->args[0];
        if (ec->bb == PX) {
          if (!isPure(ec->op) || ec->args.n > 2)
            continue;
          bool argsOk = true;
          for (Inst* a : ec->args)
            if (!outsideLoops(a) && !(a->op == Op::Const && a->ty == IT_W))
              argsOk = false;
          if (!argsOk)
            continue;
        } else if (!outsideLoops(ec)) {
          continue;
        }
        bool pxOnlyEc = true;
        for (Inst* x : PX->insts)
          if (!x->dead && !dbg(x) && x != tpx && x != ec && !constLike(x))
            pxOnlyEc = false;
        if (!pxOnlyEc)
          continue;
        // R must be equivalent to X
        bool rEqX = false;
        if (R == X) {
          rEqX = true;
          u32 rIdx = ~0u, hIdx = ~0u;
          for (u32 q = 0; q < X->preds.n; q++) {
            if (X->preds[q] == PX)
              rIdx = q;
            if (X->preds[q] == H)
              hIdx = q;
          }
          if (rIdx == ~0u || hIdx == ~0u)
            rEqX = false;
          for (Inst* x : X->insts)
            if (rEqX && !x->dead && x->op == Op::Phi) {
              Inst *rv = x->args[rIdx], *hv = x->args[hIdx];
              if (rv == hv)
                continue;
              i32 rk = redOf(hv);
              if (rk < 0 || rv != pre.reds[(u32)rk])
                rEqX = false;
            }
        } else if (isBareRet(R) && isBareRet(X) && R->term()->args.n == X->term()->args.n) {
          if (R->term()->args.n == 0) {
            rEqX = true;
          } else if (R->term()->args.n == 1) {
            Inst *rv = R->term()->args[0], *xv = X->term()->args[0];
            if (rv == xv || (constLike(rv) && rv->op == xv->op && rv->ty == xv->ty && rv->imm == xv->imm))
              rEqX = true;
            else if (i32 rk = redOf(xv); rk >= 0 && rv == pre.reds[(u32)rk])
              rEqX = true;
          }
        }
        if (!rEqX)
          continue;
        pre.R = R;
        pre.earlyCond = ec;
        pre.earlyFlip = flip;
      } else {
        continue;
      }
      // check PB body is 1-to-1 isomorphic to copy 0 of B
      Vec<Inst*> pflat;
      Vec<u32> ppos;
      ppos.resize(f->nextId);
      bool bodyOk = true;
      for (Inst* x : PB->insts) {
        if (x->dead || dbg(x) || x == PB->term() || x == pcl.inc || constLike(x))
          continue;
        if (x->op == Op::Phi || x->vol || (!isPure(x->op) && x->op != Op::Store)) {
          bodyOk = false;
          break;
        }
        ppos[x->id] = pflat.n;
        pflat.push(x);
      }
      if (!bodyOk || pflat.n != len)
        continue;
      auto samePre = [&](Inst* a, Inst* b) -> bool {
        if (a == iv)
          return b == pcl.iv;
        if (i32 rk = redOf(a); rk >= 0)
          return b == pre.reds[(u32)rk];
        if (inB(a) && cp[a->id] == 0)
          return b->bb == PB && ppos[b->id] == pos[a->id];
        if (constLike(a) && b->op == a->op)
          return b->ty == a->ty && b->imm == a->imm;
        return a == b && outsideLoops(a);
      };
      for (u32 q = 0; q < len && bodyOk; q++) {
        Inst *a = flat[q], *b = pflat[q];
        if (a->op != b->op || a->ty != b->ty || a->size != b->size || a->sign != b->sign || a->imm != b->imm ||
            a->aux != b->aux || a->tc != b->tc || a->args.n != b->args.n) {
          bodyOk = false;
          break;
        }
        for (u32 k = 0; k < a->args.n && bodyOk; k++)
          if (!samePre(a->args[k], b->args[k]))
            bodyOk = false;
      }
      if (!bodyOk)
        continue;
      for (u32 k = 0; k < reds.n && bodyOk; k++)
        if (pre.reds[k]->args[pcl.lk] != pflat[pos[chain[k * K]->id]])
          bodyOk = false;
      if (!bodyOk)
        continue;
      // check no live-out values from PH/PB/PX used outside (except pcl.iv -> iv and pre.reds -> reds/R)
      bool noLiveOut = true;
      for (Block* blk : {PH, PB, PX})
        for (Inst* x : blk->insts) {
          if (!noLiveOut || x->dead || constLike(x))
            continue;
          bool isPreRed = false;
          for (Inst* pr : pre.reds)
            isPreRed |= pr == x;
          for (Inst* u : x->users) {
            if (dbg(u) || u->bb == PH || u->bb == PB || u->bb == PX)
              continue;
            if (x == pcl.iv && u == iv)
              continue;
            if (isPreRed && (u->bb == H || (pre.R && u->bb == pre.R)))
              continue;
            noLiveOut = false;
            break;
          }
        }
      if (!noLiveOut)
        continue;
      pre.ok = true;
      return true;
    }
    pre = Prefix{};
    return false;
  }

  Inst* make(Block* b, Op op, u8 ty, Inst* a = nullptr, Inst* c = nullptr) {
    return f->emitEnd(b, op, ty, cmp->loc, a, c);
  }
  Inst* k(Block* b, i64 v) { return f->emitConstEnd(b, canonW(v, M.wordBits), IT_W, cmp->loc); }
  Block* block() {
    Block* b = f->newBlock();
    f->cfgEpoch++;
    return b;
  }
  // a branch to t, or to t and e on c; e's edge is the caller's
  void jump(Block* a, Inst* c, Block* t, Block* e) {
    Inst* x = make(a, c ? Op::CondBr : Op::Br, IT_VOID, c);
    x->tgt[0] = t;
    x->tgt[1] = e;
    a->succs.push(t);
    t->preds.push(a);
  }
  Inst* mapped(Inst* x) { return x->id < map.n && map[x->id] ? map[x->id] : x; }

  // the rolled loop, entered from the guard G before the header (or before a
  // matched prefix loop when fusing); returns its header
  RIVR_NOINLINE Block* transform() {
    matchPrefix();
    bool sign = cmp->op == Op::LtS;
    Op lt = cmp->op, le = sign ? Op::LeS : Op::LeU;
    Inst *i0 = nullptr, *end = nullptr, *ok = nullptr;
    Vec<Inst*> redInits;
    if (pre.ok) {
      if (pre.P0) {
        // split P0's terminator into P0_orig so P0 acts as guard G
        Block* P0 = pre.P0;
        Block* P0_orig = block();
        Inst* origBr = P0->insts.back();
        P0->insts.pop();
        origBr->bb = P0_orig;
        P0_orig->insts.push(origBr);
        for (Block* s : P0->succs) {
          P0_orig->succs.push(s);
          for (Block*& p : s->preds)
            if (p == P0)
              p = P0_orig;
        }
        P0->succs.clear();
        P0_orig->preds.push(P0);
        G = P0;
        fallback = P0_orig;
      } else {
        Vec<u32> ks;
        for (u32 q = 0; q < pre.PH->preds.n; q++)
          if (pre.PH->preds[q] != pre.PB)
            ks.push(q);
        G = splitEdges(M, f, pre.PH, ks, nullptr, cmp->loc);
        G->insts.pop();
        G->succs.clear();
        fallback = pre.PH;
      }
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
      i0 = k(G, 0);
      end = n;
      for (Inst* r0 : pre.inits)
        redInits.push(r0);
      // soundness guard: 0 <= m <= n, (n - m) % K == 0, and if early exit
      // fires then m == n (so H would run 0 iterations)
      Inst* m = pre.m;
      bool modK = isModK(m, sign);
      bool earlyImplied = false;
      if (modK && pre.earlyCond && !pre.earlyFlip && pre.earlyCond->op == lt && pre.earlyCond->args.n == 2 &&
          pre.earlyCond->args[0] == n && pre.earlyCond->args[1]->op == Op::Const &&
          pre.earlyCond->args[1]->imm <= (i64)K)
        earlyImplied = true;
      if (modK) {
        ok = sign ? make(G, Op::LeS, IT_W, k(G, 0), n) : k(G, 1);
      } else {
        ok = make(G, le, IT_W, m, n);
        if (sign)
          ok = make(G, Op::And, IT_W, make(G, Op::LeS, IT_W, k(G, 0), m), ok);
        Inst* d = make(G, Op::Sub, IT_W, n, m);
        Inst* rem = (K & (K - 1)) == 0 ? make(G, Op::And, IT_W, d, k(G, (i64)K - 1)) : make(G, Op::RemU, IT_W, d, k(G, K));
        ok = make(G, Op::And, IT_W, ok, make(G, Op::Eq, IT_W, rem, k(G, 0)));
      }
      if (pre.earlyCond && !earlyImplied) {
        Inst* ec = pre.earlyCond;
        if (ec->bb == pre.PX) {
          Inst* a = ec->args[0];
          Inst* b = ec->args.n > 1 ? ec->args[1] : nullptr;
          if (a && a->bb == pre.PX && constLike(a))
            a = k(G, a->imm);
          if (b && b->bb == pre.PX && constLike(b))
            b = k(G, b->imm);
          ec = make(G, ec->op, IT_W, a, b);
        }
        Inst* notEarly = pre.earlyFlip ? ec : make(G, Op::Eq, IT_W, ec, k(G, 0));
        ok = make(G, Op::And, IT_W, ok, make(G, Op::Or, IT_W, notEarly, make(G, Op::Eq, IT_W, m, n)));
      }
    } else {
      Vec<u32> ks;
      for (u32 q = 0; q < H->preds.n; q++)
        if (q != pb)
          ks.push(q);
      G = splitEdges(M, f, H, ks, nullptr, cmp->loc);
      u32 gk = H->preds[0] == G ? 0 : 1;
      i0 = iv->args[gk];
      for (Inst* x : reds)
        redInits.push(x->args[gk]);
      G->insts.pop();
      G->succs.clear();
      fallback = H;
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
      // n' = i0 + K * (q + (r != 0)), q and r of (n - i0) / K; i0 < n and n <= n'
      Inst* d = make(G, Op::Sub, IT_W, n, i0);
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
      ok = make(G, Op::And, IT_W, make(G, lt, IT_W, i0, n), make(G, le, IT_W, n, end));
    }
    Block *RH = block(), *RB = block();
    Inst* gb = make(G, Op::CondBr, IT_VOID, ok);
    gb->tgt[0] = RH;
    gb->tgt[1] = fallback;
    G->succs.push(RH);
    G->succs.push(fallback);
    RH->preds.push(G);
    map.assign(f->nextId, nullptr);
    Inst* niv = make(RH, Op::Phi, IT_W);
    addArg(niv, i0);
    Vec<Inst*> nred;
    for (u32 q = 0; q < reds.n; q++) {
      Inst* x = reds[q];
      Inst* p = make(RH, Op::Phi, x->ty);
      addArg(p, redInits[q]);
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
    RH->succs.push(Z);
    Z->preds.push(RH);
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
          clearDbg(w);
        continue;
      }
      Inst* p = f->emitAt(Z, 0, Op::Phi, v->ty, v->loc, v, mapped(v));
      for (Inst* w : users) {
        for (Inst*& a : w->args)
          if (a == v) {
            a = p;
            p->users.push(w);
          }
        for (u32 q = v->users.n; q-- > 0;)
          if (v->users[q] == w)
            v->users.erase(q);
      }
    }
    for (Block* b : {H, B})
      for (Inst* v : b->insts)
        if (!v->dead)
          for (u32 q = v->users.n; q-- > 0;)
            if (q < v->users.n && dbg(v->users[q]) && v->users[q]->bb != H && v->users[q]->bb != B)
              clearDbg(v->users[q]);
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
  out.loop = r.fallback;
  out.copies = r.K;
  out.fused = r.pre.ok;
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
