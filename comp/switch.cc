// rivr - lowering of switch terminators
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// A Switch becomes a binary search tree of compares over clusters of its
// cases: ranges of consecutive values with one target, and jump tables
// for dense runs. The clustering is the dynamic program of Kannan and
// Proebsting ("Correction to 'Producing Good Code for the Case
// Statement'", 1994): the fewest clusters, where a run of
// clusters is a table when it holds enough cases densely, a range of
// values counted as the two compares a tree takes for it. The tree tracks
// the bounds its compares establish, so leaves test only what is unknown.
#include "ir.h"
#include "fold.h"
#include "simplify.h"

namespace {

const u32 MIN_TABLE = 4;     // compares a jump table replaces at least,
const u32 DENSITY = 10;      // in percent of its entries
const u32 MAX_VALTAB = 256;  // max entries in a .rodata value table
const u32 CHAIN = 3;         // clusters tested in turn, not split

struct Cluster {
  i64 lo, hi;
  Block* to;        // range target, null for a table
  u32 first, last;  // table: the ranges it holds
};

struct Lower {
  IRModule& M;
  IRFunc* f;
  Inst* v = nullptr;
  u32 bits = 0;                           // 32: compares of v's low 32 bits, else words
  Block* from = nullptr;                  // the block the switch ends
  Block *def = nullptr, *miss = nullptr;  // the default; where a cluster's test goes when it fails
  Loc loc;
  Vec<Cluster> ranges, cls;
  Vec<u64> clsW;
  bool usePgo = false;
  u32 padding = 0;  // extra copies of the final default entry
  Vec<Block*> made;
  // phi values of the switch block's targets, given again on new edges: a
  // target's follow each other, from phiAt[its id] - 1 on
  Vec<Pair<Inst*, Inst*>> phiVals;
  Vec<u32> phiAt;
  // the predecessors of join by their id
  Block* join = nullptr;
  Vec<u32> joinPred;

  Lower(IRModule& m, IRFunc* fn) : M(m), f(fn) {}

  Inst* make(Block* b, Op op, u8 ty, Inst* a = nullptr, Inst* c = nullptr) {
    return f->emitEnd(b, op, ty, loc, a, c);
  }
  Inst* k(Block* b, i64 x) { return f->emitConstEnd(b, canonW(x, M.wordBits), IT_W, loc); }
  Inst* offset(Block* b, i64 lo) { return lo ? make(b, Op::Add, IT_W, v, k(b, (i64)(0 - (u64)lo))) : v; }
  Inst* cmp(Block* b, Op op, Inst* a, Inst* c) {
    Inst* x = make(b, op, IT_W, a, c);
    x->imm = bits;
    return x;
  }
  RIVR_NOINLINE Block* block() {
    Block* b = f->newBlock(from, true, false);
    b->id = phiAt.n;
    phiAt.push(0u);
    made.push(b);
    return b;
  }
  RIVR_NOINLINE void edge(Block* from, Block* to) {
    irAddEdge(from, to);
    if (u32 q = phiAt[to->id])
      for (q--; q < phiVals.n && phiVals[q].first->bb == to; q++)
        addArg(phiVals[q].first, phiVals[q].second);
  }
  void br(Block* b, Block* to) {
    Inst* j = make(b, Op::Br, IT_VOID);
    j->tgt[0] = to;
    edge(b, to);
  }
  RIVR_NOINLINE void condbr(Block* b, Inst* c, Block* t, Block* e) {
    Inst* j = make(b, Op::CondBr, IT_VOID, c);
    j->tgt[0] = t;
    j->tgt[1] = e;
    edge(b, t);
    edge(b, e);
  }

  // 3+ cases all targeting one non-default block within wordBits -> bit test;
  // same (cluster's): by range the last of the run of ranges with its target
  RIVR_NOINLINE bool bitTest(const Vec<Cluster>& r, u32 i, u32 j, u64 n, const Vec<u32>* same = nullptr) const {
    if (n < 3 || j <= i || (u64)r[j].hi - (u64)r[i].lo >= M.wordBits)
      return false;
    Block* t = r[i].to;
    if (!t || t == def)
      return false;
    if (same)
      return j <= (*same)[i];
    for (u32 q = i + 1; q <= j; q++)
      if (r[q].to != t)
        return false;
    return true;
  }
  // a table: enough cases, densely (-Os/-Oz: denser), over less than 2^31 values
  u32 density() const { return M.size >= 2 ? 60 : M.size ? 50
                                                         : DENSITY; }
  u32 minTable() const { return M.size ? 6 : MIN_TABLE; }
  // the fewest clusters for the ranges: minimal partitions of each suffix.
  // With cases(j) those of ranges 0..j, ranges i..j are dense enough where
  // 100 cases(j) - D hi(j) >= 100 cases(i - 1) - D (lo(i) - 1): a tree over
  // the last ranges in the order of the left side finds the best j of all
  // that reach the right side, O(m log m)
  RIVR_NOINLINE void cluster() {
    u32 m = ranges.n;
    struct Last {
      u32 best = ~0u, j = ~0u;
      bool operator<(const Last& o) const { return best < o.best || (best == o.best && j < o.j); }
    };
    Vec<u32> best, end, same, order, rank;
    Vec<u64> rest;  // compares for ranges i..m-1: one for a value, else two
    Vec<Last> tree;
    best.resize(m + 1);
    end.resize(m + 1);
    same.resize(m + 1);
    rest.resize(m + 1);
    rank.resize(m);
    tree.resize(2 * m);
    for (u32 i = m; i-- > 0;) {
      rest[i] = rest[i + 1] + std::min<u64>((u64)ranges[i].hi - (u64)ranges[i].lo, 1) + 1;
      same[i] = i + 1 < m && ranges[i + 1].to == ranges[i].to ? same[i + 1] : i;
    }
    // computed on use: Vec<__int128> exceeds malloc alignment with a 64-bit max_align_t
    auto key = [&](u32 j) { return (__int128)(rest[0] - rest[j + 1]) * 100 - (__int128)ranges[j].hi * density(); };
    for (u32 j = 0; j < m; j++)
      order.push(j);
    msort(order, [&](u32 a, u32 b) { return key(a) < key(b); });
    for (u32 k = 0; k < m; k++)
      rank[order[k]] = k;
    auto set = [&](u32 j, Last l) {
      u32 k = rank[j] + m;
      for (tree[k] = l; k > 1; k /= 2)
        tree[k / 2] = std::min(tree[k], tree[k ^ 1]);
    };
    // last ranges in the tree: from in on, below out
    u32 in = m, out = m;
    for (u32 i = m; i-- > 0;) {
      best[i] = 1 + best[i + 1];
      end[i] = i;
      Last l;
      auto cases = [&](u32 j) { return rest[i] - rest[j + 1]; };
      auto span = [&](u32 j) { return (u64)ranges[j].hi - (u64)ranges[i].lo; };
      for (; in > i + 1 && cases(in - 1) >= minTable(); in--)
        set(in - 1, Last{best[in], in - 1});
      for (; out > in && span(out - 1) >= (u64)1 << 31; out--)
        set(out - 1, Last());
      __int128 from = (__int128)(rest[0] - rest[i]) * 100 - ((__int128)ranges[i].lo - 1) * density();
      u32 lo = 0, hi = m;
      while (lo < hi) {
        u32 mid = (lo + hi) / 2;
        if (key(order[mid]) < from)
          lo = mid + 1;
        else
          hi = mid;
      }
      for (u32 a = lo + m, b = 2 * m; a < b; a /= 2, b /= 2) {
        if (a & 1)
          l = std::min(l, tree[a++]);
        if (b & 1)
          l = std::min(l, tree[--b]);
      }
      for (u32 j = i + 1; j <= same[i] && span(j) < M.wordBits; j++)
        if (bitTest(ranges, i, j, cases(j), &same))
          l = std::min(l, Last{best[j + 1], j});
      if (l.j != ~0u && 1 + l.best < best[i]) {
        best[i] = 1 + l.best;
        end[i] = l.j;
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

  // pure block: only dead insts, Const, DbgValue, Phi, and its terminator
  RIVR_NOINLINE static bool pureBlock(Block* b) {
    Inst* t = b->term();
    if (!t)
      return false;
    for (Inst* i : b->insts)
      if (!i->dead && i != t && i->op != Op::Const && i->op != Op::DbgValue && i->op != Op::Phi)
        return false;
    return true;
  }
  RIVR_NOINLINE static bool retConst(Block* b, i64& val) {
    if (!pureBlock(b))
      return false;
    Inst* t = b->term();
    if (t->op != Op::Ret || t->imm || t->args.n != 1 || t->args[0]->op != Op::Const || t->args[0]->ty != IT_W)
      return false;
    val = t->args[0]->imm;
    return true;
  }
  // constant values block T supplies to each live phi of join block J
  RIVR_NOINLINE bool joinConsts(Block* T, Block* J, const Vec<Inst*>& phis, Vec<i64>& out) {
    out.clear();
    if (T == J) {
      for (Inst* p : phis) {
        Inst* v = nullptr;
        if (u32 q = phiAt[J->id])
          for (q--; q < phiVals.n && phiVals[q].first->bb == J && !v; q++)
            if (phiVals[q].first == p)
              v = phiVals[q].second;
        if (!v || v->op != Op::Const || v->ty != IT_W)
          return false;
        out.push(v->imm);
      }
      return true;
    }
    if (!pureBlock(T))
      return false;
    Inst* t = T->term();
    if (t->op != Op::Br || t->tgt[0] != J)
      return false;
    if (join != J) {
      join = J;
      joinPred.resize(phiAt.n);
      for (u32 k = 0; k < J->preds.n; k++)
        joinPred[J->preds[k]->id] = k;
    }
    u32 pk = joinPred[T->id];
    for (Inst* p : phis) {
      Inst* v = p->args[pk];
      if (!v || v->op != Op::Const || v->ty != IT_W)
        return false;
      out.push(v->imm);
    }
    return true;
  }
  // emit a compact .rodata table for vals[0..span-1] and load table[idx] in to
  RIVR_NOINLINE Inst* emitValueLoad(Block* to, Inst* idx, const Vec<i64>& vals) {
    u32 W = M.wordBits;
    bool u8ok = true, s8ok = true, u16ok = true, s16ok = true, u32ok = true, s32ok = true;
    for (i64 raw : vals) {
      i64 v = canonW(raw, W);
      u64 u = (u64)v;
      u8ok &= u <= 0xffull;
      s8ok &= v >= -128 && v <= 127;
      u16ok &= u <= 0xffffull;
      s16ok &= v >= -32768 && v <= 32767;
      u32ok &= u <= 0xffffffffull;
      s32ok &= v >= INT32_MIN && v <= INT32_MAX;
    }
    u32 elemSize = 8;
    bool isSigned = false;
    if (u8ok) {
      elemSize = 1;
      isSigned = false;
    } else if (s8ok) {
      elemSize = 1;
      isSigned = true;
    } else if (W <= 16) {
      elemSize = 2;
      isSigned = false;
    } else if (u16ok) {
      elemSize = 2;
      isSigned = false;
    } else if (s16ok) {
      elemSize = 2;
      isSigned = true;
    } else if (W <= 32) {
      elemSize = 4;
      isSigned = false;
    } else if (u32ok) {
      elemSize = 4;
      isSigned = false;
    } else if (s32ok) {
      elemSize = 4;
      isSigned = true;
    }
    u32 gi = M.globals.n;
    Global& g = M.globals.add();
    if (M.escapes.n)
      M.escapes.push((u8)0);
    g.name = strtab.internf(".Lswt.%u", gi);
    g.sect = Global::RODATA;
    g.align = elemSize;
    for (i64 raw : vals) {
      u64 u = (u64)canonW(raw, W);
      for (u32 k = 0; k < elemSize; k++) {
        u32 sh = (M.bigEndian ? elemSize - 1 - k : k) * 8;
        g.data.push((u8)(u >> sh));
      }
    }
    g.size = g.data.n;
    Inst* off = idx;
    if (elemSize > 1)
      off = make(to, Op::Shl, IT_W, idx, k(to, elemSize == 2 ? 1 : elemSize == 4 ? 2
                                                                                 : 3));
    Inst* tab = make(to, Op::Global, IT_W);
    tab->imm = gi;
    Inst* addr = make(to, Op::Add, IT_W, tab, off);
    Inst* ld = make(to, Op::Load, IT_W, addr);
    ld->size = (u8)elemSize;
    ld->sign = isSigned;
    return ld;
  }
  // lower dense constant-result switch cluster to .rodata value table(s)
  RIVR_NOINLINE bool valueTable(Block* to, const Cluster& c, Inst* idx) {
    if (!M.level)
      return false;
    u64 span64 = (u64)c.hi - (u64)c.lo + 1;
    if (span64 < MIN_TABLE || span64 > MAX_VALTAB)
      return false;
    u32 span = (u32)span64;
    bool hasGaps = false;
    {
      u64 covered = 0;
      for (u32 r = c.first; r <= c.last; r++)
        covered += ((u64)ranges[r].hi - (u64)ranges[r].lo) + 1;
      hasGaps = covered < span64;
    }
    // Case A: every case block (and def if gaps exist) returns an IT_W constant
    if (f->retTy == IT_W && !f->sret) {
      i64 defVal = 0;
      bool ok = !hasGaps || retConst(def, defVal);
      Vec<i64> rvals;
      for (u32 r = c.first; ok && r <= c.last; r++) {
        i64 rv = 0;
        if (!retConst(ranges[r].to, rv))
          ok = false;
        else
          rvals.push(rv);
      }
      if (ok) {
        Vec<i64> vals;
        vals.resize(span);
        u32 r = c.first;
        for (u32 i = 0; i < span; i++) {
          i64 x = c.lo + (i64)i;
          while (ranges[r].hi < x)
            r++;
          vals[i] = ranges[r].lo <= x ? rvals[r - c.first] : defVal;
        }
        Inst* ld = emitValueLoad(to, idx, vals);
        make(to, Op::Ret, IT_VOID, ld);
        return true;
      }
    }
    // Case B: every case block jumps to the same join block J, feeding IT_W constants to J's phis
    Block* J = nullptr;
    for (u32 r = c.first; r <= c.last; r++) {
      Block* T = ranges[r].to;
      if (pureBlock(T) && T->term()->op == Op::Br) {
        J = T->term()->tgt[0];
        break;
      }
    }
    if (!J)
      return false;
    Vec<Inst*> phis;
    for (Inst* p : J->insts)
      if (!p->dead && p->op == Op::Phi) {
        if (p->ty != IT_W)
          return false;
        phis.push(p);
      }
    if (!phis.n || phis.n > 2)
      return false;
    Vec<i64> defVals;
    if (hasGaps && !joinConsts(def, J, phis, defVals))
      return false;
    u32 nr = c.last - c.first + 1;
    Vec<i64> rvals, tmp;
    rvals.resize(nr * phis.n);
    for (u32 r = c.first; r <= c.last; r++) {
      if (!joinConsts(ranges[r].to, J, phis, tmp))
        return false;
      for (u32 m = 0; m < phis.n; m++)
        rvals[(r - c.first) * phis.n + m] = tmp[m];
    }
    Vec<Inst*> loads;
    Vec<i64> vals;
    vals.resize(span);
    for (u32 m = 0; m < phis.n; m++) {
      u32 r = c.first;
      for (u32 i = 0; i < span; i++) {
        i64 x = c.lo + (i64)i;
        while (ranges[r].hi < x)
          r++;
        vals[i] = ranges[r].lo <= x ? rvals[(r - c.first) * phis.n + m] : defVals[m];
      }
      loads.push(emitValueLoad(to, idx, vals));
    }
    Inst* j = make(to, Op::Br, IT_VOID);
    j->tgt[0] = J;
    irAddEdge(to, J);
    for (u32 m = 0; m < phis.n; m++)
      addArg(phis[m], loads[m]);
    return true;
  }

  // b branches to cluster c's targets, v known within [lo, hi]; to miss
  // when v is not in the cluster
  RIVR_NOINLINE void leaf(Block* b, const Cluster& c, i64 lo, i64 hi) {
    bool below = lo<c.lo, above = hi> c.hi;
    Block* to = c.to;
    if (!to)
      to = below || above ? block() : b;
    // v - c.lo: the range check's and the table's index
    Inst* d = nullptr;
    if (below || above) {
      Inst* x;
      if (c.lo == c.hi)
        x = cmp(b, Op::Eq, v, k(b, c.lo));
      else if (!below)
        x = cmp(b, Op::LeS, v, k(b, c.hi));
      else if (!above)
        x = cmp(b, Op::LeS, k(b, c.lo), v);
      else {
        Inst* _h0 = k(b, (i64)((u64)c.hi - (u64)c.lo));
        x = cmp(b, Op::LeU, d = offset(b, c.lo), _h0);
      }
      condbr(b, x, to, miss);
    } else if (c.to) {
      br(b, to);
    }
    if (c.to)
      return;
    Inst* idx = d ? d : offset(to, c.lo);
    if ((u64)c.hi - (u64)c.lo < M.wordBits) {
      Block* t = ranges[c.first].to;
      bool single = t && t != def;
      for (u32 r = c.first + 1; single && r <= c.last; r++)
        single = ranges[r].to == t;
      if (single) {
        u64 mask = 0;
        for (u32 r = c.first; r <= c.last; r++)
          for (i64 x = ranges[r].lo;; x++) {
            mask |= 1ull << ((u64)x - (u64)c.lo);
            if (x == ranges[r].hi)
              break;
          }
        Inst* _h1 = k(to, 1);
        Inst* bit = make(to, Op::And, IT_W, make(to, Op::ShrL, IT_W, k(to, (i64)mask), idx), _h1);
        condbr(to, bit, t, def);
        return;
      }
    }
    if (valueTable(to, c, idx))
      return;
    // the table's index is v - lo, every entry a case's target or the default
    make(to, Op::JumpTable, IT_VOID, idx)->imm = padding;
    u32 r = c.first;
    for (i64 x = c.lo;; x++) {
      while (ranges[r].hi < x)
        r++;
      edge(to, ranges[r].lo <= x ? ranges[r].to : def);
      if (x == c.hi - padding)
        break;
    }
  }
  // clusters i..j, v within [lo, hi]: up to CHAIN are tested in turn: a value outside a few sparse cases
  // misses every test, which a branch predictor learns, where a split by
  // order follows the data. More are split at the middle one
  RIVR_NOINLINE void tree(Block* b, u32 i, u32 j, i64 lo, i64 hi) {
    if (j - i < CHAIN) {
      for (u32 c = i;; c++) {
        bool last = c == j || (lo >= cls[c].lo && hi <= cls[c].hi);
        Block* next = last ? def : block();
        miss = next;
        leaf(b, cls[c], lo, hi);
        miss = def;
        if (last)
          return;
        // past a cluster that starts the range, v is above it
        if (lo == cls[c].lo)
          lo = cls[c].hi + 1;
        b = next;
      }
    }
    u32 mid = (i + j + 1) / 2;
    if (clsW.n) {
      u64 total = 0;
      for (u32 c = i; c <= j; c++)
        total += clsW[c];
      if (total) {
        u64 left = 0, bestDiff = ~0ull;
        u32 bestMid = mid;
        for (u32 c = i + 1; c <= j; c++) {
          left += clsW[c - 1];
          u64 right = total - left;
          u64 diff = left > right ? left - right : right - left;
          if (diff < bestDiff) {
            bestDiff = diff;
            bestMid = c;
          }
        }
        mid = bestMid;
      }
    }
    i64 pivot = cls[mid].lo;
    Block *l = block(), *r = block();
    condbr(b, cmp(b, Op::LtS, v, k(b, pivot)), l, r);
    tree(l, i, mid - 1, lo, pivot - 1);
    tree(r, mid, j, pivot, hi);
  }

  RIVR_NOINLINE void run(Block* b, Inst* t) {
    v = t->args[0];
    bool sole = irSoleUser(v) == t;
    from = b;
    def = miss = b->succs[0];
    loc = t->loc;
    ranges.clear();
    padding = 0;
    cls.clear();
    made.clear();
    phiVals.clear();
    u64 zero = knownZeroBits(v, M.wordBits);
    for (u32 x = 1; x < t->args.n; x++) {
      if (t->args[x]->op != Op::Const)
        fatal("internal: switch case operand is not Const");
      if (b->succs[x] != def && !((u64)t->args[x]->imm & zero))
        ranges.push(Cluster{t->args[x]->imm, t->args[x]->imm, b->succs[x], 0, 0});
    }
    u32 cases = ranges.n;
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
      if (phiAt[s->id])
        continue;
      ss.push(s);
      phiAt[s->id] = phiVals.n + 1;
      u32 pk = 0;
      while (s->preds[pk] != b)
        pk++;
      for (Inst* p : s->insts)
        if (!p->dead && p->op == Op::Phi)
          phiVals.push(makePair(p, p->args[pk]));
    }
    removeOutEdges(f, b);
    u64 known = (u64)t->imm;
    dropArgs(t);
    t->dead = true;
    irEpoch++;
    b->insts.pop();
    i64 lo = canonW((i64)(1ull << (M.wordBits - 1)), M.wordBits), hi = canonW((i64)((1ull << (M.wordBits - 1)) - 1), M.wordBits);
    if (!ranges.n)
      br(b, def);
    else {
      cluster();
      clsW.clear();
      if (usePgo) {
        clsW.reserve(cls.n);
        for (const Cluster& c : cls) {
          u64 w = 0;
          if (c.to) {
            if (c.to->id < f->pgoCounts.n)
              w = f->pgoCounts[c.to->id];
          } else {
            for (u32 r = c.first; r <= c.last; r++)
              if (ranges[r].to->id < f->pgoCounts.n)
                w += f->pgoCounts[ranges[r].to->id];
          }
          clsW.push(w);
        }
      }
      // the tree starts from what is known of the value
      u64 top = known ? known - 1 : ~knownZeroBits(v, M.wordBits) & lowMask(v->zeroAbove ? v->zeroAbove : M.wordBits);
      if (v->ty == IT_W && top <= (u64)hi) {
        lo = 0;
        hi = (i64)top;
      }
      // Cover a bounded index with a dense table instead of a range check.
      if (M.level >= 2 && !M.size && cls.n == 1 && !cls[0].to && cls[0].lo == 0 && !lo) {
        Cluster& c = cls[0];
        if (hi < MAX_VALTAB && hi > c.hi && (u64)hi + 1 <= 2ull * cases && !bitTest(ranges, c.first, c.last, cases)) {
          padding = (u32)(hi - c.hi - 1);
          ranges.push(Cluster{c.hi + 1, hi, def, 0, 0});
          c.hi = hi;
          c.last++;
        }
      }
      // an int extended for the switch alone is compared as it is, but for
      // a table, whose index needs the word
      bool tables = false;
      for (const Cluster& c : cls)
        tables |= !c.to;
      bits = 0;
      if (M.wordBits == 64 && (M.features & FT_CMP32) && sole && !tables && v->op == Op::SExt && v->imm == 32 &&
          ranges[0].lo >= INT32_MIN && ranges.back().hi <= INT32_MAX) {
        bits = 32;
        v = v->args[0];
      }
      tree(b, 0, cls.n - 1, lo, hi);
    }
    for (Block* s : ss)
      phiAt[s->id] = 0;
    join = nullptr;
    f->cfgEpoch++;
  }
};

}  // namespace

void lowerSwitches(IRModule& m, IRFunc* f) {
  Lower l(m, f);
  bool any = false;
  for (u32 x = 0; x < f->blocks.n; x++) {
    Inst* t = f->blocks[x]->term();
    f->blocks[x]->id = x;
    any |= t && t->op == Op::Switch;
  }
  if (!any)
    return;
  l.usePgo = m.hasPgo && f->pgoCounts.n == f->blocks.n;
  l.phiAt.assign(f->blocks.n, 0);
  Vec<Block*> blocks;
  for (Block* b : f->blocks) {
    blocks.push(b);
    Inst* t = b->term();
    if (!t || t->op != Op::Switch)
      continue;
    // the new blocks follow b
    l.run(b, t);
    for (Block* n : l.made)
      blocks.push(n);
  }
  f->blocks = std::move(blocks);
  for (u32 x = 0; x < f->blocks.n; x++)
    f->blocks[x]->id = x;
}
