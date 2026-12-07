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
// vregs to a subset of their class (byte registers of i386).
#include <cmath>
#include "target.h"

namespace {

const u32 NONE = UINT32_MAX;

struct Range {
  u32 s, e;
};

// sorted, disjoint ranges
struct Ranges {
  Vec<Range> r;
  void finish() {
    msort(r, [](const Range& a, const Range& b) { return a.s < b.s; });
    u32 k = 0;
    for (u32 i = 0; i < r.n; i++) {
      if (k && r[i].s <= r[k - 1].e + 1) {
        if (r[i].e > r[k - 1].e)
          r[k - 1].e = r[i].e;
      } else
        r[k++] = r[i];
    }
    r.resize(k);
  }
  u32 start() const { return r[0].s; }
  u32 end() const { return r[r.n - 1].e; }
  bool covers(u32 p) const {
    u32 lo = 0, hi = r.n;
    while (lo < hi) {
      u32 mid = (lo + hi) / 2;
      if (r[mid].e < p)
        lo = mid + 1;
      else
        hi = mid;
    }
    return lo < r.n && r[lo].s <= p;
  }
  // the end of the last range before p, 0 if none
  u32 endBefore(u32 p) const {
    u32 lo = 0, hi = r.n;
    while (lo < hi) {
      u32 mid = (lo + hi) / 2;
      if (r[mid].e < p)
        lo = mid + 1;
      else
        hi = mid;
    }
    return lo ? r[lo - 1].e : 0;
  }
  // first position both cover, NONE if disjoint
  u32 intersect(const Ranges& o) const {
    u32 i = 0, j = 0;
    while (i < r.n && j < o.r.n) {
      const Range &a = r[i], &b = o.r[j];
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

// loop nesting depth of each block, from the natural loops of retreating edges
void loopDepth(const MFunc& f, Vec<u32>& depth) {
  u32 nb = f.blocks.n;
  depth.resize(nb);
  depth.fill(0);
  if (!nb)
    return;
  Vec<Vec<u32>> preds;
  preds.resize(nb);
  for (u32 b = 0; b < nb; b++)
    for (u32 s : f.blocks[b].succs)
      preds[s].push(b);
  // iterative DFS; an edge to a block on the stack enters a loop header
  Vec<u8> state;  // 0 new, 1 on stack, 2 done
  state.resize(nb);
  Vec<Vec<u32>> tails;
  tails.resize(nb);
  Vec<std::pair<u32, u32>> st;
  st.push(std::make_pair(0u, 0u));
  state[0] = 1;
  while (st.n) {
    auto& top = st.back();
    const MBlock& mb = f.blocks[top.first];
    if (top.second < mb.succs.n) {
      u32 s = mb.succs[top.second++];
      if (state[s] == 1)
        tails[s].push(top.first);
      else if (!state[s]) {
        state[s] = 1;
        st.push(std::make_pair(s, 0u));
      }
    } else {
      state[top.first] = 2;
      st.pop();
    }
  }
  // the loop of header h: blocks reaching a tail backwards without passing h
  Vec<u32> mark, work;
  mark.resize(nb);
  mark.fill(NONE);
  for (u32 h = 0; h < nb; h++) {
    if (!tails[h].n)
      continue;
    mark[h] = h;
    depth[h]++;
    work.clear();
    for (u32 t : tails[h])
      work.push(t);
    while (work.n) {
      u32 b = work.back();
      work.pop();
      if (mark[b] == h)
        continue;
      mark[b] = h;
      depth[b]++;
      for (u32 p : preds[b])
        if (mark[p] != h)
          work.push(p);
    }
  }
}

namespace {

// removes instructions whose defs are all vregs no other instruction reads,
// like address arithmetic that selection folded into its loads; stores,
// calls, branches, volatile accesses and anything defining physical registers stay
void deadDefs(MFunc& f, Target& T) {
  u32 nv = f.nvregs - VREG0;
  Vec<u32> uses;
  uses.resize(nv);
  uses.fill(0);
  Vec<u32> us, ds;
  bool clob;
  for (MBlock& mb : f.blocks)
    for (MInst& m : mb.insts) {
      if (m.flags & MF_DBG)
        continue;
      us.clear();
      ds.clear();
      T.operands(m, us, ds, clob);
      for (u32 u : us)
        if (isVreg(u))
          uses[u - VREG0]++;
    }
  for (bool again = true; again;) {
    again = false;
    for (u32 b = f.blocks.n; b-- > 0;) {
      Vec<MInst>& is = f.blocks[b].insts;
      u32 k = 0;
      for (u32 j = 0; j < is.n; j++) {
        MInst& m = is[j];
        bool dead = false;
        if (!(m.flags & (MF_DBG | MF_VOL)) && m.nd) {
          us.clear();
          ds.clear();
          T.operands(m, us, ds, clob);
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
            again = true;
          }
        }
        if (!dead)
          is[k++] = m;
      }
      is.resize(k);
    }
  }
}

// state of the iterated spill everywhere rewriting
struct Split {
  Vec<i32> home;   // by vreg: its stack slot once rewritten into temporaries
  Vec<u8> temp;    // by vreg: a temporary of spill code
  Vec<u8> isHome;  // by slot: a home slot, accessed by placeholder spill code
  u8 noTemps[RC_COUNT] = {};
};

// a spill load or store of vreg (or register) v and slot s, built on a
// placeholder register of v's class; the final rewrite builds it again
MInst access(MFunc& f, Target& T, bool load, u32 v, u32 s, const MInst& at) {
  u32 ph = isVreg(v) ? T.ri.order[T.ri.classOf(f, v)][0] : v;
  MInst m = load ? T.spillLoad(ph, s) : T.spillStore(ph, s);
  for (u32 j = 0; j < (u32)m.nd + m.nu; j++)
    if (m.r[j] == ph)
      m.r[j] = v;
  m.line = at.line;
  m.file = at.file;
  m.site = at.site;
  return m;
}

bool sameInst(const MInst& a, const MInst& b) {
  if (a.op != b.op || a.nd != b.nd || a.nu != b.nu || a.sym != b.sym || a.imm != b.imm || a.aux != b.aux)
    return false;
  for (u32 j = 0; j < MI_OPS; j++)
    if (a.r[j] != b.r[j])
      return false;
  return true;
}

// m is spill code built by access() on a vreg, not an instruction with a
// memory operand folded from a slot
bool isAccess(MFunc& f, Target& T, const MInst& m) {
  u32 v = 0;
  for (u32 j = 0; j < (u32)m.nd + m.nu; j++)
    if (isVreg(m.r[j])) {
      if (v && v != m.r[j])
        return false;
      v = m.r[j];
    }
  return v && sameInst(m, access(f, T, m.nd != 0, v, m.sym, m));
}

// one spilled use of m read from its slot by a memory operand form of the
// instruction (Appel and George 2001: spilling for CISC machines)
template <class Slot>
void foldUse(const MFunc& f, Target& T, MInst& m, Slot slot) {
  for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++) {
    i32 s = slot(m.r[j]);
    if (s >= 0 && T.foldSpill(f, m, j, (u32)s))
      return;
  }
}

// each use of a vreg in out reads a new temporary loaded (or rematerialized)
// before it, each def writes one stored to the vreg's home slot after it
void spillEverywhere(MFunc& f, Target& T, Split& sp, const Vec<u8>& out, const Vec<u8>& remat, const Vec<MInst>& rdef,
                     const Vec<i32>& slot) {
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
      return access(f, T, true, v, (u32)sp.home[x], at);
    MInst m = rdef[x];
    m.r[0] = v;
    m.line = at.line;
    m.file = at.file;
    m.site = at.site;
    return m;
  };
  Vec<std::pair<u32, u32>> tm;  // vreg, its temporary in this instruction
  Vec<MInst> post;
  for (MBlock& mb : f.blocks) {
    Vec<MInst> o;
    o.reserve(mb.insts.n);
    for (MInst m : mb.insts) {
      u32 cd, cs;
      if (m.flags & MF_DBG)
        o.push(m);
      else if (m.nd == 1 && in(m.r[0]) && remat[m.r[0] - VREG0])
        continue;
      else if (T.isCopy(m, cd, cs) && in(cd) && in(cs) && !remat[cs - VREG0] && sp.home[cd - VREG0] == sp.home[cs - VREG0])
        continue;
      else if (T.isCopy(m, cd, cs) && in(cd) != in(cs) && ri.classOf(f, cd) == ri.classOf(f, cs))
        o.push(in(cs) ? load(cd, cs, m) : access(f, T, false, cs, (u32)sp.home[cd - VREG0], m));
      else {
        tm.clear();
        post.clear();
        auto tempOf = [&](u32 r, bool& fresh) {
          for (auto& p : tm)
            if (p.first == r) {
              fresh = false;
              return p.second;
            }
          u32 t = f.newVreg(f.vclass[r - VREG0]);
          if (r - VREG0 < f.vsub.n && f.vsub[r - VREG0])
            f.restrict(t, f.vsub[r - VREG0]);
          while (sp.temp.n <= t - VREG0)
            sp.temp.push((u8)0);
          sp.temp[t - VREG0] = 1;
          tm.push(std::make_pair(r, t));
          fresh = true;
          return t;
        };
        foldUse(f, T, m, [&](u32 r) { return in(r) && !remat[r - VREG0] ? sp.home[r - VREG0] : -1; });
        bool fresh;
        for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++)
          if (in(m.r[j])) {
            u32 t = tempOf(m.r[j], fresh);
            if (fresh)
              o.push(load(t, m.r[j], m));
            m.r[j] = t;
          }
        for (u32 j = 0; j < m.nd; j++)
          if (in(m.r[j])) {
            u32 t = tempOf(m.r[j], fresh);
            post.push(access(f, T, false, t, (u32)sp.home[m.r[j] - VREG0], m));
            m.r[j] = t;
          }
        o.push(m);
        for (MInst& s : post)
          o.push(s);
      }
    }
    mb.insts = std::move(o);
  }
  while (sp.home.n < f.nvregs - VREG0)
    sp.home.push(-1);
  while (sp.temp.n < f.nvregs - VREG0)
    sp.temp.push((u8)0);
}

// one linear scan; false after rewriting spilled vregs, to run again
bool allocate(MFunc& f, Target& T, Split& sp) {
  const RegInfo& ri = T.ri;
  auto shares = [&](u32 a, u32 b) {
    for (u32 r : ri.alias[a])
      if (r == b)
        return true;
    return false;
  };
  auto overlaps = [&](u32 a, u32 b) { return a == b || shares(a, b); };
  u32 nb = f.blocks.n, nv = f.nvregs - VREG0, W = (nv + 63) / 64;
  Vec<u32> first;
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

  // without vregs W is 0, the sets empty (pointers, no element references)
  Vec<u64> gen, kill, lin, lout;
  gen.resize(nb * W);
  kill.resize(nb * W);
  lin.resize(nb * W);
  lout.resize(nb * W);
  Vec<u32> uses, defs;
  bool clob;
  for (u32 b = 0; b < nb; b++) {
    u64 *g = gen.p + b * W, *k = kill.p + b * W;
    for (MInst& m : f.blocks[b].insts) {
      if (m.flags & MF_DBG)
        continue;
      uses.clear();
      defs.clear();
      T.operands(m, uses, defs, clob);
      for (u32 u : uses)
        if (isVreg(u)) {
          u32 x = u - VREG0;
          if (!(k[x / 64] >> (x % 64) & 1))
            g[x / 64] |= 1ull << (x % 64);
        }
      for (u32 d : defs)
        if (isVreg(d)) {
          u32 x = d - VREG0;
          k[x / 64] |= 1ull << (x % 64);
        }
    }
  }
  for (bool changed = true; changed;) {
    changed = false;
    for (u32 b = nb; b-- > 0;) {
      u64 *out = lout.p + b * W, *in = lin.p + b * W, *g = gen.p + b * W, *k = kill.p + b * W;
      for (u32 s : f.blocks[b].succs)
        for (u32 w = 0; w < W; w++)
          out[w] |= lin[s * W + w];
      for (u32 w = 0; w < W; w++) {
        u64 v = g[w] | (out[w] & ~k[w]);
        if (v != in[w]) {
          in[w] = v;
          changed = true;
        }
      }
    }
  }

  Vec<u32> depth;
  loopDepth(f, depth);

  // live ranges by a backward walk of each block; spill weights; copy hints
  Vec<Ranges> live;
  live.resize(nv);
  Vec<double> weight;
  weight.resize(nv);
  weight.fill(0);
  Vec<std::pair<u32, u32>> copies;  // vreg, partner (vreg or physical)
  Vec<u32> ndefs;
  Vec<MInst> rdef;  // a constant load defining the vreg
  Vec<u8> rok, pinned;
  ndefs.resize(nv);
  ndefs.fill(0);
  rdef.resize(nv);
  rok.resize(nv);
  rok.fill(0);
  pinned.resize(nv);
  pinned.fill(0);
  Ranges fixed[NPHYS];
  auto alloc = [&](u32 r) {
    if (ri.allocatable.has(r))
      return true;
    for (u32 c = 0; c < RC_COUNT; c++)
      for (u32 k = 0; k < countof(ri.scratch[c]); k++)
        if (ri.scratchFree[c] >> k & 1 && ri.scratch[c][0] != ri.scratch[c][1] && r == ri.scratch[c][k])
          return true;
    return false;
  };
  Vec<u32> openEnd, opened;
  openEnd.resize(nv);
  openEnd.fill(NONE);
  u32 fixEnd[NPHYS];
  for (u32 b = 0; b < nb; b++) {
    u32 bs = 2 * first[b], be = first[b + 1] > first[b] ? 2 * first[b + 1] - 1 : bs;
    double freq = 1;
    for (u32 d = 0; d < depth[b] && d < 8; d++)
      freq *= 8;
    opened.clear();
    for (u32 x = 0; x < nv; x++)
      if (lout[b * W + x / 64] >> (x % 64) & 1) {
        openEnd[x] = be;
        opened.push(x);
      }
    for (u32 r = 0; r < NPHYS; r++)
      fixEnd[r] = NONE;
    MBlock& mb = f.blocks[b];
    u32 real = first[b + 1] - first[b];
    for (u32 k = mb.insts.n; k-- > 0;) {
      MInst& m = mb.insts[k];
      if (m.flags & MF_DBG)
        continue;
      u32 idx = first[b] + --real, pu = 2 * idx, pd = pu + 1;
      uses.clear();
      defs.clear();
      T.operands(m, uses, defs, clob);
      u32 pv = T.earlyDef(m) ? pu : pd;
      u32 cd, cs;
      if (T.isCopy(m, cd, cs) && cd != cs) {
        if (isVreg(cd))
          copies.push(std::make_pair(cd - VREG0, cs));
        if (isVreg(cs))
          copies.push(std::make_pair(cs - VREG0, cd));
      }
      for (u32 d : defs) {
        if (isVreg(d)) {
          u32 x = d - VREG0;
          weight[x] += freq;
          pinned[x] |= T.branchDef(m);
          if (!ndefs[x]++ && T.remat(m) && m.r[0] == d) {
            rdef[x] = m;
            rok[x] = 1;
          }
          if (openEnd[x] != NONE) {
            live[x].r.push(Range{pv, openEnd[x]});
            openEnd[x] = NONE;
          } else
            live[x].r.push(Range{pv, pd});
        } else if (alloc(d)) {
          fixed[d].r.push(Range{pd, fixEnd[d] != NONE ? fixEnd[d] : pd});
          fixEnd[d] = NONE;
        }
      }
      if (clob)
        for (u32 r = 0; r < NPHYS; r++)
          if (alloc(r) && ri.callerSaved.has(r))
            fixed[r].r.push(Range{pd, pd});
      for (u32 u : uses) {
        if (isVreg(u)) {
          u32 x = u - VREG0;
          weight[x] += freq;
          if (openEnd[x] == NONE) {
            openEnd[x] = pu;
            opened.push(x);
          }
        } else if (alloc(u) && fixEnd[u] == NONE) {
          fixEnd[u] = pu;
        }
      }
    }
    for (u32 x : opened)
      if (openEnd[x] != NONE) {
        live[x].r.push(Range{bs, openEnd[x]});
        openEnd[x] = NONE;
      }
    // physical registers are never live across blocks
    for (u32 r = 0; r < NPHYS; r++)
      if (fixEnd[r] != NONE)
        fixed[r].r.push(Range{bs, fixEnd[r]});
  }
  for (u32 x = 0; x < nv; x++)
    live[x].finish();
  Vec<u8> remat;
  remat.resize(nv);
  for (u32 x = 0; x < nv; x++) {
    remat[x] = rok[x] && ndefs[x] == 1;
    if (remat[x])
      weight[x] *= 0.25;
  }
  // weights per instruction covered, plus 25 so short intervals count by
  // their uses (LLVM's normalizeSpillWeight; Chaitin's cost / degree)
  Vec<u32> starts[RC_COUNT];
  for (u32 x = 0; x < nv; x++)
    if (live[x].r.n)
      starts[f.vclass[x]].push(live[x].start());
  for (u32 c = 0; c < RC_COUNT; c++)
    msort(starts[c], [](u32 a, u32 b) { return a < b; });
  auto startsUpTo = [&](const Vec<u32>& s, u32 p) {
    u32 lo = 0, hi = s.n;
    while (lo < hi) {
      u32 mid = (lo + hi) / 2;
      if (s[mid] <= p)
        lo = mid + 1;
      else
        hi = mid;
    }
    return lo;
  };
  for (u32 x = 0; x < nv; x++) {
    const Ranges& ix = live[x];
    if (!ix.r.n)
      continue;
    u32 size = 0;
    for (const Range& r : ix.r)
      size += r.e - r.s + 1;
    weight[x] /= size / 2.0 + 25;
    // no interval of the class starts inside: spilling it frees a register
    // for nobody (Chaitin 1982: infinite cost), evict others instead
    const Vec<u32>& s = starts[f.vclass[x]];
    if (startsUpTo(s, ix.end()) == startsUpTo(s, ix.start()) || sp.temp[x] || pinned[x])
      weight[x] = HUGE_VAL;
  }
  for (u32 r = 0; r < NPHYS; r++)
    fixed[r].finish();

  // the block of position p; intervals within one block
  auto blockOf = [&](u32 p) {
    u32 lo = 0, hi = nb;
    while (lo + 1 < hi) {
      u32 mid = (lo + hi) / 2;
      if (2 * first[mid] <= p)
        lo = mid;
      else
        hi = mid;
    }
    return lo;
  };
  auto local = [&](const Ranges& r) { return blockOf(r.start()) == blockOf(r.end()); };

  // copy partners by vreg (CSR)
  Vec<u32> hintAt, hints;
  hintAt.resize(nv + 1);
  hintAt.fill(0);
  for (auto& c : copies)
    hintAt[c.first + 1]++;
  for (u32 x = 0; x < nv; x++)
    hintAt[x + 1] += hintAt[x];
  hints.resize(copies.n);
  {
    Vec<u32> fill;
    fill.resize(nv);
    for (u32 x = 0; x < nv; x++)
      fill[x] = hintAt[x];
    for (auto& c : copies)
      hints[fill[c.first]++] = c.second;
  }

  // linear scan with active (live at the position) and inactive (in a hole)
  // intervals; each vreg only competes for registers of its class
  Vec<u32> order;
  for (u32 x = 0; x < nv; x++)
    if (live[x].r.n)
      order.push(x);
  msort(order, [&](u32 a, u32 b) { return live[a].start() < live[b].start(); });
  Vec<i32> assign, spill;
  assign.resize(nv);
  spill.resize(nv);
  // RegInfo::scratchFree: a class's scratch registers are allocated too,
  // unless a value of the class spills, then it runs again without them;
  // caller saved ones before the first callee saved register, the others last
  u8 withScratch[RC_COUNT] = {};
  Vec<u32> ordS[RC_COUNT];
  for (u32 c = 0; c < RC_COUNT; c++) {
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
  auto ord = [&](u8 c) -> const Vec<u32>& { return withScratch[c] ? ordS[c] : f.order[c].n ? f.order[c]
                                                                                           : ri.order[c]; };
  u32 slots0 = f.slots.n;
  // a vreg restricted to a subset of its class (MFunc::vsub)
  auto allowed = [&](u32 x, u32 r) { u8 k = x < f.vsub.n ? f.vsub[x] : 0; return !k || ri.sub[k].has(r); };
  auto inSub = [&](u32 r) { return ri.sub[1].has(r); };
  Vec<u32> restricted;
  for (u32 x = 0; x < f.vsub.n; x++)
    if (f.vsub[x] && live[x].r.n)
      restricted.push(x);
  auto spillTo = [&](u32 x) {
    if (remat[x])
      return;
    // scalable vectors have no fixed size spill slot yet
    if (f.vclass[x] == RC_VEC && !T.vecSpills())
      fatal("internal: vector register spill not supported yet in '%s'", S(f.name));
    u32 sz = T.spillSize(f.vclass[x]);
    f.slots.push(MSlot{sz, sz, 0});
    spill[x] = (i32)f.slots.n - 1;
  };
  Vec<u32> active, inactive;
  u32 freeUntil[NPHYS], lastUse[NPHYS];
  double cost[NPHYS];
  for (bool again = true; again;) {
    RegSet inOrd[RC_COUNT], used;
    bool windowUsed = false;
    for (u32 c = 0; c < RC_COUNT; c++)
      for (u32 r : ord((u8)c))
        inOrd[c].set(r);
    assign.fill(-1);
    spill.fill(-1);
    f.slots.resize(slots0);
    active.clear();
    inactive.clear();
    for (u32 r = 0; r < NPHYS; r++)
      lastUse[r] = 0;
    // the last use of y's register before pos
    auto leave = [&](u32 y, u32 pos) {
      u32 e = live[y].endBefore(pos);
      if (assign[y] >= 0 && e > lastUse[assign[y]])
        lastUse[assign[y]] = e;
    };
    for (u32 x : order) {
      const Ranges& ix = live[x];
      u32 pos = ix.start(), end = ix.end();
      for (u32 k = 0; k < active.n;) {
        u32 y = active[k];
        if (live[y].end() < pos) {
          leave(y, pos);
          active[k] = active.back();
          active.pop();
        } else if (!live[y].covers(pos)) {
          leave(y, pos);
          inactive.push(y);
          active[k] = active.back();
          active.pop();
        } else
          k++;
      }
      for (u32 k = 0; k < inactive.n;) {
        u32 y = inactive[k];
        if (live[y].end() < pos) {
          leave(y, pos);
          inactive[k] = inactive.back();
          inactive.pop();
        } else if (live[y].covers(pos)) {
          active.push(y);
          inactive[k] = inactive.back();
          inactive.pop();
        } else
          k++;
      }
      u8 c = f.vclass[x];
      for (u32 r : ord(c)) {
        u32 fx = fixed[r].r.n ? ix.intersect(fixed[r]) : NONE;
        for (u32 a : ri.alias[r])
          if (fixed[a].r.n) {
            u32 p = ix.intersect(fixed[a]);
            fx = p < fx ? p : fx;
          }
        freeUntil[r] = fx;
      }
      // registers of other classes block those sharing their storage
      auto blocks = [&](u32 y, u32 at) {
        if (f.vclass[y] == c) {
          if (at < freeUntil[assign[y]])
            freeUntil[assign[y]] = at;
          return;
        }
        for (u32 a : ri.alias[assign[y]])
          if (at < freeUntil[a])
            freeUntil[a] = at;
      };
      for (u32 y : active)
        blocks(y, 0);
      for (u32 y : inactive) {
        if (f.vclass[y] != c && !ri.alias[assign[y]].n)
          continue;
        u32 p = ix.intersect(live[y]);
        if (p != NONE)
          blocks(y, p);
      }
      // a register free for the whole interval, a copy partner's first; a
      // physical partner only from the order of this pass (freeUntil is set)
      i32 pick = -1;
      for (u32 h = hintAt[x]; h < hintAt[x + 1] && pick < 0; h++) {
        u32 p = hints[h];
        i32 r = isVreg(p) ? assign[p - VREG0] : inOrd[c].has(p) ? (i32)p
                                                                : -1;
        if (r >= 0 && inOrd[c].has((u32)r) && freeUntil[r] > end && allowed(x, (u32)r))
          pick = r;
      }
      // an unrestricted vreg overlapping restricted ones leaves them their
      // subset where another register is free
      bool avoid = false;
      if (!(x < f.vsub.n && f.vsub[x]))
        for (u32 k = 0; k < restricted.n && !avoid; k++)
          avoid = ix.intersect(live[restricted[k]]) != NONE;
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
      for (u32 pass = avoid ? 0 : 1; pass < 2 && pick < 0; pass++) {
        i32 lru = -1;
        u32 at = 0;
        bool lruPref = false;
        for (u32 r : ord(c)) {
          if (freeUntil[r] > end && allowed(x, r) && (pass || !inSub(r))) {
            if (!spread) {
              pick = (i32)r;
              break;
            }
            if (pick < 0)
              pick = (i32)r;
            u32 u = fixed[r].r.n && fixed[r].endBefore(pos) > lastUse[r] ? fixed[r].endBefore(pos) : lastUse[r];
            // last read by the defining instruction itself: no anti dependence
            // (after the registers never used)
            if (u + 1 == pos)
              u = 1;
            bool save = ri.calleeSaved.has(r) || (f.window.has(r) && !windowUsed) || r == ri.scratch[c][0] || r == ri.scratch[c][1];
            // RegInfo::spread first, then the least recently used
            bool p = ri.spread.has(r);
            if ((used.has(r) || !save) && (lru < 0 || p > lruPref || (p == lruPref && u < at))) {
              lru = (i32)r;
              at = u;
              lruPref = p;
            }
          }
        }
        if (lru >= 0)
          pick = lru;
      }
      if (pick < 0) {
        // evict the cheapest register's intervals, or spill x
        for (u32 r : ord(c))
          cost[r] = !allowed(x, r) || (fixed[r].r.n && ix.intersect(fixed[r]) != NONE) ? -1 : 0;
        // not evicted across classes: storage another class holds stays
        for (u32 r : ord(c))
          for (u32 a : ri.alias[r])
            if (fixed[a].r.n && ix.intersect(fixed[a]) != NONE)
              cost[r] = -1;
        for (u32 y : active)
          if (f.vclass[y] != c)
            for (u32 a : ri.alias[assign[y]])
              cost[a] = -1;
        for (u32 y : inactive)
          if (f.vclass[y] != c && ri.alias[assign[y]].n && ix.intersect(live[y]) != NONE)
            for (u32 a : ri.alias[assign[y]])
              cost[a] = -1;
        for (u32 y : active)
          if (f.vclass[y] == c && cost[assign[y]] >= 0)
            cost[assign[y]] += weight[y];
        for (u32 y : inactive)
          if (f.vclass[y] == c && cost[assign[y]] >= 0 && ix.intersect(live[y]) != NONE)
            cost[assign[y]] += weight[y];
        i32 best = -1;
        for (u32 r : ord(c))
          if (cost[r] >= 0 && (best < 0 || cost[r] < cost[best]))
            best = (i32)r;
        if (best < 0 || cost[best] >= weight[x]) {
          spillTo(x);
          continue;
        }
        for (u32 k = 0; k < active.n;) {
          u32 y = active[k];
          if (assign[y] == best) {
            assign[y] = -1;
            spillTo(y);
            active[k] = active.back();
            active.pop();
          } else
            k++;
        }
        for (u32 k = 0; k < inactive.n;) {
          u32 y = inactive[k];
          if (assign[y] == best && ix.intersect(live[y]) != NONE) {
            assign[y] = -1;
            spillTo(y);
            inactive[k] = inactive.back();
            inactive.pop();
          } else {
            k++;
          }
        }
        pick = best;
      }
      assign[x] = pick;
      used.set((u32)pick);
      windowUsed |= f.window.has((u32)pick);
      active.push(x);
    }
    // a temporary without a register: the class reserves its scratch registers
    again = false;
    for (u32 x : order)
      if (assign[x] < 0 && sp.temp[x] && withScratch[f.vclass[x]]) {
        withScratch[f.vclass[x]] = 0;
        sp.noTemps[f.vclass[x]] = 1;
        again = true;
      }
    // spill code of a class takes its scratch registers: classes sharing
    // their storage (RegInfo::alias) leave theirs unallocated
    for (u32 x : order)
      for (u32 c = 0; c < RC_COUNT && assign[x] < 0; c++)
        for (u32 k = 0; k < countof(ri.scratch[c]) && withScratch[c]; k++)
          if (shares(ri.scratch[f.vclass[x]][0], ri.scratch[c][k]) || shares(ri.scratch[f.vclass[x]][1], ri.scratch[c][k])) {
            withScratch[c] = 0;
            sp.noTemps[c] = 1;
            again = true;
          }
  }
  for (u32 x : order)
    if (assign[x] < 0 && pinned[x])
      fatal("internal: no register for the def of a branch in '%s'", S(f.name));
  Vec<u8> split;
  split.resize(nv);
  split.fill(0);
  bool rewrite = false;
  for (u32 x : order)
    if (assign[x] < 0 && withScratch[f.vclass[x]])
      rewrite = (split[x] = 1);
  // each spilled vreg its own slot, coalesced after the allocation (coalesceSlots)
  if (rewrite) {
    f.slots.resize(slots0);
    Vec<i32> slot;
    slot.resize(nv);
    slot.fill(-1);
    for (u32 x = 0; x < nv; x++)
      if (split[x] && !remat[x]) {
        u32 sz = T.spillSize(f.vclass[x]);
        f.slots.push(MSlot{sz, sz, 0});
        slot[x] = (i32)f.slots.n - 1;
      }
    spillEverywhere(f, T, sp, split, remat, rdef, slot);
    return false;
  }

  // rewrite operands, insert spill code; spilled operands use the scratch
  // registers of their class, a spilled def the first one like its first use
  for (u32 x = 0; x < nv; x++)
    if (assign[x] >= 0)
      f.usedRegs.set((u32)assign[x]);
  auto spilled = [&](u32 r) { return isVreg(r) && assign[r - VREG0] < 0; };
  // the load of spilled vreg r into reg: its constant again, or from its slot
  auto reload = [&](u32 reg, u32 r, const MInst& at) {
    u32 x = r - VREG0;
    MInst ld = remat[x] ? rdef[x] : T.spillLoad(reg, (u32)spill[x]);
    if (remat[x])
      ld.r[0] = reg;
    ld.line = at.line;
    ld.file = at.file;
    ld.site = at.site;
    return ld;
  };
  auto loc = [&](u32 r) { return isVreg(r) ? (u32)assign[r - VREG0] : r; };
  Vec<i32> emergency;  // the slots of registers borrowed for spilled uses
  for (MBlock& mb : f.blocks) {
    Vec<MInst> out;
    out.reserve(mb.insts.n);
    for (MInst m : mb.insts) {
      // debug markers are no uses, their vregs map to the final location
      if (m.flags & MF_DBG) {
        for (u32 p = 0; p < dbgPieces(m); p++) {
          if (dbgKind(m, p) != DK_REG || !isVreg(m.r[p]))
            continue;
          u32 x = m.r[p] - VREG0;
          if (assign[x] >= 0)
            m.r[p] = (u32)assign[x];
          else if (spill[x] >= 0 || sp.home[x] >= 0) {
            setDbgKind(m, p, DK_SPILL);
            m.r[p] = (u32)(spill[x] >= 0 ? spill[x] : sp.home[x]);
          } else
            setDbgKind(m, p, DK_NONE);
        }
        out.push(m);
        continue;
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
          u32 s = ri.scratch[ri.classOf(f, v)][0];
          if (m.nd) {
            out.push(access(f, T, true, s, m.sym, m));
            out.push(access(f, T, false, s, (u32)spill[v - VREG0], m));
          } else {
            out.push(reload(s, v, m));
            out.push(access(f, T, false, s, m.sym, m));
          }
        } else
          out.push(access(f, T, m.nd, loc(v), m.sym, m));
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
        MInst x = spilled(cs) ? reload(loc(cd), cs, m) : T.spillStore(loc(cs), (u32)spill[cd - VREG0]);
        x.line = m.line;
        x.file = m.file;
        x.site = m.site;
        out.push(x);
        continue;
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
            out.push(reload(rb[p], r, m));
          }
          MInst add = T.addIndex(ri.scratch[RC_INT][0], rb[0], rb[1], m.shift);
          add.line = m.line;
          add.file = m.file;
          add.site = m.site;
          out.push(add);
          m.r[m.base] = ri.scratch[RC_INT][0];
          m.nu--;
          m.index = m.base = m.shift = 0;
          k[RC_INT] = 1;
        }
      }
      foldUse(f, T, m, [&](u32 r) { return spilled(r) && !remat[r - VREG0] ? spill[r - VREG0] : -1; });
      const MInst orig = m;
      // more spilled uses of a class than scratch registers (fused multiply-
      // adds): another register of the class, saved around the instruction
      // in an emergency slot (LLVM's RegScavenger)
      u32 nb = 0, borrowed[MI_OPS];
      u32 picked[MI_OPS], npk = 0;
      auto busy = [&](u32 p) {
        for (u32 j = 0; j < (u32)m.nd + m.nu; j++)
          if (overlaps(p, loc(orig.r[j])))
            return true;
        for (u32 q = 0; q < nb; q++)
          if (overlaps(p, borrowed[q]))
            return true;
        for (u32 q = 0; q < npk; q++)
          if (overlaps(p, picked[q]))
            return true;
        return p == ri.scratch[ri.cls[p]][0] || p == ri.scratch[ri.cls[p]][1];
      };
      // a scratch register sharing storage with another operand's is borrowed instead
      auto clash = [&](u32 p) {
        for (u32 q = 0; q < npk; q++)
          if (overlaps(p, picked[q]))
            return true;
        return false;
      };
      auto borrow = [&](u8 c) {
        for (u32 p : f.order[c].n ? f.order[c] : ri.order[c])
          if (!busy(p)) {
            while (emergency.n <= nb)
              emergency.push(-1);
            if (emergency[nb] < 0 || f.slots[(u32)emergency[nb]].size < T.spillSize(c)) {
              u32 sz = T.spillSize(c);
              f.slots.push(MSlot{sz, sz, 0});
              emergency[nb] = (i32)f.slots.n - 1;
            }
            out.push(T.spillStore(p, (u32)emergency[nb]));
            return borrowed[nb++] = p;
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
        u8 c = f.vclass[x];
        u32 s = k[c] < countof(ri.scratch[c]) && !clash(ri.scratch[c][k[c]]) ? ri.scratch[c][k[c]++] : borrow(c);
        out.push(reload(s, r, m));
        m.r[j] = s;
        picked[npk++] = s;
      }
      // spilled defs: one that is also read keeps the scratch register of
      // its use (an updated address), the others take the free ones
      u32 posts[MI_OPS], np = 0, taken[RC_COUNT] = {};
      for (u32 j = 0; j < m.nd; j++) {
        u32 r = m.r[j];
        if (!isVreg(r) || assign[r - VREG0] >= 0)
          continue;
        for (u32 q = m.nd; q < (u32)m.nd + m.nu; q++)
          if (orig.r[q] == r) {
            m.r[j] = m.r[q];
            u8 c = f.vclass[r - VREG0];
            taken[c] |= ri.scratch[c][1] == m.r[q] ? 2 : 1;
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
          while (next[c] < countof(ri.scratch[c]) && (taken[c] >> next[c] & 1))
            next[c]++;
          if (next[c] >= countof(ri.scratch[c]))
            fatal("internal: too many spilled operands");
          m.r[j] = ri.scratch[c][next[c]++];
        }
        posts[np++] = j;
      }
      u32 d, s;
      if (!(T.isCopy(m, d, s) && d == s))
        out.push(m);
      for (u32 p = 0; p < np; p++) {
        MInst st = T.spillStore(m.r[posts[p]], (u32)spill[orig.r[posts[p]] - VREG0]);
        st.line = m.line;
        st.file = m.file;
        st.site = m.site;
        out.push(st);
      }
      for (u32 q = 0; q < nb; q++)
        out.push(T.spillLoad(borrowed[q], (u32)emergency[q]));
    }
    mb.insts = std::move(out);
  }
  return true;
}

}  // namespace

// the spill slot m accesses, -1 for none
static i32 slotOf(const MFunc& f, const MInst& m, u32 first) {
  return !(m.flags & MF_DBG) && (m.flags & MF_FRAME) && m.sym >= first && m.sym < f.slots.n ? (i32)m.sym : -1;
}

// m is exactly a spill load of r[0], or a spill store of the register returned
static bool isSpillLoad(Target& T, const MInst& m) { return m.nd == 1 && m.r[0] < NPHYS && sameInst(m, T.spillLoad(m.r[0], m.sym)); }

static i32 spillStoreReg(Target& T, const MInst& m) {
  for (u32 j = 0; !m.nd && j < m.nu; j++)
    if (m.r[j] < NPHYS && sameInst(m, T.spillStore(m.r[j], m.sym)))
      return (i32)m.r[j];
  return -1;
}

// by register: the spill slot whose value it holds, -1 none; within a block,
// from spill loads and stores until the register or the slot is written again
// or a call clobbers (spill slots are not addressed otherwise)
struct Holds {
  Target& T;
  Vec<i32> slot;
  Vec<u32> uses, defs;
  explicit Holds(Target& t) : T(t) { slot.resize(NPHYS); }
  void reset() { slot.fill(-1); }
  void forget(u32 r) {
    slot[r] = -1;
    for (u32 a : T.ri.alias[r])
      slot[a] = -1;
  }
  void written(i32 s) {
    for (u32 r = 0; r < NPHYS; r++)
      if (slot[r] == s)
        slot[r] = -1;
  }
  // after m, an access of spill slot s (-1 none) that is no exact load or
  // store: a memory operand the scheduler's view tells read only keeps it
  void after(const MInst& m, i32 s) {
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
    T.operands(m, uses, defs, clobber);
    if (clobber)
      reset();
    for (u32 d : defs)
      if (d < NPHYS)
        forget(d);
  }
};

// spill slot coalescing: Chaitin's coalescing (Chaitin 1982) on the spill
// slots, with their liveness from the spill code after the allocation. A
// slot interferes with those live at its stores but the one whose value the
// store copies (a register still holding it), and with those live where a
// memory operand writes it; slots copied into each other share one where
// they do not interfere, innermost copies first and along each chain of
// copies from its start (a rotation's values pair up); slots not copied stay
// apart, so a variable's debug location in one holds past its live range
static void coalesceSlots(MFunc& f, Target& T, u32 first) {
  u32 ns = f.slots.n - first, W = (ns + 63) / 64, nb = f.blocks.n;
  if (ns < 2)
    return;
  Vec<u32> depth;
  loopDepth(f, depth);
  // the block's slots read before a store (gen) and stored (kill); per
  // instruction the slot a store copies, the copies (to, from) and their depth
  Vec<u64> gen, kill, lin, lout;
  for (Vec<u64>* v : {&gen, &kill, &lin, &lout}) {
    v->resize(nb * W);
    v->fill(0);
  }
  auto bit = [](u64* s, u32 x) { return s[x / 64] >> (x % 64) & 1; };
  auto set = [](u64* s, u32 x) { s[x / 64] |= 1ull << (x % 64); };
  auto clr = [](u64* s, u32 x) { s[x / 64] &= ~(1ull << (x % 64)); };
  Vec<u32> at;
  Vec<i32> src;
  Vec<std::pair<u32, u32>> cp;
  Vec<u32> cpDepth;
  // slots with spill stores: the others (written otherwise) keep their own
  Vec<u8> known;
  known.resize(ns);
  known.fill(0);
  Holds h(T);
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
        if (c >= 0 && c != s && f.slots[(u32)c].size == f.slots[(u32)s].size && f.slots[(u32)c].align == f.slots[(u32)s].align) {
          cp.push(std::make_pair((u32)s - first, (u32)c - first));
          cpDepth.push(depth[b]);
        }
        h.written(s);
        h.slot[(u32)r] = s;
      } else
        h.after(m, s);
      src.push(c >= 0 ? c - (i32)first : -1);
    }
    u64 *g = gen.p + b * W, *k = kill.p + b * W;
    for (u32 j = f.blocks[b].insts.n; j-- > 0;) {
      const MInst& m = f.blocks[b].insts[j];
      i32 s = slotOf(f, m, first);
      if (s < 0)
        continue;
      u32 x = (u32)s - first;
      if (spillStoreReg(T, m) >= 0) {
        clr(g, x);
        set(k, x);
        known[x] = 1;
      } else
        set(g, x);
    }
  }
  for (bool changed = true; changed;) {
    changed = false;
    for (u32 b = nb; b-- > 0;) {
      u64 *out = lout.p + b * W, *in = lin.p + b * W, *g = gen.p + b * W, *k = kill.p + b * W;
      for (u32 s : f.blocks[b].succs)
        for (u32 w = 0; w < W; w++)
          out[w] |= lin[s * W + w];
      for (u32 w = 0; w < W; w++) {
        u64 v = g[w] | (out[w] & ~k[w]);
        if (v != in[w]) {
          in[w] = v;
          changed = true;
        }
      }
    }
  }
  // interference at each store; rows and members of each group's slots
  Vec<u64> row, mem, live;
  row.resize(ns * W);
  row.fill(0);
  mem.resize(ns * W);
  mem.fill(0);
  live.resize(W);
  for (u32 b = 0; b < nb; b++) {
    for (u32 w = 0; w < W; w++)
      live[w] = lout[b * W + w];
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
      for (u32 y = 0; y < ns && (store || rmw); y++)
        if (bit(live.p, y) && y != x && (rmw || (i32)y != src[at[b] + j])) {
          set(row.p + x * W, y);
          set(row.p + y * W, x);
        }
      if (store)
        clr(live.p, x);
      else
        set(live.p, x);
    }
  }
  // the copies' order: innermost first, then by the distance of their source
  // from a slot no copy stores (breadth first; cycles from any member)
  Vec<u32> first2, to, rank, queue, rep;
  first2.resize(ns + 1);
  first2.fill(0);
  rank.resize(ns);
  rank.fill(NONE);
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
    stored.resize(ns);
    stored.fill(0);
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
    return cpDepth[a] != cpDepth[b] ? cpDepth[a] > cpDepth[b] : rank[cp[a].second] < rank[cp[b].second];
  });
  rep.resize(ns);
  for (u32 x = 0; x < ns; x++) {
    rep[x] = x;
    set(mem.p + x * W, x);
  }
  auto find = [&](u32 x) {
    while (rep[x] != x)
      x = rep[x] = rep[rep[x]];
    return x;
  };
  auto join = [&](u32 a, u32 b) {
    const MSlot &sa = f.slots[first + a], &sb = f.slots[first + b];
    if (a == b || !known[a] || !known[b] || sa.size != sb.size || sa.align != sb.align)
      return false;
    for (u32 w = 0; w < W; w++)
      if (row[a * W + w] & mem[b * W + w])
        return false;
    for (u32 w = 0; w < W; w++) {
      row[a * W + w] |= row[b * W + w];
      mem[a * W + w] |= mem[b * W + w];
    }
    rep[b] = a;
    return true;
  };
  for (u32 k : order)
    join(find(cp[k].second), find(cp[k].first));
  for (MBlock& mb : f.blocks)
    for (MInst& m : mb.insts) {
      if (m.flags & MF_DBG) {
        for (u32 p = 0; p < dbgPieces(m); p++)
          if (dbgKind(m, p) == DK_SPILL && m.r[p] >= first && m.r[p] < f.slots.n)
            m.r[p] = first + find(m.r[p] - first);
      } else if (slotOf(f, m, first) >= 0)
        m.sym = first + find(m.sym - first);
    }
  for (u32 x = 0; x < ns; x++)
    if (find(x) != x)
      f.slots[first + x] = MSlot{0, 1, 0};
}

// a reload of a spill slot into a register that still holds it goes, one
// that another register holds becomes a copy where the target has one; a
// store of a register holding the slot's value goes, a spill store the block
// overwrites before any reload too, and a reload whose register the block
// writes before reading it
static void redundantReloads(MFunc& f, Target& T, u32 first) {
  Holds h(T);
  for (MBlock& mb : f.blocks) {
    h.reset();
    Vec<MInst> out;
    out.reserve(mb.insts.n);
    for (const MInst& m : mb.insts) {
      i32 s = slotOf(f, m, first), r = s >= 0 ? spillStoreReg(T, m) : -1;
      if (s >= 0 && isSpillLoad(T, m)) {
        if (h.slot[m.r[0]] == s)
          continue;
        // forwarded from another register that holds the slot
        MInst c = m;
        for (u32 x = 0; x < NPHYS; x++)
          if (h.slot[x] == s && T.reloadCopy(m.r[0], x, c))
            break;
        h.forget(m.r[0]);
        h.slot[m.r[0]] = s;
        out.push(c);
        continue;
      }
      if (r >= 0) {
        if (h.slot[(u32)r] == s)
          continue;
        h.written(s);
        h.slot[(u32)r] = s;
        out.push(m);
        continue;
      }
      h.after(m, s);
      out.push(m);
    }
    Vec<u8> over;
    over.resize(f.slots.n);
    RegSet dead;
    Vec<u32>&uses = h.uses, &defs = h.defs;
    u32 keep = out.n;
    for (u32 k = out.n; k-- > 0;) {
      const MInst& m = out[k];
      i32 s = slotOf(f, m, first);
      bool drop = false;
      if (s >= 0 && spillStoreReg(T, m) >= 0) {
        drop = over[(u32)s];
        over[(u32)s] = 1;
      } else if (s >= 0)
        over[(u32)s] = 0;
      if (s >= 0 && isSpillLoad(T, m) && dead.has(m.r[0]))
        drop = true;
      if (!drop && !(m.flags & MF_DBG)) {
        bool clobber = false;
        uses.clear();
        defs.clear();
        T.operands(m, uses, defs, clobber);
        auto mark = [&](u32 r, bool d) {
          if (r >= NPHYS)
            return;
          d ? dead.set(r) : dead.clr(r);
          for (u32 a : T.ri.alias[r])
            d ? dead.set(a) : dead.clr(a);
        };
        // a predicated instruction may leave its defs as they were
        for (u32 d : defs)
          if (!m.pred)
            mark(d, true);
        for (u32 u : uses)
          mark(u, false);
      }
      if (!drop)
        out[--keep] = m;
    }
    mb.insts.clear();
    for (u32 k = keep; k < out.n; k++)
      mb.insts.push(out[k]);
  }
}

void regalloc(MFunc& f, Target& T) {
  deadDefs(f, T);
  Split sp;
  sp.home.resize(f.nvregs - VREG0);
  sp.home.fill(-1);
  sp.temp.resize(f.nvregs - VREG0);
  sp.temp.fill(0);
  // slots from here on are spill slots
  u32 first = f.slots.n;
  while (!allocate(f, T, sp))
    ;
  coalesceSlots(f, T, first);
  redundantReloads(f, T, first);
}
