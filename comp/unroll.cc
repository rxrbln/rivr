// rivr - runtime unrolling of small loops with a remainder loop
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// A rotated loop counted by a constant step s (a power of two) up to an
// invariant bound n,
//   do { body(i); i += s } while (i < n)
// of a trip count unknown at compile time runs K copies of its body per
// test while K iterations remain, then the original loop for the rest
// (Davidson and Jinturkar, CC 1996), counted by m = tc >> log2 K, tc = ((n - i0 - 1) >> log2 s) + 1:
//   if (m) { u = 0; do { body(i); ...; body(i + (K - 1) s); i += K s } while (++u < m) }
//   if (i < n) do { body(i); i += s } while (i < n)
// A loop of several blocks (no inner loops, one exit at its test) is copied
// whole; values used after it leave through phis of a dedicated exit (LCSSA).
#include "fold.h"
#include "scev.h"

namespace {

struct Unroller {
  IRModule& M;
  IRFunc* f;
  // header, latch, preheader, exit; the loop's blocks in reverse postorder
  Block *H = nullptr, *L = nullptr, *P = nullptr, *X = nullptr;
  Vec<Block*> body;
  Vec<u8> in;
  Inst *iv = nullptr, *inc = nullptr, *n = nullptr, *cmp = nullptr, *tc = nullptr;
  Inst *down = nullptr, *count = nullptr;  // countdown after the step and on entry, at the tested width
  u32 pk = 0, lk = 0, ops = 0;
  bool cont = true;  // the latch continues on a true condition
  bool grd = false;  // entry bound holds and no wrap
  i64 step = 0;
  LoopTest::Rel rel = LoopTest::LT;
  Op lt = Op::LtS;
  Loc loc;
  // the dominators of before the first loop changed: those of the others stay, and guarded asks for branches that are
  // the only way in now
  LoopHeaders loops;

  Unroller(IRModule& m, IRFunc* fn) : M(m), f(fn), loops(fn, m.verifyIr) {}

  u64 absStep() const { return step < 0 ? (u64)(0 - (u64)step) : (u64)step; }

  bool dom(Block* a, Block* b) { return irDominates(f, a, b); }
  bool inLoop(Inst* x) const { return x->bb->id < in.n && in[x->bb->id]; }
  RIVR_NOINLINE bool addrOnly(Inst* x, u32 d = 0) const {
    if (d > 4 || x->ty != IT_W || (x->op != Op::Shl && x->op != Op::Add))
      return false;
    bool any = false;
    for (Inst* u : x->users) {
      if (u->dead || u->op == Op::DbgValue)
        continue;
      any = true;
      if ((u->op == Op::Load || u->op == Op::Store) && u->args[0] == x && (u->op == Op::Load || u->args[1] != x))
        continue;
      if (u->op == Op::Add && addrOnly(u, d + 1))
        continue;
      return false;
    }
    return any;
  }

  // the loop of header h and its counter: one preheader, one latch whose
  // test is the only exit, no inner loops, nothing a copy cannot repeat
  RIVR_NOINLINE bool analyze(Block* h) {
    if (h->rem || f->domOrder[h->id] < 0 || h == f->blocks[0])
      return false;
    CountedLoop cl;
    if (!irMatchSingleLatch(f, h, cl))
      return false;
    Inst* pt = cl.P->term();
    if (!pt || (pt->op != Op::Br && pt->op != Op::CondBr) || pt->tgt[0] == pt->tgt[1])
      return false;
    H = cl.H;
    L = cl.L;
    P = cl.P;
    pk = cl.pk;
    lk = cl.lk;
    // the counter: i += s while i < n, i <= n, or i != n (up or down),
    // or i -= 1 while 0 < i (or its extension in the test's order)
    Counted c;
    if (!loopTest(L, L->term()->tgt[0] == H, c.t) || c.t.cmp->imm || !counted(c.t, H, lk, c) || !c.post || !c.r.konst() ||
        c.n->ty != IT_W)
      return false;
    rel = c.t.rel;
    X = c.t.X;
    cont = c.t.cont;
    cmp = c.t.cmp;
    lt = c.t.lt();
    inc = c.r.add;
    n = c.n;
    iv = c.r.iv;
    step = c.r.step->imm;
    down = rel == LoopTest::LT && c.down ? c.x : nullptr;
    count = nullptr;
    if (down) {
      if (n->op != Op::Const || n->imm || (down != inc && down->op != (c.t.sign() ? Op::SExt : Op::ZExt)) ||
          down->ty != IT_W || step != -1 || !guarded(iv->args[pk]))
        return false;
    } else {
      if (c.x != c.r.add || (rel != LoopTest::NE && c.down))
        return false;
      u64 s = absStep();
      if ((rel != LoopTest::NE && step <= 0) || !s || s > 0xffff || (s & (s - 1)))
        return false;
    }
    irLoopBody(f, H, L, in, &body, &f->rpo);
    if (inLoop(n))
      return false;
    ops = 0;
    for (Block* b : body) {
      if (b->rem)
        return false;
      for (Block* s : b->succs)
        if (in[s->id] ? !loops.known(s) || (s == H ? b != L : f->domOrder[s->id] <= f->domOrder[b->id]) : b != L)
          return false;
      for (Block* p : b->preds)
        if (b != H && !in[p->id])
          return false;
      for (Inst* x : b->insts) {
        if (x->dead)
          continue;
        switch (x->op) {
        case Op::Call:
        case Op::CallInd:
        case Op::CallRes:
        case Op::Syscall:
        case Op::MemCopy:
        case Op::MemSet:
        case Op::AtomicRmw:
        case Op::AtomicCmpXchg:
        case Op::Asm:
        case Op::Switch:
        case Op::JumpTable:
        case Op::CountSet:
        case Op::CountBr:
        case Op::Ret:
        case Op::Sp:
        case Op::Pc:
        case Op::Fp:
        case Op::RetAddr:
        case Op::Bsp:
        case Op::EhPtr:
        case Op::EhSel:
        case Op::Alloca:
        case Op::StackSave:
        case Op::StackRestore:
        case Op::BuildError: return false;
        default: break;
        }
        if (isVecTy(x->ty) || (x->op >= Op::VLen && x->op <= Op::VSwap) || x->op == Op::VField)
          return false;
        ops += x->op != Op::Phi && x->op != Op::DbgValue && x->op != Op::Const &&
               !((M.features & FT_INDEXED) && addrOnly(x));
      }
    }
    return true;
  }

  // x depends on the counter within the loop
  RIVR_NOINLINE bool varies(Inst* x, u32 depth = 0) {
    if (x == iv)
      return true;
    if (!inLoop(x) || x->op == Op::Phi || x->op == Op::Load || depth > 8)
      return false;
    for (Inst* a : x->args)
      if (varies(a, depth + 1))
        return true;
    return false;
  }
  // the terms of address a's sum, constants and constant factors dropped
  RIVR_NOINLINE void terms(Inst* a, Vec<Inst*>& out, u32 depth = 0) {
    bool k = a->args.n == 2 && a->args[1]->op == Op::Const;
    if (a->op == Op::Const)
      return;
    if (depth < 8 && (a->op == Op::Add || a->op == Op::Sub)) {
      terms(a->args[0], out, depth + 1);
      terms(a->args[1], out, depth + 1);
    } else if (depth < 8 && k && (a->op == Op::Shl || a->op == Op::Mul))
      terms(a->args[0], out, depth + 1);
    else
      out.push(a);
  }
  // the address streams that scale the counter by an invariant: each copy
  // of the body takes a pointer of its own for them (no constant offset)
  RIVR_NOINLINE u32 streams() {
    Vec<Vec<u32>> keys;
    Vec<Inst*> ts;
    for (Block* b : body)
      for (Inst* x : b->insts) {
        if (x->dead || (x->op != Op::Load && x->op != Op::Store))
          continue;
        ts.clear();
        terms(x->args[0], ts);
        bool scaled = false;
        for (Inst* t : ts)
          for (u32 j = 0; j < 2 && (t->op == Op::Mul || t->op == Op::Shl) && t->args[1]->op != Op::Const; j++)
            scaled |= varies(t->args[j]) && !inLoop(t->args[j ^ 1]);
        if (!scaled)
          continue;
        Vec<u32> key;
        for (Inst* t : ts)
          key.push(t->id);
        msort(key, [](u32 p, u32 q) { return p < q; });
        bool seen = false;
        for (Vec<u32>& o : keys)
          if (o.n == key.n) {
            bool eq = true;
            for (u32 j = 0; j < key.n; j++)
              eq &= o[j] == key[j];
            seen |= eq;
          }
        if (!seen)
          keys.add() = std::move(key);
      }
    return keys.n;
  }

  // Copies, fills and FP expressions at constant offsets reuse integer temporaries.
  bool reuseTemps(u32 copies) const {
    if (body.n != 1)
      return false;
    Inst *load = nullptr, *store = nullptr;
    u32 fp = 0;
    for (Inst* x : H->insts) {
      if (x->dead || x == iv || x == inc || x == cmp || x == H->term() ||
          x->op == Op::Const || x->op == Op::DbgValue || addrOnly(x))
        continue;
      if ((x->ty == IT_F32 || x->ty == IT_F64) && !x->vol &&
          (x->op == Op::Load || x->op == Op::FAdd || x->op == Op::FSub || x->op == Op::FMul || x->op == Op::FMA)) {
        Inst* user = irSoleUser(x);
        if (!user || user->bb != H)
          return false;
        // A single-use tree needs at most one register per leaf in each copy.
        if (x->op == Op::Load)
          fp++;
        else
          for (Inst* a : x->args)
            fp += !inLoop(a) || a->op == Op::Const;
      } else if (x->op == Op::Load && !x->vol && !load)
        load = x;
      else if (x->op == Op::Store && !x->vol && !store)
        store = x;
      else
        return false;
    }
    if (!store)
      return false;
    Inst* value = store->args[1];
    if (value->op == Op::Load && inLoop(value))
      return (!load || value == load) && store->args[0] != value && irSoleUser(value) == store;
    if (fp) {
      // Under pressure, require a constant start and enough work for the full factor.
      return !load && isFloatTy(value->ty) && inLoop(value) && iv->args[pk]->op == Op::Const && copies == M.unroll &&
             fp * copies <= M.addr.fpRegs;
    }
    return !load && (value->op == Op::Const || !inLoop(value));
  }

  static bool same(Inst* a, Inst* b) { return a == b || (a->op == Op::Const && b->op == Op::Const && a->imm == b->imm); }
  // c is entered only from d, but over back edges (an outer loop's header
  // entered from its guard): the values tested before stay
  bool onlyFrom(Block* c, Block* d) {
    for (Block* p : c->preds)
      if (p != d && !(loops.known(p) && f->domOrder[p->id] >= 0 && dom(c, p)))
        return false;
    return true;
  }
  // (n - i0) is a multiple of |step| (so i += step reaches n without missing it)
  RIVR_NOINLINE bool neAligned(Inst* i0) const {
    u64 s = absStep();
    if (s == 1)
      return true;
    i64 o0 = 0, on = 0;
    Inst *b0 = addrBase(i0, o0), *bn = addrBase(n, on);
    if (sameAddr(b0, bn) && !(((u64)on - (u64)o0) & (s - 1)))
      return true;
    if (s <= 64 && pow2Align(i0) >= s && pow2Align(n) >= s)
      return true;
    if (s <= 64 && n->op == Op::Add) {
      if (same(n->args[0], i0) && pow2Align(n->args[1]) >= s)
        return true;
      if (same(n->args[1], i0) && pow2Align(n->args[0]) >= s)
        return true;
    }
    if (s <= 64 && n->op == Op::Sub && same(n->args[0], i0) && pow2Align(n->args[1]) >= s)
      return true;
    return false;
  }
  // i + step cannot wrap past n (for NE: reaches n without missing it)
  RIVR_NOINLINE bool noWrap() {
    if (rel == LoopTest::NE)
      return neAligned(iv->args[pk]);
    u64 mask = lowMask(M.wordBits);
    if (rel == LoopTest::LE) {
      u64 lim = (lt == Op::LtU ? mask : (mask >> 1)) - (u64)step;
      if (n->op == Op::Const)
        return lt == Op::LtU ? ((u64)n->imm & mask) <= lim : n->imm <= (i64)lim;
      if (n->op == Op::ZExt && n->imm > 0 && n->imm < M.wordBits)
        return lowMask((u32)n->imm) <= lim;
      if (n->op == Op::SExt && lt == Op::LtS && n->imm > 0 && n->imm < M.wordBits)
        return lowMask((u32)n->imm - 1) <= lim;
      if (n->op == Op::And && n->args[1]->op == Op::Const)
        return ((u64)n->args[1]->imm & mask) <= lim;
      if (n->op == Op::ShrL && n->args[1]->op == Op::Const && n->args[1]->imm > 0 && n->args[1]->imm < M.wordBits)
        return (mask >> (u32)n->args[1]->imm) <= lim;
      return false;
    }
    if (step == 1)
      return true;
    if (n->op != Op::Const)
      return false;
    if (lt == Op::LtU)
      return ((u64)n->imm & mask) <= mask - (u64)(step - 1);
    i64 maxS = (i64)(mask >> 1);
    return n->imm <= maxS - (step - 1);
  }
  // exact trip count when both bounds are constants and the loop terminates without wrap, else 0
  RIVR_NOINLINE u64 constTrips() {
    Inst* i0 = iv->args[pk];
    u64 t;
    return !down && i0->op == Op::Const && n->op == Op::Const &&
                   ::constTrips(i0->imm, step, n->imm, rel, false, lt == Op::LtS, M.wordBits, false, t)
               ? t
               : 0;
  }

  // entry condition (i0 < n, i0 <= n, i0 != n, or 0 < i0 for countdown) holds on entry:
  // a branch on it into H or a dominator of P, the blocks between entered only from their
  // dominator or over back edges
  RIVR_NOINLINE bool guarded(Inst* i0) {
    if (constTrips())
      return true;
    for (Block *c = H, *d = P;; c = d, d = loops.at[(u32)f->domIdom[d->id]]) {
      Inst* t = d->term();
      if (c != H && !onlyFrom(c, d))
        t = nullptr;
      Inst* q = t && t->op == Op::CondBr && t->tgt[0] != t->tgt[1] ? t->args[0] : nullptr;
      if (!q || q->imm || q->args.n != 2) {
        if (!d->id)
          return false;
        continue;
      }
      if (rel == LoopTest::NE) {
        bool neq = (q->op == Op::Ne && t->tgt[0] == c) || (q->op == Op::Eq && t->tgt[1] == c) ||
                   ((q->op == Op::LtS || q->op == Op::LtU) && t->tgt[0] == c) ||
                   ((q->op == Op::LeS || q->op == Op::LeU) && t->tgt[1] == c);
        if (neq && ((same(q->args[0], i0) && same(q->args[1], n)) || (same(q->args[0], n) && same(q->args[1], i0))))
          return true;
      } else {
        Op leOp = lt == Op::LtS ? Op::LeS : Op::LeU;
        bool less = q->op == lt && t->tgt[0] == c;
        bool le = q->op == leOp && t->tgt[1] == c;
        if (less || le) {
          Inst *a = q->args[le], *b = q->args[less];
          if (!down && same(a, i0) && same(b, n))
            return true;
          // A positive countdown cannot wrap. Match any extension on both tests.
          if (down && same(a, n)) {
            bool match = down == inc ? same(b, i0)
                                     : b->op == down->op && b->imm == down->imm && same(b->args[0], i0);
            if (match) {
              count = b;
              return true;
            }
          }
        }
        if (rel == LoopTest::LE && !down) {
          bool leT = q->op == leOp && t->tgt[0] == c;
          bool ltF = q->op == lt && t->tgt[1] == c;
          if ((leT && same(q->args[0], i0) && same(q->args[1], n)) ||
              (ltF && same(q->args[1], i0) && same(q->args[0], n)))
            return true;
        }
      }
      if (!d->id)
        return false;
    }
  }

  Inst* make(Block* b, Op op, u8 ty, Inst* a = nullptr, Inst* c = nullptr, Inst* d = nullptr) {
    return f->emitEnd(b, op, ty, loc, a, c, d);
  }
  // x, made last in b, moved before b's terminator
  RIVR_NOINLINE static Inst* before(Block* b, Inst* x) {
    b->insts.pop();
    b->insts.insert(b->insts.n - 1, x);
    return x;
  }
  Inst* k(Block* b, i64 v) { return f->emitConstEnd(b, canonW(v, M.wordBits), IT_W, loc); }
  Inst* clone(Inst* i, Block* b) { return irCloneInst(f, i, b, nullptr, true); }
  RIVR_NOINLINE Block* block(u32& at) {
    Block* b = f->newBlock(H, true, false);
    b->id = f->blocks.n;
    f->blocks.insert(at++, b);
    f->cfgEpoch++;
    return b;
  }
  void br(Block* a, Block* t) { irEmitBr(f, a, t, loc); }
  void condbr(Block* a, Inst* c, Block* t, Block* e) { irEmitCondBr(f, a, c, t, e, loc); }
  RIVR_NOINLINE static void replace(SmallVec<Block*, 2>& v, Block* from, Block* to) {
    for (Block*& b : v)
      if (b == from) {
        b = to;
        return;
      }
  }

  // the unrolled loop's steps: trip count over K (0 when the entry/alignment/bound guard fails),
  // without overflow
  RIVR_NOINLINE Inst* steps(Block* b, u32 K) {
    Inst* i0 = iv->args[pk];
    u64 s = absStep();
    Inst *span = make(b, Op::Sub, IT_W, step < 0 ? i0 : n, step < 0 ? n : i0), *d = span;
    if (rel == LoopTest::NE) {
      if (s > 1)
        d = make(b, Op::ShrL, IT_W, d, k(b, log2u(s)));
    } else if (rel == LoopTest::LE) {
      if (s > 1)
        d = make(b, Op::ShrL, IT_W, d, k(b, log2u(s)));
      d = make(b, Op::Add, IT_W, d, k(b, 1));
    } else if (s > 1) {
      Inst* _h0 = k(b, log2u(s));
      Inst* q = make(b, Op::ShrL, IT_W, make(b, Op::Sub, IT_W, d, k(b, 1)), _h0);
      d = make(b, Op::Add, IT_W, q, k(b, 1));
    }
    tc = d;
    Inst* m = make(b, Op::ShrL, IT_W, d, k(b, log2u(K)));
    if (!grd) {
      if (rel == LoopTest::NE) {
        if (s > 1 && !neAligned(i0)) {
          Inst* rem = make(b, Op::And, IT_W, span, k(b, (i64)(s - 1)));
          m = make(b, Op::And, IT_W, m, make(b, Op::Neg, IT_W, make(b, Op::Eq, IT_W, rem, k(b, 0))));
        }
      } else if (rel == LoopTest::LE) {
        Op le = lt == Op::LtS ? Op::LeS : Op::LeU;
        Inst* ok = make(b, le, IT_W, i0, n);
        if (!noWrap()) {
          u64 mask = lowMask(M.wordBits);
          i64 lim = (i64)((lt == Op::LtU ? mask : (mask >> 1)) - s);
          ok = make(b, Op::And, IT_W, ok, make(b, le, IT_W, n, k(b, lim)));
        }
        m = make(b, Op::And, IT_W, m, make(b, Op::Neg, IT_W, ok));
      } else {
        m = make(b, Op::And, IT_W, m, make(b, Op::Neg, IT_W, make(b, lt, IT_W, i0, n)));
      }
    }
    return m;
  }

  // Whether header phi p is an associative reduction that can be split across
  // K independent accumulators (integer Add/Xor/Or/And, or FP FAdd/FMul/FMA
  // under -fassociative-math).
  RIVR_NOINLINE bool reductionOp(Inst* p, Op& comb) {
    if (p == iv)
      return false;
    Inst* acc = p->args[lk];
    if (!acc || acc->dead || !inLoop(acc) || acc->ty != p->ty || !dom(acc->bb, L))
      return false;
    if (p->ty == IT_W && (acc->op == Op::Add || acc->op == Op::Xor || acc->op == Op::Or || acc->op == Op::And)) {
      comb = acc->op;
    } else if (M.assoc && (p->ty == IT_F32 || p->ty == IT_F64)) {
      if (acc->op == Op::FAdd || acc->op == Op::FMul)
        comb = acc->op;
      else if (acc->op == Op::FMA && acc->args.n == 3 && acc->args[2] == p && acc->args[0] != p && acc->args[1] != p)
        comb = Op::FAdd;
      else
        return false;
    } else {
      return false;
    }
    u32 occ = 0;
    for (Inst* a : acc->args)
      occ += a == p;
    if (occ != 1)
      return false;
    for (Inst* u : p->users)
      if (!u->dead && u->op != Op::DbgValue && u != acc)
        return false;
    for (Inst* u : acc->users)
      if (!u->dead && u->op != Op::DbgValue && inLoop(u) && u != p)
        return false;
    return true;
  }

  RIVR_NOINLINE Inst* identityConst(Block* b, u8 ty, Op comb) {
    Inst* c = before(b, make(b, Op::Const, ty));
    if (comb == Op::And)
      c->imm = canonW(-1, M.wordBits);
    else if (comb == Op::FMul)
      c->imm = ty == IT_F32 ? 0x3f800000ll : 0x3ff0000000000000ll;
    else
      c->imm = 0;
    return c;
  }

  RIVR_NOINLINE Inst* combineTree(Block* b, Op comb, u8 ty, const Vec<Inst*>& vals) {
    Vec<Inst*> cur;
    for (Inst* v : vals)
      cur.push(v);
    while (cur.n > 1) {
      Vec<Inst*> next;
      for (u32 i = 0; i + 1 < cur.n; i += 2) {
        Inst* m = make(b, comb, ty, cur[i], cur[i + 1]);
        before(b, m);
        next.push(m);
      }
      if (cur.n & 1)
        next.push(cur.back());
      cur = std::move(next);
    }
    return cur[0];
  }

  // a floating-point value each step computes from the last one that does
  // not split (no reassociation): copies wait on it as the steps do, the
  // recurrence bounds them (Rau, "Iterative modulo scheduling", 1994)
  RIVR_NOINLINE bool fpRecurrence() {
    for (Inst* p : H->insts) {
      Op comb;
      if (p->dead || p->op != Op::Phi || (p->ty != IT_F32 && p->ty != IT_F64) || reductionOp(p, comb))
        continue;
      Inst* acc = p->args[lk];
      if (acc && !acc->dead && inLoop(acc) && (acc->op == Op::FAdd || acc->op == Op::FSub || acc->op == Op::FMul || acc->op == Op::FMA))
        for (Inst* a : acc->args)
          if (a == p)
            return true;
    }
    return false;
  }

  RIVR_NOINLINE void findReductions(const Vec<Inst*>& hphis, u32 K, i32 room, Vec<Op>& redOp) {
    redOp.assign(hphis.n, Op::Const);
    u32 nSplit = 0, nInt = 0;
    for (u32 q = 0; q < hphis.n && nSplit < 2; q++) {
      Op comb = Op::Const;
      if (!reductionOp(hphis[q], comb))
        continue;
      if (hphis[q]->ty == IT_W) {
        if ((i32)((nInt + 1) * (K - 1)) > room)
          continue;
        nInt++;
      }
      redOp[q] = comb;
      nSplit++;
    }
  }

  static void rewriteUsers(Inst* from, Inst* to, const Vec<Inst*>& users) { irRewriteUsers(from, to, users); }

  RIVR_NOINLINE void transform(u32 K, i32 room, bool exact) {
    loc = L->term()->loc;
    bool positive = !exact && !down && guarded(iv->args[pk]);
    if (!exact) {
      grd = positive && noWrap();
      if (down)
        cmp->op = cont ? Op::Ne : Op::Eq;  // nonnegative even on the last step
    }
    // constants move to P: shared by the copies, no exit phis (operands
    // such as a vector length stay constants)
    for (Block* b : body)
      for (u32 k = 0; k < b->insts.n;) {
        Inst* c = b->insts[k];
        if (c->dead || c->op != Op::Const) {
          k++;
          continue;
        }
        b->insts.erase(k);
        c->bb = P;
        P->insts.insert(P->insts.n - 1, c);
      }
    u32 at = 0;
    while (f->blocks[at] != L)
      at++;
    at++;
    Inst* lt0 = L->term();
    Block* XE = nullptr;
    Vec<Inst*> outs, xphis, users;
    Vec<Inst*> outUsers;  // exact: each once
    IdVec<u8> isUser;
    isUser.resize(f->nextId);
    if (!exact) {
      // the exit X gets a block of its own, with phis of the loop's values used after it
      XE = block(at);
      lt0->tgt[cont ? 1 : 0] = XE;
      replace(L->succs, X, XE);
      replace(X->preds, L, XE);
      XE->preds.push(L);
      Inst* j = make(XE, Op::Br, IT_VOID);
      j->tgt[0] = X;
      XE->succs.push(X);
    }
    for (Block* b : body)
      for (Inst* v : b->insts) {
        if (v->dead || v == b->term())
          continue;
        users.clear();
        bool realOut = false;
        for (Inst* u : v->users)
          if (!inLoop(u)) {
            realOut |= u->op != Op::DbgValue;
            bool seen = false;
            for (Inst* w : users)
              seen |= w == u;
            if (!seen)
              users.push(u);
          }
        if (!users.n)
          continue;
        if (exact) {
          outs.push(v);
          for (Inst* u : users)
            if (!isUser[u->id]) {
              isUser[u->id] = 1;
              outUsers.push(u);
            }
          continue;
        }
        if (!realOut) {
          for (Inst* u : users)
            dropArgs(u);
          continue;
        }
        Inst* p = make(XE, Op::Phi, v->ty);
        XE->insts.pop();
        XE->insts.insert(0, p);
        addArg(p, v);
        rewriteUsers(v, p, users);
        outs.push(v);
        xphis.push(p);
      }

    Block *PE = nullptr, *setup = nullptr;
    Inst *iExit = nullptr, *m = nullptr, *zero = nullptr, *limit = nullptr, *enter = nullptr;
    if (!exact) {
      // the entry test, K copies of the loop counted by u up to m, the test
      // for a remainder and its preheader RJ joining both ways into the loop
      at = 0;
      while (f->blocks[at] != H)
        at++;
      PE = block(at);
      setup = PE;
      zero = down ? nullptr : k(PE, 0);
      limit = down ? k(PE, K - 1) : zero;
      // The Kth iteration starts at (K - 1) * step. Round only on the long path.
      if (rel == LoopTest::LT && positive && !grd && !inc->imm && log2u(K) + log2u((u64)step) < M.wordBits) {
        Inst *init = iv->args[pk], *span = make(PE, Op::Sub, IT_W, n, init);
        enter = make(PE, Op::LtU, IT_W, k(PE, (K - 1) * step), span);
        setup = block(at);
        // Compare the IV for equality even if the last group wraps to the start.
        Inst* rounded = make(setup, Op::Add, IT_W, span, k(setup, step - 1));
        Inst* delta = make(setup, Op::And, IT_W, rounded, k(setup, -(i64)K * step));
        iExit = make(setup, Op::Add, IT_W, init, delta);
      } else {
        m = down ? count : steps(PE, K);
        enter = make(PE, Op::LtU, IT_W, limit, m);
      }
      Inst* pt = P->term();
      for (u32 q = 0; q < countof(pt->tgt); q++)
        if (pt->tgt[q] == H)
          pt->tgt[q] = PE;
      replace(P->succs, H, PE);
      PE->preds.push(P);
    }

    Vec<Inst*> hphis, hv, phis0, accIds;
    IdVec<Inst*> map;
    for (Inst* x : H->insts)
      if (!x->dead && x->op == Op::Phi)
        hphis.push(x);
    Vec<Op> redOp;
    if (!exact || X->preds.n == 1)
      findReductions(hphis, K, room, redOp);
    else
      redOp.assign(hphis.n, Op::Const);
    Vec<Vec<Inst*>> accPhis, accFin;
    accPhis.resize(hphis.n);
    accFin.resize(hphis.n);
    Vec<Block*> cb;
    u32 latch = 0;
    while (body[latch] != L)
      latch++;
    auto mapped = [&](Inst* a) { return inLoop(a) && a->id < map.n && map[a->id] ? map[a->id] : a; };
    Block *H0 = nullptr, *prevL = nullptr, *firstCb = nullptr;
    Inst* u = nullptr;
    if (exact) {
      accIds.assign(hphis.n, nullptr);
      for (u32 q = 0; q < hphis.n; q++)
        if (redOp[q] != Op::Const) {
          Inst* x = hphis[q];
          accIds[q] = identityConst(P, x->ty, redOp[q]);
          accPhis[q].push(x);
          accFin[q].push(x->args[lk]);
          for (u32 r = 1; r < K; r++) {
            Inst* np = make(H, Op::Phi, x->ty);
            H->insts.pop();
            H->insts.insert(0, np);
            accPhis[q].push(np);
          }
        }
      map.resize(f->nextId);
      for (Block* b : body)
        for (Inst* x : b->insts)
          if (!x->dead)
            map[x->id] = x;
      removeUser(lt0->args[0], lt0);
      lt0->args.clear();
      lt0->dead = true;
      L->insts.pop();
      L->succs.clear();
      prevL = L;
    }
    for (u32 j = exact ? 1 : 0; j < K; j++) {
      hv.clear();
      for (u32 q = 0; q < hphis.n; q++)
        hv.push(j && redOp[q] == Op::Const ? mapped(hphis[q]->args[lk]) : exact ? accPhis[q][j]
                                                                                : nullptr);
      cb.clear();
      for (u32 q = 0; q < body.n; q++) {
        Block* nb = block(at);
        if (exact)
          nb->rem = true;
        cb.push(nb);
      }
      if (!exact)
        H0 = j ? H0 : cb[0];
      for (u32 q = 0; q < hphis.n; q++) {
        Inst* x = hphis[q];
        map.resize(f->nextId + 1);
        if (!exact && !j) {
          if (redOp[q] != Op::Const) {
            for (u32 r = 0; r < K; r++)
              accPhis[q].push(make(H0, Op::Phi, x->ty));
            phis0.push(accPhis[q][0]);
          } else {
            phis0.push(make(H0, Op::Phi, x->ty));
          }
        }
        map[x->id] = exact ? hv[q] : redOp[q] != Op::Const ? accPhis[q][j]
                                                           : (j ? hv[q] : phis0[q]);
      }
      if (!exact && !j && !down && !iExit)
        u = make(H0, Op::Phi, IT_W);
      irCopyRegion(f, body, cb, map, H, lt0);
      for (u32 q = 0; q < hphis.n; q++)
        if (redOp[q] != Op::Const)
          accFin[q].push(mapped(hphis[q]->args[lk]));
      if (exact && prevL == L)
        firstCb = cb[0];
      else if (prevL)
        br(prevL, cb[0]);
      prevL = cb[latch];
    }
    if (exact) {
      br(L, firstCb);
      Inst* nt = make(prevL, Op::CondBr, IT_VOID, mapped(cmp));
      nt->tgt[0] = cont ? H : X;
      nt->tgt[1] = cont ? X : H;
      prevL->succs.push(nt->tgt[0]);
      prevL->succs.push(nt->tgt[1]);
      replace(H->preds, L, prevL);
      replace(X->preds, L, prevL);
      IdVec<Inst*> redComb;
      redComb.assign(f->nextId, nullptr);
      for (u32 q = 0; q < hphis.n; q++) {
        Inst* x = hphis[q];
        if (redOp[q] != Op::Const) {
          for (u32 j = 1; j < K; j++)
            for (u32 pi = 0; pi < H->preds.n; pi++)
              addArg(accPhis[q][j], pi == pk ? accIds[q] : accFin[q][j]);
          for (Inst* ov : outs)
            if (ov == x->args[lk]) {
              redComb[ov->id] = combineTree(prevL, redOp[q], x->ty, accFin[q]);
              break;
            }
          continue;
        }
        Inst *old = x->args[lk], *nv = mapped(old);
        if (nv != old) {
          removeUser(old, x);
          x->args[lk] = nv;
          nv->users.push(x);
        }
      }
      // at once: a value of the last iteration may be another's of the one before
      IdVec<Inst*> last;
      last.resize(f->nextId);
      for (Inst* v : outs)
        last[v->id] = v->id < redComb.n && redComb[v->id] ? redComb[v->id] : mapped(v);
      for (Inst* u : outUsers)
        for (Inst*& a : u->args)
          if (Inst* nv = last[a->id]; nv && nv != a) {
            removeUser(a, u);
            a = nv;
            nv->users.push(u);
          }
    } else {
      // guarded ascending loops run the remainder tc mod K times, counted by a counter
      // of its own after a test of that count (the guard of counted loops)
      Block *R = block(at), *RJ = block(at), *RH = grd ? block(at) : nullptr;
      Inst* u1 = u ? make(prevL, Op::Add, IT_W, u, k(prevL, 1)) : nullptr;
      Inst* more = iExit ? make(prevL, Op::Ne, IT_W, mapped(inc), iExit) : down ? make(prevL, Op::LtU, IT_W, limit, mapped(down))
                                                                                : make(prevL, Op::LtU, IT_W, u1, m);
      condbr(prevL, more, H0, R);
      condbr(PE, enter, setup == PE ? H0 : setup, RJ);
      if (setup != PE)
        br(setup, H0);
      // closed-form exit value of the counted IV after m unrolled iterations
      u64 s = absStep();
      u32 sh = s > 1 ? log2u(K) + log2u(s) : 0;
      if (!iExit && !down && !inc->imm && sh < M.wordBits) {
        Inst* delta = s == 1 ? make(R, Op::And, IT_W, tc, k(R, -(i64)K))
                             : make(R, Op::Shl, IT_W, m, k(R, sh));
        iExit = make(R, step < 0 ? Op::Sub : Op::Add, IT_W, iv->args[pk], delta);
      }
      if (grd)
        br(R, RJ);
      else if (iExit) {
        Op rcmp = rel == LoopTest::NE ? Op::Ne : rel == LoopTest::LE ? (lt == Op::LtS ? Op::LeS : Op::LeU)
                                                                     : lt;
        condbr(R, make(R, rcmp, IT_W, iExit, n), RJ, XE);
      } else if (cont)
        condbr(R, mapped(cmp), RJ, XE);
      else
        condbr(R, mapped(cmp), XE, RJ);
      if (u)
        for (Block* p : H0->preds)
          addArg(u, p == setup ? zero : u1);
      // a loop value after the loop from PE (only where i0 < n fails: never)
      Vec<Inst*> none;
      for (Inst* v : outs) {
        Inst* z = v->bb == H && v->op == Op::Phi ? v->args[pk] : make(PE, Op::Const, v->ty);
        if (z->bb == PE) {
          PE->insts.pop();
          PE->insts.insert(PE->insts.n - 1, z);
        }
        none.push(z);
      }
      IdVec<Inst*> redComb;
      redComb.assign(f->nextId, nullptr);
      if (iExit)
        redComb[inc->id] = iExit;
      for (u32 q = 0; q < hphis.n; q++) {
        Inst *x = hphis[q], *init = x->args[pk], *fin = nullptr;
        if (redOp[q] != Op::Const) {
          Inst* id = identityConst(PE, x->ty, redOp[q]);
          for (u32 j = 0; j < K; j++)
            for (Block* p : H0->preds)
              addArg(accPhis[q][j], p == setup ? (j ? id : init) : accFin[q][j]);
          fin = combineTree(R, redOp[q], x->ty, accFin[q]);
          redComb[x->args[lk]->id] = fin;
        } else {
          fin = mapped(x->args[lk]);
          for (Block* p : H0->preds)
            addArg(phis0[q], p == setup ? init : fin);
          if (x == iv && iExit)
            fin = iExit;
        }
        Inst* r = make(RJ, Op::Phi, x->ty);
        for (Block* p : RJ->preds)
          addArg(r, p == PE ? init : fin);
        removeUser(init, x);
        x->args[pk] = r;
        r->users.push(x);
      }
      for (u32 j = 0; j < outs.n; j++) {
        Inst* v = outs[j]->id < redComb.n && redComb[outs[j]->id] ? redComb[outs[j]->id] : mapped(outs[j]);
        if (grd) {
          Inst* r = make(RJ, Op::Phi, v->ty);
          for (Block* p : RJ->preds)
            addArg(r, p == PE ? none[j] : v);
          v = r;
        }
        outs[j] = v;
      }
      Block* RL = RJ;
      Inst* r = nullptr;
      if (grd) {
        Inst* km = before(PE, k(PE, K - 1));
        r = before(PE, make(PE, Op::And, IT_W, tc, km));
        condbr(RJ, make(RJ, Op::LtU, IT_W, zero, r), RH, XE);
        RL = RH;
      }
      br(RL, H);
      H->preds.pop();
      H->preds[pk] = RL;
      if (r) {
        Inst* v = make(H, Op::Phi, IT_W);
        H->insts.pop();
        H->insts.insert(0, v);
        Inst* lt0 = L->term();
        Inst* one = before(L, k(L, 1));
        Inst* v1 = before(L, make(L, Op::Add, IT_W, v, one));
        Inst* c = before(L, make(L, cont ? Op::LtU : Op::LeU, IT_W, cont ? v1 : r, cont ? r : v1));
        for (Block* p : H->preds)
          addArg(v, p == L ? v1 : zero);
        removeUser(lt0->args[0], lt0);
        lt0->args[0] = c;
        c->users.push(lt0);
      }
      for (u32 j = 0; j < outs.n; j++)
        addArg(xphis[j], outs[j]);
    }
    for (Block* b : body)
      b->rem = true;
  }
};

}  // namespace

// loops of at most UNROLL_BODY operations, by the factor halved while the
// copies exceed UNROLL_OPS operations or their pointers the registers left
// (Davidson and Jinturkar: unrolling bounded by register pressure); loops of
// a known constant trip count divisible by K need no remainder and allow a
// larger body. A count register that counts for free at the latch (CL_LATCH)
// leaves a test nothing to save: only those are unrolled, for what their
// copies share
const u32 UNROLL_BODY = 16, UNROLL_OPS = 64, UNROLL_CONST_BODY = 48, UNROLL_CONST_OPS = 192;

bool unrollRuntime(IRModule& m, IRFunc* f) {
  if (m.unroll < 2 || m.size || m.level < 2)
    return false;
  Vec<Block*> heads;
  for (u32 k = 1; k < f->blocks.n; k++) {
    Block* b = f->blocks[k];
    if (b->reachable && !b->rem && b->preds.n == 2)
      heads.push(b);
  }
  if (!heads.n)
    return false;
  bool any = false, free = (m.features & FT_CLOOP) && (m.cloop & CL_LATCH);
  Unroller u(m, f);
  Vec<i32> live;  // by head: the values live there, all counted before the first loop changes
  for (u32 hi = 0; hi < heads.n; hi++) {
    Block* h = heads[hi];
    if (!h->reachable || h->rem || h->preds.n != 2 || !u.loops.is(h) || !u.analyze(h))
      continue;
    u64 ctc = u.constTrips();
    if (m.unrollKnown && !ctc)
      continue;
    bool exact = ctc >= 2 && u.ops <= UNROLL_CONST_BODY;
    if (!exact && (free || u.ops > UNROLL_BODY || u.fpRecurrence()))
      continue;
    u32 maxOps = exact ? UNROLL_CONST_OPS : UNROLL_OPS;
    u32 K = m.unroll;
    if (!exact && !u.down && u.step > 0)
      if (Inst* i0 = u.iv->args[u.pk]; i0->op == Op::Const && i0->imm == 0) {
        i64 bound = -1;
        if ((u.n->op == Op::RemS || u.n->op == Op::RemU) && u.n->args[1]->op == Op::Const && u.n->args[1]->imm > 0)
          bound = u.n->args[1]->imm - 1;
        else if (u.n->op == Op::And && u.n->args[1]->op == Op::Const && u.n->args[1]->imm >= 0)
          bound = u.n->args[1]->imm;
        if (bound >= 0) {
          u64 trips = u.rel == LoopTest::LE ? (u64)bound / (u64)u.step + 1
                      : bound               ? ((u64)bound + (u64)u.step - 1) / (u64)u.step
                                            : 0;
          while (K >= 2 && trips < 2 * (u64)K)
            K /= 2;
          if (K < 2)
            continue;
        }
      }
    while (K > 2 && K * u.ops > maxOps)
      K /= 2;
    if (exact) {
      while (K >= 2 && (ctc < K || (ctc % K) != 0))
        K /= 2;
      if (K < 2) {
        if (free || u.ops > UNROLL_BODY || u.fpRecurrence())
          continue;
        exact = false;
        K = m.unroll;
        while (K > 2 && K * u.ops > UNROLL_OPS)
          K /= 2;
      }
    }
    u32 rs = u.streams();
    bool indexed = (m.features & FT_INDEXED) != 0;
    i32 regs = (i32)m.addr.intRegs;
    if (!live.n) {
      liveValues(f, live);
      for (u32 k = 0; k < heads.n; k++)
        live[k] = live[heads[k]->id];  // (in the order of their ids)
    }
    i32 room = regs - loopValues(f, u.body, u.in, exact ? -1 : live[hi], indexed);
    if (rs) {
      while (K >= 2 && (i32)((K - 1) * rs) > room)
        K /= 2;
      if (K < 2)
        continue;
    } else if (exact && room < -2) {
      u32 shiftPhis = 0;
      for (Inst* p : u.H->insts)
        if (!p->dead && p->op == Op::Phi) {
          Inst* bk = p->args[u.lk];
          shiftPhis += bk && !bk->dead && bk->bb == u.H && bk->op == Op::Phi && bk != p;
        }
      if (shiftPhis < 3)
        continue;
      while (K > 4)
        K /= 2;
      while (K >= 2 && (ctc < K || (ctc % K) != 0))
        K /= 2;
      if (K < 2)
        continue;
    } else if (!exact && room < (regs < 8 ? -2 : 0) &&
               (!u.reuseTemps(K) || loopValues(f, u.body, u.in, -1, indexed) >= regs)) {
      continue;
    }
    bool doExact = exact && ctc >= K && !(ctc % K);
    if (!doExact && u.ops > UNROLL_BODY)
      continue;
    u.transform(K, room, doExact);
    f->cfgEpoch++;
    any = true;
  }
  return any;
}
