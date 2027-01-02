// rivr - machine loop-invariant code motion
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Constants and addresses selection materializes at each use move out of
// loops (Click, PLDI 1995): per natural loop, innermost
// first, what Target::invariant accepts with invariant operands moves from
// the blocks each iteration runs to the preheader, a vreg with all its
// definitions (chains like lui, addiw, slli) in one block when no value of
// it enters the loop, within the loop's register pressure. Equal moved
// chains merge. Chains of several instructions (Target::rematCost) also
// move out of blocks not run each iteration and keep a callee-saved register.
// Then equal chains merge across the function (Licm::cse).
#include "codegen/cfg.h"
#include "codegen/target.h"

namespace {

// a vreg: definitions in the function and in the loop, their block and the
// last place there, reads in the loop and by moved code, representative;
// moved definitions seen and the last one (value numbering)
struct VReg {
  u32 ndef, nIn, blk, last, reads, mreads, canon, seen, at, cost;
  bool used, ok, mark, touched, every;
};

const u32 NO = UINT32_MAX;

struct LicmScratch {
  struct Scope {
    u32 b, ents, keys;
    bool exit;
  };
  struct Ent {
    u64 h;
    u32 vreg, off, nwords;
    i32 next;
  };
  Vec<u32> us, ds, touched;
  Vec<VReg> v;
  Vec<u64> live, inLoop, crossCall;
  Vec<Vec<u32>> added;
  Vec<Pair<u32, u32>> cand;
  Vec<u32> order, body, between;
  Vec<u32> nd, blk, first, last, cost;
  Vec<u8> bad, rd, drop, preUse, pathDef;
  Vec<i32> firstKid, nextSib, heads;
  Vec<Ent> ents;
  Vec<u64> keys, kx;
  Vec<Scope> stack;

  RIVR_NOINLINE void trimScratch() {
    trimNestedVecRaw(added.raw(), sizeof(u32), 64, 4096);
    const TrimVec vecs[] = {
        TRIM_VEC(us),
        TRIM_VEC(ds),
        TRIM_VEC(touched),
        TRIM_VEC(v),
        TRIM_VEC(live),
        TRIM_VEC(inLoop),
        TRIM_VEC(crossCall),
        TRIM_VEC(cand),
        TRIM_VEC(order),
        TRIM_VEC(body),
        TRIM_VEC(between),
        TRIM_VEC(nd),
        TRIM_VEC(blk),
        TRIM_VEC(first),
        TRIM_VEC(last),
        TRIM_VEC(cost),
        TRIM_VEC(bad),
        TRIM_VEC(rd),
        TRIM_VEC(drop),
        TRIM_VEC(preUse),
        TRIM_VEC(pathDef),
        TRIM_VEC(firstKid),
        TRIM_VEC(nextSib),
        TRIM_VEC(heads),
        TRIM_VEC(ents),
        TRIM_VEC(keys),
        TRIM_VEC(kx),
        TRIM_VEC(stack),
    };
    trimVecs(vecs, countof(vecs));
  }
};

struct Licm {
  using Scope = LicmScratch::Scope;
  using Ent = LicmScratch::Ent;
  MFunc& f;
  Target& T;
  LicmScratch& sc;
  u32 nb, nv, W;
  Vec<u32>& us;
  Vec<u32>& ds;
  Vec<u32>& touched;
  bool clob = false, calls = false, markers = false;
  RegSet defd, callKept;
  Vec<VReg>& v;
  Vec<u64>& live;
  Vec<u64>& inLoop;
  Vec<u64>& crossCall;
  const LiveSets* lv = nullptr;  // before hoisting
  Vec<Vec<u32>>& added;          // by block: the vregs hoisting made live into it
  Vec<Pair<u32, u32>>& cand;

  Licm(MFunc& fn, Target& t, LicmScratch& s)
      : f(fn), T(t), sc(s), nb(fn.blocks.n), nv(fn.nvregs - VREG0), W((nv + 63) / 64), us(s.us), ds(s.ds), touched(s.touched), v(s.v),
        live(s.live), inLoop(s.inLoop), crossCall(s.crossCall), added(s.added), cand(s.cand) {}

  RIVR_NOINLINE void ops(const MInst& m) {
    us.clear();
    ds.clear();
    instOperands(T, f, m, us, ds, clob);
  }
  void noteCall(const MInst& m) {
    if (!clob)
      return;
    RegSet kept = f.callKnown ? callPreservedOf(f, m, T.ri.directCall) : f.callPreserved;
    if (!calls) {
      calls = true;
      callKept = kept;
    } else
      for (u32 w = 0; w < countof(callKept.w); w++)
        callKept.w[w] &= kept.w[w];
  }
  RIVR_NOINLINE void liveness() {
    lv = &vregLiveness(f, T);
    added.resize(nb);
    for (u32 b = 0; b < nb; b++) {
      added[b].clear();
      for (const MInst& m : f.blocks[b].insts)
        markers |= (m.flags & MF_DBG) != 0;
    }
  }
  bool liveIn(u32 b, u32 x) {
    if (lv->liveIn(b, x))
      return true;
    for (u32 y : added[b])
      if (y == x)
        return true;
    return false;
  }
  void addLive(u32 b, u32 x) {
    if (!liveIn(b, x))
      added[b].push(x);
  }
  MInst& at(u32 c) { return f.blocks[cand[c].first].insts[cand[c].second]; }
  // one-instruction chains of the same operation, operands and class
  RIVR_NOINLINE bool sameOne(const MInst& a, const MInst& b) {
    bool eq = a.op == b.op && a.nd == 1 && b.nd == 1 && a.nu == b.nu && a.imm == b.imm && a.coff == b.coff && a.sym == b.sym && a.aux == b.aux &&
              a.flags == b.flags && a.base == b.base && a.index == b.index && a.shift == b.shift && a.msize == b.msize &&
              f.vclass[a.r[0] - VREG0] == f.vclass[b.r[0] - VREG0];
    for (u32 j = 0; eq && j < a.nu; j++)
      eq = a.r[1 + j] == b.r[1 + j] && a.r[1 + j] != a.r[0] && b.r[1 + j] != b.r[0];
    return eq;
  }
  RIVR_NOINLINE bool self(u32 r) {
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
  // most: the most live at once, per class, of the vregs in count if given;
  // callMost: when given, the most callee-saved vregs live at once in b
  RIVR_NOINLINE void walk(u32 b, u32* most, const Vec<u64>* count = nullptr, u32* callMost = nullptr) {
    live.fill(0);
    u32 cnt[RC_COUNT] = {}, ccnt[RC_COUNT] = {};
    auto set = [&](u32 x, bool on) {
      if ((live[x >> 6] >> (x & 63) & 1) != on) {
        live[x >> 6] ^= 1ull << (x & 63);
        if (!count || (*count)[x >> 6] >> (x & 63) & 1) {
          u32 cl = f.vclass[x];
          cnt[cl] += on ? 1 : -1;
          if (callMost && (crossCall[x >> 6] >> (x & 63) & 1))
            ccnt[cl] += on ? 1 : -1;
        }
      }
    };
    for (u32 s : f.blocks[b].succs) {
      for (u32 k = lv->inOff[s]; k < lv->inOff[s + 1]; k++)
        if (v[lv->in[k]].canon == lv->in[k] + VREG0)
          set(lv->in[k], true);
      for (u32 x : added[s])
        if (v[x].canon == x + VREG0)
          set(x, true);
    }
    Vec<MInst>& is = f.blocks[b].insts;
    for (u32 k = is.n; k-- > 0;) {
      if (is[k].flags & MF_DBG)
        continue;
      ops(is[k]);
      for (u32 d : ds)
        if (isVreg(d))
          set(d - VREG0, false);
      if (callMost && clob)
        for (u32 c = 0; c < RC_COUNT; c++)
          callMost[c] = cnt[c] > callMost[c] ? cnt[c] : callMost[c];
      for (u32 u : us)
        if (isVreg(u))
          set(u - VREG0, true);
      for (u32 c = 0; c < RC_COUNT; c++) {
        most[c] = cnt[c] > most[c] ? cnt[c] : most[c];
        if (callMost)
          callMost[c] = ccnt[c] > callMost[c] ? ccnt[c] : callMost[c];
      }
    }
  }

  // in dominance order: a candidate whose operands are not invariant, or
  // one of whose vregs stays, keeps its vregs in the loop
  RIVR_NOINLINE void prune() {
    for (u32 c = 0; c < cand.n; c++) {
      ops(at(c));
      bool good = true;
      for (u32 d : ds)
        good &= v[d - VREG0].ok;
      for (u32 u : us)
        if (!isVreg(u))
          good &= !T.ri.allocatable.has(u) && !defd.has(u) && !(calls && T.ri.callerSaved.has(u) && !callKept.has(u));
        else if (v[u - VREG0].nIn)
          good &= v[u - VREG0].ok;
        else if (sc.pathDef.n && sc.pathDef[u - VREG0])
          good = false;
      for (u32 d : ds)
        v[d - VREG0].ok &= good;
    }
  }

  // loop l's body to its preheader (or immediate dominator when it has none),
  // before the jump to the header
  RIVR_NOINLINE void hoist(const LoopNest& L, u32 l) {
    const Preds& preds = blockPreds(f);
    const DomTree& D = blockDominators(f);
    Vec<u32>& body = sc.body;
    body.clear();
    for (u32 b : L.body[l])
      body.push(b);
    u32 h = body[0];
    bool hasPre = L.pre[l] >= 0;
    u32 P = 0, ins = 0;
    Vec<u32>& between = sc.between;
    Vec<u8>& pathDef = sc.pathDef;
    between.clear();
    pathDef.clear();
    if (hasPre) {
      P = (u32)L.pre[l];
      ins = (u32)jumpAt(f, T, P, h);
    } else {
      if (!h || !D.has(h) || D.idom[h] < 0)
        return;
      P = (u32)D.idom[h];
      if (L.has(l, P) || L.inner[P] != L.parent[l])
        return;
      u32 realSuccs = 0;
      for (u32 s : f.blocks[P].succs)
        realSuccs += (i32)s != f.blocks[P].ehPad;
      if (realSuccs > 2 || blockFreqs(f).freq[P] >= blockFreqs(f).freq[h])
        return;
      // find the latest point at or before the first jump in P where no
      // implicit resource (>= RES0, e.g. condition flags) is live
      const Vec<MInst>& pi = f.blocks[P].insts;
      u32 firstBr = pi.n, lastBr = pi.n;
      for (u32 k = 0; k < pi.n; k++) {
        if (pi[k].flags & MF_DBG)
          continue;
        if (pi[k].op == OP_TABLE || pi[k].op == T.ri.tailCall)
          return;
        if (blockJump(T, pi[k])) {
          if (firstBr == pi.n)
            firstBr = k;
          lastBr = k;
        }
      }
      if (firstBr == pi.n)
        return;
      SchedInfo si;
      Vec<u32> liveRes;
      i32 found = -1;
      for (u32 k = pi.n; k-- > 0;) {
        const MInst& m = pi[k];
        if (m.flags & MF_DBG)
          continue;
        if (m.op == T.ri.entry)
          return;
        ops(m);
        si.reset();
        T.schedInfo(m, si);
        bool hasRes = false;
        for (u32 x : si.uses)
          hasRes |= x >= RES0;
        for (u32 x : si.defs)
          hasRes |= x >= RES0;
        bool jmp = blockJump(T, m);
        bool uncond = jmp && k == lastBr && (realSuccs == 1 || k > firstBr);
        if (jmp && !uncond && !hasRes && (!m.nu || m.pred))
          return;
        if (clob) {
          if (liveRes.n)
            return;
        } else {
          if (liveRes.n && (m.op == OP_ASM || (si.cls == OC_NONE && !hasRes && !(jmp && m.nu && !m.pred))))
            return;
          for (u32 d : si.defs)
            for (u32 q = 0; q < liveRes.n;)
              if (liveRes[q] == d) {
                liveRes[q] = liveRes.back();
                liveRes.pop();
              } else
                q++;
          for (u32 u : si.uses)
            if (u >= RES0) {
              bool seen = false;
              for (u32 x : liveRes)
                seen |= x == u;
              if (!seen)
                liveRes.push(u);
            }
        }
        if (k <= firstBr && !liveRes.n) {
          found = (i32)k;
          break;
        }
      }
      if (found < 0)
        return;
      ins = (u32)found;
      // blocks strictly on outside paths from P to h: none in a deeper loop
      Vec<u8> seen;
      seen.assign(nb, 0);
      seen[P] = 1;
      for (u32 q : preds[h])
        if (D.has(q) && !L.has(l, q) && !seen[q]) {
          seen[q] = 1;
          between.push(q);
        }
      for (u32 i = 0; i < between.n; i++) {
        if (L.inner[between[i]] != L.parent[l])
          return;
        for (u32 q : preds[between[i]])
          if (D.has(q) && !L.has(l, q) && !seen[q]) {
            seen[q] = 1;
            between.push(q);
          }
      }
    }
    Vec<MInst>& pi = f.blocks[P].insts;
    msort(body, [&](u32 a, u32 b) { return D.place[a] < D.place[b]; });
    // the loop's definitions and reads, none between those of a chain;
    // candidates in the blocks each iteration runs (dominating the latches)
    defd = RegSet();
    callKept = RegSet();
    calls = false;
    if (!hasPre) {
      pathDef.assign(nv, 0);
      auto scanPath = [&](const Vec<MInst>& is, u32 from) {
        for (u32 k = from; k < is.n; k++) {
          if (is[k].flags & MF_DBG)
            continue;
          ops(is[k]);
          noteCall(is[k]);
          for (u32 d : ds)
            if (isVreg(d))
              pathDef[d - VREG0] = 1;
            else
              defd.set(d);
        }
      };
      scanPath(pi, ins);
      for (u32 b : between)
        scanPath(f.blocks[b].insts, 0);
    }
    touched.clear();
    cand.clear();
    SchedInfo csi;
    for (u32 b : body) {
      bool every = true;
      for (u32 p : preds[h])
        every &= !L.has(l, p) || D.dominates(b, p);
      Vec<MInst>& is = f.blocks[b].insts;
      for (u32 k = 0; k < is.n; k++) {
        if (is[k].flags & MF_DBG)
          continue;
        ops(is[k]);
        noteCall(is[k]);
        bool c = is[k].op != OP_ASM && (every || T.rematCost(is[k]) > 1) && !(is[k].flags & (MF_VOL | MF_HERE)) && !is[k].pred && !clob && ds.n && T.invariant(is[k]);
        if (c && !hasPre) {
          csi.reset();
          T.schedInfo(is[k], csi);
          for (u32 u : csi.uses)
            if (u >= RES0)
              c = false;
        }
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
          x.every = every;
          x.cost += T.rematCost(is[k]);
        }
        if (c)
          cand.push(makePair(b, k));
        for (u32 d : ds)
          if (!c && isVreg(d))
            v[d - VREG0].ok = false;
      }
    }
    // when hoisting into a non-preheader dominator, a moved vreg must not be
    // live at (P, ins) (e.g. along an outer-loop path that skips loop l)
    if (!hasPre) {
      live.fill(0);
      for (u32 s : f.blocks[P].succs) {
        for (u32 k = lv->inOff[s]; k < lv->inOff[s + 1]; k++)
          if (v[lv->in[k]].canon == lv->in[k] + VREG0)
            live[lv->in[k] >> 6] |= 1ull << (lv->in[k] & 63);
        for (u32 x : added[s])
          if (v[x].canon == x + VREG0)
            live[x >> 6] |= 1ull << (x & 63);
      }
      for (u32 k = pi.n; k-- > ins;) {
        if (pi[k].flags & MF_DBG)
          continue;
        ops(pi[k]);
        for (u32 d : ds)
          if (isVreg(d))
            live[(d - VREG0) >> 6] &= ~(1ull << ((d - VREG0) & 63));
        for (u32 u : us)
          if (isVreg(u))
            live[(u - VREG0) >> 6] |= 1ull << ((u - VREG0) & 63);
      }
    }
    // a vreg moves when all its definitions are here and no value enters
    for (u32 r : touched)
      v[r].ok &= v[r].nIn == v[r].ndef && !liveIn(h, r) && (hasPre || !(live[r >> 6] >> (r & 63) & 1));
    auto resetTouched = [&]() {
      for (u32 r : touched)
        v[r].nIn = v[r].reads = v[r].mreads = v[r].cost = v[r].ok = v[r].mark = v[r].touched = v[r].every = 0;
    };
    auto anyOk = [&]() {
      for (u32 r : touched)
        if (v[r].ok)
          return true;
      return false;
    };
    prune();
    if (!anyOk()) {
      resetTouched();
      return;
    }
    // readers first, so an operand only moved code reads holds no register
    // in the loop; one instruction beside calls saves less than the
    // callee-saved register it would take. The pressure counts the vregs the
    // loop reads or writes: those live through it unused spill around it
    // cheaply
    u32 most[RC_COUNT] = {}, callMost[RC_COUNT] = {}, room[RC_COUNT] = {}, callRoom[RC_COUNT] = {};
    inLoop.assign(W, 0);
    for (u32 r : touched)
      inLoop[r >> 6] |= 1ull << (r & 63);
    for (u32 b : body)
      walk(b, most, &inLoop, calls ? callMost : nullptr);
    for (u32 c = 0; c < RC_COUNT; c++)
      for (u32 r : f.order[c].n ? f.order[c] : T.ri.order[c]) {
        room[c]++;
        callRoom[c] += !calls || callKept.has(r) || !(T.ri.callerSaved.has(r) || (c == RC_VEC && T.ri.vecClobbered.has(r)));
      }
    // and the scratch registers the allocator takes while nothing spills
    for (u32 c = 0; c < RC_COUNT; c++)
      for (u32 k = 0; k < countof(T.ri.scratch[c]) && T.ri.scratch[c][0] != T.ri.scratch[c][1]; k++) {
        u32 r = T.ri.scratch[c][k];
        if (T.ri.scratchFree[c] >> k & 1) {
          room[c]++;
          callRoom[c] += !calls || callKept.has(r) || !(T.ri.callerSaved.has(r) || (c == RC_VEC && T.ri.vecClobbered.has(r)));
        }
      }
    // a one-instruction chain equal to a held one merges into it: no register
    Vec<u32> kept, rematCands;
    if (!calls)
      for (u32 c = 0; c < cand.n; c++) {
        const MInst& mc = at(c);
        if (mc.nd == 1 && isVreg(mc.r[0])) {
          VReg& x = v[mc.r[0] - VREG0];
          if (x.ok && x.nIn == 1 && x.cost > 1 && T.remat(mc))
            rematCands.push(c);
        }
      }
    u32 rematHoist[RC_COUNT] = {};
    for (int pass = 0; pass < 2; pass++)
      for (u32 c = cand.n; c-- > 0;) {
        ops(at(c));
        if (!ds.n || v[ds[0] - VREG0].every != (pass == 0))
          continue;
        bool all = true;
        for (u32 d : ds) {
          VReg& x = v[d - VREG0];
          if (x.ok && x.last == cand[c].second) {
            bool held = x.reads > x.mreads, dup = false;
            u8 cl = f.vclass[d - VREG0];
            for (u32 k : kept)
              dup |= x.nIn == 1 && sameOne(at(c), at(k));
            // an operand from before the loop that only moved code reads then
            // leaves its register to the result
            bool frees = false;
            for (u32 u : us)
              if (isVreg(u) && !self(u) && f.vclass[u - VREG0] == cl && !v[u - VREG0].nIn) {
                u32 n = 0;
                for (u32 w : us)
                  n += w == u;
                frees |= v[u - VREG0].reads == v[u - VREG0].mreads + n;
              }
            bool sharedRemat = false;
            if (!dup && held && !frees && !calls && most[cl] >= room[cl] && rematHoist[cl] < 2 &&
                x.nIn == 1 && x.cost > 1 && T.remat(at(c)) && rematCands.n >= 3) {
              u32 cnt = 0;
              for (u32 k : rematCands)
                if (k <= c && sameOne(at(c), at(k)) && ++cnt >= 3) {
                  sharedRemat = true;
                  break;
                }
            }
            bool fits = most[cl] < room[cl] && (!calls || callMost[cl] + 1 < callRoom[cl]);
            x.ok = dup || sharedRemat || (!(x.cost < 2 && calls && held) && (!held || frees || fits));
            if (sharedRemat)
              rematHoist[cl]++;
            if (x.ok && held && !dup && !frees) {
              most[cl]++;
              if (calls)
                callMost[cl]++;
            }
            if (x.ok && held && !dup && x.nIn == 1)
              kept.push(c);
          }
          all &= x.ok;
        }
        for (u32 u : us)
          if (all && isVreg(u) && !self(u))
            v[u - VREG0].mreads++;
      }
    prune();
    if (!anyOk()) {
      resetTouched();
      return;
    }
    // out of the blocks in dominance order; a moved value read in the loop
    // or behind it (far) is live all over it
    Vec<MInst> moved;
    Vec<u32> outs, far;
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
        for (u32 d : ds) {
          const u32 x = d - VREG0;
          bool behind = false;
          for (const ExitEdge& ex : L.exits[l])
            behind |= liveIn(ex.to, x);
          if (behind)
            far.push(x);
          if (behind || v[x].reads > v[x].mreads)
            outs.push(x);
        }
      }
      is.resize(w);
    }
    resetTouched();
    if (!moved.n)
      return;
    f.codeChanged();
    // the vregs merged into others live as those
    Vec<u32> gone;
    number(moved, gone);
    bool merged = gone.n != 0;
    for (u32 b = 0; b < f.blocks.n; b++)
      for (u32 r : far)
        if (liveIn(b, r))
          addLive(b, rep(r + VREG0) - VREG0);
    for (u32& x : outs)
      x = rep(x + VREG0) - VREG0;
    msort(outs, [](u32 a, u32 b) { return a < b; });
    for (u32 k = 0; k < outs.n; k++)
      if (!k || outs[k] != outs[k - 1]) {
        if (calls)
          crossCall[outs[k] >> 6] |= 1ull << (outs[k] & 63);
        for (u32 q : body)
          addLive(q, outs[k]);
        for (u32 q : between)
          addLive(q, outs[k]);
      }
    // before the insertion point, at its source position
    u32 ref = ins;
    while (ref < pi.n && (pi[ref].flags & MF_DBG))
      ref++;
    u32 line = ref < pi.n ? pi[ref].line : 0;
    u16 file = ref < pi.n ? pi[ref].file : 0;
    u16 site = ref < pi.n ? pi[ref].site : 0;
    for (MInst& m : moved) {
      m.line = line;
      m.file = file;
      m.site = site;
      pi.insert(ins++, m);
    }
    // their readers: here, in the loop and where they are live (markers anywhere)
    for (u32 b = 0; b < f.blocks.n && merged; b++) {
      bool read = markers || L.has(l, b) || b == P;
      for (u32 k = 0; k < far.n && !read; k++)
        read = liveIn(b, far[k]);
      if (read)
        for (MInst& m : f.blocks[b].insts)
          for (u32 j = 0; j < MI_OPS; j++)
            if (m.flags & MF_DBG ? j < dbgPieces(m) && dbgKind(m, j) == DK_REG : j >= m.nd && j < (u32)m.nd + m.nu)
              m.r[j] = rep(m.r[j]);
    }
  }

  // an instruction of a chain as numbers: its operands' representatives,
  // the chain's own vreg as ~0
  static constexpr u32 KEY_FIELDS = 4, KEY_WORDS = KEY_FIELDS + MI_OPS - 1;
  RIVR_NOINLINE void key(const MInst& m, u64* k) {
    u32 x = m.r[0] - VREG0;
    k[0] = m.op | (u64)m.nd << 16 | (u64)m.nu << 24 | (u64)m.base << 32 | (u64)m.index << 40 |
           (u64)m.shift << 48 | (u64)m.msize << 56;
    k[1] = (u64)m.imm;
    k[2] = m.sym | (u64)m.aux << 32;
    k[3] = (u64)f.vclass[x] | (u64)(x < f.vsub.n ? f.vsub[x] : 0) << 8 | (u64)m.flags << 16 | (u64)(u32)m.coff << 32;
    for (u32 j = 0; j < MI_OPS - 1; j++)
      k[KEY_FIELDS + j] = j >= m.nu ? 0 : m.r[m.nd + j] == m.r[0] ? ~0ull
                                                                  : rep(m.r[m.nd + j]);
  }

  // value numbering: a moved chain (the definitions of a vreg, besides
  // scratch vregs nothing reads) equal to an earlier one gives way to it (gone)
  RIVR_NOINLINE void number(Vec<MInst>& moved, Vec<u32>& gone) {
    Vec<u32> prev;  // a chain's previous definition
    Vec<u64> keys;
    Vec<u8> drop;
    prev.resize(moved.n);
    keys.resize(moved.n * KEY_WORDS);
    drop.resize(moved.n);
    struct Ent {
      u64 h;
      u32 idx;
      i32 next;
    };
    u32 nbuk = 16;
    while (nbuk < moved.n * 2)
      nbuk *= 2;
    u32 mask = nbuk - 1;
    Vec<i32> heads;
    heads.assign(nbuk, -1);
    Vec<Ent> ents;
    for (u32 i = 0; i < moved.n; i++) {
      VReg& x = v[moved[i].r[0] - VREG0];
      prev[i] = x.seen++ ? x.at : NO;
      x.at = i;
      key(moved[i], &keys[KEY_WORDS * i]);
      for (u32 d = 1; d < moved[i].nd; d++)
        x.mark |= !isVreg(moved[i].r[d]) || v[moved[i].r[d] - VREG0].used;
      bool eq = false;
      if (x.seen == x.ndef && !x.mark) {
        u64 h = 0x9E3779B97F4A7C15ull;
        for (u32 a = i; a != NO; a = prev[a])
          for (u32 t = 0; t < KEY_WORDS; t++)
            h = (h ^ keys[KEY_WORDS * a + t]) * 0x9E3779B97F4A7C15ull;
        for (i32 e = heads[h & mask]; e >= 0 && !eq; e = ents[e].next) {
          if (ents[e].h != h)
            continue;
          u32 a = i, b = ents[e].idx;
          for (eq = true; eq && a != NO && b != NO; a = prev[a], b = prev[b])
            for (u32 t = 0; t < KEY_WORDS; t++)
              eq &= keys[KEY_WORDS * a + t] == keys[KEY_WORDS * b + t];
          eq &= a == b;
          if (eq)
            x.canon = moved[ents[e].idx].r[0];
        }
        if (!eq) {
          ents.push(Ent{h, i, heads[h & mask]});
          heads[h & mask] = (i32)ents.n - 1;
        }
      }
      for (u32 a = i; eq && a != NO; a = prev[a])
        drop[a] = 1;
      if (eq)
        gone.push(moved[i].r[0] - VREG0);
    }
    u32 w = 0;
    for (u32 i = 0; i < moved.n; i++) {
      v[moved[i].r[0] - VREG0].seen = v[moved[i].r[0] - VREG0].mark = 0;
      if (!drop[i])
        moved[w++] = moved[i];
    }
    moved.resize(w);
  }

  // dominator-based value numbering of chains (Briggs, Cooper and Simpson,
  // "Value Numbering", SPE 1997): a chain equal to one of a dominating block
  // (or earlier in its own) goes, its readers take that one's vreg
  RIVR_NOINLINE void cse() {
    if (!nv)
      return;
    bool single = nb == 1 && !f.blocks[0].succs.n;
    defd = RegSet();
    callKept = RegSet();
    calls = false;
    v.resize(nv);
    for (u32 x = 0; x < nv; x++)
      v[x].canon = x + VREG0;
    // per vreg: its definitions, in one block without a read between them
    // and all invariant (else bad), their cost
    Vec<u32>& nd = sc.nd;
    Vec<u32>& blk = sc.blk;
    Vec<u32>& first = sc.first;
    Vec<u32>& last = sc.last;
    Vec<u32>& cost = sc.cost;
    Vec<u8>& bad = sc.bad;
    Vec<u8>& rd = sc.rd;
    Vec<u8>& drop = sc.drop;
    Vec<u8>& preUse = sc.preUse;
    for (Vec<u32>* a : {&nd, &blk, &first, &last, &cost}) {
      a->resize(nv);
      a->fill(0);
    }
    for (Vec<u8>* a : {&bad, &rd, &drop}) {
      a->resize(nv);
      a->fill(0);
    }
    if (single)
      preUse.assign(nv, 0);
    for (u32 b = 0; b < nb; b++) {
      Vec<MInst>& is = f.blocks[b].insts;
      for (u32 k = 0; k < is.n; k++) {
        if (is[k].flags & MF_DBG)
          continue;
        ops(is[k]);
        noteCall(is[k]);
        bool inv = is[k].op != OP_ASM && !(is[k].flags & (MF_VOL | MF_HERE)) && !is[k].pred && !clob && ds.n == 1 && T.invariant(is[k]);
        for (u32 u : us)
          if (isVreg(u)) {
            u32 x = u - VREG0;
            if (single && !nd[x])
              preUse[x] = 1;
            if (!self(u) && nd[x] && blk[x] == b)
              rd[x] = 1;
          }
        for (u32 d : ds) {
          if (!isVreg(d)) {
            defd.set(d);
            continue;
          }
          u32 x = d - VREG0;
          if (!nd[x]++) {
            blk[x] = b;
            first[x] = k;
          }
          bad[x] |= blk[x] != b || rd[x] || !inv;
          last[x] = k;
          cost[x] += T.rematCost(is[k]);
        }
      }
    }
    u32 nc = 0;
    for (u32 x = 0; x < nv; x++)
      nc += nd[x] && !bad[x];
    if (nc < 2)
      return;
    if (!single)
      liveness();
    auto liveAt = [&](u32 b, u32 x) -> u64 { return single ? preUse[x] : liveIn(b, x); };
    // one value wherever read: defined once, or a chain, before its reads
    auto once = [&](u32 x) { return nd[x] && (nd[x] == 1 || !bad[x]) && !liveAt(blk[x], x) && !liveAt(0, x); };
    bool useDepth = !single && naturalLoops(f).n;
    const Vec<u32>& depth = blockFreqs(f).depth;
    Vec<i32>& firstKid = sc.firstKid;
    Vec<i32>& nextSib = sc.nextSib;
    if (!single) {
      firstKid.assign(nb, -1);
      nextSib.assign(nb, -1);
      const Vec<i32>& idom = blockDominators(f).idom;
      for (u32 b = nb; b-- > 1;)
        if (idom[b] >= 0) {
          u32 p = (u32)idom[b];
          nextSib[b] = firstKid[p];
          firstKid[p] = (i32)b;
        }
    }
    // the scoped hash table: the chains (their vreg and keys) of the dominators
    u32 nbuk = 64;
    while (nbuk < nv * 2)
      nbuk *= 2;
    u32 mask = nbuk - 1;
    Vec<i32>& heads = sc.heads;
    heads.assign(nbuk, -1);
    Vec<Ent>& ents = sc.ents;
    Vec<u64>& keys = sc.keys;
    Vec<u64>& kx = sc.kx;
    Vec<Scope>& stack = sc.stack;
    ents.clear();
    keys.clear();
    stack.clear();
    stack.push(Scope{0, 0, 0, false});
    bool any = false;
    while (stack.n) {
      Scope s = stack.back();
      stack.pop();
      if (s.exit) {
        while (ents.n > s.ents) {
          Ent& e = ents.back();
          heads[e.h & mask] = e.next;
          ents.pop();
        }
        keys.resize(s.keys);
        continue;
      }
      stack.push(Scope{s.b, ents.n, keys.n, true});
      if (!single)
        for (i32 c = firstKid[s.b]; c >= 0; c = nextSib[c])
          stack.push(Scope{(u32)c, 0, 0, false});
      Vec<MInst>& is = f.blocks[s.b].insts;
      u32 side = sideJump(T, is);
      for (u32 k = 0; k < is.n; k++) {
        if (is[k].flags & MF_DBG || is[k].nd != 1 || !isVreg(is[k].r[0]))
          continue;
        u32 x = is[k].r[0] - VREG0;
        if (bad[x] || last[x] != k || !once(x))
          continue;
        // its operands hold one value: such vregs, registers nobody writes
        bool good = true;
        kx.clear();
        for (u32 j = first[x]; j <= k && good; j++) {
          if (is[j].flags & MF_DBG || is[j].r[0] != x + VREG0)
            continue;
          ops(is[j]);
          for (u32 u : us)
            if (!isVreg(u))
              good &= !T.ri.allocatable.has(u) && !defd.has(u) && !(calls && T.ri.callerSaved.has(u) && !callKept.has(u));
            else if (!self(u))
              good &= once(u - VREG0);
          kx.resize(kx.n + KEY_WORDS);
          key(is[j], &kx[kx.n - KEY_WORDS]);
        }
        if (!good)
          continue;
        // one live into the block already; else never into a deeper loop,
        // single instructions (the allocator rematerializes) within a block
        u64 h = 0x9E3779B97F4A7C15ull ^ kx.n;
        for (u64 w : kx)
          h = (h ^ w) * 0x9E3779B97F4A7C15ull;
        u32 y = NO;
        for (i32 e = heads[h & mask]; e >= 0 && y == NO; e = ents[e].next) {
          if (ents[e].h != h || ents[e].nwords != kx.n)
            continue;
          bool eq = true;
          for (u32 i = 0; eq && i < kx.n; i++)
            eq = keys[ents[e].off + i] == kx[i];
          if (eq)
            y = ents[e].vreg;
        }
        bool near = y != NO && (!useDepth || depth[s.b] <= depth[blk[y]]) && (cost[x] > 1 || (blk[y] == s.b && nd[x] == 1 && T.remat(is[k])));
        if (y != NO && (near || liveAt(s.b, y))) {
          v[x].canon = y + VREG0;
          drop[x] = any = true;
          continue;
        }
        // a path into the dominated blocks branches off before it
        if (k > side)
          continue;
        u32 off = keys.n;
        for (u64 w : kx)
          keys.push(w);
        ents.push(Ent{h, x, off, kx.n, heads[h & mask]});
        heads[h & mask] = (i32)ents.n - 1;
      }
    }
    if (!any)
      return;
    f.codeChanged();
    for (MBlock& mb : f.blocks) {
      u32 w = 0;
      for (u32 k = 0; k < mb.insts.n; k++) {
        MInst m = mb.insts[k];
        if (!(m.flags & MF_DBG) && m.nd == 1 && isVreg(m.r[0]) && drop[m.r[0] - VREG0])
          continue;
        for (u32 j = 0; j < MI_OPS; j++)
          if (m.flags & MF_DBG ? j < dbgPieces(m) && dbgKind(m, j) == DK_REG : j >= m.nd && j < (u32)m.nd + m.nu)
            m.r[j] = rep(m.r[j]);
        mb.insts[w++] = m;
      }
      mb.insts.resize(w);
    }
  }

  RIVR_NOINLINE void run() {
    const Vec<Vec<u32>>& loops = naturalLoops(f);
    if (!loops.n)
      return;
    v.assign(nv, VReg{});
    for (u32 x = 0; x < nv; x++)
      v[x].canon = x + VREG0;
    for (u32 b = 0; b < nb; b++)
      for (MInst& m : f.blocks[b].insts) {
        if (m.flags & MF_DBG)
          continue;
        ops(m);
        for (u32 u : us)
          if (isVreg(u))
            v[u - VREG0].used = true;
        for (u32 d : ds)
          if (isVreg(d))
            v[d - VREG0].ndef++;
      }
    liveness();
    live.resize(W);
    crossCall.assign(W, 0);
    for (u32 b = 0; b < nb; b++) {
      bool hasCall = false;
      for (const MInst& m : f.blocks[b].insts)
        if (!(m.flags & MF_DBG)) {
          ops(m);
          if (clob) {
            hasCall = true;
            break;
          }
        }
      if (!hasCall)
        continue;
      live.fill(0);
      for (u32 s : f.blocks[b].succs)
        for (u32 k = lv->inOff[s]; k < lv->inOff[s + 1]; k++)
          live[lv->in[k] >> 6] |= 1ull << (lv->in[k] & 63);
      Vec<MInst>& is = f.blocks[b].insts;
      for (u32 k = is.n; k-- > 0;) {
        if (is[k].flags & MF_DBG)
          continue;
        ops(is[k]);
        for (u32 d : ds)
          if (isVreg(d))
            live[(d - VREG0) >> 6] &= ~(1ull << ((d - VREG0) & 63));
        if (clob)
          for (u32 w = 0; w < W; w++)
            crossCall[w] |= live[w];
        for (u32 u : us)
          if (isVreg(u))
            live[(u - VREG0) >> 6] |= 1ull << ((u - VREG0) & 63);
      }
    }
    // innermost first: an inner loop's body is a part of the outer one's
    Vec<u32>& order = sc.order;
    order.clear();
    for (u32 k = 0; k < loops.n; k++)
      order.push(k);
    msort(order, [&](u32 a, u32 b) { return loops[a].n < loops[b].n; });
    const LoopNest& L = loopNest(f, T);
    for (u32 k : order)
      hoist(L, k);
  }
};

}  // namespace

void hoistInvariants(MFunc& f, Target& T) {
  static thread_local LicmScratch sc;
  Licm licm(f, T, sc);
  if (f.blocks.n > 1)
    licm.run();
  licm.cse();
  sc.trimScratch();
}
