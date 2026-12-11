// rivr - lowering of switch terminators
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// A Switch becomes a binary search tree of compares over clusters of its
// cases: ranges of consecutive values with one target, and jump tables
// for dense runs. The clustering is the dynamic program of Kannan and
// Proebsting ("Correction to 'Producing Good Code for the Case
// Statement'", 1994, as in LLVM): the fewest clusters, where a run of
// clusters is a table when it holds enough cases densely. The tree tracks
// the bounds its compares establish, so leaves test only what is unknown.
#include "ir.h"
#include "fold.h"

namespace {

const u32 MIN_TABLE = 4;  // cases for a jump table
const u32 DENSITY = 10;   // percent of a table's entries that are cases

struct Cluster {
  i64 lo, hi;
  Block* to;        // range target, null for a table
  u32 first, last;  // table: the ranges it holds
};

struct Lower {
  IRModule& M;
  IRFunc* f;
  Inst* v = nullptr;
  Block* def = nullptr;
  Loc loc;
  Vec<Cluster> ranges, cls;
  Vec<Block*> made;
  // phi values of the switch block's targets, given again on new edges
  Vec<std::pair<Inst*, Inst*>> phiVals;

  Lower(IRModule& m, IRFunc* fn) : M(m), f(fn) {}

  Inst* make(Block* b, Op op, u8 ty, Inst* a = nullptr, Inst* c = nullptr) {
    Inst* i = M.A.make<Inst>();
    i->op = op;
    i->ty = ty;
    i->id = f->nextId++;
    i->bb = b;
    i->loc = loc;
    if (a)
      addArg(i, a);
    if (c)
      addArg(i, c);
    b->insts.push(i);
    return i;
  }
  Inst* k(Block* b, i64 x) {
    Inst* c = make(b, Op::Const, IT_W);
    c->imm = canonW(x, M.wordBits);
    return c;
  }
  Inst* offset(Block* b, i64 lo) { return lo ? make(b, Op::Add, IT_W, v, k(b, (i64)(0 - (u64)lo))) : v; }
  Block* block() {
    Block* b = M.A.make<Block>();
    b->sealed = b->reachable = true;
    made.push(b);
    return b;
  }
  void edge(Block* from, Block* to) {
    from->succs.push(to);
    to->preds.push(from);
    for (auto& pv : phiVals)
      if (pv.first->bb == to)
        addArg(pv.first, pv.second);
  }
  void br(Block* b, Block* to) {
    Inst* j = make(b, Op::Br, IT_VOID);
    j->tgt[0] = to;
    edge(b, to);
  }
  void condbr(Block* b, Inst* c, Block* t, Block* e) {
    Inst* j = make(b, Op::CondBr, IT_VOID, c);
    j->tgt[0] = t;
    j->tgt[1] = e;
    edge(b, t);
    edge(b, e);
  }

  // ranges i..j with n cases are a table: enough of them, densely (-Os/-Oz: denser)
  bool table(const Vec<Cluster>& r, u32 i, u32 j, u64 n) const {
    u32 minT = M.size ? 6 : MIN_TABLE, dens = M.size >= 2 ? 60 : M.size ? 50
                                                                        : DENSITY;
    u64 span = (u64)r[j].hi - (u64)r[i].lo;  // exact: hi >= lo
    return n >= minT && span < (u64)1 << 31 && (span + 1) * dens <= n * 100;
  }
  // the fewest clusters for the ranges: minimal partitions of each suffix
  void cluster() {
    u32 m = ranges.n;
    Vec<u32> best, end;
    best.resize(m + 1);
    end.resize(m + 1);
    for (u32 i = m; i-- > 0;) {
      best[i] = 1 + best[i + 1];
      end[i] = i;
      u64 n = ((u64)ranges[i].hi - (u64)ranges[i].lo) + 1;
      for (u32 j = i + 1; j < m; j++) {
        n += ((u64)ranges[j].hi - (u64)ranges[j].lo) + 1;
        if (table(ranges, i, j, n) && 1 + best[j + 1] < best[i]) {
          best[i] = 1 + best[j + 1];
          end[i] = j;
        }
      }
    }
    for (u32 i = 0; i < m; i = end[i] + 1) {
      if (end[i] == i) {
        cls.push(ranges[i]);
        continue;
      }
      cls.push(Cluster{ranges[i].lo, ranges[end[i]].hi, nullptr, i, end[i]});
    }
  }

  // b branches to cluster c's targets, v known within [lo, hi]
  void leaf(Block* b, const Cluster& c, i64 lo, i64 hi) {
    bool below = lo<c.lo, above = hi> c.hi;
    Block* to = c.to;
    if (!to)
      to = below || above ? block() : b;
    // v - c.lo: the range check's and the table's index
    Inst* d = nullptr;
    if (below || above) {
      Inst* x;
      if (c.lo == c.hi)
        x = make(b, Op::Eq, IT_W, v, k(b, c.lo));
      else if (!below)
        x = make(b, Op::LeS, IT_W, v, k(b, c.hi));
      else if (!above)
        x = make(b, Op::LeS, IT_W, k(b, c.lo), v);
      else
        x = make(b, Op::LeU, IT_W, d = offset(b, c.lo), k(b, (i64)((u64)c.hi - (u64)c.lo)));
      condbr(b, x, to, def);
    } else if (c.to) {
      br(b, to);
    }
    if (c.to)
      return;
    // the table's index is v - lo, every entry a case's target or the default
    make(to, Op::JumpTable, IT_VOID, d ? d : offset(to, c.lo));
    u32 r = c.first;
    for (i64 x = c.lo;; x++) {
      while (ranges[r].hi < x)
        r++;
      edge(to, ranges[r].lo <= x ? ranges[r].to : def);
      if (x == c.hi)
        break;
    }
  }
  // clusters i..j, v within [lo, hi]: split at the middle one
  void tree(Block* b, u32 i, u32 j, i64 lo, i64 hi) {
    if (i == j) {
      leaf(b, cls[i], lo, hi);
      return;
    }
    u32 mid = (i + j + 1) / 2;
    i64 pivot = cls[mid].lo;
    Block *l = block(), *r = block();
    condbr(b, make(b, Op::LtS, IT_W, v, k(b, pivot)), l, r);
    tree(l, i, mid - 1, lo, pivot - 1);
    tree(r, mid, j, pivot, hi);
  }

  void run(Block* b, Inst* t) {
    v = t->args[0];
    def = b->succs[0];
    loc = t->loc;
    ranges.clear();
    cls.clear();
    made.clear();
    phiVals.clear();
    for (u32 x = 1; x < t->args.n; x++)
      if (b->succs[x] != def)
        ranges.push(Cluster{t->args[x]->imm, t->args[x]->imm, b->succs[x], 0, 0});
    msort(ranges, [](const Cluster& a, const Cluster& c) { return a.lo < c.lo; });
    u32 n = 0;
    for (Cluster& c : ranges)
      if (n && ranges[n - 1].to == c.to && (u64)ranges[n - 1].hi + 1 == (u64)c.lo)
        ranges[n - 1].hi = c.hi;
      else
        ranges[n++] = c;
    ranges.resize(n);
    // the edges from b go, their phi values come again on the new ones
    Vec<Block*> ss;
    for (Block* s : b->succs) {
      bool seen = false;
      for (Block* x : ss)
        seen |= x == s;
      if (seen)
        continue;
      ss.push(s);
      u32 pk = 0;
      while (s->preds[pk] != b)
        pk++;
      for (Inst* p : s->insts)
        if (!p->dead && p->op == Op::Phi)
          phiVals.push(std::make_pair(p, p->args[pk]));
    }
    for (Block* s : ss)
      while (true) {
        bool any = false;
        for (Block* p : s->preds)
          any |= p == b;
        if (!any)
          break;
        removeEdge(f, b, s);
      }
    for (Inst* a : t->args)
      removeUser(a, t);
    t->args.clear();
    t->dead = true;
    irEpoch++;
    b->insts.pop();
    i64 lo = canonW((i64)(1ull << (M.wordBits - 1)), M.wordBits), hi = canonW((i64)((1ull << (M.wordBits - 1)) - 1), M.wordBits);
    if (!ranges.n)
      br(b, def);
    else {
      cluster();
      tree(b, 0, cls.n - 1, lo, hi);
    }
    // the new blocks follow b
    u32 at = 0;
    while (f->blocks[at] != b)
      at++;
    for (u32 x = 0; x < made.n; x++)
      f->blocks.insert(at + 1 + x, made[x]);
    f->cfgEpoch++;
  }
};

}  // namespace

void lowerSwitches(IRModule& m, IRFunc* f) {
  Lower l(m, f);
  Vec<Block*> blocks;
  for (Block* b : f->blocks)
    blocks.push(b);
  for (Block* b : blocks) {
    Inst* t = b->term();
    if (t && t->op == Op::Switch)
      l.run(b, t);
  }
  for (u32 x = 0; x < f->blocks.n; x++)
    f->blocks[x]->id = x;
}
