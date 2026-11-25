// rivr - target independent linear scan register allocation
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Instruction i has use position 2i and def position 2i+1. Each vreg gets one
// interval (hull of its live range). Physical registers used for calling
// convention moves and clobbered by calls form fixed ranges that block
// assignment. Spilled vregs are accessed through reserved scratch registers.
#include "target.h"

namespace {

struct Range { u32 s, e; };

struct Fixed {
  Vec<Range> r;
  void finish() {
    msort(r, [](const Range& a, const Range& b) { return a.s < b.s; });
    u32 k = 0;
    for (u32 i = 0; i < r.n; i++) {
      if (k && r[i].s <= r[k - 1].e + 1) { if (r[i].e > r[k - 1].e) r[k - 1].e = r[i].e; }
      else r[k++] = r[i];
    }
    r.resize(k);
  }
  bool conflicts(u32 s, u32 e) const {
    u32 lo = 0, hi = r.n;
    while (lo < hi) {
      u32 mid = (lo + hi) / 2;
      if (r[mid].e < s) lo = mid + 1; else hi = mid;
    }
    return lo < r.n && r[lo].s <= e;
  }
};

} // namespace

void regalloc(MFunc& f, Target& T) {
  const RegInfo& ri = T.ri;
  u32 nb = f.blocks.n, nv = f.nvregs - VREG0, W = (nv + 63) / 64;
  Vec<u32> first;
  first.resize(nb + 1);
  u32 ni = 0;
  for (u32 b = 0; b < nb; b++) { first[b] = ni; ni += f.blocks[b].insts.n; }
  first[nb] = ni;

  Vec<u64> gen, kill, lin, lout;
  gen.resize(nb * W); kill.resize(nb * W); lin.resize(nb * W); lout.resize(nb * W);
  Vec<u32> uses, defs;
  bool clob;
  for (u32 b = 0; b < nb; b++) {
    u64* g = &gen[b * W], *k = &kill[b * W];
    for (MInst& m : f.blocks[b].insts) {
      uses.clear(); defs.clear();
      T.operands(m, uses, defs, clob);
      for (u32 u : uses)
        if (isVreg(u)) { u32 x = u - VREG0; if (!(k[x / 64] >> (x % 64) & 1)) g[x / 64] |= 1ull << (x % 64); }
      for (u32 d : defs)
        if (isVreg(d)) { u32 x = d - VREG0; k[x / 64] |= 1ull << (x % 64); }
    }
  }
  for (bool changed = true; changed;) {
    changed = false;
    for (u32 b = nb; b-- > 0;) {
      u64* out = &lout[b * W], *in = &lin[b * W], *g = &gen[b * W], *k = &kill[b * W];
      for (u32 s : f.blocks[b].succs)
        for (u32 w = 0; w < W; w++) out[w] |= lin[s * W + w];
      for (u32 w = 0; w < W; w++) {
        u64 v = g[w] | (out[w] & ~k[w]);
        if (v != in[w]) { in[w] = v; changed = true; }
      }
    }
  }

  // intervals
  Vec<u32> is, ie;
  is.resize(nv); ie.resize(nv);
  is.fill(UINT32_MAX);
  auto ext = [&](u32 x, u32 p) { if (p < is[x]) is[x] = p; if (p > ie[x]) ie[x] = p; };
  Fixed fixed[NPHYS];
  i64 open[NPHYS], last[NPHYS];
  for (u32 r = 0; r < NPHYS; r++) open[r] = last[r] = -1;
  auto close = [&](u32 r) {
    if (open[r] < 0) return;
    fixed[r].r.push(Range{(u32)open[r], (u32)(last[r] > open[r] ? last[r] : open[r])});
    open[r] = last[r] = -1;
  };
  auto alloc = [&](u32 r) { return ri.allocatable.has(r); };
  for (u32 b = 0; b < nb; b++) {
    u32 bs = 2 * first[b], be = first[b + 1] > first[b] ? 2 * first[b + 1] - 1 : bs;
    for (u32 x = 0; x < nv; x++) {
      if (lin[b * W + x / 64] >> (x % 64) & 1) ext(x, bs);
      if (lout[b * W + x / 64] >> (x % 64) & 1) ext(x, be);
    }
    MBlock& mb = f.blocks[b];
    for (u32 k = 0; k < mb.insts.n; k++) {
      u32 idx = first[b] + k;
      uses.clear(); defs.clear();
      T.operands(mb.insts[k], uses, defs, clob);
      for (u32 u : uses) {
        if (isVreg(u)) ext(u - VREG0, 2 * idx);
        else if (alloc(u)) { if (open[u] < 0) open[u] = 2 * idx; last[u] = 2 * idx; }
      }
      if (clob)
        for (u32 r = 0; r < NPHYS; r++)
          if (alloc(r) && ri.callerSaved.has(r)) { close(r); fixed[r].r.push(Range{2 * idx + 1, 2 * idx + 1}); }
      for (u32 d : defs) {
        if (isVreg(d)) ext(d - VREG0, 2 * idx + 1);
        else if (alloc(d)) { close(d); open[d] = last[d] = 2 * idx + 1; }
      }
    }
    for (u32 r = 0; r < NPHYS; r++) close(r);
  }
  for (u32 r = 0; r < NPHYS; r++) fixed[r].finish();

  // linear scan, each vreg only competes for registers of its class
  Vec<u32> order;
  for (u32 x = 0; x < nv; x++) if (is[x] != UINT32_MAX) order.push(x);
  msort(order, [&](u32 a, u32 b) { return is[a] < is[b]; });
  Vec<i32> assign, spill;
  assign.resize(nv); spill.resize(nv);
  assign.fill(-1); spill.fill(-1);
  auto spillTo = [&](u32 x) {
    u32 sz = T.spillSize(f.vclass[x]);
    f.slots.push(MSlot{sz, sz, 0});
    spill[x] = (i32)f.slots.n - 1;
  };
  Vec<u32> active;
  RegSet busy;
  for (u32 x : order) {
    for (u32 k = 0; k < active.n;) {
      u32 y = active[k];
      if (ie[y] < is[x]) { busy.clr((u32)assign[y]); active[k] = active.back(); active.pop(); }
      else k++;
    }
    u8 c = f.vclass[x];
    i32 pick = -1;
    for (u32 r : ri.order[c]) {
      if (busy.has(r) || fixed[r].conflicts(is[x], ie[x])) continue;
      pick = (i32)r;
      break;
    }
    if (pick < 0) {
      i32 best = -1;
      for (u32 k = 0; k < active.n; k++) {
        u32 y = active[k];
        if (f.vclass[y] != c || ie[y] <= ie[x] || fixed[assign[y]].conflicts(is[x], ie[x])) continue;
        if (best < 0 || ie[y] > ie[active[best]]) best = (i32)k;
      }
      if (best < 0) { spillTo(x); continue; }
      u32 y = active[best];
      assign[x] = assign[y];
      assign[y] = -1;
      spillTo(y);
      active[best] = x;
      continue;
    }
    assign[x] = pick;
    busy.set((u32)pick);
    active.push(x);
  }

  // rewrite operands, insert spill code; spilled operands use the scratch
  // registers of their class, a spilled def the first one like its first use
  for (u32 x = 0; x < nv; x++) if (assign[x] >= 0) f.usedRegs.set((u32)assign[x]);
  for (MBlock& mb : f.blocks) {
    Vec<MInst> out;
    out.reserve(mb.insts.n);
    for (MInst m : mb.insts) {
      // debug markers are no uses, their vregs map to the final location
      if (m.flags & MF_DBG) {
        for (u32 p = 0; p < dbgPieces(m); p++) {
          if (dbgKind(m, p) != DK_REG || !isVreg(m.r[p])) continue;
          u32 x = m.r[p] - VREG0;
          if (assign[x] >= 0) m.r[p] = (u32)assign[x];
          else if (spill[x] >= 0) { setDbgKind(m, p, DK_SPILL); m.r[p] = (u32)spill[x]; }
          else setDbgKind(m, p, DK_NONE);
        }
        out.push(m);
        continue;
      }
      u32 k[RC_COUNT] = {};
      for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++) {
        u32 r = m.r[j];
        if (!isVreg(r)) continue;
        u32 x = r - VREG0;
        if (assign[x] >= 0) { m.r[j] = (u32)assign[x]; continue; }
        u8 c = f.vclass[x];
        if (k[c] >= 2) fatal("internal: too many spilled operands");
        u32 s = ri.scratch[c][k[c]++];
        MInst ld = T.spillLoad(s, (u32)spill[x]);
        ld.line = m.line;
        ld.file = m.file;
        out.push(ld);
        m.r[j] = s;
      }
      bool post = false;
      MInst st;
      for (u32 j = 0; j < m.nd; j++) {
        u32 r = m.r[j];
        if (!isVreg(r)) continue;
        u32 x = r - VREG0;
        if (assign[x] >= 0) { m.r[j] = (u32)assign[x]; continue; }
        u32 s = ri.scratch[f.vclass[x]][0];
        m.r[j] = s;
        st = T.spillStore(s, (u32)spill[x]);
        st.line = m.line;
        st.file = m.file;
        post = true;
      }
      u32 d, s;
      if (!(T.isCopy(m, d, s) && d == s)) out.push(m);
      if (post) out.push(st);
    }
    mb.insts = std::move(out);
  }
}
