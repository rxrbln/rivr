// rivr - target independent linear scan register allocation
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Instruction i has use position 2i and def position 2i+1. Each vreg gets an
// interval of live ranges with holes, from block liveness (Wimmer and Franz:
// "Linear Scan Register Allocation on SSA Form"), without splitting: a vreg
// lives in one register or in its spill slot. Physical registers used for
// calling convention moves and clobbered by calls form fixed ranges. Copies
// make their operands prefer the same register, spill choice weighs uses by
// loop depth. Spilled vregs are accessed through reserved scratch registers;
// a vreg whose only definition loads a constant is rematerialized instead
// (Briggs, Cooper and Torczon 1992): no slot, the load again at each use,
// so it costs a quarter of its weight to spill. Targets with few registers
// allocate a class's scratch registers too: its spilled vregs are rewritten
// into short-lived temporaries and the scan runs again (spill everywhere,
// iterated: Chaitin 1982, Poletto and Sarkar 1999), the scratch registers
// reserved only if a temporary cannot get a register. They also restrict
// vregs to a subset of their class (byte registers of i386). Classes may
// share registers (x86 xmm, AArch64 v: floats and vectors); the spill hooks
// get the vreg's class, slots its size (vectors: the unit's width).
#include <algorithm>
#include <cmath>
#include "codegen/cfg.h"
#include "codegen/frame.h"
#include "codegen/spill.h"
#include "codegen/target.h"

namespace {

const u32 NONE = UINT32_MAX;

template <class Less>
static inline u32 lowerBoundIdx(u32 lo, u32 hi, Less&& less) {
  while (lo < hi) {
    u32 mid = lo + ((hi - lo) >> 1);
    if (less(mid))
      lo = mid + 1;
    else
      hi = mid;
  }
  return lo;
}

struct Range {
  u32 s, e;
};

static RIVR_NOINLINE void sortRanges(Range* p, u32 m) {
  // liveness pushes ranges in reverse block/inst order, so descending is common
  if (p[0].s > p[m - 1].s)
    for (u32 lo = 0, hi = m - 1; lo < hi; lo++, hi--)
      std::swap(p[lo], p[hi]);
  if (m <= 32) {
    for (u32 i = 1; i < m; i++) {
      Range x = p[i];
      if (x.s >= p[i - 1].s)
        continue;
      u32 j = i;
      while (j && p[j - 1].s > x.s) {
        p[j] = p[j - 1];
        j--;
      }
      p[j] = x;
    }
    return;
  }
  bool sorted = true;
  for (u32 i = 1; i < m; i++)
    if (p[i].s < p[i - 1].s) {
      sorted = false;
      break;
    }
  if (!sorted)
    msortBytes(
        p, m, sizeof(Range),
        [](const void* x, const void* y, void*) -> bool { return ((const Range*)x)->s < ((const Range*)y)->s; },
        nullptr);
}

// sorted, disjoint ranges
struct Ranges {
  static constexpr bool relocatable = true;
  Range inl[2];
  u32 n = 0;
  Vec<Range> ext;
  const Range* data() const { return ext.n ? ext.p : inl; }
  Range* data() { return ext.n ? ext.p : inl; }
  const Range& operator[](u32 i) const { return data()[i]; }
  Range& operator[](u32 i) { return data()[i]; }
  RIVR_NOINLINE void clear() {
    n = 0;
    ext.clear();
  }
  RIVR_NOINLINE void trim(u32 maxBytes = 4096) {
    n = 0;
    if ((size_t)ext.cap * sizeof(Range) > maxBytes)
      ext.reset();
    else
      ext.clear();
  }
  [[gnu::noinline]] void push(Range x) {
    if (!ext.n) {
      if (n < 2) {
        inl[n++] = x;
        return;
      }
      ext.reserve(4);
      ext.push(inl[0]);
      ext.push(inl[1]);
    }
    ext.push(x);
    n = ext.n;
  }
  [[gnu::noinline]] void finish() {
    if (n <= 1)
      return;
    if (!ext.n) {
      if (inl[1].s < inl[0].s) {
        Range tmp = inl[0];
        inl[0] = inl[1];
        inl[1] = tmp;
      }
      if (inl[1].s <= inl[0].e + 1) {
        if (inl[1].e > inl[0].e)
          inl[0].e = inl[1].e;
        n = 1;
      }
      return;
    }
    Range* p = ext.p;
    u32 m = ext.n;
    sortRanges(p, m);
    u32 k = 0;
    for (u32 i = 0; i < m; i++) {
      if (k && p[i].s <= p[k - 1].e + 1) {
        if (p[i].e > p[k - 1].e)
          p[k - 1].e = p[i].e;
      } else
        p[k++] = p[i];
    }
    if (k <= 2) {
      for (u32 i = 0; i < k; i++)
        inl[i] = p[i];
      ext.clear();
      n = k;
    } else {
      ext.n = k;
      n = k;
    }
  }
  u32 start() const { return data()[0].s; }
  u32 end() const { return data()[n - 1].e; }
  [[gnu::noinline]] bool covers(u32 p) const {
    const Range* rp = data();
    u32 lo = lowerBoundIdx(0, n, [&](u32 m) { return rp[m].e < p; });
    return lo < n && rp[lo].s <= p;
  }
  bool coversFrom(u32 p, u32& cur) const {
    const Range* rp = data();
    while (cur < n && rp[cur].e < p)
      cur++;
    return cur < n && rp[cur].s <= p;
  }
  // the end of the last range before p, 0 if none, advancing cur monotonically
  u32 endBeforeFrom(u32 p, u32& cur) const {
    const Range* rp = data();
    while (cur < n && rp[cur].e < p)
      cur++;
    return cur ? rp[cur - 1].e : 0;
  }
  // first position both cover, NONE if disjoint
  [[gnu::noinline]] u32 intersect(const Ranges& o) const {
    const Range *rp = data(), *op = o.data();
    if (!n || !o.n || rp[n - 1].e < op[0].s || op[o.n - 1].e < rp[0].s)
      return NONE;
    // far fewer ranges on one side: each of them searched in the other
    if (n > 16 * (u64)o.n || o.n > 16 * (u64)n) {
      const Ranges &few = n < o.n ? *this : o, &many = n < o.n ? o : *this;
      const Range *fp = few.data(), *mp = many.data();
      for (u32 i = 0, j = 0; i < few.n; i++) {
        j = lowerBoundIdx(j, many.n, [&](u32 m) { return mp[m].e < fp[i].s; });
        if (j == many.n)
          break;
        if (mp[j].s <= fp[i].e)
          return fp[i].s > mp[j].s ? fp[i].s : mp[j].s;
      }
      return NONE;
    }
    u32 i = 0, j = 0;
    if (o.n > 8 && op[0].e < rp[0].s)
      j = lowerBoundIdx(0, o.n, [&](u32 m) { return op[m].e < rp[0].s; });
    else if (n > 8 && rp[0].e < op[0].s)
      i = lowerBoundIdx(0, n, [&](u32 m) { return rp[m].e < op[0].s; });
    while (i < n && j < o.n) {
      const Range &a = rp[i], &b = op[j];
      if (a.e < b.s)
        i++;
      else if (b.e < a.s)
        j++;
      else
        return a.s > b.s ? a.s : b.s;
    }
    return NONE;
  }
  // first position both cover from o[cur] onward (below limit), advancing cur past ranges ending before r[0].s
  RIVR_NOINLINE u32 intersectFrom(const Ranges& o, u32& cur, u32 limit = NONE) const {
    u32 on = o.n;
    if (cur >= on)
      return NONE;
    const Range *rp = data(), *op = o.data();
    Range b = op[cur];
    u32 s0 = rp[0].s;
    if (b.e >= s0) {
      if (rp[n - 1].e < b.s || b.s >= limit)
        return NONE;
      if (b.s <= rp[0].e) {
        u32 hit = s0 > b.s ? s0 : b.s;
        return hit < limit ? hit : NONE;
      }
    }
    return intersectFromSlow(o, cur, limit);
  }
  [[gnu::noinline]] u32 intersectFromSlow(const Ranges& o, u32& cur, u32 limit = NONE) const {
    const Range *rp = data(), *op = o.data();
    u32 s0 = rp[0].s, on = o.n;
    if (cur < on && op[cur].e < s0) {
      if (on - cur > 8)
        cur = lowerBoundIdx(cur, on, [&](u32 m) { return op[m].e < s0; });
      else
        while (cur < on && op[cur].e < s0)
          cur++;
    }
    if (cur >= on || rp[n - 1].e < op[cur].s || op[cur].s >= limit)
      return NONE;
    if (op[cur].s <= rp[0].e) {
      u32 hit = s0 > op[cur].s ? s0 : op[cur].s;
      return hit < limit ? hit : NONE;
    }
    u32 i = 1, j = cur, rn = n;
    while (i < rn && j < on) {
      const Range &a = rp[i], &b = op[j];
      if (a.s >= limit || b.s >= limit)
        return NONE;
      if (a.e < b.s)
        i++;
      else if (b.e < a.s)
        j++;
      else
        return a.s > b.s ? a.s : b.s;
    }
    return NONE;
  }
};

}  // namespace

// loopDepth is defined in codegen/cfg.cc

namespace {

// state of the iterated spill everywhere rewriting
struct Split {
  Vec<i32> home;    // by vreg: its stack slot once rewritten into temporaries
  Vec<u8> temp;     // by vreg: a temporary of spill code
  Vec<u8> isHome;   // by slot: a home slot, accessed by placeholder spill code
  Vec<i32> within;  // by vreg: the header of the loop a loop temporary holds it in, -1 none
  Vec<u8> outer;    // by vreg: lives outside a region of shrinkWrapSplit, its clone within

  Vec<Pair<u32, double>> retry;  // vreg, minimum spill weight after freeing a register in its loop header
  u32 rounds = 0;
  u8 noTemps[RC_COUNT] = {};
};

struct RegallocScratch {
  Vec<u32> uses, us, ds;
  Vec<u8> over;
  Split sp;
};
static thread_local RegallocScratch rsc;

// removes instructions whose defs are all vregs no other instruction reads,
// like address arithmetic that selection folded into its loads; stores,
// calls, branches, volatile accesses and anything defining physical registers stay
bool deadDefs(MFunc& f, Target& T) {
  u32 nb = f.blocks.n, nv = f.nvregs - VREG0;
  Vec<u32>& uses = rsc.uses;
  uses.assign(nv, 0);
  Vec<u32>& us = rsc.us;
  Vec<u32>& ds = rsc.ds;
  bool clob;
  for (u32 b = 0; b < nb; b++)
    for (MInst& m : f.blocks[b].insts) {
      if (m.flags & MF_DBG)
        continue;
      InstOpsView ov = instOperandsView(T, f, m, us, ds);
      for (u32 j = 0; j < ov.un; j++)
        if (isVreg(ov.up[j]))
          uses[ov.up[j] - VREG0]++;
    }
  bool killed = false;
  for (bool again = true; again;) {
    again = false;
    for (u32 b = f.blocks.n; b-- > 0;) {
      Vec<MInst>& is = f.blocks[b].insts;
      u32 k = 0;
      for (u32 j = 0; j < is.n; j++) {
        MInst& m = is[j];
        bool dead = false;
        if (!(m.flags & (MF_DBG | MF_VOL | MF_SIDE)) && m.nd) {
          bool maybe = true;
          if (m.op != OP_ASM) {
            for (u32 q = 0; q < m.nd; q++) {
              u32 d = m.r[q];
              if (!isVreg(d)) {
                maybe = false;
                break;
              }
              u32 self = 0;
              u32 nops = (u32)m.nd + m.nu;
              for (u32 i = 0; i < nops; i++)
                self += m.r[i] == d;
              if (uses[d - VREG0] > self) {
                maybe = false;
                break;
              }
            }
          }
          if (maybe && T.symKind(m.op) != SYM_BLOCK) {
            us.clear();
            ds.clear();
            instOperands(T, f, m, us, ds, clob);
            dead = !clob && ds.n;
            for (u32 d : ds) {
              if (!isVreg(d)) {
                dead = false;
                break;
              }
              u32 self = 0;
              for (u32 u : us)
                self += u == d;
              if (uses[d - VREG0] != self)
                dead = false;
            }
            if (dead) {
              for (u32 u : us)
                if (isVreg(u))
                  uses[u - VREG0]--;
              again = killed = true;
            }
          }
        }
        if (!dead) {
          if (k != j)
            is[k] = m;
          k++;
        }
      }
      is.resize(k);
    }
  }
  return killed;
}

// the natural loops of f, their nesting and dedicated preheaders
struct Loops {
  const Vec<Vec<u32>>& body;  // the header first
  const Preds& preds;
  Vec<u64> in;      // body bits, W words per loop
  Vec<i32> inner;   // by block: its innermost loop, -1 none
  Vec<i32> parent;  // by loop: the loop around it, -1 none
  Vec<i32> pre;     // by loop: its preheader, -1 none
  u32 W = 0;
  bool has(u32 l, u32 b) const { return in[l * W + b / 64] >> (b % 64) & 1; }
  RIVR_NOINLINE Loops(MFunc& f, Target& T) : body(naturalLoops(f)), preds(blockPreds(f)) {
    u32 nb = f.blocks.n;
    W = (nb + 63) / 64;
    in.assign(body.n * W, 0);
    for (u32 l = 0; l < body.n; l++)
      for (u32 b : body[l])
        in[l * W + b / 64] |= 1ull << (b % 64);
    inner.assign(nb, -1);
    for (u32 l = 0; l < body.n; l++)
      for (u32 b : body[l])
        if (inner[b] < 0 || body[(u32)inner[b]].n > body[l].n)
          inner[b] = (i32)l;
    parent.resize(body.n);
    pre.resize(body.n);
    for (u32 l = 0; l < body.n; l++) {
      u32 h = body[l][0];
      parent[l] = -1;
      for (u32 o = 0; o < body.n; o++)
        if (o != l && has(o, h) && body[o].n > body[l].n && (parent[l] < 0 || body[o].n < body[(u32)parent[l]].n))
          parent[l] = (i32)o;
      // the only predecessor outside, ending in a jump to the header
      i32 P = -1;
      for (u32 q : preds[h])
        if (!has(l, q))
          P = P == -1 || P == (i32)q ? (i32)q : -2;
      pre[l] = -1;
      if (P >= 0 && f.blocks[(u32)P].succs.n == 1 && jumpAt(f, T, (u32)P, h) >= 0)
        pre[l] = P;
    }
  }
  // the index of block p's jump to h, -1 if it ends otherwise
  RIVR_NOINLINE static i32 jumpAt(MFunc& f, Target& T, u32 p, u32 h) {
    Vec<MInst>& pi = f.blocks[p].insts;
    i32 j = (i32)pi.n - 1;
    while (j >= 0 && (pi[(u32)j].flags & MF_DBG))
      j--;
    return j >= 0 && pi[(u32)j].op != OP_TABLE && pi[(u32)j].op != OP_ASM && T.symKind(pi[(u32)j].op) == SYM_BLOCK && pi[(u32)j].sym == h ? j : -1;
  }
};

// a spill load or store of vreg (or register) v of class c and slot s,
// built on a placeholder register of the class; the final rewrite builds it again
RIVR_NOINLINE void buildAccess(MInst& m, MFunc& f, Target& T, bool load, u32 v, u32 s, const MInst& at, u8 c) {
  u32 ph = !isVreg(v) ? v : f.order[c].n ? f.order[c][0]
                                         : T.ri.order[c][0];
  m = load ? T.spillLoad(ph, s, c) : T.spillStore(ph, s, c);
  for (u32 j = 0; j < (u32)m.nd + m.nu; j++)
    if (m.r[j] == ph)
      m.r[j] = v;
  m.line = at.line;
  m.file = at.file;
  m.site = at.site;
}

RIVR_NOINLINE MInst access(MFunc& f, Target& T, bool load, u32 v, u32 s, const MInst& at, u8 c) {
  MInst m;
  buildAccess(m, f, T, load, v, s, at, c);
  return m;
}

RIVR_NOINLINE void emitAccess(Vec<MInst>& out, MFunc& f, Target& T, bool load, u32 v, u32 s, const MInst& at, u8 c) {
  buildAccess(out.add(), f, T, load, v, s, at, c);
}

RIVR_NOINLINE bool sameInst(const MInst& a, const MInst& b) {
  if (a.op != b.op || a.nd != b.nd || a.nu != b.nu || a.sym != b.sym || a.imm != b.imm || a.aux != b.aux)
    return false;
  for (u32 j = 0; j < MI_OPS; j++)
    if (a.r[j] != b.r[j])
      return false;
  return true;
}

// m is spill code built by access() on a vreg, not an instruction with a
// memory operand folded from a slot
RIVR_NOINLINE bool isAccess(MFunc& f, Target& T, const MInst& m) {
  u32 v = 0;
  for (u32 j = 0; j < (u32)m.nd + m.nu; j++)
    if (isVreg(m.r[j])) {
      if (v && v != m.r[j])
        return false;
      v = m.r[j];
    }
  return v && sameInst(m, access(f, T, m.nd != 0, v, m.sym, m, f.vregClass(v)));
}

// one spilled use of m read from its slot by a memory operand form of the
// instruction (Appel and George 2001: spilling for CISC machines)
template <class Slot, class InArg>
void foldUse(const MFunc& f, Target& T, MInst& m, Slot slot, InArg inArg) {
  for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++) {
    u32 r = m.r[j];
    i32 s = slot(r);
    if (s >= 0 && T.foldSpill(f, m, j, (u32)s))
      return;
    i64 off = inArg(r);
    if (off >= 0 && (!m.nd || m.r[0] != r) && T.foldSpill(f, m, j, 0)) {
      m.flags = (m.flags & ~(u32)MF_FRAME) | MF_INARG;
      m.sym = 0;
      m.imm += off;
      return;
    }
  }
}

struct LoopExit {
  u32 b, target;
  bool atStart;
};

struct LoopTempSpec {
  static constexpr bool relocatable = true;
  u32 l = 0;
  bool rw = false, loadInPre = true;
  Vec<LoopExit> exits;
};

struct LiveThruSpec {
  static constexpr bool relocatable = true;
  u32 y = 0, l = 0;
  Vec<LoopExit> exits;
};

// Exit placement points for vreg x leaving loop l; false if any live-out exit is a critical edge.
RIVR_NOINLINE bool findLoopExits(MFunc& f, Target& T, const Loops& L, const LiveSets& lv, u32 l, u32 x, Vec<LoopExit>& exits) {
  exits.clear();
  for (u32 u : L.body[l])
    for (u32 v : f.blocks[u].succs) {
      if (L.has(l, v))
        continue;
      if (!lv.liveIn(v, x))
        continue;
      bool allIn = v != 0 && L.preds[v].n > 0;
      for (u32 p : L.preds[v])
        if (!L.has(l, p)) {
          allIn = false;
          break;
        }
      if (allIn) {
        bool seen = false;
        for (const LoopExit& e : exits)
          if (e.atStart && e.b == v) {
            seen = true;
            break;
          }
        if (!seen)
          exits.push(LoopExit{v, 0, true});
      } else if (f.blocks[u].succs.n == 1 && Loops::jumpAt(f, T, u, v) >= 0)
        exits.push(LoopExit{u, v, false});
      else
        return false;
    }
  return true;
}

RIVR_NOINLINE MInst firstRealRef(const MFunc& f, const MBlock& mb) {
  for (const MInst& m : mb.insts)
    if (!(m.flags & MF_DBG))
      return m;
  MInst ref;
  ref.line = f.line;
  ref.file = f.file;
  return ref;
}

static RIVR_NOINLINE u32 cloneVreg(MFunc& f, u32 x) {
  u32 t = f.newVreg(f.vclass[x]);
  if (x < f.vsub.n && f.vsub[x])
    f.restrict(t, f.vsub[x]);
  return t;
}

static RIVR_NOINLINE u32 allocSpillSlot(MFunc& f, Target& T, u8 c) {
  f.slots.push(MSlot{T.spillSize(c), T.spillAlign(c), 0});
  f.slots.back().scalable = !T.spillSize(c);  // sized at run time
  return f.slots.n - 1;
}

static RIVR_NOINLINE void insertAtExit(MFunc& f, Target& T, const LoopExit& ex, bool load, u32 v, u32 s, u8 c) {
  MBlock& eb = f.blocks[ex.b];
  if (ex.atStart)
    eb.insts.insert(0, access(f, T, load, v, s, firstRealRef(f, eb), c));
  else {
    u32 jt = (u32)Loops::jumpAt(f, T, ex.b, ex.target);
    eb.insts.insert(jt, access(f, T, load, v, s, eb.insts[jt], c));
  }
}

// each use of a vreg in out reads a new temporary loaded (or rematerialized)
// before it, each def writes one stored to the vreg's home slot after it
// at: by vreg the loops whose accesses take a loop temporary
// ltSplits: live-through vregs split around loops to free registers inside them
void spillEverywhere(MFunc& f, Target& T, Split& sp, const Vec<u8>& out, const Vec<u8>& remat,
                     const Vec<i32>& rdefIdx, const Vec<MInst>& rematDefs,
                     const Vec<i32>& slot, const Loops& L, const Vec<Vec<LoopTempSpec>>& at,
                     const Vec<LiveThruSpec>& ltSplits) {
  const RegInfo& ri = T.ri;
  u32 nv = f.nvregs - VREG0;
  for (u32 x = 0; x < nv; x++)
    if (out[x] && !remat[x])
      sp.home[x] = slot[x];
  while (sp.isHome.n < f.slots.n)
    sp.isHome.push((u8)0);
  for (u32 x = 0; x < nv; x++)
    if (out[x] && !remat[x])
      sp.isHome[(u32)sp.home[x]] = 1;
  auto in = [&](u32 r) { return isVreg(r) && r - VREG0 < nv && out[r - VREG0]; };
  auto load = [&](u32 v, u32 r, const MInst& at) {
    u32 x = r - VREG0;
    if (!remat[x])
      return access(f, T, true, v, (u32)sp.home[x], at, f.vclass[x]);
    MInst m = rematDefs[(u32)rdefIdx[x]];
    m.r[0] = v;
    m.line = at.line;
    m.file = at.file;
    m.site = at.site;
    return m;
  };
  u32 nb = f.blocks.n;
  struct LoopTemp {
    u32 l, t;
    bool rw, loadInPre;
    const Vec<LoopExit>* exits;
  };
  Vec<Vec<LoopTemp>> loopTemp;  // by vreg: loop temporaries
  loopTemp.resize(nv);
  for (u32 x = 0; x < nv; x++)
    for (const LoopTempSpec& s : at[x]) {
      u32 t = cloneVreg(f, x);
      loopTemp[x].push(LoopTemp{s.l, t, s.rw, s.loadInPre, &s.exits});
    }
  // the temporary holding vreg r in block b, 0 if none
  auto held = [&](u32 r, u32 b, bool forDef) -> u32 {
    if (!in(r) || !loopTemp[r - VREG0].n)
      return 0;
    for (const LoopTemp& p : loopTemp[r - VREG0])
      if (L.has(p.l, b) && (!forDef || p.rw))
        return p.t;
    return 0;
  };
  auto isHomeStore = [&](const MInst& m) -> bool {
    if (m.nd || !(m.flags & MF_FRAME) || !isAccess(f, T, m))
      return false;
    for (u32 j = 0; j < m.nu; j++)
      if (in(m.r[j]) && !remat[m.r[j] - VREG0] && (i32)m.sym == sp.home[m.r[j] - VREG0])
        return true;
    return false;
  };
  Vec<Pair<u32, u32>> tm, promoted;  // vreg, its temporary in this instruction; promoted temps (temp, home)
  Vec<MInst> post;
  Vec<u32> lastT, lastP, lastG, us, ds;
  lastT.resize(nv);
  lastP.resize(nv);
  lastG.resize(nv);
  u32 gen = 0;
  auto clearLast = [&]() {
    if (++gen == 0) {
      lastG.fill(0);
      gen = 1;
    }
  };
  for (u32 b = 0; b < nb; b++) {
    MBlock& mb = f.blocks[b];
    Vec<MInst> o;
    o.reserve(mb.insts.n);
    clearLast();
    u32 pos = 0;
    for (MInst m : mb.insts) {
      u32 cd, cs;
      if (m.flags & MF_DBG) {
        for (u32 p = 0; p < dbgPieces(m); p++)
          if (dbgKind(m, p) == DK_REG)
            if (u32 t = held(m.r[p], b, true))
              m.r[p] = t;
        o.push(m);
        continue;
      }
      for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++)
        if (u32 t = held(m.r[j], b, false))
          m.r[j] = t;
      for (u32 j = 0; j < m.nd; j++)
        if (u32 t = held(m.r[j], b, true))
          m.r[j] = t;
      if (m.nd == 1 && in(m.r[0]) && remat[m.r[0] - VREG0])
        continue;
      // a loop temporary spilled again: its load from or store to its home goes
      else if (m.nd == 1 && in(m.r[0]) && (m.flags & MF_FRAME) && (i32)m.sym == sp.home[m.r[0] - VREG0] && isAccess(f, T, m))
        continue;
      else if (isHomeStore(m))
        continue;
      else if (T.isCopy(m, cd, cs) && in(cd) && in(cs) && !remat[cs - VREG0] && sp.home[cd - VREG0] == sp.home[cs - VREG0])
        continue;
      else if (T.isCopy(m, cd, cs) && in(cd) != in(cs) && ri.classOf(f, cd) == ri.classOf(f, cs)) {
        if (in(cd)) {
          lastG[cd - VREG0] = 0;
          emitAccess(o, f, T, false, cs, (u32)sp.home[cd - VREG0], m, f.vregClass(cd));
        } else if (sp.rounds == 1 && !remat[cs - VREG0] && !sp.temp[cs - VREG0] && lastG[cs - VREG0] == gen &&
                   pos - lastP[cs - VREG0] <= 16) {
          u32 t = lastT[cs - VREG0];
          sp.temp[t - VREG0] = 0;
          promoted.push(makePair(t - VREG0, (u32)sp.home[cs - VREG0]));
          for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++)
            if (m.r[j] == cs)
              m.r[j] = t;
          o.push(m);
        } else {
          o.push(load(cd, cs, m));
        }
        pos++;
      } else {
        pos++;
        bool clob = false;
        us.clear();
        ds.clear();
        instOperands(T, f, m, us, ds, clob);
        tm.clear();
        post.clear();
        auto tempOf = [&](u32 r, bool& fresh, bool isDef) {
          for (auto& p : tm)
            if (p.first == r) {
              fresh = false;
              return p.second;
            }
          u32 x = r - VREG0;
          // reuse a recent temporary in the same block across a short gap
          // (no intervening call, not already a spill temporary, not a def)
          if (!isDef && !sp.temp[x] && lastG[x] == gen && pos - lastP[x] <= 8) {
            bool defSame = false;
            for (u32 j = 0; j < m.nd; j++)
              defSame |= m.r[j] == r;
            if (!defSame) {
              lastP[x] = pos;
              tm.push(makePair(r, lastT[x]));
              fresh = false;
              return lastT[x];
            }
          }
          u32 t = cloneVreg(f, x);
          while (sp.temp.n <= t - VREG0)
            sp.temp.push((u8)0);
          sp.temp[t - VREG0] = 1;
          tm.push(makePair(r, t));
          fresh = true;
          return t;
        };
        for (u32 j = 0; j < m.nd; j++)
          if (in(m.r[j]))
            lastG[m.r[j] - VREG0] = 0;
        foldUse(
            f, T, m,
            [&](u32 r) {
              if (!in(r) || remat[r - VREG0])
                return -1;
              u32 x = r - VREG0;
              return !sp.temp[x] && lastG[x] == gen && pos - lastP[x] <= 8 ? -1 : sp.home[x];
            },
            [&](u32 r) -> i64 {
              return in(r) && remat[r - VREG0] && (rematDefs[(u32)rdefIdx[r - VREG0]].flags & MF_INARG) ? rematDefs[(u32)rdefIdx[r - VREG0]].imm : -1;
            });
        bool fresh;
        for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++)
          if (in(m.r[j])) {
            u32 r = m.r[j], t = tempOf(r, fresh, false);
            if (fresh) {
              o.push(load(t, r, m));
              if (!sp.temp[r - VREG0]) {
                lastT[r - VREG0] = t;
                lastP[r - VREG0] = pos;
                lastG[r - VREG0] = gen;
              }
            }
            m.r[j] = t;
          }
        for (u32 j = 0; j < m.nd; j++)
          if (in(m.r[j])) {
            u32 r = m.r[j], t = tempOf(r, fresh, true);
            emitAccess(post, f, T, false, t, (u32)sp.home[r - VREG0], m, f.vregClass(t));
            if (!sp.temp[r - VREG0]) {
              lastT[r - VREG0] = t;
              lastP[r - VREG0] = pos;
              lastG[r - VREG0] = gen;
            }
            m.r[j] = t;
          }
        o.push(m);
        for (MInst& s : post)
          o.push(s);
        if (clob)
          clearLast();
      }
    }
    mb.insts = std::move(o);
  }
  while (sp.home.n < f.nvregs - VREG0)
    sp.home.push(-1);
  for (auto& p : promoted)
    sp.home[p.first] = (i32)p.second;
  while (sp.temp.n < f.nvregs - VREG0)
    sp.temp.push((u8)0);
  while (sp.within.n < f.nvregs - VREG0)
    sp.within.push(-1);
  // 1. Live-through stores in preheaders (before loopTemp loads so live ranges do not overlap);
  // reuse one home spill slot per split vreg across loops
  Vec<u32> ltSlot;
  ltSlot.reserve(ltSplits.n);
  for (const LiveThruSpec& ls : ltSplits) {
    u8 c = f.vclass[ls.y];
    u32 s;
    if (sp.home[ls.y] >= 0) {
      s = (u32)sp.home[ls.y];
    } else {
      s = allocSpillSlot(f, T, c);
      sp.home[ls.y] = (i32)s;
      while (sp.isHome.n < f.slots.n)
        sp.isHome.push((u8)0);
      sp.isHome[s] = 1;
    }
    ltSlot.push(s);
    u32 h = L.body[ls.l][0], P = (u32)L.pre[ls.l];
    Vec<MInst>& pi = f.blocks[P].insts;
    u32 jt = (u32)Loops::jumpAt(f, T, P, h);
    pi.insert(jt, access(f, T, false, VREG0 + ls.y, s, pi[jt], c));
  }
  // 2. LoopTemp loads in preheaders
  for (u32 x = 0; x < nv; x++)
    for (const LoopTemp& p : loopTemp[x]) {
      u32 h = L.body[p.l][0], P = (u32)L.pre[p.l];
      sp.home[p.t - VREG0] = sp.home[x];
      sp.within[p.t - VREG0] = (i32)h;
      if (p.loadInPre) {
        Vec<MInst>& pi = f.blocks[P].insts;
        u32 jt = (u32)Loops::jumpAt(f, T, P, h);
        pi.insert(jt, load(p.t, VREG0 + x, pi[jt]));
      }
    }
  // 3. Live-through exit reloads at block starts (prepended first so loopTemp exit stores precede them)
  for (u32 k = 0; k < ltSplits.n; k++) {
    const LiveThruSpec& ls = ltSplits[k];
    u8 c = f.vclass[ls.y];
    for (const LoopExit& ex : ls.exits)
      if (ex.atStart)
        insertAtExit(f, T, ex, true, VREG0 + ls.y, ltSlot[k], c);
  }
  // 4. LoopTemp exit stores (at block starts or before exit jumps)
  for (u32 x = 0; x < nv; x++)
    for (const LoopTemp& p : loopTemp[x])
      for (const LoopExit& ex : *p.exits)
        insertAtExit(f, T, ex, false, p.t, (u32)sp.home[x], f.vclass[x]);
  // 5. Live-through exit reloads before exit jumps (inserted after loopTemp exit stores)
  for (u32 k = 0; k < ltSplits.n; k++) {
    const LiveThruSpec& ls = ltSplits[k];
    u8 c = f.vclass[ls.y];
    for (const LoopExit& ex : ls.exits)
      if (!ex.atStart)
        insertAtExit(f, T, ex, true, VREG0 + ls.y, ltSlot[k], c);
  }
}

struct CopyHint {
  u32 x, p;
  double w;
  bool dead;  // nothing reads what the copy writes
};
// from position s to e physical register r holds a copy of vreg x, which lives on
struct HeldCopy {
  u32 x, r, s, e;
};
struct CallSite {
  u32 idx, pu, pd;
  double freq;
};
struct AllocScratch {
  Vec<u32> first, uses, defs, ndefs, openEnd, opened;
  Vec<double> wLen, peakFreq;
  Vec<double> weight, useFreq, defFreq, useEntry, defEntry, raw, hintW, effWeight;
  // registers saved apart (planFrame): each block's least frequent dominator (the nearest
  // to the entry); by vreg the nearest dominator of its blocks
  Vec<u32> spot;
  Vec<i32> vdom;
  Vec<u32> saveAt[NPHYS];  // by register: where its saves go, none of them below another
  double saveSum[NPHYS];   // their frequencies
  // one save point for all registers: the heads of the frame's regions and their frequencies,
  // frameAt0 of the blocks that need it whatever the registers
  Vec<u32> frameAt, frameAt0;
  double frameSum = 0, frameSum0 = 0;
  Vec<Ranges> live;
  Vec<CopyHint> copies;
  Vec<HeldCopy> heldCopies;
  Vec<u32> lastDef;
  Vec<i32> rdefIdx, assign, spill;
  Vec<i32> spare[RC_COUNT];  // spill slots of values that took a register after all
  Vec<MInst> rematDefs;
  Vec<u8> pinned, remat, callSplit, zeroBase, intoPad;
  Vec<CallSite> callSites;
  // registers not opened: the end of the values that would be in each, what they cost elsewhere
  struct Rent {
    u32 end;
    double paid;
  };
  Vec<Rent> rents;
  Vec<u32> partners[NPHYS];  // by register of RegInfo::shortEnc: where its copy partners start to live, ascending
  Vec<u32> starts[RC_COUNT], ordS[RC_COUNT];
  Vec<u32> hintAt, hints, fill, order, restricted;
  Vec<RegSet> hintRegs;  // the registers of each vreg's copy partners, also ones they lost
  struct Inact {
    u32 y, end, nextLo;
    u8 cls;
  };
  Vec<u32> active, liveCur, liveEnd;
  Vec<Inact> inactByReg[NPHYS];
  bool dbg;  // the function has debug markers
};

static thread_local AllocScratch asc;
static thread_local Ranges fixedReg[NPHYS], fixedNoCallReg[NPHYS], callRanges, nonSplitCallRanges;
static thread_local RegSet prevAllocSet;

static RIVR_NOINLINE void trimRegallocScratch() {
  const TrimVec rVecs[] = {
      TRIM_VEC(rsc.uses),
      TRIM_VEC(rsc.us),
      TRIM_VEC(rsc.ds),
      TRIM_VEC(rsc.over),
      TRIM_VEC(rsc.sp.home),
      TRIM_VEC(rsc.sp.temp),
      TRIM_VEC(rsc.sp.isHome),
      TRIM_VEC(rsc.sp.outer),
      TRIM_VEC(rsc.sp.within),
      TRIM_VEC(rsc.sp.retry),
  };
  const TrimVec aVecs[] = {
      TRIM_VEC(asc.first),
      TRIM_VEC(asc.uses),
      TRIM_VEC(asc.defs),
      TRIM_VEC(asc.ndefs),
      TRIM_VEC(asc.openEnd),
      TRIM_VEC(asc.opened),
      TRIM_VEC(asc.lastDef),
      TRIM_VEC(asc.heldCopies),
      TRIM_VEC(asc.vdom),
      TRIM_VEC(asc.spot),
      TRIM_VEC(asc.wLen),
      TRIM_VEC(asc.peakFreq),
      TRIM_VEC(asc.weight),
      TRIM_VEC(asc.useFreq),
      TRIM_VEC(asc.defFreq),
      TRIM_VEC(asc.useEntry),
      TRIM_VEC(asc.defEntry),
      TRIM_VEC(asc.raw),
      TRIM_VEC(asc.hintW),
      TRIM_VEC(asc.effWeight),
      TRIM_VEC(asc.copies),
      TRIM_VEC(asc.rdefIdx),
      TRIM_VEC(asc.assign),
      TRIM_VEC(asc.spill),
      TRIM_VEC(asc.frameAt),
      TRIM_VEC(asc.frameAt0),
      TRIM_VEC(asc.rematDefs),
      TRIM_VEC(asc.pinned),
      TRIM_VEC(asc.zeroBase),
      TRIM_VEC(asc.intoPad),
      TRIM_VEC(asc.remat),
      TRIM_VEC(asc.callSplit),
      TRIM_VEC(asc.callSites),
      TRIM_VEC(asc.hintAt),
      TRIM_VEC(asc.hints),
      TRIM_VEC(asc.hintRegs),
      TRIM_VEC(asc.fill),
      TRIM_VEC(asc.order),
      TRIM_VEC(asc.restricted),
      TRIM_VEC(asc.active),
      TRIM_VEC(asc.liveCur),
      TRIM_VEC(asc.liveEnd),
  };
  trimVecs(rVecs, countof(rVecs));
  trimVecs(aVecs, countof(aVecs));
  if ((size_t)asc.live.cap * sizeof(Ranges) > 16384)
    asc.live.reset();
  else
    for (u32 i = 0; i < asc.live.n; i++)
      asc.live[i].trim();
  for (u32 c = 0; c < RC_COUNT; c++) {
    trimVecRaw(asc.starts[c].raw(), sizeof(u32));
    trimVecRaw(asc.ordS[c].raw(), sizeof(u32));
  }
  for (u32 w = 0; w < countof(prevAllocSet.w); w++)
    for (u64 m = prevAllocSet.w[w]; m; m &= m - 1) {
      u32 r = w * 64 + (u32)__builtin_ctzll(m);
      fixedReg[r].trim();
      fixedNoCallReg[r].trim();
      trimVecRaw(asc.inactByReg[r].raw(), sizeof(AllocScratch::Inact));
    }
  for (Vec<i32>& v : asc.spare)
    trimVecRaw(v.raw(), sizeof(i32));
  for (Vec<u32>& v : asc.partners)
    trimVecRaw(v.raw(), sizeof(u32));
  callRanges.trim();
  nonSplitCallRanges.trim();
}

struct AddrCand {
  u32 x, b;
  MInst m;
};

struct Allocator {
  MFunc& f;
  Target& T;
  const RegInfo& ri;
  Split& sp;
  AllocScratch& sc;
  Ranges (&fixed)[NPHYS];
  Ranges (&fixedNoCall)[NPHYS];
  Ranges& calls;
  Ranges& nonSplitCalls;
  RegSet& prevAlloc;
  RegSet allocCallerSaved, callClobSet;
  // of the function as walked
  u32 nb = 0, nv = 0, slots0 = 0;
  const DomTree& dom;
  const Freqs& freqs;
  const LiveSets& lv;
  bool walked = false;   // walk's results are the function's
  bool restart = false;  // spillTo: the target reserved registers, allocate again
  bool apart = false;    // callee-saved registers are saved where they are needed
  u8 withScratch[RC_COUNT] = {};
  Vec<AddrCand> addresses;
  static constexpr double bias = 25;
  // an estimated frequency counts this much against one of the entry block
  static constexpr double UNSURE = 2;
  // the nearest dominator of the blocks that need the frame: before the scan, with its values

  Allocator(MFunc& fn, Target& t, Split& s, AllocScratch& scr, Ranges (&fx)[NPHYS], Ranges (&fxNC)[NPHYS],
            Ranges& cl, Ranges& nscl, RegSet& pa)
      : f(fn), T(t), ri(t.ri), sp(s), sc(scr), fixed(fx), fixedNoCall(fxNC), calls(cl), nonSplitCalls(nscl),
        prevAlloc(pa), dom(fn.an.doms), freqs(fn.an.freqs), lv(fn.an.live) {}

  bool overlaps(u32 a, u32 b) const { return ri.overlaps(a, b); }
  bool vecCall(u8 c, u32 r) const { return c == RC_VEC && calls.n && ri.vecClobbered.has(r); }
  const Vec<u32>& ord(u8 c) const {
    return withScratch[c] ? sc.ordS[c] : f.order[c].n ? f.order[c]
                                                      : ri.order[c];
  }
  RIVR_NOINLINE bool allowed(u32 x, u32 r) const {
    u8 k = x < f.vsub.n ? f.vsub[x] : 0;
    return !k || (k < countof(ri.sub) && ri.sub[k].has(r));
  }
  bool inSub(u32 r) const { return ri.sub[1].has(r); }
  bool spilled(u32 r) const { return isVreg(r) && sc.assign[r - VREG0] < 0; }
  u32 loc(u32 r) const { return isVreg(r) ? (u32)sc.assign[r - VREG0] : r; }
  RIVR_NOINLINE u32 blockOf(u32 p) const {
    return lowerBoundIdx(1, nb, [&](u32 m) { return 2 * sc.first[m] <= p; }) - 1;
  }
  i32 hintReg(u32 p, const RegSet& ordSet) const {
    i32 r = isVreg(p) ? sc.assign[p - VREG0] : (i32)p;
    return r >= 0 && ordSet.has((u32)r) ? r : -1;
  }
  double hintWeight(u32 x, i32 r, const RegSet& ordSet) const {
    double w = 0;
    for (u32 g = sc.hintAt[x]; g < sc.hintAt[x + 1]; g++)
      if (sc.hints[g] != VREG0 + x && hintReg(sc.hints[g], ordSet) == r)
        w += sc.hintW[g];
    return w;
  }
  void setReg(u32 x, u32 r) {
    sc.assign[x] = (i32)r;
    for (u32 h = sc.hintAt[x]; h < sc.hintAt[x + 1]; h++)
      if (isVreg(sc.hints[h]))
        sc.hintRegs[sc.hints[h] - VREG0].set(r);
  }
  // one hop through an unallocated copy partner q (e.g. phi copy chain): the
  // first register r of q's partners with ok(q, r), -1: none
  template <class F>
  i32 hopReg(u32 x, const RegSet& ordSet, F ok) const {
    for (u32 h = sc.hintAt[x]; h < sc.hintAt[x + 1]; h++) {
      if (!isVreg(sc.hints[h]) || sc.assign[sc.hints[h] - VREG0] >= 0)
        continue;
      u32 q = sc.hints[h] - VREG0;
      bool any = false;
      for (u32 w = 0; w < countof(ordSet.w) && !any; w++)
        for (u64 m = sc.hintRegs[q].w[w] & ordSet.w[w]; m && !any; m &= m - 1)
          any = ok(q, w * 64 + (u32)__builtin_ctzll(m));
      for (u32 g = sc.hintAt[q]; g < sc.hintAt[q + 1] && any; g++) {
        i32 r = hintReg(sc.hints[g], ordSet);
        if (r >= 0 && ok(q, (u32)r))
          return r;
      }
    }
    return -1;
  }
  // whether vreg x meets the fixed uses of r only where r holds its own copy:
  // x can live there
  RIVR_NOINLINE bool ownCopies(u32 x, u32 r) const {
    const Vec<HeldCopy>& hc = sc.heldCopies;
    Ranges own;
    for (u32 k = lowerBoundIdx(0, hc.n, [&](u32 m) { return hc[m].x < x; }); k < hc.n && hc[k].x == x; k++)
      if (hc[k].r == r)
        own.push(Range{hc[k].s, hc[k].e});
    if (!own.n)
      return false;
    own.finish();
    const Ranges &ix = sc.live[x], &fx = fixed[r];
    u32 i = 0, j = 0, q = 0;
    while (i < ix.n && j < fx.n) {
      u32 s = std::max(ix[i].s, fx[j].s), e = std::min(ix[i].e, fx[j].e);
      while (q < own.n && own[q].e < s)
        q++;
      if (s <= e && (q == own.n || own[q].s > s || own[q].e < e))
        return false;
      if (ix[i].e < fx[j].e)
        i++;
      else
        j++;
    }
    return true;
  }
  bool local(const Ranges& r) const { return blockOf(r.start()) == blockOf(r.end()); }
  // the nearest dominator of the blocks x lives in
  RIVR_NOINLINE i32 domOf(u32 x) const {
    i32& d = sc.vdom[x];
    if (d != -2)
      return d;
    d = -1;
    const Ranges& ix = sc.live[x];
    for (u32 k = 0; k < ix.n && d; k++)
      for (u32 b = blockOf(ix[k].s), e = blockOf(ix[k].e); b <= e && d; b++)
        if (dom.has(b))
          d = d < 0 ? (i32)b : (i32)dom.common((u32)d, b);
    return d;
  }
  // the saves of a register in blocks of this frequency together: with the frame beyond APART_PAYS
  double saveCost(double sum) const { return sum <= APART_PAYS * freqs.freq[0] ? sum : freqs.freq[0]; }
  // The saves and restores r runs more with x in it: a callee-saved register is a value
  // spilled around its uses (George and Appel, TOPLAS 1996), around each region of them at
  // the cheapest dominator (the regions of planFrame)
  double openCost(u32 x, u32 r) const {
    if (!apart || !ri.calleeSaved.has(r))
      return 0;
    i32 d = domOf(x);
    if (d < 0)
      return 0;
    u32 s = sc.spot[(u32)d];
    double sum = freqs.freq[s];
    for (u32 p : sc.saveAt[r]) {
      if (dom.dominates(p, (u32)d))
        return 0;
      if (!dom.dominates(s, p))
        sum += freqs.freq[p];
    }
    double c = 2 * (saveCost(sum) - saveCost(sc.saveSum[r]));
    return c > 0 ? c : 0;
  }
  // The same where one save point holds the frame with all its registers. What its saves run
  // at with x's blocks among those that need it: at the heads of their regions (frameBlocks)
  double frameFreq(u32 x) const {
    i32 d = domOf(x);
    if (d < 0)
      return sc.frameSum;
    u32 s = sc.spot[(u32)d];
    double sum = freqs.freq[s];
    for (u32 p : sc.frameAt) {
      if (dom.dominates(p, (u32)d))
        return sc.frameSum;
      if (!dom.dominates(s, p))
        sum += freqs.freq[p];
    }
    return sum < freqs.freq[0] ? sum : freqs.freq[0];
  }
  // what the target's instructions for one more register run there, and those of the
  // registers saved already more often with x's blocks in the frame
  double frameSave(u32 x, u32 r, const RegSet& used) const {
    if (!ri.calleeSaved.has(r))
      return 0;
    double at = frameFreq(x), c = 0;
    if (used.has(r) && at <= sc.frameSum)
      return 0;
    u32 n[RC_COUNT] = {};
    for (u32 q = 0; q < NPHYS; q++)
      n[ri.cls[q]] += used.has(q) && ri.calleeSaved.has(q);
    for (u32 k = 0; k < RC_COUNT && at > sc.frameSum; k++)
      for (u32 j = 0; j < n[k]; j++)
        c += T.saveInsns((u8)k, j, f.hasCalls) * (at - sc.frameSum);
    return used.has(r) ? c : c + T.saveInsns(ri.cls[r], n[ri.cls[r]], f.hasCalls) * (domOf(x) < 0 ? freqs.freq[0] : at);
  }
  // block d needs the frame: a region of its own, the entry where the regions run more
  void frameAdd(Vec<u32>& at, double& sum, u32 d) const {
    u32 s = sc.spot[d], n = 0;
    double all = freqs.freq[s];
    for (u32 p : at) {
      if (dom.dominates(p, d))
        return;
      if (!dom.dominates(s, p)) {
        at[n++] = p;
        all += freqs.freq[p];
      }
    }
    at.resize(n);
    if (all >= freqs.freq[0]) {
      at.clear();
      s = 0;
      all = freqs.freq[0];
    }
    at.push(s);
    sum = all;
  }
  void needFrame(u32 x) {
    if (!apart && domOf(x) >= 0)
      frameAdd(sc.frameAt, sc.frameSum, (u32)domOf(x));
  }
  // x lives outside a region of shrinkWrapSplit: there it takes no register
  // that the values within have to save, which the split is for
  bool keptOut(u32 x, u32 r) const { return x < sp.outer.n && sp.outer[x] && openCost(x, r) > 0; }
  void saveFor(u32 x, u32 r) {
    if (!apart) {
      if (ri.calleeSaved.has(r))
        needFrame(x);
      return;
    }
    if (!ri.calleeSaved.has(r) || domOf(x) < 0)
      return;
    u32 d = (u32)domOf(x), s = sc.spot[d], n = 0;
    Vec<u32>& at = sc.saveAt[r];
    double sum = freqs.freq[s];
    for (u32 p : at) {
      if (dom.dominates(p, d))
        return;
      if (!dom.dominates(s, p)) {
        at[n++] = p;
        sum += freqs.freq[p];
      }
    }
    at.resize(n);
    if (sum > APART_PAYS * freqs.freq[0]) {
      at.clear();
      s = 0;
      sum = freqs.freq[0];
    }
    at.push(s);
    sc.saveSum[r] = sum;
  }
  [[gnu::noinline]] void spillTo(u32 x) {
    if (sc.remat[x])
      return;
    // scalable vectors: slots sized at run time, the allocation again once the target reserved their addressing
    if (f.vclass[x] == RC_VEC && !T.vecSpills()) {
      if (!T.scalableSpills())
        fatal("internal: vector register spill not supported yet in '%s'", S(f.name));
      if (!f.scalableSlots) {
        f.scalableSlots = true;
        T.reserveScalable(f);
        restart = true;
      }
    }
    Vec<i32>& spare = sc.spare[f.vclass[x]];
    if (spare.n) {
      sc.spill[x] = spare.back();
      spare.pop();
    } else
      sc.spill[x] = (i32)allocSpillSlot(f, T, f.vclass[x]);
    needFrame(x);
  }
  [[gnu::noinline]] static void emitAt(Vec<MInst>& out, const MInst& x, const MInst& at) {
    out.push(x);
    MInst& n = out.back();
    n.line = at.line;
    n.file = at.file;
    n.site = at.site;
  }
  [[gnu::noinline]] void emitReload(Vec<MInst>& out, u32 reg, u32 r, const MInst& at) const {
    u32 x = r - VREG0;
    MInst& ld = out.add();
    ld = sc.remat[x] ? sc.rematDefs[(u32)sc.rdefIdx[x]] : T.spillLoad(reg, (u32)sc.spill[x], f.vclass[x]);
    if (sc.remat[x])
      ld.r[0] = reg;
    ld.line = at.line;
    ld.file = at.file;
    ld.site = at.site;
  }
  [[gnu::noinline]] void emitStore(Vec<MInst>& out, u32 reg, u32 slot, u8 cls, const MInst& at) const {
    emitAt(out, T.spillStore(reg, slot, cls), at);
  }
  [[gnu::noinline]] void emitLoad(Vec<MInst>& out, u32 reg, u32 slot, u8 cls, const MInst& at) const {
    emitAt(out, T.spillLoad(reg, slot, cls), at);
  }
  [[gnu::noinline]] bool mapDbg(MInst& d, const Vec<u32>* preSplits, const Vec<u32>& callSlot) const {
    bool changed = false;
    for (u32 p = 0; p < dbgPieces(d); p++) {
      if (dbgKind(d, p) != DK_REG || !isVreg(d.r[p]))
        continue;
      u32 x = d.r[p] - VREG0;
      if (preSplits) {
        bool inSplit = false;
        for (u32 sx : *preSplits)
          if (sx == x) {
            inSplit = true;
            break;
          }
        if (inSplit && !sc.remat[x]) {
          setDbgKind(d, p, DK_SPILL);
          d.r[p] = callSlot[x];
          changed = true;
          continue;
        }
      }
      if (sc.assign[x] >= 0)
        d.r[p] = (u32)sc.assign[x];
      else if (sc.spill[x] >= 0 || sp.home[x] >= 0) {
        setDbgKind(d, p, DK_SPILL);
        d.r[p] = (u32)(sc.spill[x] >= 0 ? sc.spill[x] : sp.home[x]);
      } else
        setDbgKind(d, p, DK_NONE);
    }
    return changed;
  }

  [[gnu::noinline]] void walk();
  [[gnu::noinline]] void weigh();
  [[gnu::noinline]] i32 pickSpillOrCallSplit(u32 x, u8 c, u32 pos, u32 end, bool avoid,
                                             const RegSet (&inOrd)[RC_COUNT], u32* fixedCur, u32* fixedNoCallCur,
                                             u32& callsCur, const u32* inactMinNextLo, double* cost, double* mem, double save,
                                             bool* evict);
  [[gnu::noinline]] void linearScan();
  [[gnu::noinline]] void rewriteLoopSpills(Vec<u8>& split);
  [[gnu::noinline]] void computeSplitDbg(Vec<i32>& varMap, Vec<MInst>& dbgPool, Vec<u32>& dbgHash, Vec<Vec<i32>>& dbgIn, u32& nsv);
  [[gnu::noinline]] void endDeadDbg();
  [[gnu::noinline]] void rewriteOperands();
};

// The live ranges, copies, calls and the frequencies of each vreg's reads and
// writes, by a backward walk of each block
void Allocator::walk() {
  walked = true;
  nb = f.blocks.n;
  nv = f.nvregs - VREG0;
  Vec<u32>& first = sc.first;
  first.resize(nb + 1);
  // positions count instructions, not debug markers: -g must not change
  // the intervals (nor the allocation)
  u32 ni = 0;
  for (u32 b = 0; b < nb; b++) {
    first[b] = ni;
    for (MInst& m : f.blocks[b].insts)
      ni += !(m.flags & MF_DBG);
  }
  first[nb] = ni;
  sc.dbg = false;
  for (u32 b = 0; b < nb && !sc.dbg; b++)
    sc.dbg = first[b + 1] - first[b] != f.blocks[b].insts.n;

  vregLiveness(f, T);
  Vec<u32>& uses = sc.uses;
  Vec<u32>& defs = sc.defs;
  const Vec<double>& bfreq = blockFreqs(f).freq;
  apart = T.saveApart && edgeFrames(f, T);
  blockDominators(f);
  sc.spot.assign(nb, 0);
  for (u32 b : dom.rpo) {
    u32 d = sc.spot[(u32)dom.idom[b]];
    sc.spot[b] = bfreq[b] < bfreq[d] ? b : d;
  }

  sc.frameAt0.clear();
  sc.frameSum0 = 0;
  if (f.hasAlloca)
    frameAdd(sc.frameAt0, sc.frameSum0, 0);
  // live ranges by a backward walk of each block; spill weights; copy hints
  Vec<Ranges>& live = sc.live;
  if (nv > live.n)
    live.resize(nv);
  for (u32 x = 0; x < nv; x++)
    live[x].clear();
  Vec<double>& weight = sc.weight;
  Vec<double>& useFreq = sc.useFreq;
  Vec<double>& defFreq = sc.defFreq;
  Vec<double>&wLen = sc.wLen, &peakFreq = sc.peakFreq;
  weight.assign(nv, 0);
  useFreq.assign(nv, 0);
  defFreq.assign(nv, 0);
  sc.useEntry.assign(nv, 0);
  sc.defEntry.assign(nv, 0);
  wLen.assign(nv, 0);
  peakFreq.assign(nv, 0);
  Vec<CopyHint>& copies = sc.copies;  // vreg, partner (vreg or physical), block frequency
  copies.clear();
  Vec<HeldCopy>& heldCopies = sc.heldCopies;
  heldCopies.clear();
  Vec<u32>& lastDef = sc.lastDef;  // by vreg: its next definition in the block walked, if after the position
  lastDef.assign(nv, 0);
  addresses.clear();
  Vec<u32>& ndefs = sc.ndefs;
  Vec<i32>& rdefIdx = sc.rdefIdx;
  Vec<MInst>& rematDefs = sc.rematDefs;  // constant loads defining rematerializable vregs
  Vec<u8>& pinned = sc.pinned;
  ndefs.assign(nv, 0);
  rdefIdx.assign(nv, -1);
  rematDefs.clear();
  pinned.assign(nv, 0);
  sc.zeroBase.assign(nv, 0);
  sc.intoPad.assign(nv, 0);
  for (u32 b = 0; b < nb; b++)
    for (u32 k = lv.inOff[b]; f.blocks[b].isEhPad && k < lv.inOff[b + 1]; k++)
      sc.intoPad[lv.in[k]] = 1;
  Vec<CallSite>& callSites = sc.callSites;
  callSites.clear();
  RegSet allocSet = ri.allocatable;
  for (u32 c = 0; c < RC_COUNT; c++)
    for (u32 k = 0; k < countof(ri.scratch[c]); k++)
      if (ri.scratchFree[c] >> k & 1 && ri.scratch[c][0] != ri.scratch[c][1])
        allocSet.set(ri.scratch[c][k]);
  for (u32 w = 0; w < countof(allocSet.w); w++)
    for (u64 m = allocSet.w[w] | prevAlloc.w[w]; m; m &= m - 1) {
      u32 r = w * 64 + (u32)__builtin_ctzll(m);
      fixed[r].clear();
      fixedNoCall[r].clear();
    }
  prevAlloc = allocSet;
  calls.clear();
  nonSplitCalls.clear();
  allocCallerSaved = {};
  callClobSet = {};
  for (u32 w = 0; w < countof(allocSet.w); w++)
    allocCallerSaved.w[w] = allocSet.w[w] & ri.callerSaved.w[w] & ~f.callPreserved.w[w];
  for (u32 r = 0; r < NPHYS; r++)
    if (ri.hasAny(allocCallerSaved, r))
      callClobSet.set(r);
  bool hasInArgStore = false;
  for (const MBlock& mb : f.blocks)
    for (const MInst& m : mb.insts)
      if (!(m.flags & MF_DBG) && (m.flags & MF_INARG) && !m.nd)
        hasInArgStore = true;
  Vec<u32>& openEnd = sc.openEnd;
  Vec<u32>& opened = sc.opened;
  openEnd.assign(nv, NONE);
  u32 fixEnd[NPHYS];
  for (u32 b = 0; b < nb; b++) {
    u32 bs = 2 * first[b], be = first[b + 1] > first[b] ? 2 * first[b + 1] - 1 : bs;
    double freq = bfreq[b];
    opened.clear();
    for (u32 k = lv.outOff[b]; k < lv.outOff[b + 1]; k++) {
      u32 x = lv.out[k];
      openEnd[x] = be;
      opened.push(x);
    }
    RegSet fixOpen;
    MBlock& mb = f.blocks[b];
    u32 real = first[b + 1] - first[b];
    u32 csStart = callSites.n;
    for (u32 k = mb.insts.n; k-- > 0;) {
      MInst& m = mb.insts[k];
      if (m.flags & MF_DBG)
        continue;
      u32 idx = first[b] + --real, pu = 2 * idx, pd = pu + 1;
      if (m.index && m.shift && !m.imm && !(m.flags & MF_DATA) && isVreg(m.r[m.base]))
        sc.zeroBase[m.r[m.base] - VREG0] = 1;
      InstOpsView ov = instOperandsView(T, f, m, uses, defs);
      bool splitCall = ov.clobber && !m.pred && !m.nd;
      // as frameNeed's
      if (!apart && dom.has(b) && (ov.clobber || mb.isEhPad || (m.flags & (MF_FRAME | MF_INARG)) || T.writesRA(m)))
        frameAdd(sc.frameAt0, sc.frameSum0, b);
      if (splitCall)
        callSites.push(CallSite{idx, pu, pd, bfreq[b]});
      u32 pv = T.earlyDef(m) ? pu : pd;
      u32 cd, cs;
      if (T.isCopy(m, cd, cs) && cd != cs) {
        bool dead = isVreg(cd) && openEnd[cd - VREG0] == NONE;
        if (isVreg(cd))
          copies.push(CopyHint{cd - VREG0, cs, bfreq[b], dead});
        if (isVreg(cs))
          copies.push(CopyHint{cs - VREG0, cd, bfreq[b], dead});
      }
      for (u32 j = 0; j < ov.dn; j++) {
        u32 d = ov.dp[j];
        if (isVreg(d)) {
          u32 x = d - VREG0;
          weight[x] += freq;
          defFreq[x] += bfreq[b];
          if (!b)
            sc.defEntry[x] += bfreq[b];
          lastDef[x] = pv;
          pinned[x] |= T.branchDef(m);
          if (!ndefs[x]++ && !(m.flags & MF_HERE) && T.remat(m) && m.r[0] == d &&
              (!(m.flags & MF_INARG) || !hasInArgStore)) {
            rdefIdx[x] = (i32)rematDefs.n;
            rematDefs.push(m);
          }
          if (m.index && m.nd == 1 && m.nu == 2 && m.r[0] == d && !m.flags && !m.pred && !ov.clobber && ov.dn == 1 && ov.un == m.nu &&
              f.level >= 2 && !f.size && ndefs[x] == 1 && f.vclass[x] == RC_INT && isVreg(m.r[1]) && isVreg(m.r[2]) && T.invariant(m))
            addresses.push(AddrCand{x, b, m});
          if (openEnd[x] != NONE) {
            live[x].push(Range{pv, openEnd[x]});
            wLen[x] += freq * (double)(openEnd[x] - pv + 1);
            if (freq > peakFreq[x])
              peakFreq[x] = freq;
            openEnd[x] = NONE;
          } else {
            live[x].push(Range{pv, pd});
            wLen[x] += freq * (double)(pd - pv + 1);
            if (freq > peakFreq[x])
              peakFreq[x] = freq;
          }
        } else if (allocSet.has(d)) {
          bool open = fixOpen.has(d);
          // A call lists every possible return register. Keep actual result uses fixed.
          if (ov.clobber && !open && f.callPreserved.has(d))
            continue;
          u32 fe = open ? fixEnd[d] : pd;
          if (open && ov.dn == 1 && !m.pred && T.isCopy(m, cd, cs) && cd == d && isVreg(cs) && openEnd[cs - VREG0] != NONE &&
              (lastDef[cs - VREG0] <= pv || lastDef[cs - VREG0] > fe))
            heldCopies.push(HeldCopy{cs - VREG0, d, pv, fe});
          fixed[d].push(Range{pv, fe});
          if (!splitCall || open)
            fixedNoCall[d].push(Range{pv, fe});
          if (open)
            fixOpen.clr(d);
        }
      }
      if (ov.clobber) {
        calls.push(Range{pd, pd});
        if (!splitCall) {
          nonSplitCalls.push(Range{pd, pd});
          for (u32 w = 0; w < countof(allocCallerSaved.w); w++)
            for (u64 m = allocCallerSaved.w[w]; m; m &= m - 1)
              fixedNoCall[w * 64 + (u32)__builtin_ctzll(m)].push(Range{pd, pd});
        }
      }
      for (u32 j = 0; j < ov.un; j++) {
        u32 u = ov.up[j];
        if (isVreg(u)) {
          u32 x = u - VREG0;
          weight[x] += freq;
          useFreq[x] += bfreq[b];
          if (!b)
            sc.useEntry[x] += bfreq[b];
          if (freq > peakFreq[x])
            peakFreq[x] = freq;
          if (openEnd[x] == NONE) {
            openEnd[x] = pu;
            opened.push(x);
          }
        } else if (allocSet.has(u) && !fixOpen.has(u)) {
          fixEnd[u] = pu;
          fixOpen.set(u);
        }
      }
    }
    for (u32 i = csStart, j = callSites.n; i + 1 < j; i++, j--) {
      CallSite tmp = callSites[i];
      callSites[i] = callSites[j - 1];
      callSites[j - 1] = tmp;
    }
    for (u32 x : opened)
      if (openEnd[x] != NONE) {
        live[x].push(Range{bs, openEnd[x]});
        wLen[x] += freq * (double)(openEnd[x] - bs + 1);
        openEnd[x] = NONE;
      }
    // physical registers are never live across blocks
    for (u32 w = 0; w < countof(fixOpen.w); w++)
      for (u64 m = fixOpen.w[w]; m; m &= m - 1) {
        u32 r = w * 64 + (u32)__builtin_ctzll(m);
        fixed[r].push(Range{bs, fixEnd[r]});
        fixedNoCall[r].push(Range{bs, fixEnd[r]});
      }
  }
  for (u32 x = 0; x < nv; x++)
    live[x].finish();
  for (u32 w = 0; w < countof(allocSet.w); w++)
    for (u64 m = allocSet.w[w]; m; m &= m - 1) {
      u32 r = w * 64 + (u32)__builtin_ctzll(m);
      fixed[r].finish();
      fixedNoCall[r].finish();
    }
  calls.finish();
  nonSplitCalls.finish();
  Vec<u8>& remat = sc.remat;
  remat.resize(nv);
  for (u32 x = 0; x < nv; x++) {
    remat[x] = rdefIdx[x] >= 0 && ndefs[x] == 1;
    if (remat[x])
      weight[x] *= (rematDefs[(u32)rdefIdx[x]].flags & MF_INARG) ? 0.85 : 0.25;
  }
}

// The spill weights and the copy partners, of what walk found
void Allocator::weigh() {
  Vec<Ranges>& live = sc.live;
  Vec<double>&weight = sc.weight, &wLen = sc.wLen, &peakFreq = sc.peakFreq;
  Vec<u8>& pinned = sc.pinned;
  Vec<CopyHint>& copies = sc.copies;
  Vec<HeldCopy>& heldCopies = sc.heldCopies;
  // weights per instruction covered, plus 25 so short intervals count by
  // their uses (LLVM's normalizeSpillWeight; Chaitin's cost / degree)
  Vec<double>& raw = sc.raw;
  raw.resize(nv);
  for (u32 x = 0; x < nv; x++)
    raw[x] = weight[x];
  u32 maxEnd[RC_COUNT] = {};
  bool hasCls[RC_COUNT] = {};
  for (u32 x = 0; x < nv; x++)
    if (live[x].n) {
      u32 c = f.vclass[x];
      hasCls[c] = true;
      u32 e = live[x].end();
      if (e > maxEnd[c])
        maxEnd[c] = e;
    }
  Vec<u32>* starts = sc.starts;
  for (u32 c = 0; c < RC_COUNT; c++) {
    if (!hasCls[c])
      continue;
    starts[c].resize(maxEnd[c] + 1);
    memset(starts[c].p, 0, (size_t)(maxEnd[c] + 1) * sizeof(u32));
  }
  for (u32 x = 0; x < nv; x++)
    if (live[x].n)
      starts[f.vclass[x]].p[live[x].start()]++;
  for (u32 c = 0; c < RC_COUNT; c++) {
    if (!hasCls[c])
      continue;
    u32* p = starts[c].p;
    u32 n = maxEnd[c] + 1;
    for (u32 i = 1; i < n; i++)
      p[i] += p[i - 1];
  }
  for (u32 x = 0; x < nv; x++) {
    const Ranges& ix = live[x];
    if (!ix.n)
      continue;
    if (sp.temp[x] || pinned[x]) {
      weight[x] = HUGE_VAL;
      continue;
    }
    double effSize = peakFreq[x] > 0 ? wLen[x] / peakFreq[x] : 0.0;
    if (effSize <= 0.0) {
      u32 size = 0;
      const Range* rp = ix.data();
      for (u32 k = 0; k < ix.n; k++)
        size += rp[k].e - rp[k].s + 1;
      effSize = (double)size;
    }
    weight[x] /= effSize / 2.0 + bias;
    // no interval of the class starts inside: spilling it frees a register
    // for nobody (Chaitin 1982: infinite cost), evict others instead
    const u32* p = starts[f.vclass[x]].p;
    if (p[ix.end()] == p[ix.start()])
      weight[x] = HUGE_VAL;
  }
  for (auto [x, w] : sp.retry)
    if (weight[x] < w)
      weight[x] = w;
  msort(heldCopies, [](const HeldCopy& a, const HeldCopy& b) { return a.x < b.x; });

  // copy partners by vreg (CSR) with their block frequencies
  Vec<u32>& hintAt = sc.hintAt;
  Vec<u32>& hints = sc.hints;
  Vec<double>& hintW = sc.hintW;
  hintAt.assign(nv + 1, 0);
  for (auto& c : copies)
    hintAt[c.x + 1]++;
  for (u32 x = 0; x < nv; x++)
    hintAt[x + 1] += hintAt[x];
  hints.resize(copies.n);
  hintW.resize(copies.n);
  Vec<u32>& fill = sc.fill;
  fill.resize(nv);
  for (u32 x = 0; x < nv; x++)
    fill[x] = hintAt[x];
  for (auto& c : copies) {
    u32 at = fill[c.x]++;
    hints[at] = c.p;
    hintW[at] = c.w;
  }
}

i32 Allocator::pickSpillOrCallSplit(u32 x, u8 c, u32 pos, u32 end, bool avoid, const RegSet (&inOrd)[RC_COUNT],
                                    u32* fixedCur, u32* fixedNoCallCur, u32& callsCur, const u32* inactMinNextLo,
                                    double* cost, double* mem, double save, bool* evict) {
  Vec<Ranges>& live = sc.live;
  Vec<u32>& active = sc.active;
  Vec<AllocScratch::Inact>* inactByReg = sc.inactByReg;
  Vec<u32>& liveCur = sc.liveCur;
  Vec<i32>& assign = sc.assign;
  Vec<u8>& callSplit = sc.callSplit;
  Vec<double>& weight = sc.weight;
  Vec<double>& effWeight = sc.effWeight;
  Vec<u32>& hintAt = sc.hintAt;
  Vec<u32>& hints = sc.hints;
  Vec<CallSite>& callSites = sc.callSites;
  const Ranges& ix = live[x];

  // the loads and stores of y in memory; outside the entry block their frequencies are estimates
  auto inMem = [&](u32 y) {
    double e = sc.remat[y] ? sc.useEntry[y] : sc.useEntry[y] + sc.defEntry[y];
    return UNSURE * (sc.remat[y] ? sc.useFreq[y] : sc.useFreq[y] + sc.defFreq[y]) - (UNSURE - 1) * e;
  };
  // Charge each register for all overlapping intervals it would evict.
  for (u32 r : ord(c)) {
    cost[r] = allowed(x, r) ? 0 : -1;
    mem[r] = 0;
  }
  for (u32 y : active) {
    u32 r = (u32)assign[y];
    if (f.vclass[y] == c) {
      if (cost[r] >= 0) {
        cost[r] += effWeight[y];
        mem[r] += inMem(y);
      }
    } else {
      if (inOrd[c].has(r))
        cost[r] = -1;
      for (u32 a : ri.alias[r])
        cost[a] = -1;
    }
  }
  for (u32 r : ord(c)) {
    if (cost[r] < 0)
      continue;
    if (end >= inactMinNextLo[r]) {
      for (const AllocScratch::Inact& it : inactByReg[r]) {
        if (it.nextLo > end || ix.intersectFrom(live[it.y], liveCur[it.y]) == NONE)
          continue;
        if (it.cls == c) {
          cost[r] += effWeight[it.y];
          mem[r] += inMem(it.y);
        } else {
          cost[r] = -1;
          break;
        }
      }
    }
    if (cost[r] < 0)
      continue;
    for (u32 a : ri.alias[r]) {
      if (end < inactMinNextLo[a])
        continue;
      for (const AllocScratch::Inact& it : inactByReg[a])
        if (it.nextLo <= end && ix.intersectFrom(live[it.y], liveCur[it.y]) != NONE) {
          cost[r] = -1;
          break;
        }
      if (cost[r] < 0)
        break;
    }
  }

  auto conflict = [&](u32 r, Ranges* ranges, u32* cur) {
    if (ranges[r].n && ix.intersectFrom(ranges[r], cur[r]) != NONE)
      return true;
    for (u32 a : ri.alias[r])
      if (ranges[a].n && ix.intersectFrom(ranges[a], cur[a]) != NONE)
        return true;
    return false;
  };
  bool callHit = calls.n && ix.intersectFrom(calls, callsCur) != NONE;
  i32 pick = -1;
  double budget = weight[x];
  // a value that takes a register in any case puts out the holders that cost least in memory
  bool byMem = weight[x] == HUGE_VAL;
  for (u32 r : ord(c))
    if (save == 0 && cost[r] >= 0 && cost[r] < weight[x] && !conflict(r, fixed, fixedCur) &&
        !(callHit && (callClobSet.has(r) || vecCall(c, r))) && (byMem ? pick < 0 || mem[r] < mem[pick] : cost[r] < budget)) {
      pick = (i32)r;
      budget = cost[r];
    }

  // Opening a callee-saved register (save) competes with x in memory, with a register whose
  // values go to memory for it, and with a split around the calls x crosses (Lueh and Gross,
  // "Call-cost directed register allocation", PLDI 1997), by their loads and stores
  double alt = save;
  i32 ev = -1;
  bool xMem = false;
  u32 rent = 0;
  if (save > 0) {
    while (rent < sc.rents.n && sc.rents[rent].end >= pos)
      rent++;
    if (rent == sc.rents.n)
      sc.rents.push(AllocScratch::Rent{0, 0});
    alt -= sc.rents[rent].paid;
  }
  // (in the first scan: the later ones place the spill code of its choices)
  if (save > 0 && !sp.rounds) {
    if (weight[x] != HUGE_VAL && inMem(x) < alt) {
      alt = inMem(x);
      xMem = true;
    }
    for (u32 r : ord(c))
      if (cost[r] > 0 && cost[r] != HUGE_VAL && mem[r] < alt && !conflict(r, fixed, fixedCur) &&
          !(callHit && (callClobSet.has(r) || vecCall(c, r))) && openCost(x, r) <= 0) {
        ev = (i32)r;
        alt = mem[r];
        xMem = false;
      }
  }
  // A split around calls competes with both spilling x and evicting
  // the cheapest occupants of a register preserved across the calls. A call
  // that throws does not return to the reload after it: not into a landing pad.
  if (budget > 0 && (pick < 0 || weight[x] != HUGE_VAL || byMem)) {
    if (f.level > 0 && !sp.temp[x] && !sc.intoPad[x] && callSites.n && callHit &&
        (sc.remat[x] || c != RC_VEC || T.vecSpills())) {
      u32 lo = lowerBoundIdx(0, callSites.n, [&](u32 m) { return callSites[m].pd < pos; });
      double callFreq = 0;
      u32 nCrossed = 0;
      for (u32 k = lo; k < callSites.n && callSites[k].pd <= end; k++)
        if (ix.covers(callSites[k].pu) && ix.covers(callSites[k].pd)) {
          callFreq += callSites[k].freq;
          nCrossed++;
        }
      double spillCost = sc.remat[x] ? sc.useFreq[x] : sc.useFreq[x] + sc.defFreq[x];
      double callCost = sc.remat[x] ? sc.defFreq[x] + callFreq : 2.0 * callFreq;
      if (nCrossed && callCost < spillCost && (save == 0 || (nCrossed == 1 && callCost < alt))) {
        double saveCost = weight[x] == HUGE_VAL ? 0 : weight[x] * (callCost / spillCost);
        i32 csPick = -1, csBest = -1;
        double limit = byMem ? weight[x] : budget - saveCost;
        // For a free register compare the geometric means of total and
        // normalized costs, so a long interval alone cannot dominate.
        bool preferFree = save > 0;
        if (save > 0)
          limit = 0;
        if (pick >= 0 && limit <= 0)
          for (u32 y : active)
            if (assign[y] == pick && !callSplit[y] && weight[y] * sc.raw[y] > saveCost * callCost)
              preferFree = true;
        RegSet freeNoCall;
        bool nonSplitHit = c == RC_VEC && nonSplitCalls.n && ix.intersect(nonSplitCalls) != NONE;
        for (u32 r : ord(c)) {
          if (cost[r] < 0 || (save > 0 && !callClobSet.has(r) && !vecCall(c, r)) || (cost[r] >= limit && !(preferFree && cost[r] == 0)) || conflict(r, fixedNoCall, fixedNoCallCur) ||
              (nonSplitHit && ri.vecClobbered.has(r)) || (byMem && pick >= 0 && mem[r] + callCost >= mem[pick]))
            continue;
          if (cost[r] == 0)
            freeNoCall.set(r);
          if (csBest < 0 || cost[r] < cost[csBest])
            csBest = (i32)r;
        }
        // prefer copy partners so loop phis and return values coalesce
        for (u32 h = hintAt[x]; h < hintAt[x + 1] && csPick < 0; h++) {
          i32 r = hintReg(hints[h], inOrd[c]);
          if (r >= 0 && freeNoCall.has((u32)r))
            csPick = r;
        }
        if (csPick < 0)
          csPick = hopReg(x, inOrd[c], [&](u32 q, u32 r) {
            return freeNoCall.has(r) && allowed(q, r) && (!fixedNoCall[r].n || live[q].intersect(fixedNoCall[r]) == NONE);
          });
        for (u32 pass = avoid ? 0 : 1; pass < 2 && csPick < 0; pass++)
          for (u32 r : ord(c))
            if (freeNoCall.has(r) && (pass || !inSub(r))) {
              csPick = (i32)r;
              break;
            }
        if (csPick < 0)
          csPick = csBest;
        if (csPick >= 0) {
          pick = csPick;
          callSplit[x] = 1;
          effWeight[x] = weight[x] - saveCost;
          ev = -1;
          xMem = false;
          alt = callCost;
        }
      }
    }
  }
  if (save > 0) {
    // as long as not opening the register has cost less than opening it (ski rental: Karlin,
    // Manasse, Rudolph and Sleator, "Competitive snoopy caching", Algorithmica 1988)
    if (pick < 0 && ev < 0 && !xMem) {
      sc.rents.erase(rent);
      return -1;
    }
    sc.rents[rent].paid += alt;
    if (end > sc.rents[rent].end)
      sc.rents[rent].end = end;
  }
  if (pick < 0 && ev >= 0) {
    *evict = true;
    return ev;
  }
  if (pick < 0) {
    spillTo(x);
    return xMem ? -2 : -1;
  }
  return pick;
}

void Allocator::linearScan() {
  Vec<Ranges>& live = sc.live;
  Vec<u32>& order = sc.order;
  order.clear();
  order.reserve(nv);
  Ranges* liveP = live.p;
  bool sorted = true;
  u32 prevStart = 0;
  for (u32 x = 0; x < nv; x++)
    if (liveP[x].n) {
      u32 s = liveP[x].start();
      if (order.n && s < prevStart)
        sorted = false;
      prevStart = s;
      order.push(x);
    }
  // stable sort by start position (preserves vreg id order on ties)
  if (!sorted && order.n > 1)
    msort(order, [&](u32 a, u32 b) { return liveP[a].start() < liveP[b].start(); });
  Vec<i32>& assign = sc.assign;
  Vec<i32>& spill = sc.spill;
  Vec<u8>& callSplit = sc.callSplit;
  Vec<double>& effWeight = sc.effWeight;
  assign.resize(nv);
  spill.resize(nv);
  callSplit.resize(nv);
  effWeight.resize(nv);
  // RegInfo::scratchFree: a class's scratch registers are allocated too,
  // unless a value of the class spills, then it runs again without them;
  // caller saved ones before the first callee saved register, the others last
  Vec<u32>* ordS = sc.ordS;
  for (u32 c = 0; c < RC_COUNT; c++) {
    ordS[c].clear();
    const Vec<u32>& o = f.order[c].n ? f.order[c] : ri.order[c];
    if (!o.n || !ri.scratchFree[c] || ri.scratch[c][0] == ri.scratch[c][1] || sp.noTemps[c])
      continue;
    u32 at = 0;
    while (at < o.n && !ri.calleeSaved.has(o[at]))
      at++;
    for (u32 j = 0; j <= o.n; j++) {
      for (u32 k = 0; k < countof(ri.scratch[c]) && j == at; k++)
        if (ri.scratchFree[c] >> k & 1 && !ri.calleeSaved.has(ri.scratch[c][k]))
          ordS[c].push(ri.scratch[c][k]);
      if (j < o.n)
        ordS[c].push(o[j]);
    }
    for (u32 k = 0; k < countof(ri.scratch[c]); k++)
      if (ri.scratchFree[c] >> k & 1 && ri.calleeSaved.has(ri.scratch[c][k]))
        ordS[c].push(ri.scratch[c][k]);
    withScratch[c] = 1;
  }
  Vec<u32>& restricted = sc.restricted;
  restricted.clear();
  if (f.vsub.n)
    for (u32 x : order)
      if (x < f.vsub.n && f.vsub[x])
        restricted.push(x);
  Vec<u32>& active = sc.active;
  Vec<AllocScratch::Inact>* inactByReg = sc.inactByReg;
  Vec<u32>& liveCur = sc.liveCur;
  Vec<u32>& liveEnd = sc.liveEnd;
  Vec<u32>& hintAt = sc.hintAt;
  Vec<u32>& hints = sc.hints;
  liveCur.resize(nv);
  liveEnd.resize(nv);
  for (u32 x = 0; x < nv; x++)
    if (live[x].n)
      liveEnd[x] = live[x].end();
  u32 lastUse[NPHYS], partnerCur[NPHYS], fixedCur[NPHYS], fixedNoCallCur[NPHYS], callsCur;
  u32 inactMinEv[NPHYS], inactMinNextLo[NPHYS];
  double cost[NPHYS], mem[NPHYS];
  bool brief[RC_COUNT] = {};  // classes with registers in RegInfo::shortEnc; an order all of MFunc's is a choice already
  for (u32 c = 0; c < RC_COUNT; c++)
    for (u32 r : ri.order[c])
      brief[c] |= ri.shortEnc.has(r);
  for (bool again = true; again;) {
    RegSet inOrd[RC_COUNT], used, activeRegs, inactNonEmpty;
    u32 activeAliased = 0;
    bool windowUsed = false;
    for (u32 c = 0; c < RC_COUNT; c++)
      for (u32 r : ord((u8)c))
        inOrd[c].set(r);
    assign.fill(-1);
    spill.fill(-1);
    for (Vec<i32>& v : sc.spare)
      v.clear();
    callSplit.fill(0);
    liveCur.fill(0);
    sc.vdom.assign(nv, -2);
    sc.frameAt.clear();
    for (u32 p : sc.frameAt0)
      sc.frameAt.push(p);
    sc.frameSum = sc.frameSum0;
    for (u32 r = 0; apart && r < NPHYS; r++) {
      sc.saveAt[r].clear();
      sc.saveSum[r] = 0;
    }
    sc.hintRegs.assign(nv, RegSet());
    for (u32 r = 0; r < NPHYS; r++)
      sc.partners[r].clear();
    for (u32 x : order)
      for (u32 h = hintAt[x]; h < hintAt[x + 1]; h++)
        if (!isVreg(hints[h])) {
          sc.hintRegs[x].set(hints[h]);
          if (ri.shortEnc.has(hints[h]))
            sc.partners[hints[h]].push(live[x].start());
        }
    for (u32 x = 0; x < nv; x++)
      effWeight[x] = sc.weight[x];
    f.slots.resize(slots0);
    sc.rents.clear();
    active.clear();
    u32 inactHintCnt[RC_COUNT][NPHYS] = {};
    RegSet inactHintSet[RC_COUNT];
    u32 inactHintTotal[RC_COUNT] = {};
    u32 minInactEvent = NONE;
    for (u32 r = 0; r < NPHYS; r++) {
      inactByReg[r].clear();
      inactMinEv[r] = NONE;
      inactMinNextLo[r] = NONE;
      lastUse[r] = 0;
      partnerCur[r] = 0;
      fixedCur[r] = 0;
      fixedNoCallCur[r] = 0;
    }
    auto pushActive = [&](u32 y, u32 r) {
      active.push(y);
      activeRegs.set(r);
      if (ri.alias[r].n)
        activeAliased++;
    };
    auto dropActive = [&](u32 k, u32 r) {
      activeRegs.clr(r);
      if (ri.alias[r].n)
        activeAliased--;
      active[k] = active.back();
      active.pop();
    };
    auto addInact = [&](u32 r, const AllocScratch::Inact& it) {
      inactByReg[r].push(it);
      inactNonEmpty.set(r);
      u32 ev = it.end + 1 < it.nextLo ? it.end + 1 : it.nextLo;
      if (ev < inactMinEv[r])
        inactMinEv[r] = ev;
      if (ev < minInactEvent)
        minInactEvent = ev;
      if (it.nextLo < inactMinNextLo[r])
        inactMinNextLo[r] = it.nextLo;
      if (hintAt[it.y] < hintAt[it.y + 1]) {
        if (!inactHintCnt[it.cls][r]++)
          inactHintSet[it.cls].set(r);
        inactHintTotal[it.cls]++;
      }
    };
    auto dropInact = [&](u32 r, u32 k) {
      Vec<AllocScratch::Inact>& v = inactByReg[r];
      AllocScratch::Inact it = v[k];
      if (hintAt[it.y] < hintAt[it.y + 1]) {
        if (!--inactHintCnt[it.cls][r])
          inactHintSet[it.cls].clr(r);
        inactHintTotal[it.cls]--;
      }
      v[k] = v.back();
      v.pop();
    };
    callsCur = 0;
    u32 restLo = 0;
    // the last use of y's register before pos
    auto leave = [&](u32 y, u32 pos) {
      u32 e = live[y].endBeforeFrom(pos, liveCur[y]);
      if (assign[y] >= 0 && e > lastUse[assign[y]])
        lastUse[assign[y]] = e;
    };
    for (u32 x : order) {
      const Ranges& ix = live[x];
      u32 pos = ix.start(), end = liveEnd[x];
      for (u32 k = 0; k < active.n;) {
        u32 y = active[k];
        u32 ry = (u32)assign[y];
        if (liveEnd[y] < pos) {
          if (liveEnd[y] > lastUse[ry])
            lastUse[ry] = liveEnd[y];
          dropActive(k, ry);
        } else if (!live[y].coversFrom(pos, liveCur[y])) {
          leave(y, pos);
          addInact(ry, AllocScratch::Inact{y, liveEnd[y], live[y][liveCur[y]].s, f.vclass[y]});
          dropActive(k, ry);
        } else
          k++;
      }
      if (pos >= minInactEvent) {
        minInactEvent = NONE;
        for (u32 wi = 0; wi < countof(inactNonEmpty.w); wi++) {
          for (u64 m = inactNonEmpty.w[wi]; m; m &= m - 1) {
            u32 r = wi * 64 + (u32)__builtin_ctzll(m);
            if (pos < inactMinEv[r]) {
              if (inactMinEv[r] < minInactEvent)
                minInactEvent = inactMinEv[r];
              continue;
            }
            Vec<AllocScratch::Inact>& v = inactByReg[r];
            u32 rEv = NONE, rLo = NONE;
            for (u32 k = 0; k < v.n;) {
              AllocScratch::Inact& it = v[k];
              if (it.end < pos) {
                if (it.end > lastUse[r])
                  lastUse[r] = it.end;
                dropInact(r, k);
              } else if (it.nextLo <= pos) {
                u32 y = it.y;
                if (live[y].coversFrom(pos, liveCur[y])) {
                  pushActive(y, r);
                  dropInact(r, k);
                } else {
                  it.nextLo = live[y][liveCur[y]].s;
                  u32 ev = it.end + 1 < it.nextLo ? it.end + 1 : it.nextLo;
                  if (ev < rEv)
                    rEv = ev;
                  if (it.nextLo < rLo)
                    rLo = it.nextLo;
                  k++;
                }
              } else {
                u32 ev = it.end + 1 < it.nextLo ? it.end + 1 : it.nextLo;
                if (ev < rEv)
                  rEv = ev;
                if (it.nextLo < rLo)
                  rLo = it.nextLo;
                k++;
              }
            }
            inactMinEv[r] = rEv;
            inactMinNextLo[r] = rLo;
            if (!v.n)
              inactNonEmpty.clr(r);
            else if (rEv < minInactEvent)
              minInactEvent = rEv;
          }
        }
      }
      u8 c = f.vclass[x];
      RegSet activeBlocked = activeRegs;
      if (activeAliased) {
        for (u32 y : active)
          for (u32 a : ri.alias[assign[y]])
            activeBlocked.set(a);
      }
      RegSet knownBlocked = activeBlocked;
      RegSet tested = activeBlocked;
      bool callsChecked = !calls.n;
      bool callHit = false;
      auto checkFree = [&](u32 r) -> bool {
        if (tested.has(r))
          return !knownBlocked.has(r);
        tested.set(r);
        if (!callsChecked) {
          callsChecked = true;
          callHit = ix.intersectFrom(calls, callsCur) != NONE;
        }
        if (callHit && (callClobSet.has(r) || vecCall(c, r))) {
          knownBlocked.set(r);
          return false;
        }
        auto hitFixed = [&](u32 reg) {
          if (fixedCur[reg] < fixed[reg].n) {
            Range fr = fixed[reg][fixedCur[reg]];
            if ((fr.e < pos || fr.s <= end) && ix.intersectFrom(fixed[reg], fixedCur[reg]) != NONE)
              return reg != r || !ownCopies(x, r);
          }
          return false;
        };
        auto hitAny = [&](auto&& fn) {
          if (fn(r))
            return true;
          for (u32 a : ri.alias[r])
            if (fn(a))
              return true;
          return false;
        };
        if (hitAny(hitFixed)) {
          knownBlocked.set(r);
          return false;
        }
        auto hitInact = [&](u32 reg) {
          if (end < inactMinNextLo[reg])
            return false;
          for (const AllocScratch::Inact& it : inactByReg[reg])
            if (it.nextLo <= end && ix.intersectFrom(live[it.y], liveCur[it.y]) != NONE)
              return true;
          return false;
        };
        if (hitAny(hitInact)) {
          knownBlocked.set(r);
          return false;
        }
        return true;
      };
      auto saveOf = [&](u32 r) { return !ri.calleeSaved.has(r) ? 0 : apart ? openCost(x, r)
                                                                           : frameSave(x, r, used); };
      // a register free for the whole interval, the highest-frequency copy
      // partner's first; a physical partner only from the order of this pass
      i32 pick = -1;
      if (hintAt[x] < hintAt[x + 1]) {
        double best = 0;
        RegSet tried;
        for (u32 h = hintAt[x]; h < hintAt[x + 1]; h++) {
          i32 r = hintReg(hints[h], inOrd[c]);
          if (r < 0 || tried.has((u32)r) || !allowed(x, (u32)r) || !checkFree((u32)r))
            continue;
          tried.set((u32)r);
          double w = hintWeight(x, r, inOrd[c]);
          if (w > best && (callHit || !keptOut(x, (u32)r))) {
            best = w;
            pick = r;
          }
        }
      }
      if (pick < 0)
        pick = hopReg(x, inOrd[c], [&](u32 q, u32 r) {
          return allowed(x, r) && checkFree(r) && allowed(q, r) && (!fixed[r].n || live[q].intersect(fixed[r]) == NONE) &&
                 (!calls.n || !allocCallerSaved.has(r) || live[q].intersect(calls) == NONE) && (callHit || !keptOut(x, r));
        });
      bool avoid = false;
      if (pick < 0) {
        // an unrestricted vreg overlapping restricted ones leaves them as many
        // registers of their subset where another one is free; also leave registers held by
        // inactive copy-hinted intervals so their partners can coalesce into them
        if (!(x < f.vsub.n && f.vsub[x])) {
          while (restLo < restricted.n && liveEnd[restricted[restLo]] < pos)
            restLo++;
          u32 room = 0;
          for (u32 r : ord(c))
            room += inSub(r) && allowed(x, r) && checkFree(r);
          for (u32 k = restLo; k < restricted.n && room && !avoid; k++) {
            u32 y = restricted[k];
            if (live[y].start() > end)
              break;
            if (liveEnd[y] < pos)
              continue;
            avoid = ix.intersectFrom(live[y], liveCur[y]) != NONE && !--room;
          }
        }
        RegSet inact = inactHintSet[c];
        bool hasInact = inactHintTotal[c] != 0;
        // classes of Target::spreadRegs: the least recently used of those that
        // need no save (no callee saved or scratch register not in use yet), so
        // scheduling and in-order units meet fewer anti and output dependences; copy
        // related vregs keep the first fit, which their partners may share,
        // unless float or vector ones all in one block and x first (two-address
        // copies); not the x87 stack, whose stackifier reorders by fxch instead
        bool spread = (T.spreadRegs >> c & 1) && c != RC_X87 && (hintAt[x] == hintAt[x + 1] || (c != RC_INT && local(ix)));
        for (u32 h = hintAt[x]; h < hintAt[x + 1] && spread; h++)
          spread = isVreg(hints[h]) && assign[hints[h] - VREG0] < 0 && local(live[hints[h] - VREG0]) &&
                   blockOf(live[hints[h] - VREG0].start()) == blockOf(pos);
        bool inLoop = spread && freqs.depth[blockOf(pos)] > 0;
        // of registers as cheap one that the defining instruction reads last, which it may write over,
        // then one of shorter encodings that no copy partner to come would like, then the first
        auto rank = [&](u32 r) {
          if (lastUse[r] + 1 == pos)
            return 3u;
          const Vec<u32>& at = sc.partners[r];
          u32& k = partnerCur[r];
          while (k < at.n && at[k] <= pos)
            k++;
          return ri.shortEnc.has(r) && (k == at.n || at[k] > end) ? 2u : 1u;
        };
        for (u32 pass = avoid || hasInact ? 0 : 1; pass < 2 && pick < 0; pass++) {
          i32 lru = -1, lruSave = -1, low = -1;
          u32 at = 0, atSave = 0;
          bool lruPref = false;
          u32 fit = 0;
          double lowCost = 0;
          for (u32 r : ord(c)) {
            if (fit && (rank(r) <= fit || ri.calleeSaved.has(r) != ri.calleeSaved.has((u32)pick)))
              continue;
            if ((pass || ((!avoid || !inSub(r)) && !inact.has(r))) && allowed(x, r) && checkFree(r)) {
              if (pick < 0)
                pick = (i32)r;
              // of the callee-saved registers the one that costs the least to save
              double oc = apart ? openCost(x, r) : used.has(r) ? frameSave(x, r, used)
                                                               : 0;
              if (!spread) {
                if (sc.zeroBase[x] && ri.needsDisp.has(r))
                  continue;
                if (oc > 0) {
                  if (low < 0 || oc < lowCost) {
                    low = (i32)r;
                    lowCost = oc;
                  }
                  continue;
                }
                pick = (i32)r;
                fit = rank(r);
                if (fit == 3 || !brief[c])
                  break;
                continue;
              }
              u32 fe = fixedCur[r] ? fixed[r][fixedCur[r] - 1].e : 0;
              if (callsCur && allocCallerSaved.has(r) && calls[callsCur - 1].e > fe)
                fe = calls[callsCur - 1].e;
              u32 u = fe > lastUse[r] ? fe : lastUse[r];
              // last read by the defining instruction itself: no anti dependence
              // (after the registers never used)
              if (u + 1 == pos)
                u = 1;
              bool isScr = false;
              for (u32 k = 0; k < countof(ri.scratch[c]); k++)
                isScr |= r == ri.scratch[c][k];
              bool save = ri.calleeSaved.has(r) || (f.window.has(r) && !windowUsed) || isScr;
              // RegInfo::shortEnc first, then the least recently used
              bool p = ri.shortEnc.has(r) || (c == RC_FP && T.spreadFP);
              if (((used.has(r) && oc <= 0) || !save) && (lru < 0 || p > lruPref || (p == lruPref && u < at))) {
                lru = (i32)r;
                at = u;
                lruPref = p;
              } else if (inLoop && !isScr && ri.calleeSaved.has(r) && !f.window.has(r) && (lruSave < 0 || u < atSave)) {
                lruSave = (i32)r;
                atSave = u;
              }
            }
          }
          // in a loop, break immediate anti dependences (last use within 3 insts)
          // before reusing the same register: try inactive registers in pass 1,
          // or open an unused callee-saved register once for the whole loop
          if (inLoop && lru >= 0 && at > 1 && at + 6 >= pos) {
            if (!pass && !avoid) {
              pick = -1;
              continue;
            }
            if (lruSave >= 0 && atSave < at)
              lru = lruSave;
          }
          if (lru >= 0)
            pick = lru;
          if (!fit && low >= 0)
            pick = low;
          // none without saves but those left to the inactive intervals' partners: these too
          if (!pass && pick >= 0 && saveOf((u32)pick) > 0)
            pick = -1;
        }
      }
      // what opening pick, a callee-saved register, costs: weighed against the value in
      // memory or stored around a call (pickSpillOrCallSplit)
      double save = pick >= 0 ? saveOf((u32)pick) : 0;
      // the values in pick go to memory
      auto evictFrom = [&]() {
        for (u32 k = 0; k < active.n;) {
          u32 y = active[k];
          if (assign[y] == pick) {
            assign[y] = -1;
            callSplit[y] = 0;
            spillTo(y);
            dropActive(k, (u32)pick);
          } else
            k++;
        }
        Vec<AllocScratch::Inact>& v = inactByReg[pick];
        u32 rEv = NONE, rLo = NONE;
        for (u32 k = 0; k < v.n;) {
          const AllocScratch::Inact& it = v[k];
          if (it.nextLo <= end && ix.intersectFrom(live[it.y], liveCur[it.y]) != NONE) {
            u32 y = it.y;
            assign[y] = -1;
            callSplit[y] = 0;
            spillTo(y);
            dropInact((u32)pick, k);
          } else {
            u32 ev = it.end + 1 < it.nextLo ? it.end + 1 : it.nextLo;
            if (ev < rEv)
              rEv = ev;
            if (it.nextLo < rLo)
              rLo = it.nextLo;
            k++;
          }
        }
        inactMinEv[pick] = rEv;
        inactMinNextLo[pick] = rLo;
        if (!v.n)
          inactNonEmpty.clr((u32)pick);
      };
      if (save > 0 && !f.size && f.level) {
        bool evict = false;
        i32 r = pickSpillOrCallSplit(x, c, pos, end, false, inOrd, fixedCur, fixedNoCallCur, callsCur, inactMinNextLo,
                                     cost, mem, save, &evict);
        if (r == -2)
          continue;
        if (r >= 0)
          pick = r;
        if (evict)
          evictFrom();
      }
      if (pick < 0) {
        pick = pickSpillOrCallSplit(x, c, pos, end, avoid, inOrd, fixedCur, fixedNoCallCur, callsCur, inactMinNextLo,
                                    cost, mem, 0, nullptr);
        if (pick < 0)
          continue;
        evictFrom();
      }
      setReg(x, (u32)pick);
      used.set((u32)pick);
      saveFor(x, (u32)pick);
      windowUsed |= f.window.has((u32)pick);
      pushActive(x, (u32)pick);
    }
    // a temporary without a register: the class reserves its scratch registers
    again = false;
    for (u32 x : order)
      if (assign[x] < 0 && sp.temp[x] && withScratch[f.vclass[x]]) {
        withScratch[f.vclass[x]] = 0;
        sp.noTemps[f.vclass[x]] = 1;
        again = true;
      }
    // spill code of a class takes its scratch registers (a class allocating
    // them rewrites its spilled values instead): classes sharing their
    // storage (the same registers or RegInfo::alias) leave theirs unallocated
    for (u32 x : order)
      for (u32 c = 0; c < RC_COUNT && assign[x] < 0 && !withScratch[f.vclass[x]]; c++)
        for (u32 k = 0; k < countof(ri.scratch[c]) && withScratch[c] && c != f.vclass[x]; k++)
          for (u32 j = 0; j < countof(ri.scratch[f.vclass[x]]); j++)
            if (overlaps(ri.scratch[f.vclass[x]][j], ri.scratch[c][k])) {
              withScratch[c] = 0;
              sp.noTemps[c] = 1;
              again = true;
              break;
            }
    bool inMemory = false;
    for (u32 x : order)
      inMemory |= assign[x] < 0;
    if (!again && (sc.copies.n || apart || inMemory)) {
      // Post-scan copy recoloring: linear scan visits intervals in start-position
      // order, so an earlier vreg (e.g. a pre-dispatch phi) cannot see the
      // register later assigned to a call-crossing copy partner. Recolor vregs to
      // a free copy-partner register when it strictly increases coalesced weight.
      struct RegSpan {
        u32 s, e, maxE, y;
      };
      Vec<RegSpan> byReg[NPHYS];
      for (u32 x : order)
        if (assign[x] >= 0) {
          Vec<RegSpan>& v = byReg[assign[x]];
          u32 e = liveEnd[x];
          u32 me = v.n && v.back().maxE > e ? v.back().maxE : e;
          v.push(RegSpan{live[x].start(), e, me, x});
        }
      auto regFree = [&](u32 x, u8 c, u32 r) -> bool {
        if (!inOrd[c].has(r) || !allowed(x, r))
          return false;
        if (keptOut(x, r) && !(calls.n && live[x].intersect(calls) != NONE))
          return false;
        if (!used.has(r) && (ri.calleeSaved.has(r) || (f.window.has(r) && !windowUsed)))
          return false;
        const Ranges& ix = live[x];
        if (calls.n && (callClobSet.has(r) || vecCall(c, r)) && ix.intersect(calls) != NONE)
          return false;
        u32 pos = ix.start(), end = liveEnd[x];
        auto conflicts = [&](u32 q) -> bool {
          if (fixed[q].n && ix.intersect(fixed[q]) != NONE && (q != r || !ownCopies(x, r)))
            return true;
          const Vec<RegSpan>& v = byReg[q];
          u32 lo = lowerBoundIdx(0, v.n, [&](u32 m) { return v[m].maxE < pos; });
          for (u32 j = lo; j < v.n; j++) {
            if (v[j].s > end)
              break;
            if (v[j].e >= pos && ix.intersect(live[v[j].y]) != NONE)
              return true;
          }
          return false;
        };
        if (conflicts(r))
          return false;
        for (u32 a : ri.alias[r])
          if (conflicts(a))
            return false;
        return true;
      };
      auto leave = [&](u32 x) {
        Vec<RegSpan>& oldv = byReg[assign[x]];
        for (u32 j = 0; j < oldv.n; j++)
          if (oldv[j].y == x) {
            oldv.erase(j);
            u32 m = j ? oldv[j - 1].maxE : 0;
            for (u32 k = j; k < oldv.n; k++) {
              if (oldv[k].e > m)
                m = oldv[k].e;
              if (oldv[k].maxE == m)
                break;
              oldv[k].maxE = m;
            }
            break;
          }
      };
      auto moveTo = [&](u32 x, u32 r) {
        if (assign[x] >= 0)
          leave(x);
        Vec<RegSpan>& newv = byReg[r];
        u32 xs = live[x].start(), xe = liveEnd[x];
        u32 lo = lowerBoundIdx(0, newv.n, [&](u32 m) { return newv[m].s < xs; });
        u32 m = lo ? newv[lo - 1].maxE : 0;
        if (xe > m)
          m = xe;
        newv.insert(lo, RegSpan{xs, xe, m, x});
        for (u32 k = lo + 1; k < newv.n && newv[k].maxE < m; k++)
          newv[k].maxE = m;
        assign[x] = (i32)r;
        used.set(r);
        saveFor(x, r);
      };
      // Second chance (Traub, Holloway and Smith, PLDI 1998): a value left in memory takes a
      // register where the accesses that saves outweigh those its holders get (not by weights)
      if (f.level && inMemory) {
        Vec<u32> second, out;
        for (u32 x : order)
          if (assign[x] < 0 && live[x].n && !sp.temp[x] && !sc.remat[x] && sc.weight[x] != HUGE_VAL && withScratch[f.vclass[x]])
            second.push(x);
        auto inMem = [&](u32 y) { return sc.remat[y] ? sc.useFreq[y] : sc.useFreq[y] + sc.defFreq[y]; };
        msort(second, [&](u32 a, u32 b) { return inMem(a) > inMem(b); });
        // the stores and loads around the calls y lives through
        auto aroundCalls = [&](u32 y) {
          const Ranges& iy = live[y];
          double freq = 0;
          if (calls.n && iy.intersect(calls) != NONE)
            for (u32 k = lowerBoundIdx(0, sc.callSites.n, [&](u32 m) { return sc.callSites[m].pd < iy.start(); });
                 k < sc.callSites.n && sc.callSites[k].pd <= iy.end(); k++)
              if (iy.covers(sc.callSites[k].pu) && iy.covers(sc.callSites[k].pd))
                freq += sc.callSites[k].freq;
          return sc.remat[y] ? sc.defFreq[y] + freq : 2.0 * freq;
        };
        // what the values of q cost that x would put out, false: x cannot take q
        auto holders = [&](u32 x, u32 q, const Ranges* fix, double& sum, Vec<u32>* ys) {
          const Ranges& ix = live[x];
          if (fix[q].n && ix.intersect(fix[q]) != NONE)
            return false;
          const Vec<RegSpan>& v = byReg[q];
          u32 pos = ix.start(), end = ix.end();
          for (u32 j = lowerBoundIdx(0, v.n, [&](u32 m) { return v[m].maxE < pos; }); j < v.n && v[j].s <= end; j++)
            if (v[j].e >= pos && ix.intersect(live[v[j].y]) != NONE) {
              u32 y = v[j].y;
              if (sc.weight[y] == HUGE_VAL || sp.temp[y])
                return false;
              sum += inMem(y) - (callSplit[y] ? aroundCalls(y) : 0);
              if (ys)
                ys->push(y);
            }
          return true;
        };
        for (u32 x : second) {
          u8 c = f.vclass[x];
          const Ranges& ix = live[x];
          bool callHit = calls.n && ix.intersect(calls) != NONE;
          double callCost = callHit ? aroundCalls(x) : 0, best = 0;
          bool canSplit = callCost > 0 && callCost < inMem(x) && !sc.intoPad[x] && (c != RC_VEC || T.vecSpills());
          i32 pick = -1;
          bool pickSplit = false;
          for (u32 r : ord(c)) {
            bool clob = callHit && (callClobSet.has(r) || vecCall(c, r));
            if (!inOrd[c].has(r) || !allowed(x, r) || (keptOut(x, r) && !callHit) || (clob && !canSplit) ||
                (!used.has(r) && (ri.calleeSaved.has(r) || f.window.has(r))) || (ri.calleeSaved.has(r) && apart && openCost(x, r) > 0) ||
                (clob && c == RC_VEC && nonSplitCalls.n && ix.intersect(nonSplitCalls) != NONE))
              continue;
            const Ranges* fix = clob ? fixedNoCall : fixed;
            double sum = clob ? callCost : 0;
            bool ok = holders(x, r, fix, sum, nullptr);
            for (u32 a : ri.alias[r])
              ok = ok && holders(x, a, fix, sum, nullptr);
            if (ok && inMem(x) - sum > best) {
              best = inMem(x) - sum;
              pick = (i32)r;
              pickSplit = clob;
            }
          }
          if (pick < 0)
            continue;
          double sum = 0;
          out.clear();
          holders(x, (u32)pick, pickSplit ? fixedNoCall : fixed, sum, &out);
          for (u32 a : ri.alias[(u32)pick])
            holders(x, a, pickSplit ? fixedNoCall : fixed, sum, &out);
          if (spill[x] >= 0)
            sc.spare[c].push(spill[x]);
          spill[x] = -1;
          for (u32 y : out) {
            leave(y);
            assign[y] = -1;
            callSplit[y] = 0;
            spillTo(y);
          }
          moveTo(x, (u32)pick);
          setReg(x, (u32)pick);
          callSplit[x] = pickSplit;
          effWeight[x] = sc.weight[x] * (pickSplit ? 1 - callCost / inMem(x) : 1);
        }
      }
      // a value stored around its calls takes a callee-saved register that others opened
      // after it, where that saves it nowhere else
      for (u32 x : order) {
        if (!apart || assign[x] < 0 || !callSplit[x])
          continue;
        u8 c = f.vclass[x];
        for (u32 r : ord(c))
          if (ri.calleeSaved.has(r) && used.has(r) && openCost(x, r) <= 0 && regFree(x, c, r)) {
            moveTo(x, r);
            callSplit[x] = 0;
            break;
          }
      }
      for (u32 pass = 0; pass < 3; pass++) {
        bool changed = false;
        for (u32 k = order.n; k--;) {
          u32 x = order[k];
          if (assign[x] < 0 || callSplit[x] || hintAt[x] == hintAt[x + 1])
            continue;
          u8 c = f.vclass[x];
          u32 cur = (u32)assign[x];
          double bestW = hintWeight(x, (i32)cur, inOrd[c]);
          RegSet tried;
          tried.set(cur);
          i32 bestR = -1;
          for (u32 h = hintAt[x]; h < hintAt[x + 1]; h++) {
            u32 p = hints[h];
            if (p == VREG0 + x)
              continue;
            i32 r = hintReg(p, inOrd[c]);
            if (r < 0 || tried.has((u32)r))
              continue;
            tried.set((u32)r);
            double w = hintWeight(x, r, inOrd[c]);
            if (w > bestW && regFree(x, c, (u32)r)) {
              bestW = w;
              bestR = r;
            }
          }
          if (bestR >= 0) {
            moveTo(x, (u32)bestR);
            changed = true;
          }
        }
        if (!changed)
          break;
      }
    }
  }
  for (u32 x : order)
    if (assign[x] < 0 && sc.pinned[x])
      fatal("internal: no register for the def of a branch in '%s'", S(f.name));
}

void Allocator::rewriteLoopSpills(Vec<u8>& split) {
  Vec<Ranges>& live = sc.live;
  Vec<i32>& assign = sc.assign;
  Vec<u8>& remat = sc.remat;
  Vec<i32>& rdefIdx = sc.rdefIdx;
  Vec<MInst>& rematDefs = sc.rematDefs;
  Vec<double>& weight = sc.weight;
  Vec<double>& raw = sc.raw;
  Vec<u32>& first = sc.first;

  f.slots.resize(slots0);
  sp.rounds++;
  bool allowSplit = sp.rounds <= 16;
  // Split spilled vregs at loop boundaries into loop temporaries (read-only and
  // read-write when exits are clean), and split live-through vregs around hot
  // loops when doing so frees a register for a heavier spilled vreg inside
  // (Callahan and Koblenz, PLDI 1991).
  Loops L(f, T);
  Vec<Vec<LoopTempSpec>> at;
  Vec<Vec<u32>> defAt, useAt, defBlocks;
  at.resize(nv);
  defAt.resize(nv);
  useAt.resize(nv);
  defBlocks.resize(nv);
  const u32 W = (nv + 63) / 64;
  Vec<u64> touched;  // by loop the vregs its instructions name, W words each
  if (L.body.n)
    touched.assign(L.body.n * W, 0);
  Vec<u32> us, ds, cand, chain, accBlocks;
  Vec<Vec<u32>> rebuild;  // by loop: addresses cheaper at their uses
  Vec<u8> input;
  if (addresses.n && L.body.n) {
    input.assign(nv, 0);
    rebuild.resize(L.body.n);
    u32 n = 0;
    for (const AddrCand& ac : addresses) {
      u32 x = ac.x;
      if (sc.ndefs[x] != 1 || assign[x] < 0 || sc.useFreq[x] >= sc.defFreq[x] || sp.temp[x])
        continue;
      input[ac.m.r[1] - VREG0] = input[ac.m.r[2] - VREG0] = 1;
      addresses[n++] = ac;
    }
    addresses.resize(n);
  }
  u32 pos = 1;
  for (u32 b = 0; b < nb && L.body.n; b++)
    for (const MInst& m : f.blocks[b].insts) {
      if (m.flags & MF_DBG)
        continue;
      InstOpsView ov = instOperandsView(T, f, m, us, ds);
      for (u32 j = 0; j < ov.dn; j++) {
        u32 d = ov.dp[j];
        if (isVreg(d)) {
          u32 x = d - VREG0;
          if (split[x] || (input.n && input[x]))
            defAt[x].push(pos);
          if (split[x])
            defBlocks[x].push(b);
          for (i32 l = L.inner[b]; l >= 0; l = L.parent[(u32)l])
            touched[(u32)l * W + x / 64] |= 1ull << (x % 64);
        }
      }
      pos += 2;
      for (u32 j = 0; j < ov.un; j++) {
        u32 u = ov.up[j];
        if (isVreg(u)) {
          u32 x = u - VREG0;
          if (split[x])
            useAt[x].push(b);
          for (i32 l = L.inner[b]; l >= 0; l = L.parent[(u32)l])
            touched[(u32)l * W + x / 64] |= 1ull << (x % 64);
        }
      }
    }
  // Rebuild a cheap address at its less frequent uses if neither input
  // is spilled or redefined while the address is live (Briggs et al. 1992).
  if (input.n)
    for (u32 idx = 0; idx < addresses.n; idx++) {
      const AddrCand& ac = addresses[idx];
      u32 x = ac.x, b = ac.b;
      const MInst& m = ac.m;
      i32 l = L.inner[b];
      if (input[x] || l < 0 || L.body[l][0] != b)
        continue;
      bool safe = true;
      for (u32 j = 1; j <= m.nu; j++) {
        u32 y = m.r[j] - VREG0;
        if (assign[y] < 0)
          safe = false;
        else
          for (u32 p : defAt[y])
            if (live[x].covers(p))
              safe = false;
      }
      if (safe)
        rebuild[l].push(idx);
    }
  while (sp.within.n < nv)
    sp.within.push(-1);
  for (u32 x = 0; x < nv; x++)
    if (split[x] && (!remat[x] || (rematDefs[(u32)rdefIdx[x]].flags & MF_INARG)) && !sp.temp[x] &&
        (useAt[x].n || (allowSplit && !remat[x] && defBlocks[x].n)))
      cand.push(x);
  msort(cand, [&](u32 a, u32 b) { return weight[a] > weight[b]; });
  // per loop and register the weight of the values it holds in the loop or
  // at its preheader's jump (fixed uses and claimed ones: HUGE_VAL);
  // live-through vregs with clean exits are priced at their boundary split cost
  Vec<Vec<LiveThruSpec>> ltList;
  ltList.resize(L.body.n);
  Vec<Vec<u32>> ltDone;  // by vreg: loops it is already scheduled to split around
  ltDone.resize(nv);
  Vec<LiveThruSpec> ltSplits;
  Vec<double> held;
  Vec<u8> known, defd, callIn;
  held.resize(L.body.n * NPHYS);
  known.assign(L.body.n, 0);
  defd.resize(L.body.n);
  callIn.resize(L.body.n);
  auto add = [&](double* c, u32 r, double w) {
    c[r] += w;
    for (u32 a : ri.alias[r])
      c[a] += w;
  };
  Vec<LoopExit> ltExits, rwExits;
  auto heldIn = [&](u32 l) {
    double* c = &held[l * NPHYS];
    if (known[l])
      return c;
    known[l] = 1;
    for (u32 r = 0; r < NPHYS; r++)
      c[r] = 0;
    Ranges span;
    for (u32 b : L.body[l])
      span.push(Range{2 * first[b], first[b + 1] > first[b] ? 2 * first[b + 1] - 1 : 2 * first[b]});
    if (L.pre[l] >= 0) {
      u32 P = (u32)L.pre[l];
      if (first[P + 1] > first[P])
        span.push(Range{2 * first[P + 1] - 2, 2 * first[P + 1] - 1});
    }
    span.finish();
    callIn[l] = calls.intersect(span) != NONE;
    for (u32 r = 0; r < NPHYS; r++)
      if ((fixed[r].n && fixed[r].intersect(span) != NONE) || (callIn[l] && allocCallerSaved.has(r)))
        add(c, r, HUGE_VAL);
    u32 h = L.body[l][0];
    for (u32 y = 0; y < nv; y++) {
      if (assign[y] < 0 || split[y] || !live[y].n || live[y].intersect(span) == NONE)
        continue;
      double yw = weight[y] == HUGE_VAL ? HUGE_VAL : raw[y];
      if (allowSplit && L.pre[l] >= 0 && !sp.temp[y] && !remat[y] && !sc.pinned[y] &&
          (f.vclass[y] != RC_VEC || T.vecSpills()) && lv.liveIn(h, y) &&
          !(touched[l * W + y / 64] >> (y % 64) & 1) &&
          findLoopExits(f, T, L, lv, l, y, ltExits) && ltExits.n) {
        double scost = freqs.freq[(u32)L.pre[l]];
        for (const LoopExit& ex : ltExits)
          scost += freqs.freq[ex.b];
        if (scost < yw) {
          add(c, (u32)assign[y], scost);
          LiveThruSpec& lc = ltList[l].add();
          lc.y = y;
          lc.l = l;
          lc.exits = std::move(ltExits);
          continue;
        }
      }
      add(c, (u32)assign[y], yw);
    }
    return c;
  };
  auto nested = [&](u32 a, u32 b) { return L.has(a, L.body[b][0]) || L.has(b, L.body[a][0]); };
  auto ltReady = [&](u32 l, u32 r, bool& hasLt) {
    hasLt = false;
    for (const LiveThruSpec& lc : ltList[l]) {
      if (!overlaps((u32)assign[lc.y], r) || split[lc.y])
        continue;
      hasLt = true;
      for (u32 o : ltDone[lc.y])
        if (o == l || nested(l, o))
          return false;
    }
    return true;
  };
  auto commitLt = [&](u32 l, u32 r) {
    for (const LiveThruSpec& lc : ltList[l]) {
      if (!overlaps((u32)assign[lc.y], r) || split[lc.y])
        continue;
      ltDone[lc.y].push(l);
      LiveThruSpec& ls = ltSplits.add();
      ls.y = lc.y;
      ls.l = l;
      for (const LoopExit& ex : lc.exits)
        ls.exits.push(ex);
    }
  };
  for (u32 x : cand) {
    defd.fill(0);
    for (u32 p : defAt[x])
      for (i32 l = L.inner[blockOf(p)]; l >= 0; l = L.parent[(u32)l])
        defd[(u32)l] = 1;
    i32 w = sp.within[x];
    accBlocks.clear();
    for (u32 b : useAt[x])
      accBlocks.push(b);
    if (allowSplit && !remat[x])
      for (u32 b : defBlocks[x])
        accBlocks.push(b);
    bool freedLocal = false;
    for (u32 b : accBlocks) {
      if (freedLocal)
        break;
      // Trade a header address for an invariant read every iteration.
      // Price one avoided reload over the header for the remaining scans.
      i32 l0 = L.inner[b];
      if (rebuild.n && l0 >= 0 && rebuild[l0].n && L.body[l0][0] == b && !defd[l0] && !at[x].n && !remat[x] && f.vclass[x] == RC_INT) {
        while (rebuild[l0].n && ltDone[addresses[rebuild[l0].back()].x].n)
          rebuild[l0].pop();
        double reload = freqs.freq[b] / (first[b + 1] - first[b] + bias);
        if (rebuild[l0].n && reload > weight[x]) {
          const AddrCand& ac = addresses[rebuild[l0].back()];
          rebuild[l0].pop();
          u32 y = ac.x;
          rdefIdx[y] = (i32)rematDefs.n;
          rematDefs.push(ac.m);
          remat[y] = split[y] = 1;
          split[x] = 0;
          sp.retry.push(makePair(x, reload));
          break;
        }
      }
      bool covered = false, inside = w < 0;
      for (const LoopTempSpec& s : at[x])
        covered |= L.has(s.l, b);
      chain.clear();
      for (i32 l = L.inner[b]; l >= 0 && !covered; l = L.parent[(u32)l]) {
        if ((i32)L.body[(u32)l][0] == w) {
          inside = true;
          break;
        }
        if (!defd[(u32)l] || (allowSplit && !remat[x]))
          chain.push((u32)l);
      }
      for (u32 k = chain.n; k-- > 0 && inside && !covered;) {
        u32 l = chain[k];
        bool clash = L.pre[l] < 0;
        for (const LoopTempSpec& o : at[x])
          clash |= nested(l, o.l);
        if (clash)
          continue;
        bool rw = defd[l] != 0;
        bool liveInH = !rw || lv.liveIn(L.body[l][0], x);
        rwExits.clear();
        if (rw && !findLoopExits(f, T, L, lv, l, x, rwExits))
          continue;
        bool hasOutside = !rw || liveInH || rwExits.n > 0;
        if (!hasOutside) {
          for (u32 u : useAt[x])
            if (!L.has(l, u)) {
              hasOutside = true;
              break;
            }
          for (u32 d : defBlocks[x])
            if (!L.has(l, d)) {
              hasOutside = true;
              break;
            }
        }
        double gain = 0;
        for (u32 u : useAt[x])
          gain += L.has(l, u) ? freqs.freq[u] : 0;
        if (rw)
          for (u32 d : defBlocks[x])
            gain += L.has(l, d) ? freqs.freq[d] : 0;
        if (hasOutside) {
          if (liveInH)
            gain -= freqs.freq[(u32)L.pre[l]];
          for (const LoopExit& ex : rwExits)
            gain -= freqs.freq[ex.b];
        }
        if (gain <= 0)
          continue;
        double* c = heldIn(l);
        i32 r = -1;
        bool rHasLt = false;
        for (u32 q : ord(f.vclass[x])) {
          if (!allowed(x, q) || (callIn[l] && vecCall(f.vclass[x], q)) || c[q] >= gain)
            continue;
          bool hasLt = false;
          if (!ltReady(l, q, hasLt))
            continue;
          if (!hasOutside && (!hasLt || at[x].n))
            continue;
          if (r < 0 || c[q] < c[r]) {
            r = (i32)q;
            rHasLt = hasLt;
          }
        }
        if (r < 0)
          continue;
        if (rHasLt)
          commitLt(l, (u32)r);
        for (u32 o = 0; o < L.body.n; o++)
          if (L.pre[o] >= 0 && nested(l, o))
            add(heldIn(o), (u32)r, HUGE_VAL);
        if (!hasOutside) {
          // Loop-local vreg: freeing a live-through register in l is enough; keep x intact.
          split[x] = 0;
          freedLocal = true;
          covered = true;
          break;
        }
        LoopTempSpec& spec = at[x].add();
        spec.l = l;
        spec.rw = rw;
        spec.loadInPre = liveInH;
        spec.exits = std::move(rwExits);
        covered = true;
      }
    }
  }
  // each spilled vreg its own slot, coalesced after the allocation (coalesceSlots)
  Vec<i32> slot;
  slot.assign(nv, -1);
  for (u32 x = 0; x < nv; x++)
    if (split[x] && !remat[x] && sp.home[x] >= 0)
      slot[x] = sp.home[x];
    else if (split[x] && !remat[x])
      slot[x] = (i32)allocSpillSlot(f, T, f.vclass[x]);
  // Coalesce copy relays (loop phis) into a non-interfering spilled copy
  // partner's slot where the reloads and stores of the copies run more often
  // than the relay's other references (other: with those copies, too).
  Vec<u8> relay;
  relay.assign(nv, 1);
  Vec<double> other;
  other.assign(nv, 0.0);
  Vec<i32> relayPartner;
  relayPartner.assign(nv, -1);
  Vec<double> relayWeight;
  relayWeight.assign(nv, 0.0);
  for (u32 x = 0; x < nv; x++)
    if (split[x] || remat[x] || sp.temp[x] || sp.home[x] >= 0 || !live[x].n || sc.pinned[x])
      relay[x] = 0;
  for (u32 b = 0; b < f.blocks.n; b++) {
    double bf = freqs.freq[b];
    for (const MInst& m : f.blocks[b].insts) {
      if (m.flags & MF_DBG)
        continue;
      u32 cd, cs;
      if (T.isCopy(m, cd, cs) && cd != cs && ri.classOf(f, cd) == ri.classOf(f, cs)) {
        auto note = [&](u32 a, u32 p) {
          if (!isVreg(a) || !isVreg(p))
            return;
          u32 ya = a - VREG0, xp = p - VREG0;
          if (ya >= nv || xp >= nv || !relay[ya])
            return;
          other[ya] += bf;
          if (split[xp] && !remat[xp] && !at[xp].n && !ltDone[xp].n && slot[xp] >= 0) {
            if (relayPartner[ya] == (i32)xp)
              relayWeight[ya] += bf;
            else if (bf > relayWeight[ya]) {
              relayPartner[ya] = (i32)xp;
              relayWeight[ya] = bf;
            }
          }
        };
        note(cd, cs);
        note(cs, cd);
        continue;
      }
      for (u32 j = 0; j < (u32)m.nd + m.nu; j++)
        if (isVreg(m.r[j]) && m.r[j] - VREG0 < nv)
          other[m.r[j] - VREG0] += bf;
    }
  }
  Vec<Vec<u32>> slotUsers;
  slotUsers.resize(f.slots.n);
  for (u32 x = 0; x < nv; x++)
    if (split[x] && !remat[x] && slot[x] >= 0 && (u32)slot[x] < slotUsers.n)
      slotUsers[(u32)slot[x]].push(x);
  for (u32 y = 0; y < nv; y++) {
    // a vreg split around loops keeps its register: spillEverywhere stores and
    // reloads it at those loops, which a relay spilled everywhere never fills
    if (!relay[y] || relayPartner[y] < 0 || other[y] >= 2 * relayWeight[y] || at[y].n || ltDone[y].n)
      continue;
    u32 x = (u32)relayPartner[y];
    i32 s = slot[x];
    if (s < 0 || (u32)s >= slotUsers.n)
      continue;
    bool hit = false;
    for (u32 z : slotUsers[(u32)s])
      if (live[y].intersect(live[z]) != NONE) {
        hit = true;
        break;
      }
    if (hit)
      continue;
    split[y] = 1;
    slot[y] = s;
    slotUsers[(u32)s].push(y);
  }
  spillEverywhere(f, T, sp, split, remat, rdefIdx, rematDefs, slot, L, at, ltSplits);
}

// interns a debug marker's location in dbgPool, O(1) through an open-addressed
// index (dbgHash, slot = pool index + 1, 0 empty) kept at most half full
static RIVR_NOINLINE i32 internDbg(Vec<MInst>& dbgPool, Vec<u32>& dbgHash, const MInst& dm) {
  auto hashOf = [](const MInst& m) -> u64 {
    u64 h = 0x9e3779b97f4a7c15ull;
    auto mix = [&](u64 v) { h = (h ^ v) * 0xff51afd7ed558ccdull; h ^= h >> 32; };
    mix(m.sym);
    mix(m.aux);
    mix(((u64)m.r[0] << 32) | m.r[1]);
    mix((u64)m.imm);
    mix((u32)m.coff);
    return h;
  };
  auto same = [](const MInst& o, const MInst& m) {
    return o.sym == m.sym && o.aux == m.aux && o.r[0] == m.r[0] && o.r[1] == m.r[1] && o.imm == m.imm && o.coff == m.coff;
  };
  if (dbgHash.n < 2 * (dbgPool.n + 1)) {
    u32 cap = dbgHash.n ? dbgHash.n * 2 : 64;
    while (cap < 2 * (dbgPool.n + 1))
      cap *= 2;
    dbgHash.assign(cap, 0);
    for (u32 k = 0; k < dbgPool.n; k++) {
      u32 sl = (u32)hashOf(dbgPool[k]) & (cap - 1);
      while (dbgHash[sl])
        sl = (sl + 1) & (cap - 1);
      dbgHash[sl] = k + 1;
    }
  }
  u32 mask = dbgHash.n - 1, sl = (u32)hashOf(dm) & mask;
  for (; dbgHash[sl]; sl = (sl + 1) & mask)
    if (same(dbgPool[dbgHash[sl] - 1], dm))
      return (i32)dbgHash[sl] - 1;
  dbgPool.push(dm);
  dbgHash[sl] = dbgPool.n;
  return (i32)dbgPool.n - 1;
}

RIVR_NOINLINE void Allocator::computeSplitDbg(Vec<i32>& varMap, Vec<MInst>& dbgPool, Vec<u32>& dbgHash,
                                              Vec<Vec<i32>>& dbgIn, u32& nsv) {
  u32 maxVar = 0;
  for (const MBlock& mb : f.blocks)
    for (const MInst& m : mb.insts)
      if (m.flags & MF_DBG)
        for (u32 p = 0; p < dbgPieces(m); p++)
          if (dbgKind(m, p) == DK_REG && isVreg(m.r[p]) && sc.callSplit[m.r[p] - VREG0] && sc.assign[m.r[p] - VREG0] >= 0)
            if (m.sym + 1 > maxVar)
              maxVar = m.sym + 1;
  if (!maxVar)
    return;
  varMap.assign(maxVar, -1);
  for (const MBlock& mb : f.blocks)
    for (const MInst& m : mb.insts)
      if ((m.flags & MF_DBG) && m.sym < maxVar && varMap[m.sym] < 0)
        for (u32 p = 0; p < dbgPieces(m); p++)
          if (dbgKind(m, p) == DK_REG && isVreg(m.r[p]) && sc.callSplit[m.r[p] - VREG0] && sc.assign[m.r[p] - VREG0] >= 0) {
            varMap[m.sym] = (i32)nsv++;
            break;
          }
  const Preds& preds = blockPreds(f);
  dbgIn.resize(nb);
  Vec<Vec<i32>> dbgOut;
  dbgOut.resize(nb);
  Vec<u8> done;
  done.resize(nb);
  for (u32 b = 0; b < nb; b++) {
    dbgIn[b].assign(nsv, -1);
    dbgOut[b].assign(nsv, -1);
  }
  Vec<i32> st;
  st.resize(nsv);
  // each block's markers of tracked variables, interned once: (variable, pool id)
  Vec<Vec<Pair<u32, i32>>> blockDbg;
  blockDbg.resize(nb);
  for (u32 b = 0; b < nb; b++)
    for (const MInst& m : f.blocks[b].insts)
      if ((m.flags & MF_DBG) && m.sym < varMap.n && varMap[m.sym] >= 0)
        blockDbg[b].push(makePair((u32)varMap[m.sym], internDbg(dbgPool, dbgHash, m)));
  for (bool changed = true; changed;) {
    changed = false;
    for (u32 b = 0; b < nb; b++) {
      st.fill(-1);
      bool first = true;
      if (b)
        for (u32 p : preds[b]) {
          if (!done[p])
            continue;
          for (u32 k = 0; k < nsv; k++)
            st[k] = first ? dbgOut[p][k] : st[k] == dbgOut[p][k] ? st[k]
                                                                 : -1;
          first = false;
        }
      if (b && first)
        continue;
      for (u32 k = 0; k < nsv; k++)
        dbgIn[b][k] = st[k];
      for (const Pair<u32, i32>& d : blockDbg[b])
        st[d.first] = d.second;
      bool diff = !done[b];
      for (u32 k = 0; k < nsv && !diff; k++)
        diff = dbgOut[b][k] != st[k];
      if (diff) {
        for (u32 k = 0; k < nsv; k++)
          dbgOut[b][k] = st[k];
        done[b] = 1;
        changed = true;
      }
    }
  }
}

// a marker behind the end of its vreg's live range names the register only
// while the block has not written it again
void Allocator::endDeadDbg() {
  u32 holds[NPHYS];
  bool clob = false;
  for (u32 b = 0; b < nb; b++) {
    memset(holds, 0, sizeof holds);
    u32 at = sc.first[b];
    for (MInst& m : f.blocks[b].insts) {
      if (m.flags & MF_DBG) {
        for (u32 p = 0; p < dbgPieces(m); p++) {
          if (dbgKind(m, p) != DK_REG || !isVreg(m.r[p]))
            continue;
          u32 x = m.r[p] - VREG0;
          i32 r = sc.assign[x];
          if (r >= 0 && holds[r] != m.r[p] && !(at < sc.first[b + 1] && sc.live[x].covers(2 * at)))
            setDbgKind(m, p, DK_NONE);
        }
        continue;
      }
      at++;
      sc.uses.clear();
      sc.defs.clear();
      instOperands(T, f, m, sc.uses, sc.defs, clob);
      for (u32 u : sc.uses)
        if (isVreg(u) && sc.assign[u - VREG0] >= 0)
          holds[sc.assign[u - VREG0]] = u;
      if (clob)
        for (u32 r = 0; r < NPHYS; r++)
          if (!f.callPreserved.has(r) && (!ri.calleeSaved.has(r) || ri.vecClobbered.has(r)))
            holds[r] = 0;
      for (u32 d : sc.defs) {
        i32 r = isVreg(d) ? sc.assign[d - VREG0] : (i32)d;
        if (r < 0)
          continue;
        for (u32 a : ri.alias[r])
          holds[a] = 0;
        holds[r] = d;
      }
    }
  }
}

void Allocator::rewriteOperands() {
  Vec<i32>& assign = sc.assign;
  Vec<i32>& spill = sc.spill;
  Vec<u8>& remat = sc.remat;
  Vec<i32>& rdefIdx = sc.rdefIdx;
  Vec<MInst>& rematDefs = sc.rematDefs;
  Vec<Ranges>& live = sc.live;
  Vec<CallSite>& callSites = sc.callSites;

  if (sc.dbg)
    endDeadDbg();

  // rewrite operands, insert spill code; spilled operands use the scratch
  // registers of their class, a spilled def the first one like its first use
  bool anySpill = false;
  for (u32 x = 0; x < nv; x++)
    if (assign[x] >= 0)
      f.usedRegs.set((u32)assign[x]);
    else
      anySpill = true;
  Vec<i32> emergency;  // the slots of registers borrowed for spilled uses
  Vec<u32> impUses, impDefs;
  Vec<u32> splitVregs, liveSplits;
  for (u32 x = 0; x < nv; x++)
    if (sc.callSplit[x] && assign[x] >= 0)
      splitVregs.push(x);
  // call sites come in increasing position (pu = 2 * idx): a sweep over the
  // split vregs by start, keeping the live ones and a range cursor each,
  // finds those live across a call without scanning every split vreg
  Vec<u32> svByStart, svActive, svCur;
  u32 svNext = 0;
  if (splitVregs.n) {
    for (u32 k = 0; k < splitVregs.n; k++)
      if (live[splitVregs[k]].n)
        svByStart.push(k);
    std::sort(svByStart.p, svByStart.p + svByStart.n,
              [&](u32 a, u32 b) { return live[splitVregs[a]][0].s < live[splitVregs[b]][0].s; });
    svCur.assign(splitVregs.n, 0);
  }

  // Call saves live only from the store to the reload around one call.
  // Classes of equal size and alignment share a pool, sized by peak demand.
  Vec<u32> callSlot, pool[RC_COUNT];
  u8 group[RC_COUNT];
  if (splitVregs.n) {
    callSlot.resize(nv);
    for (u8 c = 0; c < RC_COUNT; c++) {
      u8 g = 0;
      while (g < c && (T.spillSize(g) != T.spillSize(c) || T.spillAlign(g) != T.spillAlign(c)))
        g++;
      group[c] = g;
    }
  }
  // track active OP_DBG markers for variables referencing callSplit vregs
  Vec<i32> varMap;
  Vec<MInst> dbgPool;
  Vec<u32> dbgHash;
  Vec<Vec<i32>> dbgIn;
  u32 nsv = 0;
  if (splitVregs.n)
    computeSplitDbg(varMap, dbgPool, dbgHash, dbgIn, nsv);
  if (!anySpill && !splitVregs.n && !sp.isHome.n) {
    for (u32 b = 0; b < nb; b++) {
      MBlock& mb = f.blocks[b];
      u32 w = 0;
      for (u32 i = 0; i < mb.insts.n; i++) {
        MInst& m = mb.insts[i];
        if (m.flags & MF_DBG) {
          mapDbg(m, nullptr, callSlot);
          if (w != i)
            mb.insts[w] = m;
          w++;
          continue;
        }
        for (u32 j = 0; j < (u32)m.nd + m.nu; j++)
          if (isVreg(m.r[j]))
            m.r[j] = (u32)assign[m.r[j] - VREG0];
        u32 d, s;
        if (!(T.isCopy(m, d, s) && d == s)) {
          if (w != i)
            mb.insts[w] = m;
          w++;
        }
      }
      mb.insts.resize(w);
    }
    return;
  }
  Vec<i32> curDbg, splitDbg;
  // A call's reloads follow the instructions that take its results: a
  // register the call defines is live up to them, and a reload may need it
  // (SH-4 loads from a far slot through r0, the result register).
  Vec<MInst> after;
  Vec<u32> afterRegs, callDefs, opUses, opDefs;
  auto takesResult = [&](const MInst& m) {
    opUses.clear();
    opDefs.clear();
    bool clob = false, takes = false;
    instOperands(T, f, m, opUses, opDefs, clob);
    if (clob || !opDefs.n)
      return false;
    for (u32 pass = 0; pass < 2; pass++)
      for (u32 r : pass ? opDefs : opUses) {
        if (isVreg(r) && assign[r - VREG0] < 0)
          continue;
        u32 p = isVreg(r) ? (u32)assign[r - VREG0] : r;
        for (u32 q : afterRegs)
          if (overlaps(p, q))
            return false;
        for (u32 q : callDefs)
          takes |= !pass && !isVreg(r) && overlaps(p, q);
      }
    return takes;
  };
  auto flush = [&](Vec<MInst>& out) {
    for (MInst& x : after)
      out.push(x);
    after.clear();
    afterRegs.clear();
  };
  u32 csIdx = 0;
  for (u32 b = 0; b < nb; b++) {
    MBlock& mb = f.blocks[b];
    Vec<MInst> out;
    out.reserve(mb.insts.n);
    if (nsv) {
      curDbg.resize(nsv);
      for (u32 k = 0; k < nsv; k++)
        curDbg[k] = dbgIn[b][k];
    }
    u32 instIdx = sc.first[b];
    for (MInst m : mb.insts) {
      // debug markers are no uses, their vregs map to the final location
      if (m.flags & MF_DBG) {
        if (nsv && m.sym < varMap.n && varMap[m.sym] >= 0)
          curDbg[(u32)varMap[m.sym]] = internDbg(dbgPool, dbgHash, m);
        mapDbg(m, nullptr, callSlot);
        (after.n ? after : out).push(m);
        continue;
      }
      if (after.n && !takesResult(m))
        flush(out);
      u32 curIdx = instIdx++;
      liveSplits.clear();
      if (splitVregs.n && csIdx < callSites.n && callSites[csIdx].idx == curIdx) {
        const CallSite& cs = callSites[csIdx++];
        u32 used[RC_COUNT] = {};
        while (svNext < svByStart.n && live[splitVregs[svByStart[svNext]]][0].s <= cs.pu)
          svActive.push(svByStart[svNext++]);
        u32 w = 0;
        for (u32 k = 0; k < svActive.n; k++) {
          u32 a = svActive[k];
          const Ranges& R = live[splitVregs[a]];
          if (R[R.n - 1].e < cs.pu)
            continue;  // ended before this call: never live across a later one
          svActive[w++] = a;
          u32 c = svCur[a];
          bool atU = R.coversFrom(cs.pu, c);
          svCur[a] = c;
          if (atU && R.coversFrom(cs.pd, c))
            liveSplits.push(splitVregs[a]);
        }
        svActive.resize(w);
        // the order of the full scan (ascending vreg): slot assignment unchanged
        std::sort(liveSplits.p, liveSplits.p + liveSplits.n);
        for (u32 x : liveSplits) {
          if (remat[x])
            continue;
          u8 c = f.vclass[x], g = group[c];
          if (used[g] == pool[g].n)
            pool[g].push(allocSpillSlot(f, T, c));
          callSlot[x] = pool[g][used[g]++];
        }
      }
      // spill code of a home slot again on the register (or scratch) of its vreg
      if (m.flags & MF_FRAME && m.sym < sp.isHome.n && sp.isHome[m.sym] && isAccess(f, T, m)) {
        u32 v = 0;
        for (u32 j = 0; j < (u32)m.nd + m.nu; j++)
          if (isVreg(m.r[j]))
            v = m.r[j];
        if (!v)
          out.push(m);
        else if (spilled(v)) {
          u8 c = f.vregClass(v);
          u32 s = ri.scratch[c][0];
          if (m.nd) {
            emitAccess(out, f, T, true, s, m.sym, m, c);
            emitAccess(out, f, T, false, s, (u32)spill[v - VREG0], m, c);
          } else {
            emitReload(out, s, v, m);
            emitAccess(out, f, T, false, s, m.sym, m, c);
          }
        } else
          emitAccess(out, f, T, m.nd, loc(v), m.sym, m, f.vregClass(v));
        continue;
      }
      // a copy with one side in memory is a single load or store
      u32 cd, cs;
      // a rematerialized constant's definition is dropped
      if (m.nd == 1 && spilled(m.r[0]) && remat[m.r[0] - VREG0])
        continue;
      if (T.isCopy(m, cd, cs) && spilled(cd) && spilled(cs) && !remat[cs - VREG0] && spill[cd - VREG0] == spill[cs - VREG0])
        continue;
      if (T.isCopy(m, cd, cs) && spilled(cd) != spilled(cs) && ri.classOf(f, cd) == ri.classOf(f, cs)) {
        if (spilled(cs))
          emitReload(out, loc(cd), cs, m);
        else
          emitStore(out, loc(cs), (u32)spill[cd - VREG0], f.vregClass(cd), m);
        continue;
      }
      for (u32 x : liveSplits)
        if (!remat[x])
          emitStore(out, (u32)assign[x], callSlot[x], f.vclass[x], m);
      splitDbg.clear();
      if (nsv && liveSplits.n) {
        for (u32 k = 0; k < nsv; k++) {
          if (curDbg[k] < 0)
            continue;
          const MInst& dm = dbgPool[(u32)curDbg[k]];
          bool hit = false;
          for (u32 p = 0; p < dbgPieces(dm) && !hit; p++)
            if (dbgKind(dm, p) == DK_REG && isVreg(dm.r[p]))
              for (u32 sx : liveSplits)
                if (sx == dm.r[p] - VREG0) {
                  hit = true;
                  break;
                }
          if (!hit)
            continue;
          MInst pre = dm;
          for (u32 p = 0; p < dbgPieces(pre); p++)
            if (dbgKind(pre, p) == DK_REG && isVreg(pre.r[p]) && !live[pre.r[p] - VREG0].covers(2 * curIdx + 1))
              setDbgKind(pre, p, DK_NONE);
          splitDbg.push(internDbg(dbgPool, dbgHash, pre));
          if (mapDbg(pre, &liveSplits, callSlot))
            emitAt(out, pre, m);
        }
      }
      u32 k[RC_COUNT] = {};
      // an indexed access with more spilled operands than scratch registers
      // first adds the index to the base in the first one
      if (m.index) {
        u32 ns = 0;
        for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++)
          ns += spilled(m.r[j]) && ri.classOf(f, m.r[j]) == RC_INT;
        if (ns > countof(ri.scratch[RC_INT])) {
          if (m.index != m.nd + m.nu - 1)
            fatal("internal: the index is not the last use");
          u32 rb[2];
          for (u32 p = 0; p < countof(rb); p++) {
            u32 r = m.r[p ? m.index : m.base];
            rb[p] = spilled(r) ? ri.scratch[RC_INT][p] : loc(r);
            if (!spilled(r))
              continue;
            emitReload(out, rb[p], r, m);
          }
          emitAt(out, T.addIndex(ri.scratch[RC_INT][0], rb[0], rb[1], m.shift), m);
          m.r[m.base] = ri.scratch[RC_INT][0];
          m.nu--;
          m.index = m.base = m.shift = 0;
          k[RC_INT] = 1;
        }
      }
      foldUse(
          f, T, m, [&](u32 r) { return spilled(r) && !remat[r - VREG0] ? spill[r - VREG0] : -1; },
          [&](u32 r) -> i64 {
            return spilled(r) && remat[r - VREG0] && (rematDefs[(u32)rdefIdx[r - VREG0]].flags & MF_INARG) ? rematDefs[(u32)rdefIdx[r - VREG0]].imm : -1;
          });
      const MInst orig = m;
      // more spilled uses of a class than scratch registers (fused multiply-
      // adds): another register of the class, saved around the instruction
      // in an emergency slot (LLVM's RegScavenger)
      u32 nb = 0, borrowed[MI_OPS], bsave[MI_OPS];
      u8 bcls[MI_OPS];
      u32 picked[MI_OPS], npk = 0, dpicked[MI_OPS], ndpk = 0;
      bool impReady = false;
      auto isScratch = [&](u8 c, u32 p) {
        for (u32 s = 0; s < countof(ri.scratch[c]); s++)
          if (p == ri.scratch[c][s])
            return true;
        return false;
      };
      auto busy = [&](u32 p, u8 c) {
        if (isScratch(c, p))
          return true;
        for (u32 j = 0; j < (u32)m.nd + m.nu; j++)
          if (!spilled(orig.r[j]) && overlaps(p, loc(orig.r[j])))
            return true;
        for (u32 r : impUses)
          if (!isVreg(r) && overlaps(p, r))
            return true;
        for (u32 r : impDefs)
          if (!isVreg(r) && overlaps(p, r))
            return true;
        for (u32 q = 0; q < nb; q++)
          if (overlaps(p, borrowed[q]) || overlaps(p, bsave[q]))
            return true;
        for (u32 q = 0; q < npk; q++)
          if (overlaps(p, picked[q]))
            return true;
        for (u32 q = 0; q < ndpk; q++)
          if (overlaps(p, dpicked[q]))
            return true;
        return isScratch(ri.cls[p], p);
      };
      // a scratch register sharing storage with another operand's is borrowed instead
      auto clash = [&](u32 p) {
        for (u32 q = 0; q < npk; q++)
          if (overlaps(p, picked[q]))
            return true;
        return false;
      };
      auto borrow = [&](u8 c, u32 x) {
        if (!impReady) {
          impUses.clear();
          impDefs.clear();
          bool clob = false;
          instOperands(T, f, orig, impUses, impDefs, clob);
          impReady = true;
        }
        u32 fbP = ~0u, fbSave = 0;
        u8 fbCls = c;
        u32 pt = 2 * curIdx, csz = T.spillSize(c);
        for (u32 p : f.order[c].n ? f.order[c] : ri.order[c]) {
          if (busy(p, c) || !allowed(x, p))
            continue;
          u32 sr = p;
          u8 sc = c;
          bool blocked = false;
          for (u32 y = 0; y < nv; y++) {
            if (assign[y] < 0 || !overlaps(p, (u32)assign[y]) || !live[y].covers(pt))
              continue;
            u8 yc = f.vclass[y];
            u32 ysz = T.spillSize(yc);
            if (csz && (!ysz || ysz > csz)) {
              if (yc == RC_VEC && !T.vecSpills()) {
                blocked = true;
                break;
              }
              sr = (u32)assign[y];
              sc = yc;
            }
          }
          if (blocked)
            continue;
          if (sc == c) {
            fbP = p;
            fbSave = p;
            fbCls = c;
            break;
          }
          if (fbP == ~0u) {
            fbP = p;
            fbSave = sr;
            fbCls = sc;
          }
        }
        if (fbP != ~0u) {
          while (emergency.n <= nb)
            emergency.push(-1);
          u32 sz = T.spillSize(fbCls), al = T.spillAlign(fbCls);
          if (emergency[nb] < 0 || (!sz) != (!f.slots[(u32)emergency[nb]].size) ||
              f.slots[(u32)emergency[nb]].size < sz || f.slots[(u32)emergency[nb]].align < al) {
            f.slots.push(MSlot{sz, al, 0});
            f.slots.back().scalable = !sz;
            emergency[nb] = (i32)f.slots.n - 1;
          }
          emitStore(out, fbSave, (u32)emergency[nb], fbCls, m);
          bsave[nb] = fbSave;
          bcls[nb] = fbCls;
          return borrowed[nb++] = fbP;
        }
        fatal("internal: too many spilled operands");
      };
      for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++) {
        u32 r = m.r[j];
        if (!isVreg(r))
          continue;
        u32 x = r - VREG0;
        if (assign[x] >= 0) {
          m.r[j] = (u32)assign[x];
          continue;
        }
        bool reused = false;
        for (u32 q = m.nd; q < j; q++)
          if (orig.r[q] == r) {
            m.r[j] = m.r[q];
            reused = true;
            break;
          }
        if (reused)
          continue;
        u8 c = f.vclass[x];
        while (k[c] < countof(ri.scratch[c]) && (clash(ri.scratch[c][k[c]]) || !allowed(x, ri.scratch[c][k[c]])))
          k[c]++;
        u32 s = k[c] < countof(ri.scratch[c]) ? ri.scratch[c][k[c]++] : borrow(c, x);
        emitReload(out, s, r, m);
        m.r[j] = s;
        picked[npk++] = s;
      }
      // spilled defs: one that is also read keeps the scratch register of
      // its use (an updated address), the others take the free ones
      u32 posts[MI_OPS], np = 0;
      auto defClash = [&](u32 p) {
        if (T.earlyDef(m) && clash(p))
          return true;
        for (u32 q = 0; q < ndpk; q++)
          if (overlaps(p, dpicked[q]))
            return true;
        return false;
      };
      for (u32 j = 0; j < m.nd; j++) {
        u32 r = m.r[j];
        if (!isVreg(r) || assign[r - VREG0] >= 0)
          continue;
        for (u32 q = m.nd; q < (u32)m.nd + m.nu; q++)
          if (orig.r[q] == r) {
            m.r[j] = m.r[q];
            dpicked[ndpk++] = m.r[q];
            break;
          }
      }
      u32 next[RC_COUNT] = {};
      // an early def takes none of the scratch registers its uses were reloaded to
      if (T.earlyDef(m))
        for (u32 c = 0; c < RC_COUNT; c++)
          next[c] = k[c];
      for (u32 j = 0; j < m.nd; j++) {
        u32 r = orig.r[j];
        if (!isVreg(r))
          continue;
        u32 x = r - VREG0;
        if (assign[x] >= 0) {
          m.r[j] = (u32)assign[x];
          continue;
        }
        u8 c = f.vclass[x];
        if (isVreg(m.r[j])) {
          while (next[c] < countof(ri.scratch[c]) &&
                 (defClash(ri.scratch[c][next[c]]) || !allowed(x, ri.scratch[c][next[c]])))
            next[c]++;
          u32 p = next[c] < countof(ri.scratch[c]) ? ri.scratch[c][next[c]++] : borrow(c, x);
          m.r[j] = p;
          dpicked[ndpk++] = p;
        }
        posts[np++] = j;
      }
      u32 d, s;
      if (!(T.isCopy(m, d, s) && d == s))
        out.push(m);
      for (u32 p = 0; p < np; p++)
        emitStore(out, m.r[posts[p]], (u32)spill[orig.r[posts[p]] - VREG0], f.vregClass(orig.r[posts[p]]), m);
      for (u32 q = 0; q < nb; q++)
        emitLoad(out, bsave[q], (u32)emergency[q], bcls[q], m);
      if (liveSplits.n) {
        bool clob;
        callDefs.clear();
        opUses.clear();
        instOperands(T, f, orig, opUses, callDefs, clob);
      }
      for (u32 x : liveSplits) {
        MInst ld = remat[x] ? rematDefs[(u32)rdefIdx[x]] : T.spillLoad((u32)assign[x], callSlot[x], f.vclass[x]);
        if (remat[x])
          ld.r[0] = (u32)assign[x];
        emitAt(after, ld, m);
        afterRegs.push((u32)assign[x]);
      }
      for (i32 id : splitDbg) {
        MInst post = dbgPool[(u32)id];
        mapDbg(post, nullptr, callSlot);
        emitAt(after, post, m);
      }
    }
    flush(out);
    mb.insts = std::move(out);
  }
}

// one linear scan; false after rewriting spilled vregs, to run again
[[gnu::noinline]] bool allocate(Allocator& A) {
  MFunc& f = A.f;
  AllocScratch& sc = A.sc;
  // blocks and vregs only get more
  if (!A.walked || A.nb != f.blocks.n || A.nv != f.nvregs - VREG0)
    A.walk();
  A.walked = A.restart = false;
  A.slots0 = f.slots.n;
  for (u8& c : A.withScratch)
    c = 0;
  A.weigh();
  A.linearScan();
  if (A.restart) {
    f.slots.resize(A.slots0);
    return false;
  }
  Vec<u8> split;
  split.assign(A.nv, 0);
  bool rewrite = false;
  for (u32 x : sc.order)
    if (sc.assign[x] < 0 && A.withScratch[f.vclass[x]])
      rewrite = (split[x] = 1);
  if (rewrite) {
    A.rewriteLoopSpills(split);
    f.codeChanged();
    return false;
  }
  A.rewriteOperands();
  f.codeChanged();
  return true;
}

}  // namespace

i32 slotOf(const MFunc& f, const MInst& m, u32 first) {
  return !(m.flags & MF_DBG) && (m.flags & MF_FRAME) && m.sym >= first && m.sym < f.slots.n ? (i32)m.sym : -1;
}

bool isSpillLoad(Target& T, const MInst& m) {
  for (u32 c = 0; m.nd == 1 && m.r[0] < NPHYS && c < RC_COUNT; c++)
    if (sameInst(m, T.spillLoad(m.r[0], m.sym, (u8)c)))
      return true;
  return false;
}

i32 spillStoreReg(Target& T, const MInst& m) {
  for (u32 j = 0; !m.nd && j < m.nu; j++)
    for (u32 c = 0; m.r[j] < NPHYS && c < RC_COUNT; c++)
      if (sameInst(m, T.spillStore(m.r[j], m.sym, (u8)c)))
        return (i32)m.r[j];
  return -1;
}

// by register: the spill slot whose value it holds, -1 none; within a block,
// from spill loads and stores until the register or the slot is written again
// or a call clobbers (spill slots are not addressed otherwise)
namespace {
struct Holds {
  const MFunc& f;
  Target& T;
  i32 slot[NPHYS];
  Vec<u32>& uses;
  Vec<u32>& defs;
  Holds(const MFunc& fn, Target& t) : f(fn), T(t), uses(rsc.us), defs(rsc.ds) {}
  RIVR_NOINLINE void reset() {
    for (u32 r = 0; r < NPHYS; r++)
      slot[r] = -1;
  }
  RIVR_NOINLINE void clobberCall() {
    for (u32 r = 0; r < NPHYS; r++)
      if (slot[r] >= 0 && !f.callPreserved.has(r) && (!T.ri.calleeSaved.has(r) || T.ri.vecClobbered.has(r)))
        forget(r);
  }
  RIVR_NOINLINE void forget(u32 r) {
    slot[r] = -1;
    for (u32 a : T.ri.alias[r])
      slot[a] = -1;
  }
  RIVR_NOINLINE void written(i32 s) {
    for (u32 r = 0; r < NPHYS; r++)
      if (slot[r] == s)
        slot[r] = -1;
  }
  // after m, an access of spill slot s (-1 none) that is no exact load or
  // store: a memory operand the scheduler's view tells read only keeps it
  RIVR_NOINLINE void after(const MInst& m, i32 s) {
    if (m.flags & MF_DBG)
      return;
    if (s >= 0) {
      SchedInfo si;
      T.schedInfo(m, si);
      if (!si.load || si.store)
        written(s);
    }
    bool clobber = false;
    uses.clear();
    defs.clear();
    instOperands(T, f, m, uses, defs, clobber);
    if (clobber)
      clobberCall();
    for (u32 d : defs)
      if (d < NPHYS && !(clobber && f.callPreserved.has(d)))
        forget(d);
  }
};
}  // namespace

// spill slot coalescing: Chaitin's coalescing (Chaitin 1982) on the spill
// slots, with their liveness from the spill code after the allocation. A
// slot interferes with those live at its stores but the one whose value the
// store copies (a register still holding it), and with those live where a
// memory operand writes it; slots copied into each other share one where
// they do not interfere, innermost copies first and along each chain of
// copies from its start (a rotation's values pair up); slots not copied stay
// apart, so a variable's debug location in one holds past its live range
static RIVR_NOINLINE void coalesceSlots(MFunc& f, Target& T, u32 first) {
  u32 ns = f.slots.n - first, W = (ns + 63) / 64, nb = f.blocks.n;
  if (ns < 2 || (size_t)ns * W > (512u << 10) || (size_t)nb * W > (2u << 20))
    return;
  Vec<u32> at;
  Vec<i32> src;
  Vec<Pair<u32, u32>> cp;
  Vec<u32> cpBlock;
  Holds h(f, T);
  for (u32 b = 0; b < nb; b++) {
    at.push(src.n);
    h.reset();
    for (const MInst& m : f.blocks[b].insts) {
      i32 s = slotOf(f, m, first), r = s >= 0 ? spillStoreReg(T, m) : -1, c = -1;
      if (s >= 0 && isSpillLoad(T, m)) {
        h.forget(m.r[0]);
        h.slot[m.r[0]] = s;
      } else if (r >= 0) {
        c = h.slot[(u32)r];
        if (c >= 0 && c != s && f.slots[(u32)c].size == f.slots[(u32)s].size &&
            f.slots[(u32)c].align == f.slots[(u32)s].align && f.slots[(u32)c].scalable == f.slots[(u32)s].scalable) {
          cp.push(makePair((u32)s - first, (u32)c - first));
          cpBlock.push(b);
        }
        h.written(s);
        h.slot[(u32)r] = s;
      } else
        h.after(m, s);
      src.push(c >= 0 ? c - (i32)first : -1);
    }
  }
  if (!cp.n && ns <= 16)
    return;
  const Vec<u32>& depth = blockFreqs(f).depth;
  // the block's slots read before a store (gen) and stored (kill)
  Vec<u64> gen, kill, lin, lout;
  size_t liveWords = (size_t)nb * W;
  for (Vec<u64>* v : {&gen, &kill, &lin, &lout}) {
    v->resize((u32)liveWords);
    v->fill(0);
  }
  auto set = [](u64* s, u32 x) { s[x / 64] |= 1ull << (x % 64); };
  auto clr = [](u64* s, u32 x) { s[x / 64] &= ~(1ull << (x % 64)); };
  // slots with spill stores: the others (written otherwise) keep their own
  Vec<u8> known;
  known.assign(ns, 0);
  // left out of its middle (a side jump, a landing pad) a block's store does
  // not end what is live there
  Vec<u8> open;
  open.resize(nb);
  for (u32 b = 0; b < nb; b++) {
    const MBlock& mb = f.blocks[b];
    open[b] = mb.ehPad >= 0 || sideJump(T, mb.insts) != mb.insts.n;
    u64 *g = gen.p + (size_t)b * W, *k = kill.p + (size_t)b * W;
    for (u32 j = mb.insts.n; j-- > 0;) {
      const MInst& m = f.blocks[b].insts[j];
      i32 s = slotOf(f, m, first);
      if (s < 0)
        continue;
      u32 x = (u32)s - first;
      if (spillStoreReg(T, m) >= 0) {
        if (!open[b]) {
          clr(g, x);
          set(k, x);
        }
        known[x] = 1;
      } else
        set(g, x);
    }
  }
  solveLiveness(f, W, gen, kill, lin, &lout);
  // interference at each store; rows and members of each group's slots
  Vec<u64> row, mem, live;
  size_t matWords = (size_t)ns * W;
  row.assign((u32)matWords, 0);
  mem.assign((u32)matWords, 0);
  live.resize(W);
  for (u32 b = 0; b < nb; b++) {
    for (u32 w = 0; w < W; w++)
      live[w] = lout.p[(size_t)b * W + w];
    for (u32 j = f.blocks[b].insts.n; j-- > 0;) {
      const MInst& m = f.blocks[b].insts[j];
      i32 s = slotOf(f, m, first);
      if (s < 0)
        continue;
      u32 x = (u32)s - first;
      // a store; a read-modify-write (or what may write) a new value too
      bool store = spillStoreReg(T, m) >= 0, rmw = false;
      if (!store && !isSpillLoad(T, m)) {
        SchedInfo si;
        T.schedInfo(m, si);
        rmw = !si.load || si.store;
      }
      if (store || rmw) {
        u64* rx = row.p + (size_t)x * W;
        i32 skip = rmw ? -1 : src[at[b] + j];
        for (u32 w = 0; w < W; w++) {
          u64 m = live[w];
          if (w == x / 64)
            m &= ~(1ull << (x % 64));
          if (skip >= 0 && w == (u32)skip / 64)
            m &= ~(1ull << ((u32)skip % 64));
          if (!m)
            continue;
          rx[w] |= m;
          for (u64 t = m; t; t &= t - 1) {
            u32 y = w * 64 + (u32)__builtin_ctzll(t);
            set(row.p + (size_t)y * W, x);
          }
        }
      }
      if (store && !open[b])
        clr(live.p, x);
      else if (!store)
        set(live.p, x);
    }
  }
  // the copies' order: innermost first, then by the distance of their source
  // from a slot no copy stores (breadth first; cycles from any member)
  Vec<u32> first2, to, rank, queue, rep;
  first2.assign(ns + 1, 0);
  rank.assign(ns, NONE);
  for (auto& c : cp)
    first2[c.second + 1]++;
  for (u32 x = 0; x < ns; x++)
    first2[x + 1] += first2[x];
  to.resize(cp.n);
  {
    Vec<u32> fill;
    fill.resize(ns);
    for (u32 x = 0; x < ns; x++)
      fill[x] = first2[x];
    for (auto& c : cp)
      to[fill[c.second]++] = c.first;
  }
  auto walk = [&](u32 root) {
    if (rank[root] != NONE)
      return;
    rank[root] = 0;
    queue.clear();
    queue.push(root);
    for (u32 q = 0; q < queue.n; q++)
      for (u32 e = first2[queue[q]]; e < first2[queue[q] + 1]; e++)
        if (rank[to[e]] == NONE) {
          rank[to[e]] = rank[queue[q]] + 1;
          queue.push(to[e]);
        }
  };
  {
    Vec<u8> stored;
    stored.assign(ns, 0);
    for (auto& c : cp)
      stored[c.first] = 1;
    for (auto& c : cp)
      if (!stored[c.second])
        walk(c.second);
    for (auto& c : cp)
      walk(c.second);
  }
  Vec<u32> order;
  for (u32 k = 0; k < cp.n; k++)
    order.push(k);
  msort(order, [&](u32 a, u32 b) {
    u32 da = depth[cpBlock[a]], db = depth[cpBlock[b]];
    return da != db ? da > db : rank[cp[a].second] < rank[cp[b].second];
  });
  rep.resize(ns);
  for (u32 x = 0; x < ns; x++) {
    rep[x] = x;
    set(mem.p + (size_t)x * W, x);
  }
  auto find = [&](u32 x) {
    while (rep[x] != x)
      x = rep[x] = rep[rep[x]];
    return x;
  };
  auto join = [&](u32 a, u32 b) {
    const MSlot &sa = f.slots[first + a], &sb = f.slots[first + b];
    if (a == b || !known[a] || !known[b] || sa.size != sb.size || sa.align != sb.align || sa.scalable != sb.scalable)
      return false;
    u64 *ra = row.p + (size_t)a * W, *rb = row.p + (size_t)b * W;
    u64 *ma = mem.p + (size_t)a * W, *mb = mem.p + (size_t)b * W;
    for (u32 w = 0; w < W; w++)
      if (ra[w] & mb[w])
        return false;
    for (u32 w = 0; w < W; w++) {
      ra[w] |= rb[w];
      ma[w] |= mb[w];
    }
    rep[b] = a;
    return true;
  };
  for (u32 k : order) {
    u32 to = find(cp[k].first);
    join(find(cp[k].second), to);
  }
  // For functions with many spill slots, greedily color remaining
  // non-interfering spill slots of matching size/align to keep the stack frame
  // compact (disp8 encodings and lower L1i/L1d footprint).
  if (ns > 16) {
    Vec<u32> reps;
    for (u32 x = 0; x < ns; x++) {
      if (find(x) != x || !known[x])
        continue;
      bool merged = false;
      for (u32 r : reps)
        if (join(r, x)) {
          merged = true;
          break;
        }
      if (!merged)
        reps.push(x);
    }
  }
  // the slot whose value a shared one holds, by the block's accesses: a
  // marker of another one's has no location
  struct Holder {
    u32 slot, block;
  };
  Vec<Holder> holds;
  Vec<u8> shared;
  holds.assign(ns, Holder{0, NONE});
  shared.assign(ns, 0);
  for (u32 x = 0; x < ns; x++)
    shared[find(x)] |= find(x) != x;
  for (u32 b = 0; b < nb; b++)
    for (MInst& m : f.blocks[b].insts) {
      if (m.flags & MF_DBG) {
        for (u32 p = 0; p < dbgPieces(m); p++)
          if (dbgKind(m, p) == DK_SPILL && m.r[p] >= first && m.r[p] < f.slots.n) {
            u32 x = m.r[p] - first, r = find(x);
            bool in = lin.p[(size_t)b * W + x / 64] >> (x % 64) & 1;
            if (shared[r] && (holds[r].block == b ? holds[r].slot != x : !in))
              setDbgKind(m, p, DK_NONE);
            else
              m.r[p] = first + r;
          }
      } else if (slotOf(f, m, first) >= 0) {
        u32 x = m.sym - first, r = find(x);
        holds[r] = {x, b};
        m.sym = first + r;
      }
    }
  for (u32 x = 0; x < ns; x++)
    if (find(x) != x)
      f.slots[first + x] = MSlot{0, 1, 0};
}

// a reload of a spill slot into a register that still holds it goes, one
// that another register holds becomes a copy where the target has one; a
// store of a register holding the slot's value goes, a spill store the block
// overwrites before any reload too, and a reload whose register the block
// writes before reading it; redundant register-to-register copies go too
struct ExitCopy {
  i64 imm;
  u16 reg, op;
  i16 src;
  u32 aux;
  u8 full;
};

struct CopyTracker {
  Target& T;
  i16 copy[NPHYS];
  u16 copyOp[NPHYS], active[NPHYS];
  u32 copyAux[NPHYS];
  u8 copyFull[NPHYS];
  i64 copyImm[NPHYS];
  u32 activeN = 0;

  explicit CopyTracker(Target& t) : T(t) {
    for (u32 i = 0; i < NPHYS; i++)
      copy[i] = -1;
  }

  bool isFullCopy(u32 cd, const MInst& m) const {
    return (T.ri.cls[cd] == RC_INT && !m.aux && !m.imm) || T.fullCopy(m);
  }
  bool aliases(u32 a, u32 b) const { return T.ri.overlaps(a, b); }
  bool isSameCopy(u32 cd, u32 cs, const MInst& m) const {
    return (copy[cd] == (i16)cs && copyOp[cd] == m.op && copyAux[cd] == m.aux && copyImm[cd] == m.imm) ||
           (copy[cs] == (i16)cd && copyFull[cs] && copyOp[cs] == m.op && copyAux[cs] == m.aux && copyImm[cs] == m.imm);
  }
  void reset() {
    for (u32 i = 0; i < activeN; i++)
      copy[active[i]] = -1;
    activeN = 0;
  }
  RIVR_NOINLINE void clobberCallCopy(const RegSet& preserved) {
    u32 k = 0;
    for (u32 i = 0; i < activeN; i++) {
      u16 a = active[i];
      u32 b = (u32)copy[a];
      bool ka = !preserved.has(a) && (!T.ri.calleeSaved.has(a) || T.ri.vecClobbered.has(a));
      bool kb = !preserved.has(b) && (!T.ri.calleeSaved.has(b) || T.ri.vecClobbered.has(b));
      if (ka || kb)
        copy[a] = -1;
      else
        active[k++] = a;
    }
    activeN = k;
  }
  RIVR_NOINLINE void setCopy(u32 cd, u32 cs, const MInst& m) {
    if (copy[cd] < 0)
      active[activeN++] = (u16)cd;
    copy[cd] = (i16)cs;
    copyOp[cd] = m.op;
    copyAux[cd] = m.aux;
    copyImm[cd] = m.imm;
    copyFull[cd] = isFullCopy(cd, m);
  }
  RIVR_NOINLINE void killOne(u32 r) {
    if (!activeN)
      return;
    u32 k = 0;
    for (u32 i = 0; i < activeN; i++) {
      u16 a = active[i];
      if (a == r || copy[a] == (i16)r)
        copy[a] = -1;
      else
        active[k++] = a;
    }
    activeN = k;
  }
  RIVR_NOINLINE void killCopy(u32 r) {
    if (!activeN)
      return;
    killOne(r);
    if (!activeN)
      return;
    for (u32 a : T.ri.alias[r])
      killOne(a);
  }
  RIVR_NOINLINE void chainCopy(MInst& m, u32 cd, u32& cs) const {
    if (copy[cs] < 0 || copyOp[cs] != m.op || copyAux[cs] != m.aux || copyImm[cs] != m.imm)
      return;
    u32 r1 = (u32)copy[cs];
    if (r1 == cd || r1 >= NPHYS || T.ri.cls[r1] != T.ri.cls[cs] || !T.ri.allocatable.has(r1) || aliases(cd, r1))
      return;
    if (m.nd != 1 || !m.nu || m.r[0] != cd)
      return;
    for (u32 k = m.nd; k < (u32)m.nd + m.nu; k++)
      if (m.r[k] != cs)
        return;
    for (u32 k = m.nd; k < (u32)m.nd + m.nu; k++)
      m.r[k] = r1;
    cs = r1;
  }
  RIVR_NOINLINE void propUses(MInst& m, const Vec<u32>& defs, bool clobber) const {
    if (!activeN || clobber || m.op == OP_ASM || m.op == OP_TABLE || (m.flags & MF_DBG))
      return;
    bool early = T.earlyDef(m) || (m.flags & MF_SIDE);
    for (u32 k = m.nd; k < (u32)m.nd + m.nu; k++) {
      u32 u = m.r[k];
      if (u >= NPHYS || copy[u] < 0 || !copyFull[u])
        continue;
      u32 src = (u32)copy[u];
      if (src >= NPHYS || !T.ri.allocatable.has(u) || !T.ri.allocatable.has(src) || T.ri.cls[src] != T.ri.cls[u])
        continue;
      bool ok = true;
      for (u32 s = 0; s < countof(T.ri.sub); s++)
        if (T.ri.sub[s].has(u) && !T.ri.sub[s].has(src)) {
          ok = false;
          break;
        }
      if (!ok)
        continue;
      for (u32 d : defs)
        if (aliases(d, u) || (early && aliases(d, src))) {
          ok = false;
          break;
        }
      if (ok)
        m.r[k] = src;
    }
  }
};

static bool isBranchInst(Target& T, const MInst& m) {
  return !(m.flags & MF_DBG) && blockJump(T, m);
}

static RIVR_NOINLINE void sweepDead(MFunc& f, Target& T, u32 first, const CopyTracker& ct,
                                    Vec<u8>& over, Vec<u32>& uses, Vec<u32>& defs, Vec<MInst>& v, bool spills) {
  if (spills)
    over.fill(0);
  RegSet dead;
  u32 keep = v.n;
  for (u32 k = v.n; k-- > 0;) {
    const MInst& m = v[k];
    if (isBranchInst(T, m)) {
      if (spills)
        over.fill(0);
      dead = RegSet{};
    }
    bool drop = false;
    if (spills) {
      i32 s = slotOf(f, m, first);
      if (s >= 0 && spillStoreReg(T, m) >= 0) {
        drop = over[(u32)s];
        over[(u32)s] = 1;
      } else if (s >= 0)
        over[(u32)s] = 0;
      if (s >= 0 && isSpillLoad(T, m) && dead.has(m.r[0]))
        drop = true;
    }
    u32 cd, cs;
    if (!drop && !(m.flags & (MF_DBG | MF_VOL | MF_SIDE)) && !m.pred && !m.cfi && T.isCopy(m, cd, cs) && cd < NPHYS && cs < NPHYS &&
        T.ri.allocatable.has(cd) && ct.isFullCopy(cd, m) && dead.has(cd))
      drop = true;
    if (!drop && !(m.flags & MF_DBG)) {
      InstOpsView ov = instOperandsView(T, f, m, uses, defs);
      // a predicated instruction may leave its defs as they were;
      // defining a sub-register does not kill an aliased super-register
      for (u32 j = 0; j < ov.dn; j++) {
        u32 d = ov.dp[j];
        if (!m.pred && d < NPHYS && !(ov.clobber && f.callPreserved.has(d)))
          dead.set(d);
      }
      for (u32 j = 0; j < ov.un; j++) {
        u32 u = ov.up[j];
        if (u >= NPHYS)
          continue;
        dead.clr(u);
        for (u32 a : T.ri.alias[u])
          dead.clr(a);
      }
    }
    if (!drop)
      v[--keep] = m;
  }
  if (keep) {
    u32 n = v.n - keep;
    for (u32 k = 0; k < n; k++)
      v[k] = v[keep + k];
    v.n = n;
  }
}

static RIVR_NOINLINE void redundantReloads(MFunc& f, Target& T, u32 first) {
  bool hasSpills = f.slots.n > first;
  if (!hasSpills && !f.level)
    return;
  Holds h(f, T);
  Vec<u8>& over = rsc.over;
  if (hasSpills)
    over.resize(f.slots.n);
  CopyTracker ct(T);
  Vec<u32>&uses = h.uses, &defs = h.defs;
  struct ExitSpan {
    u32 copyOff = 0, copyLen = 0;
    bool saved = false;
  };
  const Preds& preds = blockPreds(f);
  Vec<u32> order;
  Vec<u8> needExit;
  Vec<ExitSpan> exitAt;
  Vec<ExitCopy> exitCopies;
  u32 nb = f.blocks.n;
  order.reserve(nb);
  if (nb > 1) {
    needExit.assign(nb, 0);
    for (u32 b = 1; b < nb; b++)
      if (preds[b].n == 1 && preds[b][0] != b)
        needExit[preds[b][0]] = 1;
    exitAt.resize(nb);
    Vec<u8> vis;
    vis.assign(nb, 0);
    struct Frame {
      u32 b, next;
    };
    Vec<Frame> stk;
    stk.push(Frame{0, 0});
    vis[0] = 1;
    while (stk.n) {
      Frame& fr = stk.back();
      const Vec<u32>& su = f.blocks[fr.b].succs;
      if (fr.next < su.n) {
        u32 s = su[fr.next++];
        if (!vis[s]) {
          vis[s] = 1;
          stk.push(Frame{s, 0});
        }
      } else {
        order.push(fr.b);
        stk.pop();
      }
    }
    for (u32 l = 0, r = order.n; l + 1 < r; l++, r--)
      std::swap(order[l], order[r - 1]);
    for (u32 b = 0; b < nb; b++)
      if (!vis[b])
        order.push(b);
  } else {
    for (u32 b = 0; b < nb; b++)
      order.push(b);
  }
  auto saveExit = [&](u32 b) {
    if (!needExit.n || !needExit[b])
      return;
    ExitSpan& es = exitAt[b];
    es.saved = true;
    es.copyOff = exitCopies.n;
    es.copyLen = ct.activeN;
    for (u32 i = 0; i < ct.activeN; i++) {
      u16 a = ct.active[i];
      exitCopies.push(ExitCopy{ct.copyImm[a], a, ct.copyOp[a], ct.copy[a], ct.copyAux[a], ct.copyFull[a]});
    }
  };
  for (u32 bi : order) {
    MBlock& mb = f.blocks[bi];
    if (hasSpills)
      h.reset();
    u32 pred = bi > 0 && preds[bi].n == 1 && preds[bi][0] != bi && !mb.isEhPad ? preds[bi][0] : NONE;
    if (pred != NONE && exitAt[pred].saved) {
      const ExitSpan& es = exitAt[pred];
      ct.reset();
      ct.activeN = es.copyLen;
      for (u32 i = 0; i < ct.activeN; i++) {
        const ExitCopy& c = exitCopies[es.copyOff + i];
        u16 a = c.reg;
        ct.active[i] = a;
        ct.copy[a] = c.src;
        ct.copyOp[a] = c.op;
        ct.copyAux[a] = c.aux;
        ct.copyFull[a] = c.full;
        ct.copyImm[a] = c.imm;
      }
    } else {
      ct.reset();
    }
    u32 w = 0, ni = mb.insts.n;
    for (u32 idx = 0; idx < ni; idx++) {
      MInst m = mb.insts[idx];
      if (m.op == OP_ASM) {
        if (hasSpills)
          h.reset();
        ct.reset();
        mb.insts[w++] = m;
        continue;
      }
      i32 s = hasSpills ? slotOf(f, m, first) : -1;
      if (hasSpills && s >= 0) {
        i32 r = spillStoreReg(T, m);
        if (isSpillLoad(T, m)) {
          if (h.slot[m.r[0]] == s)
            continue;
          // forwarded from another register that holds the slot
          MInst c = m;
          for (u32 x = 0; x < NPHYS; x++)
            if (h.slot[x] == s && T.reloadCopy(m.r[0], x, c))
              break;
          h.forget(m.r[0]);
          h.slot[m.r[0]] = s;
          ct.killCopy(m.r[0]);
          u32 cd, cs;
          if (!c.pred && T.isCopy(c, cd, cs) && cd < NPHYS && cs < NPHYS &&
              T.ri.cls[cd] == T.ri.cls[cs] && !ct.aliases(cd, cs))
            ct.setCopy(cd, cs, c);
          mb.insts[w++] = c;
          continue;
        }
        if (r >= 0) {
          if (h.slot[(u32)r] == s)
            continue;
          h.written(s);
          h.slot[(u32)r] = s;
          mb.insts[w++] = m;
          continue;
        }
      }
      u32 cd, cs;
      if (!(m.flags & MF_DBG) && !m.pred && T.isCopy(m, cd, cs) && cd < NPHYS && cs < NPHYS &&
          T.ri.cls[cd] == T.ri.cls[cs]) {
        if (!m.cfi && !(m.flags & (MF_VOL | MF_SIDE)) && ct.isSameCopy(cd, cs, m))
          continue;
        ct.chainCopy(m, cd, cs);
        if (hasSpills) {
          i32 srcSlot = h.slot[cs];
          h.after(m, s);
          if (srcSlot >= 0 &&
              (T.ri.cls[cd] == RC_INT ? !m.aux && !m.imm
                                      : (T.fullCopy(m) || (T.ri.cls[cd] == RC_FP && !m.aux && !m.imm && f.slots[(u32)srcSlot].size <= 8))) &&
              !ct.aliases(cd, cs))
            h.slot[cd] = srcSlot;
        }
        ct.killCopy(cd);
        if (!ct.aliases(cd, cs))
          ct.setCopy(cd, cs, m);
        mb.insts[w++] = m;
        continue;
      }
      if (!(m.flags & MF_DBG) && (hasSpills || ct.activeN)) {
        if (hasSpills && s >= 0) {
          SchedInfo si;
          T.schedInfo(m, si);
          if (!si.load || si.store)
            h.written(s);
        }
        bool clobber = false;
        uses.clear();
        defs.clear();
        instOperands(T, f, m, uses, defs, clobber);
        // a tail call's target stays in the register the epilogue leaves alone
        if (m.op != T.ri.tailCall)
          ct.propUses(m, defs, clobber);
        if (clobber) {
          if (hasSpills)
            h.clobberCall();
          if (ct.activeN)
            ct.clobberCallCopy(f.callPreserved);
        }
        for (u32 d : defs)
          if (d < NPHYS && !(clobber && f.callPreserved.has(d))) {
            if (hasSpills)
              h.forget(d);
            if (ct.activeN)
              ct.killCopy(d);
          }
      }
      mb.insts[w++] = m;
    }
    mb.insts.n = w;
    if (sideJump(T, mb.insts) == mb.insts.n)
      saveExit(bi);
    sweepDead(f, T, first, ct, over, uses, defs, mb.insts, hasSpills);
  }
}

// Copy-related vregs whose live ranges do not intersect become one, the most frequent
// copies first (Chaitin et al., "Register allocation via coloring", 1981): the copies
// go, and a value's weight and slot are those of all it is copied through
static RIVR_NOINLINE void coalesceCopies(Allocator& A) {
  MFunc& f = A.f;
  Target& T = A.T;
  AllocScratch& sc = A.sc;
  A.walk();
  u32 nv = A.nv;
  Vec<Ranges>& live = sc.live;
  Vec<u32> order, rep, late;
  for (u32 k = 0; k < sc.copies.n; k++)
    if (isVreg(sc.copies[k].p) && sc.copies[k].x < sc.copies[k].p - VREG0)
      order.push(k);
  if (!order.n)
    return;
  msort(order, [&](u32 a, u32 b) { return sc.copies[a].w > sc.copies[b].w; });
  rep.resize(nv);
  for (u32 x = 0; x < nv; x++)
    rep[x] = x;
  auto find = [&](u32 x) {
    while (rep[x] != x)
      x = rep[x] = rep[rep[x]];
    return x;
  };
  auto sub = [&](u32 x) { return x < f.vsub.n ? f.vsub[x] : (u8)0; };
  // a constant loaded again at its uses stays one unless the copy is its only use
  auto keeps = [&](u32 x, double w) { return sc.remat[x] && sc.useFreq[x] != w; };
  // the ranges a web took in since its own were merged (by vreg: 1 + their index), merged
  // themselves once their square exceeds those: many small values join a web in n^1.5
  Vec<Ranges> more;
  late.assign(nv, 0);
  // the registers a web is copied from and to: with none in common two stay apart, each
  // for its own, and their copy moves the value between them
  Vec<RegSet> phys;
  phys.assign(nv, RegSet());
  for (const CopyHint& c : sc.copies)
    if (!isVreg(c.p))
      phys[c.x].set(c.p);
  auto apart = [&](const RegSet& x, const RegSet& y) {
    bool some[2] = {}, both = false;
    for (u32 w = 0; w < countof(x.w); w++) {
      some[0] |= x.w[w] != 0;
      some[1] |= y.w[w] != 0;
      both |= (x.w[w] & y.w[w]) != 0;
    }
    return some[0] && some[1] && !both;
  };
  auto flush = [&](u32 a) {
    if (!late[a] || !more[late[a] - 1].n)
      return;
    Ranges& m = more[late[a] - 1];
    for (u32 i = 0; i < m.n; i++)
      live[a].push(m[i]);
    live[a].finish();
    m.clear();
  };
  bool any = false;
  for (u32 k : order) {
    const CopyHint& c = sc.copies[k];
    u32 a = find(c.x), b = find(c.p - VREG0);
    if (a == b || f.vclass[a] != f.vclass[b] || sub(a) != sub(b) || sc.pinned[a] || sc.pinned[b] ||
        keeps(c.x, c.w) || keeps(c.p - VREG0, c.w) || apart(phys[a], phys[b]))
      continue;
    if (live[a].n < live[b].n)
      std::swap(a, b);
    flush(b);
    if (live[a].intersect(live[b]) != NONE || (late[a] && more[late[a] - 1].intersect(live[b]) != NONE))
      continue;
    rep[b] = a;
    any = true;
    for (u32 w = 0; w < countof(phys[a].w); w++)
      phys[a].w[w] |= phys[b].w[w];
    u64 nb = live[b].n;
    if (nb * nb >= live[a].n) {
      for (u32 i = 0; i < live[b].n; i++)
        live[a].push(live[b][i]);
      live[a].finish();
      continue;
    }
    if (!late[a]) {
      more.add();
      late[a] = more.n;
    }
    Ranges& m = more[late[a] - 1];
    for (u32 i = 0; i < live[b].n; i++)
      m.push(live[b][i]);
    m.finish();
    if ((u64)m.n * m.n > live[a].n)
      flush(a);
  }
  if (!any)
    return;
  A.walked = false;
  // A marker names a value: once its vreg takes others, it holds where that value is the
  // last one read or written in the block, or lives into it (names: both ends of a copy)
  Vec<u32> name[2], seen;
  Vec<u8> web;
  name[0].resize(nv);
  name[1].resize(nv);
  seen.assign(nv, 0);
  web.assign(nv, 0);
  for (u32 x = 0; x < nv; x++)
    if (rep[x] != x)
      web[find(x)] = 1;
  for (u32 b = 0; b < f.blocks.n; b++) {
    MBlock& mb = f.blocks[b];
    u32 w = 0;
    auto holds = [&](u32 x, u32 r) { return seen[r] == b + 1 ? name[0][r] == x || name[1][r] == x : A.lv.liveIn(b, x); };
    auto set = [&](u32 r, u32 x, u32 y) {
      seen[r] = b + 1;
      name[0][r] = x;
      name[1][r] = y;
    };
    for (u32 k = 0; k < mb.insts.n; k++) {
      MInst& m = mb.insts[k];
      bool dbg = m.flags & MF_DBG;
      u32 np = dbg ? dbgPieces(m) : (u32)m.nd + m.nu, cd, cs;
      bool copy = !dbg && T.isCopy(m, cd, cs) && isVreg(cd) && isVreg(cs) && find(cd - VREG0) == find(cs - VREG0);
      for (u32 j = np; j-- > 0;) {
        if (!isVreg(m.r[j]) || (dbg && dbgKind(m, j) != DK_REG))
          continue;
        u32 x = m.r[j] - VREG0, r = find(x);
        m.r[j] = VREG0 + r;
        if (!web[r])
          continue;
        if (dbg && !holds(x, r))
          setDbgKind(m, j, DK_NONE);
        else if (!dbg && (j < m.nd || !holds(x, r)))
          set(r, x, x);
      }
      if (copy) {
        set(find(cd - VREG0), cd - VREG0, cs - VREG0);
        continue;
      }
      if (w != k)
        mb.insts[w] = m;
      w++;
    }
    mb.insts.resize(w);
  }
  // a web lives where one of its vregs does, unless a copy that went was the last to read it
  for (u32 x = 0; x < nv; x++)
    find(x);
  bool exact = true;
  for (u32 k : order)
    exact &= !sc.copies[k].dead || rep[sc.copies[k].x] != rep[sc.copies[k].p - VREG0];
  if (exact)
    f.an.live.rename(rep);
  else
    f.codeChanged();
}

// The blocks with a call that a value of a class with callee-saved registers
// lives across: those need such a register (or a slot)
static void crossedCalls(MFunc& f, Target& T, Vec<u8>& need) {
  u32 nb = f.blocks.n, nv = f.nvregs - VREG0;
  bool saved[RC_COUNT] = {};
  for (u32 c = 0; c < RC_COUNT; c++)
    for (u32 r : f.order[c].n ? f.order[c] : T.ri.order[c])
      saved[c] |= T.ri.calleeSaved.has(r);
  const LiveSets& L = vregLiveness(f, T);
  Vec<u8> live;
  Vec<u32> uses, defs;
  live.resize(nv);
  need.assign(nb, 0);
  for (u32 b = 0; b < nb; b++) {
    u32 n = 0;
    auto set = [&](u32 r, u8 on) {
      if (!isVreg(r) || !saved[f.vclass[r - VREG0]] || live[r - VREG0] == on)
        return;
      live[r - VREG0] = on;
      n += on ? 1 : -1;
    };
    for (u32 k = L.outOff[b]; k < L.outOff[b + 1]; k++)
      set(L.out[k] + VREG0, 1);
    const Vec<MInst>& is = f.blocks[b].insts;
    for (u32 k = is.n; k-- > 0;) {
      if (is[k].flags & MF_DBG)
        continue;
      bool clob = false;
      uses.clear();
      defs.clear();
      instOperands(T, f, is[k], uses, defs, clob);
      for (u32 r : defs)
        set(r, 0);
      need[b] |= clob && n;
      for (u32 r : uses)
        set(r, 1);
    }
    for (u32 k = L.inOff[b]; k < L.inOff[b + 1]; k++)
      live[L.in[k]] = 0;
  }
}

static bool splitRegion(MFunc& f, Target& T, const Vec<u8>& at);

// Values that live on both sides of the frame's blocks (frameBlocks) are
// another vreg within: outside they stay in caller-saved registers; the
// same for the blocks whose registers are saved apart (apartBlocks).
static RIVR_NOINLINE void shrinkWrapSplit(MFunc& f, Target& T) {
  u32 nv = f.nvregs - VREG0;
  if (f.blocks.n < 2 || !nv || f.hasAlloca)
    return;
  for (const MBlock& B : f.blocks)
    for (const MInst& m : B.insts)
      if (m.op == OP_ASM)
        return;
  Vec<u8> need, at, frame;
  auto any = [&]() {
    for (u8 x : need)
      if (x)
        return true;
    return false;
  };
  frameNeed(f, T, T.ri.calleeSaved, need, true);
  if (!need[0] && any()) {
    if (!frameBlocks(f, T, need, at))
      savedBlocks(f, need, at);
    if (at[0] != FA_SAVE && splitRegion(f, T, at))
      frame = std::move(at);
  }
  if (!T.saveApart)
    return;
  crossedCalls(f, T, need);
  if (!any() || !apartBlocks(f, T, need, at))
    return;
  bool same = frame.n == at.n;
  for (u32 b = 0; b < frame.n && same; b++)
    same = frame[b] == at[b];
  if (!same)
    splitRegion(f, T, at);
}

// the values that live into or out of the blocks at marks
static bool splitRegion(MFunc& f, Target& T, const Vec<u8>& at) {
  u32 nv = f.nvregs - VREG0;
  u32 nb = f.blocks.n;
  auto within = [&](u32 b) { return at[b] != FA_OUT && at[b] != FA_NONE; };
  u32 callerN[RC_COUNT] = {}, calleeN[RC_COUNT] = {};
  for (u32 c = 0; c < RC_COUNT; c++) {
    const Vec<u32>& ord = f.order[c].n ? f.order[c] : T.ri.order[c];
    for (u32 r : ord)
      if (T.ri.calleeSaved.has(r))
        calleeN[c]++;
      else
        callerN[c]++;
  }
  // referenced without, and live over an edge into or out of the frame
  Vec<u8> refOut, cross;
  refOut.resize(nv);
  cross.resize(nv);
  Vec<u32> uses, defs;
  bool clob = false;
  for (u32 b = 0; b < nb; b++)
    if (!within(b))
      for (const MInst& m : f.blocks[b].insts) {
        if (m.flags & MF_DBG)
          continue;
        uses.clear();
        defs.clear();
        instOperands(T, f, m, uses, defs, clob);
        for (const Vec<u32>* v : {&uses, &defs})
          for (u32 r : *v)
            if (isVreg(r))
              refOut[r - VREG0] = 1;
      }
  const LiveSets& L = vregLiveness(f, T);
  for (u32 b = 0; b < nb; b++) {
    if (frameEnters(at[b]))
      for (u32 k = L.inOff[b]; k < L.inOff[b + 1]; k++)
        cross[L.in[k]] = 1;
    if (frameLeaves(at[b]))
      for (u32 k = L.outOff[b]; k < L.outOff[b + 1]; k++)
        cross[L.out[k]] = 1;
  }
  Vec<u32> cands;
  u32 liveC[RC_COUNT] = {};
  for (u32 x = 0; x < nv; x++) {
    u8 c = f.vclass[x];
    if (!refOut[x] || !cross[x])
      continue;
    liveC[c]++;
    if (calleeN[c] && callerN[c])
      cands.push(x + VREG0);
  }
  for (u32 c = 0; c < RC_COUNT; c++)
    if (liveC[c] && liveC[c] + 2 > callerN[c])
      return false;
  // to = from, as a reload that finds its value in a register
  auto copy = [&](u32 to, u32 from, u8 c, MInst& cp) {
    const Vec<u32>& ord = f.order[c].n ? f.order[c] : T.ri.order[c];
    u32 p0 = ord[0], cd, cs;
    cp = T.spillLoad(p0, 0, c);
    if (!T.reloadCopy(p0, p0, cp) || !T.isCopy(cp, cd, cs) || cd != p0 || cs != p0)
      return false;
    cp.r[0] = to;
    for (u32 k = cp.nd; k < (u32)cp.nd + cp.nu; k++)
      if (cp.r[k] == p0)
        cp.r[k] = from;
    return true;
  };
  f.codeChanged();
  Vec<u32> map;
  map.resize(nv);
  for (u32 v : cands) {
    MInst probe;
    if (copy(v, v, f.vclass[v - VREG0], probe)) {
      map[v - VREG0] = cloneVreg(f, v - VREG0);
      rsc.sp.outer.resize(f.nvregs - VREG0);
      rsc.sp.outer[v - VREG0] = 1;
    }
  }
  auto inner = [&](u32 r) { return isVreg(r) && r - VREG0 < nv && map[r - VREG0] ? map[r - VREG0] : r; };
  for (u32 b = 0; b < nb; b++) {
    if (!within(b))
      continue;
    MBlock& B = f.blocks[b];
    for (MInst& m : B.insts) {
      u32 np = m.flags & MF_DBG ? dbgPieces(m) : (u32)m.nd + m.nu;
      for (u32 k = 0; k < np; k++)
        if (!(m.flags & MF_DBG) || dbgKind(m, k) == DK_REG)
          m.r[k] = inner(m.r[k]);
    }
    auto insert = [&](u32 at, const Vec<u32>& live, u32 from, u32 to, bool enter) {
      const MInst* pos = nullptr;
      for (u32 k = enter ? 0 : at; k < B.insts.n && !pos; k++)
        if (!(B.insts[k].flags & MF_DBG) && B.insts[k].line)
          pos = &B.insts[k];
      u32 line = pos ? pos->line : f.line, file = pos ? pos->file : f.file, site = pos ? pos->site : 0;
      for (u32 k = from; k < to; k++) {
        u32 x = live[k];
        if (!map[x])
          continue;
        MInst c;
        copy(enter ? map[x] : x + VREG0, enter ? x + VREG0 : map[x], f.vclass[x], c);
        c.line = line;
        c.file = file;
        c.site = site;
        B.insts.insert(at++, c);
      }
    };
    if (frameEnters(at[b]))
      insert(0, L.in, L.inOff[b], L.inOff[b + 1], true);
    if (frameLeaves(at[b])) {
      u32 j = B.insts.n - 1;
      while (B.insts[j].flags & MF_DBG)
        j--;
      insert(j, L.out, L.outOff[b], L.outOff[b + 1], false);
    }
  }
  return true;
}

u32 regalloc(MFunc& f, Target& T, SpillStats* stats) {
  rsc.sp.outer.clear();
  Split& sp = rsc.sp;
  sp.temp.assign(f.nvregs - VREG0, 0);
  sp.retry.clear();
  sp.rounds = 0;
  if (deadDefs(f, T))
    f.codeChanged();
  Allocator A(f, T, sp, asc, fixedReg, fixedNoCallReg, callRanges, nonSplitCallRanges, prevAllocSet);
  if (f.level && !f.returnsTwice)
    coalesceCopies(A);
  shrinkWrapSplit(f, T);
  sp.home.assign(f.nvregs - VREG0, -1);
  sp.temp.assign(f.nvregs - VREG0, 0);
  sp.isHome.clear();
  sp.within.clear();
  for (u32 c = 0; c < RC_COUNT; c++)
    sp.noTemps[c] = 0;
  // slots from here on are spill slots
  u32 first = f.slots.n;
  u32 rounds = 0;
  while (!allocate(A)) {
    if (++rounds >= 64) {
      for (u32 c = 0; c < RC_COUNT; c++)
        sp.noTemps[c] = 1;
      if (rounds >= 128)
        fatal("regalloc did not converge");
    }
  }
  if (!f.returnsTwice)
    coalesceSlots(f, T, first);
  moveSpills(f, T, first);
  redundantReloads(f, T, first);
  if (stats && first < f.slots.n)
    for (const MBlock& b : f.blocks)
      for (const MInst& m : b.insts) {
        if (slotOf(f, m, first) < 0)
          continue;
        if (spillStoreReg(T, m) >= 0)
          stats->stores++;
        else if (isSpillLoad(T, m))
          stats->loads++;
        else
          stats->folded++;
      }
  trimRegallocScratch();
  return first;
}
