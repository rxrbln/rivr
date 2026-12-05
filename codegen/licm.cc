// rivr - machine loop-invariant code motion
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Constants and addresses selection materializes at each use move out of
// loops (LLVM's MachineLICM; Click, PLDI 1995): per natural loop, innermost
// first, what Target::invariant accepts with invariant operands moves from
// the blocks each iteration runs to the preheader, a vreg with all its
// definitions (chains like lui, addiw, slli) in one block when no value of
// it enters the loop, within the loop's register pressure. Equal moved
// chains merge. Chains of several instructions (Target::rematCost) also
// move out of blocks not run each iteration and keep a callee-saved register.
#include "codegen/frame.h"

namespace {

// a vreg: definitions in the function and in the loop, their block and the
// last place there, reads in the loop and by moved code, representative;
// moved definitions seen and the last one (value numbering)
struct VReg {
  u32 ndef, nIn, blk, last, reads, mreads, canon, seen, at, cost;
  bool used, ok, mark, touched;
};

const u32 NO = UINT32_MAX;

struct Licm {
  MFunc& f;
  Target& T;
  u32 nb, nv, W;
  Vec<i32> idom, place;
  Vec<Vec<u32>> preds;
  Vec<u32> us, ds, touched;
  bool clob = false, calls = false;
  RegSet defd;
  Vec<VReg> v;
  Vec<u8> in;
  Vec<u64> liveIn, live;
  Vec<std::pair<u32, u32>> cand;

  Licm(MFunc& fn, Target& t) : f(fn), T(t), nb(fn.blocks.n), nv(fn.nvregs - VREG0), W((nv + 63) / 64) {}

  void ops(const MInst& m) {
    us.clear();
    ds.clear();
    T.operands(m, us, ds, clob);
  }
  MInst& at(u32 c) { return f.blocks[cand[c].first].insts[cand[c].second]; }
  bool self(u32 r) {
    for (u32 d : ds)
      if (d == r)
        return true;
    return false;
  }
  u32 rep(u32 r) { return isVreg(r) ? v[r - VREG0].canon : r; }
  VReg& touch(u32 r) {
    if (!v[r - VREG0].touched)
      touched.push(r - VREG0);
    v[r - VREG0].touched = true;
    return v[r - VREG0];
  }

  // walks block b back from the vregs live at its end to its start (live);
  // most: the most live at once, per class
  void walk(u32 b, u32* most) {
    live.fill(0);
    u32 cnt[RC_COUNT] = {};
    auto set = [&](u32 x, bool on) {
      if ((live[x >> 6] >> (x & 63) & 1) != on) {
        live[x >> 6] ^= 1ull << (x & 63);
        cnt[f.vclass[x]] += on ? 1 : -1;
      }
    };
    for (u32 s : f.blocks[b].succs)
      for (u32 w = 0; w < W; w++)
        for (u64 x = liveIn[s * W + w]; x; x &= x - 1)
          set(w * 64 + __builtin_ctzll(x), true);
    Vec<MInst>& is = f.blocks[b].insts;
    for (u32 k = is.n; k-- > 0;) {
      if (is[k].flags & MF_DBG)
        continue;
      ops(is[k]);
      for (u32 d : ds)
        if (isVreg(d))
          set(d - VREG0, false);
      for (u32 u : us)
        if (isVreg(u))
          set(u - VREG0, true);
      for (u32 c = 0; c < RC_COUNT; c++)
        most[c] = cnt[c] > most[c] ? cnt[c] : most[c];
    }
  }

  // the vregs live into each block (backward dataflow to its fixpoint)
  void liveness() {
    liveIn.resize(nb * W);
    live.resize(W);
    u32 most[RC_COUNT] = {};
    for (bool again = true; again;) {
      again = false;
      for (u32 b = nb; b-- > 0;) {
        walk(b, most);
        for (u32 w = 0; w < W; w++) {
          again |= live[w] != liveIn[b * W + w];
          liveIn[b * W + w] = live[w];
        }
      }
    }
  }

  // in dominance order: a candidate whose operands are not invariant, or
  // one of whose vregs stays, keeps its vregs in the loop
  void prune() {
    for (u32 c = 0; c < cand.n; c++) {
      ops(at(c));
      bool good = true;
      for (u32 d : ds)
        good &= v[d - VREG0].ok;
      for (u32 u : us)
        if (!isVreg(u))
          good &= !T.ri.allocatable.has(u) && !defd.has(u) && !(calls && T.ri.callerSaved.has(u));
        else if (v[u - VREG0].nIn)
          good &= v[u - VREG0].ok;
      for (u32 d : ds)
        v[d - VREG0].ok &= good;
    }
  }

  // loop body (its blocks marked in in, the header first) to the preheader:
  // the only predecessor outside, ending in a jump to the header
  void hoist(Vec<u32>& body) {
    u32 h = body[0];
    i32 P = -1, jt;
    for (u32 p : preds[h])
      if (!in[p])
        P = P == -1 || P == (i32)p ? (i32)p : -2;
    if (P < 0 || f.blocks[P].succs.n != 1)
      return;
    Vec<MInst>& pi = f.blocks[P].insts;
    for (jt = (i32)pi.n - 1; jt >= 0 && (pi[jt].flags & MF_DBG);)
      jt--;
    if (jt < 0 || pi[jt].op == OP_TABLE || T.symKind(pi[jt].op) != SYM_BLOCK || pi[jt].sym != h)
      return;
    msort(body, [&](u32 a, u32 b) { return place[a] < place[b]; });
    // the loop's definitions and reads, none between those of a chain;
    // candidates in the blocks each iteration runs (dominating the latches)
    defd = RegSet();
    calls = false;
    touched.clear();
    cand.clear();
    for (u32 b : body) {
      bool every = true;
      for (u32 p : preds[h])
        every &= !in[p] || blockDominates(idom, b, p);
      Vec<MInst>& is = f.blocks[b].insts;
      for (u32 k = 0; k < is.n; k++) {
        if (is[k].flags & MF_DBG)
          continue;
        ops(is[k]);
        calls |= clob;
        bool c = (every || T.rematCost(is[k]) > 1) && !(is[k].flags & MF_VOL) && !is[k].pred && !clob && ds.n && T.invariant(is[k]);
        for (u32 u : us)
          if (isVreg(u) && !self(u)) {
            VReg& x = touch(u);
            x.reads++;
            x.mark |= x.nIn && x.blk == b;
          }
        for (u32 d : ds) {
          c &= isVreg(d);
          if (!isVreg(d)) {
            defd.set(d);
            continue;
          }
          VReg& x = touch(d);
          x.ok = x.nIn++ ? x.ok && x.blk == b && !x.mark : true;
          x.blk = b;
          x.last = k;
          x.cost += T.rematCost(is[k]);
        }
        if (c)
          cand.push(std::make_pair(b, k));
        for (u32 d : ds)
          if (!c && isVreg(d))
            v[d - VREG0].ok = false;
      }
    }
    // a vreg moves when all its definitions are here and no value enters
    for (u32 r : touched)
      v[r].ok &= v[r].nIn == v[r].ndef && !(liveIn[h * W + (r >> 6)] >> (r & 63) & 1);
    prune();
    // readers first, so an operand only moved code reads holds no register
    // in the loop; one instruction beside calls saves less than the
    // callee-saved register it would take
    u32 most[RC_COUNT] = {}, room[RC_COUNT] = {};
    for (u32 b : body)
      walk(b, most);
    for (u32 c = 0; c < RC_COUNT; c++)
      for (u32 r : f.order[c].n ? f.order[c] : T.ri.order[c])
        room[c] += !calls || !T.ri.callerSaved.has(r);
    for (u32 c = cand.n; c-- > 0;) {
      ops(at(c));
      bool all = true;
      for (u32 d : ds) {
        VReg& x = v[d - VREG0];
        if (x.ok && x.last == cand[c].second) {
          bool held = x.reads > x.mreads;
          u8 cl = f.vclass[d - VREG0];
          x.ok = !(x.cost < 2 && calls && held) && (!held || most[cl] < room[cl]);
          most[cl] += x.ok && held;
        }
        all &= x.ok;
      }
      for (u32 u : us)
        if (all && isVreg(u) && !self(u))
          v[u - VREG0].mreads++;
    }
    prune();
    // out of the blocks in dominance order; a moved value read in the loop
    // is live all over it
    Vec<MInst> moved;
    for (u32 b : body) {
      Vec<MInst>& is = f.blocks[b].insts;
      u32 w = 0;
      for (u32 k = 0; k < is.n; k++) {
        bool go = !(is[k].flags & MF_DBG);
        if (go)
          ops(is[k]);
        go &= ds.n != 0;
        for (u32 d : ds)
          go &= isVreg(d) && v[d - VREG0].ok;
        if (!go) {
          is[w++] = is[k];
          continue;
        }
        moved.push(is[k]);
        for (u32 d : ds)
          for (u32 l : body)
            liveIn[l * W + ((d - VREG0) >> 6)] |= (u64)(v[d - VREG0].reads > v[d - VREG0].mreads) << ((d - VREG0) & 63);
      }
      is.resize(w);
    }
    for (u32 r : touched)
      v[r].nIn = v[r].reads = v[r].mreads = v[r].cost = v[r].ok = v[r].mark = v[r].touched = 0;
    bool merged = number(moved);
    // before the preheader's jump, at its source position
    for (MInst m : moved) {
      m.line = pi[jt].line;
      m.file = pi[jt].file;
      m.site = pi[jt].site;
      pi.insert(jt++, m);
    }
    for (MBlock& mb : f.blocks)
      for (MInst& m : mb.insts)
        for (u32 j = 0; merged && j < 4; j++)
          if (m.flags & MF_DBG ? j < dbgPieces(m) && dbgKind(m, j) == DK_REG : j >= m.nd && j < (u32)m.nd + m.nu)
            m.r[j] = rep(m.r[j]);
  }

  // an instruction of a chain as numbers: its operands' representatives,
  // the chain's own vreg as ~0
  void key(const MInst& m, u64* k) {
    u32 x = m.r[0] - VREG0;
    k[0] = m.op | (u64)m.nd << 16 | (u64)m.nu << 20 | (u64)m.flags << 24 | (u64)m.base << 32 | (u64)m.index << 40 |
           (u64)m.shift << 48;
    k[1] = (u64)m.imm;
    k[2] = m.sym | (u64)m.aux << 32;
    k[3] = m.msize | (u64)f.vclass[x] << 8 | (u64)(x < f.vsub.n ? f.vsub[x] : 0) << 16;
    for (u32 j = 0; j < 3; j++)
      k[4 + j] = j >= m.nu ? 0 : m.r[m.nd + j] == m.r[0] ? ~0ull
                                                         : rep(m.r[m.nd + j]);
  }

  // value numbering: a moved chain (the definitions of a vreg, besides
  // scratch vregs nothing reads) equal to an earlier one gives way to it
  bool number(Vec<MInst>& moved) {
    Vec<u32> prev, done;  // a chain's previous definition; complete chains
    Vec<u64> keys;
    Vec<u8> drop;
    prev.resize(moved.n);
    keys.resize(moved.n * 7);
    drop.resize(moved.n);
    bool any = false;
    for (u32 i = 0; i < moved.n; i++) {
      VReg& x = v[moved[i].r[0] - VREG0];
      prev[i] = x.seen++ ? x.at : NO;
      x.at = i;
      key(moved[i], &keys[7 * i]);
      for (u32 d = 1; d < moved[i].nd; d++)
        x.mark |= !isVreg(moved[i].r[d]) || v[moved[i].r[d] - VREG0].used;
      bool eq = false;
      for (u32 j = 0; j < done.n && !eq && x.seen == x.ndef && !x.mark; j++) {
        u32 a = i, b = done[j];
        for (eq = true; eq && a != NO && b != NO; a = prev[a], b = prev[b])
          for (u32 t = 0; t < 7; t++)
            eq &= keys[7 * a + t] == keys[7 * b + t];
        eq &= a == b;
        x.canon = eq ? moved[done[j]].r[0] : x.canon;
      }
      for (u32 a = i; eq && a != NO; a = prev[a])
        drop[a] = 1;
      if (!eq && x.seen == x.ndef && !x.mark)
        done.push(i);
      any |= eq;
    }
    u32 w = 0;
    for (u32 i = 0; i < moved.n; i++) {
      v[moved[i].r[0] - VREG0].seen = v[moved[i].r[0] - VREG0].mark = 0;
      if (!drop[i])
        moved[w++] = moved[i];
    }
    moved.resize(w);
    return any;
  }

  void run() {
    blockDominators(f, idom, &place);
    blockPreds(f, preds);
    Vec<Vec<u32>> loops;
    naturalLoops(idom, preds, loops);
    if (!loops.n)
      return;
    in.resize(nb);
    v.resize(nv);
    for (u32 x = 0; x < nv; x++)
      v[x].canon = x + VREG0;
    for (MBlock& mb : f.blocks)
      for (MInst& m : mb.insts) {
        if (m.flags & MF_DBG)
          continue;
        ops(m);
        for (u32 d : ds)
          if (isVreg(d))
            v[d - VREG0].ndef++;
        for (u32 u : us)
          if (isVreg(u))
            v[u - VREG0].used = true;
      }
    liveness();
    // innermost first: an inner loop's body is a part of the outer one's
    Vec<u32> order;
    for (u32 k = 0; k < loops.n; k++)
      order.push(k);
    msort(order, [&](u32 a, u32 b) { return loops[a].n < loops[b].n; });
    for (u32 k : order) {
      for (u32 b : loops[k])
        in[b] = 1;
      hoist(loops[k]);
      for (u32 b : loops[k])
        in[b] = 0;
    }
  }
};

}  // namespace

void hoistInvariants(MFunc& f, Target& T) {
  if (f.blocks.n > 1)
    Licm(f, T).run();
}
