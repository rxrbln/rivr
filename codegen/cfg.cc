// rivr - machine CFG, dominators, natural loops and backward liveness
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include "comp/graph.h"
#include "codegen/frame.h"
#include "codegen/target.h"

Target::Target() = default;
Target::~Target() = default;

u32 Target::startFn(const Obj& o, bool optional) const {
  u32 fn = 0;
  while (fn < o.ir->funcs.n && S(o.ir->funcs[fn]->name) != std::string_view(argsFn))
    fn++;
  if (fn == o.ir->funcs.n && optional)
    return ~0u;
  if (fn == o.ir->funcs.n)
    fatal("the start code needs the runtime function '%s' on this target", argsFn);
  return fn;
}

template <class T>
static bool same(const Vec<T>& a, const Vec<T>& b) {
  bool eq = a.n == b.n;
  for (u32 k = 0; k < a.n && eq; k++)
    eq = a[k] == b[k];
  return eq;
}
static bool same(const Preds& a, const Preds& b) { return same(a.off, b.off) && same(a.data, b.data); }
static bool same(const DomTree& a, const DomTree& b) { return same(a.idom, b.idom) && same(a.rpo, b.rpo); }
static bool same(const Freqs& a, const Freqs& b) { return same(a.depth, b.depth) && same(a.freq, b.freq); }
static bool same(const LiveSets& a, const LiveSets& b) {
  return same(a.inOff, b.inOff) && same(a.in, b.in) && same(a.outOff, b.outOff) && same(a.out, b.out);
}
static bool same(const Vec<Vec<u32>>& a, const Vec<Vec<u32>>& b) {
  bool eq = a.n == b.n;
  for (u32 k = 0; k < a.n && eq; k++)
    eq = same(a[k], b[k]);
  return eq;
}
static bool same(const LoopNest& a, const LoopNest& b) { return same(a.in, b.in) && same(a.inner, b.inner) && same(a.pre, b.pre); }

// the analysis kept in f.an, computed where it is not valid
template <class T, class F>
static const T& analysis(const MFunc& f, Analyses::Part part, T& kept, F&& compute) {
  if (!(f.an.valid & part)) {
    compute(kept);
    f.an.valid |= part;
  } else if (f.verify) {
    T now;
    compute(now);
    if (!same(now, kept))
      fatal("verify-mir: stale analysis %u of function %s", part, S(f.name));
  }
  return kept;
}

const Preds& blockPreds(const MFunc& f) {
  return analysis(f, Analyses::PREDS, f.an.preds, [&](Preds& P) {
    u32 nb = f.blocks.n;
    // off[s + 1]: where the next predecessor of block s goes, in the end s's end
    P.off.assign(nb + 2, 0);
    for (const MBlock& b : f.blocks)
      for (u32 s : b.succs)
        P.off[s + 2]++;
    for (u32 b = 0; b < nb; b++)
      P.off[b + 2] += P.off[b + 1];
    P.data.resize(P.off[nb + 1]);
    P.off.resize(nb + 1);
    for (u32 b = 0; b < nb; b++)
      for (u32 s : f.blocks[b].succs)
        P.data[P.off[s + 1]++] = b;
  });
}

// A landing pad is entered out of the middle of a block it covers, whose
// predecessors get the edge: what the block defines does not reach the pad.
const DomTree& blockDominators(const MFunc& f) {
  return analysis(f, Analyses::DOMS, f.an.doms, [&](DomTree& D) {
    u32 n = f.blocks.n;
    D.place.assign(n, -1);
    D.rpo.clear();
    D.idom.clear();
    if (!n)
      return;
    auto next = [&](u32 v, u32 k) {
      const Vec<u32>& ss = f.blocks[v].succs;
      if (k >= ss.n * 2)
        return GRAPH_END;
      i32 s = (i32)ss[k / 2];
      if (v && s == f.blocks[v].ehPad)
        return GRAPH_SKIP;
      s = k & 1 ? f.blocks[s].ehPad : s;
      return s < 0 ? GRAPH_SKIP : (u32)s;
    };
    graphDominators(n, 0, next, [](u32) { return false; }, D.idom);
    for (u32 k = domScratch.post.n; k-- > 0;) {
      D.place[domScratch.post[k]] = (i32)D.rpo.n;
      D.rpo.push(domScratch.post[k]);
    }
    domScratch.trim();
    graphIntervals(D.idom, 0, D.in, D.out);
  });
}

// fast DFS cycle check: false guarantees no natural loops
static bool hasBackEdge(const MFunc& f) {
  u32 nb = f.blocks.n;
  if (!nb)
    return false;
  static thread_local Vec<u8> state;
  static thread_local Vec<Pair<u32, u32>> st;
  state.resize(nb);
  memset(state.p, 0, nb);
  st.clear();
  st.push(makePair(0u, 0u));
  state[0] = 1;
  while (st.n) {
    auto& top = st.back();
    const MBlock& mb = f.blocks[top.first];
    if (top.second < mb.succs.n) {
      u32 s = mb.succs[top.second++];
      if (state[s] == 1) {
        trimVec(state);
        trimVec(st);
        return true;
      }
      if (!state[s]) {
        state[s] = 1;
        st.push(makePair(s, 0u));
      }
    } else {
      state[top.first] = 2;
      st.pop();
    }
  }
  trimVec(state);
  trimVec(st);
  return false;
}

bool RegInfo::overlaps(u32 a, u32 b) const {
  if (a == b)
    return true;
  if (a < NPHYS)
    for (u32 x : alias[a])
      if (x == b)
        return true;
  return false;
}

bool RegInfo::hasAny(const RegSet& s, u32 r) const {
  if (s.has(r))
    return true;
  if (r < NPHYS)
    for (u32 a : alias[r])
      if (s.has(a))
        return true;
  return false;
}

void SchedInfo::reset() {
  cls = OC_NONE;
  load = store = false;
  bytes = 0;
  base = -1;
  addr = 0;
  slots = 1;
  group = 0;
  uses.clear();
  defs.clear();
  defCls.clear();
}

const Vec<Vec<u32>>& naturalLoops(const MFunc& f) {
  return analysis(f, Analyses::LOOPS, f.an.loops, [&](Vec<Vec<u32>>& loops) {
    loops.clear();
    if (!hasBackEdge(f))
      return;
    const Preds& preds = blockPreds(f);
    const DomTree& D = blockDominators(f);
    u32 nb = f.blocks.n;
    Vec<u32> mark, work;
    mark.assign(nb, nb);
    for (u32 h = 0; h < nb; h++) {
      for (u32 p : preds[h])
        if (D.dominates(h, p))
          work.push(p);
      if (!work.n)
        continue;
      Vec<u32>& body = loops.add();
      body.push(h);
      mark[h] = h;
      while (work.n) {
        u32 b = work.back();
        work.pop();
        if (mark[b] == h)
          continue;
        mark[b] = h;
        body.push(b);
        for (u32 p : preds[b])
          if (mark[p] != h && D.has(p))
            work.push(p);
      }
    }
  });
}

i32 jumpAt(const MFunc& f, Target& T, u32 p, u32 h) {
  const Vec<MInst>& pi = f.blocks[p].insts;
  u32 j = pi.n;
  while (j && (pi[j - 1].flags & MF_DBG))
    j--;
  return j && pi[j - 1].op != OP_TABLE && pi[j - 1].op != OP_ASM && T.symKind(pi[j - 1].op) == SYM_BLOCK && pi[j - 1].sym == h ? (i32)j - 1 : -1;
}

const LoopNest& loopNest(const MFunc& f, Target& T) {
  return analysis(f, Analyses::NEST, f.an.nest, [&](LoopNest& L) {
    const Vec<Vec<u32>>& body = naturalLoops(f);
    const Preds& preds = blockPreds(f);
    u32 nb = f.blocks.n;
    L.body = body.p;
    L.n = body.n;
    L.W = (nb + 63) / 64;
    L.in.assign(body.n * L.W, 0);
    L.inner.assign(nb, -1);
    for (u32 l = 0; l < body.n; l++)
      for (u32 b : body[l]) {
        L.in[l * L.W + b / 64] |= 1ull << (b % 64);
        if (L.inner[b] < 0 || body[(u32)L.inner[b]].n > body[l].n)
          L.inner[b] = (i32)l;
      }
    L.parent.assign(body.n, -1);
    L.pre.assign(body.n, -1);
    L.exits.clear();
    L.exits.resize(body.n);
    Vec<u32> entered;  // by block: the last loop whose exits all come together there, + 1
    entered.assign(nb, 0);
    for (u32 l = 0; l < body.n; l++) {
      u32 h = body[l][0];
      for (u32 o = 0; o < body.n; o++)
        if (o != l && L.has(o, h) && body[o].n > body[l].n && (L.parent[l] < 0 || body[o].n < body[(u32)L.parent[l]].n))
          L.parent[l] = (i32)o;
      i32 P = -1;
      for (u32 q : preds[h])
        if (!L.has(l, q))
          P = P == -1 || P == (i32)q ? (i32)q : -2;
      if (P >= 0 && f.blocks[(u32)P].succs.n == 1 && jumpAt(f, T, (u32)P, h) >= 0)
        L.pre[l] = P;
      for (u32 u : body[l])
        for (u32 v : f.blocks[u].succs) {
          if (L.has(l, v) || entered[v] == l + 1)
            continue;
          bool allIn = v != 0;
          for (u32 p : preds[v])
            allIn &= L.has(l, p);
          if (allIn) {
            entered[v] = l + 1;
            L.exits[l].push(ExitEdge{{v, 0, true}, v, false});
          } else
            L.exits[l].push(ExitEdge{{u, v, false}, v, f.blocks[u].succs.n != 1 || jumpAt(f, T, u, v) < 0});
        }
    }
  });
}

static void loopDepth(const MFunc& f, Vec<u32>& depth) {
  u32 nb = f.blocks.n;
  depth.assign(nb, 0);
  if (!nb)
    return;
  // iterative DFS; an edge to a block on the stack enters a loop header
  const u32 NONE = UINT32_MAX;
  static thread_local Vec<u8> state;  // 0 new, 1 on stack, 2 done
  static thread_local Vec<Pair<u32, u32>> st;
  static thread_local Vec<u32> head, next, tail;
  state.assign(nb, 0);
  head.assign(nb, NONE);
  next.clear();
  tail.clear();
  st.clear();
  st.push(makePair(0u, 0u));
  state[0] = 1;
  while (st.n) {
    auto& top = st.back();
    const MBlock& mb = f.blocks[top.first];
    if (top.second < mb.succs.n) {
      u32 s = mb.succs[top.second++];
      if (state[s] == 1) {
        tail.push(top.first);
        next.push(head[s]);
        head[s] = tail.n - 1;
      } else if (!state[s]) {
        state[s] = 1;
        st.push(makePair(s, 0u));
      }
    } else {
      state[top.first] = 2;
      st.pop();
    }
  }
  if (!tail.n) {
    trimVec(state);
    trimVec(st);
    trimVec(head);
    trimVec(next);
    trimVec(tail);
    return;
  }
  static thread_local Vec<u32> mark, work;
  const Preds& preds = blockPreds(f);
  // the loop of header h: blocks reaching a tail backwards without passing h
  mark.assign(nb, NONE);
  for (u32 h = 0; h < nb; h++) {
    if (head[h] == NONE)
      continue;
    mark[h] = h;
    depth[h]++;
    work.clear();
    for (u32 e = head[h]; e != NONE; e = next[e])
      work.push(tail[e]);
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
  trimVec(state);
  trimVec(st);
  trimVec(head);
  trimVec(next);
  trimVec(tail);
  trimVec(mark);
  trimVec(work);
}

const Freqs& blockFreqs(const MFunc& f) {
  return analysis(f, Analyses::FREQS, f.an.freqs, [&](Freqs& F) {
    loopDepth(f, F.depth);
    auto pow8 = [](u32 d) {
      double q = 1;
      for (u32 k = 0; k < d && k < 8; k++)
        q *= 8;
      return q;
    };
    u32 nb = f.blocks.n;
    F.freq.assign(nb, 0);
    for (u32 b = 0; b < nb; b++) {
      const MBlock& mb = f.blocks[b];
      if (mb.weight.n == mb.succs.n)
        for (double w : mb.weight)
          F.freq[b] += w;
    }
    Vec<u8> guess;  // blocks without a weight, by their loop depth
    guess.assign(nb, 0);
    for (u32 b = 0; b < nb; b++) {
      const MBlock& mb = f.blocks[b];
      for (u32 k = 0; k < mb.succs.n; k++)
        if (!f.blocks[mb.succs[k]].weight.n) {
          if (mb.weight.n == mb.succs.n)
            F.freq[mb.succs[k]] += mb.weight[k];
          else
            guess[mb.succs[k]] = 1;
        }
    }
    // the others weigh 0: a profile's paths never taken, landing pads, deopt exits
    const double RARE = 1e-6;
    for (u32 b = 0; b < nb; b++)
      if (F.freq[b] <= 0)
        F.freq[b] = pow8(F.depth[b]) * (!b || guess[b] ? 1 : RARE);
    double deoptCap = (nb && F.freq[0] > 0 ? F.freq[0] : 1.0) * RARE;
    for (u32 b = 1; b < nb; b++)
      if (f.blocks[b].isDeopt && F.freq[b] > deoptCap)
        F.freq[b] = deoptCap;
  });
}

void solveLiveness(const MFunc& f, u32 W, const Vec<u64>& gen, const Vec<u64>& kill, Vec<u64>& liveIn, Vec<u64>* liveOut) {
  u32 nb = f.blocks.n;
  liveIn.assign(nb * W, 0);
  if (liveOut) {
    liveOut->resize(nb * W);
    liveOut->fill(0);
  }
  if (!W || !nb)
    return;
  const Preds& preds = blockPreds(f);
  u32 dw = (nb + 63) / 64;
  static thread_local Vec<u64> dirty;
  dirty.assign(dw, ~0ull);
  if (nb & 63)
    dirty[dw - 1] = (1ull << (nb & 63)) - 1;
  u64* inBase = liveIn.p;
  u64* outBase = liveOut ? liveOut->p : nullptr;
  for (bool any = true; any;) {
    any = false;
    for (u32 b = nb; b-- > 0;) {
      if (!dirty[b >> 6]) {
        b &= ~63u;
        continue;
      }
      if (!(dirty[b >> 6] >> (b & 63) & 1))
        continue;
      dirty[b >> 6] &= ~(1ull << (b & 63));
      const u64 *g = gen.p + b * W, *k = kill.p + b * W;
      u64* in = inBase + b * W;
      const Vec<u32>& succs = f.blocks[b].succs;
      u32 ns = succs.n;
      bool changed = false;
      if (ns == 0) {
        for (u32 w = 0; w < W; w++) {
          u64 v = g[w];
          if (v != in[w]) {
            in[w] = v;
            changed = true;
          }
        }
      } else if (ns == 1) {
        const u64* s0 = inBase + succs[0] * W;
        if (outBase) {
          u64* out = outBase + b * W;
          for (u32 w = 0; w < W; w++) {
            u64 o = s0[w];
            out[w] = o;
            u64 v = g[w] | (o & ~k[w]);
            if (v != in[w]) {
              in[w] = v;
              changed = true;
            }
          }
        } else {
          for (u32 w = 0; w < W; w++) {
            u64 v = g[w] | (s0[w] & ~k[w]);
            if (v != in[w]) {
              in[w] = v;
              changed = true;
            }
          }
        }
      } else if (ns == 2) {
        const u64 *s0 = inBase + succs[0] * W, *s1 = inBase + succs[1] * W;
        if (outBase) {
          u64* out = outBase + b * W;
          for (u32 w = 0; w < W; w++) {
            u64 o = s0[w] | s1[w];
            out[w] = o;
            u64 v = g[w] | (o & ~k[w]);
            if (v != in[w]) {
              in[w] = v;
              changed = true;
            }
          }
        } else {
          for (u32 w = 0; w < W; w++) {
            u64 v = g[w] | ((s0[w] | s1[w]) & ~k[w]);
            if (v != in[w]) {
              in[w] = v;
              changed = true;
            }
          }
        }
      } else if (outBase) {
        u64* out = outBase + b * W;
        for (u32 j = 0; j < ns; j++) {
          const u64* sj = inBase + succs[j] * W;
          for (u32 w = 0; w < W; w++)
            out[w] |= sj[w];
        }
        for (u32 w = 0; w < W; w++) {
          u64 v = g[w] | (out[w] & ~k[w]);
          if (v != in[w]) {
            in[w] = v;
            changed = true;
          }
        }
      } else {
        for (u32 w = 0; w < W; w++) {
          u64 o = 0;
          for (u32 j = 0; j < ns; j++)
            o |= inBase[succs[j] * W + w];
          u64 v = g[w] | (o & ~k[w]);
          if (v != in[w]) {
            in[w] = v;
            changed = true;
          }
        }
      }
      if (changed)
        for (u32 p : preds[b]) {
          dirty[p >> 6] |= 1ull << (p & 63);
          if (p >= b)
            any = true;
        }
    }
  }
  trimVec(dirty);
}

bool LiveSets::liveIn(u32 b, u32 x) const {
  const u32 *lo = in.p + inOff[b], *hi = in.p + inOff[b + 1];
  const u32* it = std::lower_bound(lo, hi, x);
  return it != hi && *it == x;
}

void LiveSets::rename(const Vec<u32>& to) {
  static thread_local Vec<u32> seen;
  static thread_local u32 stamp = 0;
  if (seen.n < to.n)
    seen.resize(to.n);
  for (Vec<u32>* v : {&in, &out}) {
    Vec<u32>& off = v == &in ? inOff : outOff;
    u32 w = 0;
    for (u32 b = 0, k = 0; b + 1 < off.n; b++) {
      u32 from = w;
      bool sorted = true;
      if (++stamp == 0) {
        seen.fill(0);
        stamp = 1;
      }
      for (; k < off[b + 1]; k++) {
        u32 x = to[(*v)[k]];
        if (seen[x] == stamp)
          continue;
        seen[x] = stamp;
        sorted &= w == from || (*v)[w - 1] < x;
        (*v)[w++] = x;
      }
      if (!sorted)
        std::sort(v->p + from, v->p + w);
      off[b + 1] = w;
    }
    v->resize(w);
  }
  if (seen.cap > 16384) {
    seen.reset();
    stamp = 0;
  }
}

// (block, vreg) pairs generated vreg by vreg into per-block lists, ascending
static void pairsToCSR(u32 nb, const Vec<u64>& pairs, Vec<u32>& off, Vec<u32>& data) {
  off.assign(nb + 1, 0);
  for (u64 p : pairs)
    off[(u32)(p >> 32) + 1]++;
  for (u32 b = 0; b < nb; b++)
    off[b + 1] += off[b];
  data.resize(off[nb]);
  static thread_local Vec<u32> fill;
  fill.resize(nb);
  if (nb)
    memcpy(fill.p, off.p, (size_t)nb * sizeof(u32));
  for (u64 p : pairs)
    data[fill[(u32)(p >> 32)]++] = (u32)p;
  trimVec(fill);
}

// lists of blocks by vreg into lists of vregs by block, ascending; frees list
static void transpose(u32 nb, Vec<u32>& listOff, Vec<u32>& list, Vec<u32>& off, Vec<u32>& data) {
  listOff.push(list.n);
  // off[b + 1]: where the next vreg of block b goes, in the end b's end
  off.assign(nb + 2, 0);
  for (u32 b : list)
    off[b + 2]++;
  for (u32 b = 0; b < nb; b++)
    off[b + 2] += off[b + 1];
  off.resize(nb + 1);
  data.resize(list.n);
  for (u32 x = 0; x + 1 < listOff.n; x++)
    for (u32 k = listOff[x]; k < listOff[x + 1]; k++)
      data[off[list[k] + 1]++] = x;
  list.clear();
}

// one vreg at a time (Appel, "Modern Compiler Implementation", 10.1;
// Brandner et al. 2011): backward from the blocks that read it before any
// write to it, through predecessors until blocks that write it
static void solveVregs(const MFunc& f, Target& T, LiveSets& L) {
  u32 nb = f.blocks.n, nv = f.nvregs - VREG0;
  // upward exposed uses and definitions as (vreg, block), counted by vreg
  static thread_local Vec<u32> genAt, defAt, genOff, genBlk, defOff, defBlk;
  static thread_local Vec<u64> genPairs, defPairs;
  genAt.assign(nv, 0);
  defAt.assign(nv, 0);
  genPairs.clear();
  defPairs.clear();
  static thread_local Vec<u32> uses, defs;
  uses.clear();
  defs.clear();
  for (u32 b = 0; b < nb; b++)
    for (const MInst& m : f.blocks[b].insts) {
      if (m.flags & MF_DBG)
        continue;
      InstOpsView ops = instOperandsView(T, f, m, uses, defs);
      for (u32 k = 0; k < ops.un; k++) {
        u32 u = ops.up[k];
        if (isVreg(u) && defAt[u - VREG0] != b + 1 && genAt[u - VREG0] != b + 1) {
          genAt[u - VREG0] = b + 1;
          genPairs.pushFast((u64)(u - VREG0) << 32 | b);
        }
      }
      for (u32 k = 0; k < ops.dn; k++) {
        u32 d = ops.dp[k];
        if (isVreg(d) && defAt[d - VREG0] != b + 1) {
          defAt[d - VREG0] = b + 1;
          defPairs.pushFast((u64)(d - VREG0) << 32 | b);
        }
      }
    }
  pairsToCSR(nv, genPairs, genOff, genBlk);
  pairsToCSR(nv, defPairs, defOff, defBlk);
  static thread_local Vec<u32> inMark, outMark, defMark, work;
  const Preds& preds = blockPreds(f);
  inMark.assign(nb, 0);
  outMark.assign(nb, 0);
  defMark.assign(nb, 0);
  // by vreg the blocks it is live into and out of
  static thread_local Vec<u32> ins, outs, insOff, outsOff;
  ins.clear();
  outs.clear();
  insOff.clear();
  outsOff.clear();
  insOff.reserve(nv);
  outsOff.reserve(nv);
  for (u32 x = 0; x < nv; x++) {
    insOff.pushFast(ins.n);
    outsOff.pushFast(outs.n);
    u32 g0 = genOff[x], g1 = genOff[x + 1];
    if (g0 == g1)
      continue;
    u32 stamp = x + 1;
    for (u32 k = defOff[x]; k < defOff[x + 1]; k++)
      defMark[defBlk[k]] = stamp;
    work.clear();
    for (u32 k = g0; k < g1; k++) {
      inMark[genBlk[k]] = stamp;
      work.pushFast(genBlk[k]);
    }
    while (work.n) {
      u32 b = work.back();
      work.pop();
      ins.pushFast(b);
      for (u32 p : preds[b]) {
        if (outMark[p] != stamp) {
          outMark[p] = stamp;
          outs.pushFast(p);
        }
        if (defMark[p] != stamp && inMark[p] != stamp) {
          inMark[p] = stamp;
          work.pushFast(p);
        }
      }
    }
  }
  transpose(nb, insOff, ins, L.inOff, L.in);
  transpose(nb, outsOff, outs, L.outOff, L.out);
  if (nb > 2048 || nv > 8192) {
    for (Vec<u32>* v : {&genAt, &defAt, &genOff, &genBlk, &defOff, &defBlk, &inMark, &outMark, &defMark, &work, &uses, &defs, &ins, &outs, &insOff, &outsOff})
      trimVec(*v, 262144);
    trimVec(genPairs, 262144);
    trimVec(defPairs, 262144);
  }
}

const LiveSets& vregLiveness(const MFunc& f, Target& T) {
  return analysis(f, Analyses::LIVE, f.an.live, [&](LiveSets& L) { solveVregs(f, T, L); });
}

u32 savePoint(const MFunc& f, const Vec<u8>& need) {
  const DomTree& D = blockDominators(f);
  const Vec<i32>& idom = D.idom;
  u32 n = f.blocks.n;
  i32 s = -1;
  for (u32 b = 0; b < n; b++) {
    if (!need[b] || idom[b] < 0)
      continue;
    s = s < 0 ? (i32)b : (i32)D.common((u32)s, b);
  }
  // up the dominators to one whose region is closed: everything it
  // reaches it dominates, and it reaches not itself (no loop)
  if (s <= 0)
    return 0;
  Vec<u32> chain;
  for (i32 x = s; x > 0; x = idom[(u32)x])
    chain.push((u32)x);
  chain.push(0);
  for (u32 i = 0, j = chain.n - 1; i < j; i++, j--)
    std::swap(chain[i], chain[j]);
  // deepest chain node dominating each reachable block
  Vec<i32> anc;
  anc.assign(n, -1);
  for (u32 j = 0; j < chain.n; j++)
    anc[chain[j]] = (i32)j;
  Vec<u32> path;
  for (u32 u = 0; u < n; u++) {
    if (idom[u] < 0 || anc[u] >= 0)
      continue;
    path.clear();
    u32 x = u;
    while (anc[x] < 0) {
      path.push(x);
      x = (u32)idom[x];
    }
    i32 a = anc[x];
    for (u32 y : path)
      anc[y] = a;
  }
  // an edge u -> v forbids every chain[j] (j <= anc[u]) not strictly dominating v
  Vec<i32> diff;
  diff.resize(chain.n + 1);
  for (u32 u = 0; u < n; u++) {
    if (idom[u] < 0 || anc[u] <= 0)
      continue;
    u32 du = (u32)anc[u];
    for (u32 v : f.blocks[u].succs) {
      u32 dv = (u32)anc[v];
      u32 lo = v == chain[dv] ? dv : dv + 1;
      if (lo <= du) {
        diff[lo]++;
        diff[du + 1]--;
      }
    }
  }
  i32 bad = 0;
  u32 best = 0;
  for (u32 j = 0; j < chain.n; j++) {
    bad += diff[j];
    if (j > 0 && !bad)
      best = chain[j];
  }
  return best;
}

void frameNeed(MFunc& f, Target& T, const RegSet& regs, Vec<u8>& need, bool stopOnEntry) {
  need.assign(f.blocks.n, 0);
  if (f.hasAlloca && need.n) {
    need[0] = 1;
    if (stopOnEntry)
      return;
  }
  static thread_local Vec<u32> uses, defs;
  auto has = [&](u32 r) { return T.ri.hasAny(regs, r); };
  for (u32 b = 0; b < f.blocks.n; b++) {
    for (const MInst& m : f.blocks[b].insts) {
      if (m.flags & MF_DBG)
        continue;
      if (f.blocks[b].isEhPad || (m.flags & (MF_FRAME | MF_INARG)) || T.writesRA(m)) {
        need[b] = 1;
        break;
      }
      bool clob = false;
      uses.clear();
      defs.clear();
      instOperands(T, f, m, uses, defs, clob);
      bool n = clob;
      if (!n)
        for (u32 r : uses)
          if (has(r)) {
            n = true;
            break;
          }
      if (!n)
        for (u32 r : defs)
          if (has(r)) {
            n = true;
            break;
          }
      if (n) {
        need[b] = 1;
        break;
      }
    }
    if (stopOnEntry && !b && need[0])
      return;
  }
}

void patchFrame(MFunc& f, i64 inargOff, u32 keepFlags) {
  for (MBlock& b : f.blocks)
    for (MInst& m : b.insts) {
      if (m.flags & MF_FRAME)
        m.imm += f.slots[m.sym].offset;
      else if (m.flags & MF_INARG)
        m.imm += inargOff;
      m.flags &= keepFlags | MF_TERM | MF_ADDR | MF_TRAP | MF_PATCH;
    }
}

i32 lastJump(const MFunc& f, Target& T, u32 b) {
  const Vec<MInst>& is = f.blocks[b].insts;
  i32 k = (i32)is.n - 1;
  while (k >= 0 && (is[(u32)k].flags & MF_DBG))
    k--;
  if (k < 0)
    return -1;
  const MInst& m = is[(u32)k];
  if (!blockJump(T, m) || m.nd || m.nu || m.pred || (m.flags & MF_PATCH))
    return -1;
  const Vec<MInst>& to = f.blocks[m.sym].insts;
  return to.n && to[0].op == OP_TABLE ? -1 : k;
}

bool edgeFrames(const MFunc& f, const Target& T) {
  if (!T.frameEdges || f.size || f.hasAlloca || f.returnsTwice)
    return false;
  for (const MBlock& b : f.blocks)
    if (b.isEhPad || b.ehPad >= 0)
      return false;
  return true;
}

namespace {
struct Edge {
  u32 from, to;
};

// The regions of frameBlocks: of the frame, and of each register saved apart
struct Regions {
  MFunc& f;
  Target& T;
  u32 nb;
  i32 jb = -1;         // a block that ends in a jump, to copy
  const Preds& preds;  // before splitEdge
  Vec<u8> reach, up, down, fed;
  Vec<u32> work, in, out;

  Regions(MFunc& f, Target& T) : f(f), T(T), nb(f.blocks.n), preds(blockPreds(f)) {
    flood(reach, nullptr, true);
    reach[0] = 1;
    for (u32 b = 0; b < nb && jb < 0; b++)
      if (reach[b] && lastJump(f, T, b) >= 0)
        jb = (i32)b;
  }
  void flood(Vec<u8>& seen, const Vec<u8>* from, bool fwd) {
    seen.assign(nb, 0);
    for (u32 b = 0; b < nb; b++)
      if (from ? (*from)[b] && reach[b] : !b)
        work.push(b);
    while (work.n) {
      u32 b = work.back();
      work.pop();
      auto visit = [&](u32 s) {
        if (!seen[s]) {
          seen[s] = 1;
          work.push(s);
        }
      };
      if (fwd)
        for (u32 s : f.blocks[b].succs)
          visit(s);
      else
        for (u32 p : preds[b])
          visit(p);
    }
  }
  bool any(const Vec<u8>& act, const Preds::List& bs) const {
    for (u32 b : bs)
      if (act[b])
        return true;
    return false;
  }
  void region(const Vec<u8>& need, Vec<u8>& act) {
    flood(down, &need, true);
    flood(up, &need, false);
    act.resize(nb);
    for (u32 b = 0; b < nb; b++)
      act[b] = reach[b] && (need[b] || (up[b] && down[b]));
    // blocks all of whose edges in, or out, are of blocks with the frame get it
    // as well: in, out count the edges of others, fed has a predecessor with it
    in.assign(nb, 0);
    out.assign(nb, 0);
    fed.assign(nb, 0);
    for (u32 b = 0; b < nb; b++)
      for (u32 s : f.blocks[b].succs) {
        in[s] += reach[b];
        out[b] += reach[s];
      }
    for (u32 b = 0; b < nb; b++)
      if (act[b])
        work.push(b);
    auto check = [&](u32 b) {
      const Vec<u32>& to = f.blocks[b].succs;
      if (!act[b] && reach[b] && ((preds[b].n && !in[b]) || (to.n && !out[b] && (to.n > 1 || fed[to[0]])))) {
        act[b] = 1;
        work.push(b);
      }
    };
    while (work.n) {
      u32 b = work.back();
      work.pop();
      for (u32 p : preds[b]) {
        out[p]--;
        check(p);
      }
      for (u32 s : f.blocks[b].succs) {
        in[s]--;
        bool first = !fed[s];
        fed[s] = 1;
        check(s);
        for (u32 k = 0; first && k < preds[s].n; k++)
          check(preds[s][k]);
      }
    }
  }
  bool splits(u32 b, u32 k) const {
    const Vec<u32>& to = f.blocks[b].succs;
    // a jump to the block itself, not through a table
    bool found = false;
    for (const MInst& m : f.blocks[b].insts)
      found |= !(m.flags & MF_DBG) && blockJump(T, m) && m.sym == to[k];
    for (u32 j = 0; j < k; j++)
      found &= to[j] != to[k];
    return found && jb >= 0;
  }
  // Where act changes: at a block's start (enter: no predecessor has it), its end
  // (leave: one successor), else on the edge (split); false: one cannot be split
  bool changes(const Vec<u8>& act, Vec<u8>& enter, Vec<u8>& leave, Vec<Edge>& split) const {
    enter.assign(nb, 0);
    leave.assign(nb, 0);
    split.clear();
    bool ok = true;
    for (u32 b = 0; b < nb; b++) {
      if (!reach[b])
        continue;
      const Vec<u32>& to = f.blocks[b].succs;
      enter[b] = act[b] && !any(act, preds[b]);
      for (u32 k = 0; k < to.n; k++) {
        if (act[b] == act[to[k]] || (act[to[k]] && !any(act, preds[to[k]])))
          continue;
        if (act[b] && to.n == 1 && lastJump(f, T, b) >= 0) {
          leave[b] = 1;
          continue;
        }
        ok &= !(act[b] && to.n == 1) && splits(b, k);
        split.push(Edge{b, to[k]});
      }
    }
    return ok;
  }
  // The same with no edge to split: the blocks beyond such edges join the
  // region, all of a round at once; false: the entry joins, or ROUNDS do not do
  bool inlined(Vec<u8>& need, Vec<u8>& act, Vec<u8>& enter, Vec<u8>& leave) {
    const u32 ROUNDS = 8;
    Vec<Edge> split;
    for (u32 k = 0; k < ROUNDS; k++) {
      region(need, act);
      if (act[0])
        return false;
      changes(act, enter, leave, split);
      if (!split.n)
        return true;
      for (const Edge& e : split)
        need[act[e.from] ? e.to : e.from] = 1;
    }
    return false;
  }
  Vec<Edge> have;  // the edges that get a block anyway
  bool has(const Edge& e) const {
    for (const Edge& s : have)
      if (s.from == e.from && s.to == e.to)
        return true;
    return false;
  }
  // The saves and restores a region runs by the blocks' estimated frequencies
  // (a return restores); an edge to split runs a jump as well, as JUMP of them
  double cost(const Vec<u8>& act, const Vec<u8>& enter, const Vec<u8>& leave, const Vec<Edge>& split) const {
    const double JUMP = 2;
    const Vec<double>& bfreq = blockFreqs(f).freq;
    double c = 0;
    for (u32 b = 0; b < nb; b++)
      if (act[b] && reach[b])
        c += bfreq[b] * (enter[b] + leave[b] + !f.blocks[b].succs.n);
    for (const Edge& e : split) {
      const MBlock& B = f.blocks[e.from];
      double w = 0;
      for (u32 k = 0; k < B.succs.n && w <= 0; k++)
        if (B.succs[k] == e.to)
          w = B.weight.n == B.succs.n ? B.weight[k] : bfreq[e.from] / B.succs.n;
      c += w * (has(e) ? 1 : 1 + JUMP);
    }
    return c;
  }
  // need's region as it is or without edges to split, whichever costs less, at
  // most limit; within: of these blocks only. false: neither
  bool cheapest(Vec<u8>& need, const Vec<u8>& within, double limit, Vec<u8>& act, Vec<u8>& enter, Vec<u8>& leave,
                Vec<Edge>& split) {
    auto inside = [&](const Vec<u8>& a) {
      for (u32 b = 0; b < nb; b++)
        if (a[b] && !within[b])
          return false;
      return true;
    };
    Vec<u8> ga, genter, gleave;
    region(need, act);
    if (act[0] || !inside(act))
      return false;
    bool own = changes(act, enter, leave, split);
    if (own) {
      double c = cost(act, enter, leave, split);
      own = c <= limit;
      if (own)
        limit = c;
    }
    if (split.n && inlined(need, ga, genter, gleave) && inside(ga)) {
      Vec<Edge> none;
      if (cost(ga, genter, gleave, none) <= limit) {
        act = std::move(ga);
        enter = std::move(genter);
        leave = std::move(gleave);
        split.clear();
        return true;
      }
    }
    return own;
  }
  // a block on the edge e, its number
  u32 splitEdge(const Edge& e) {
    MInst j = f.blocks[(u32)jb].insts[(u32)lastJump(f, T, (u32)jb)];
    u32 n = f.blocks.n;
    MBlock& N = f.blocks.add();
    MBlock& B = f.blocks[e.from];
    j.sym = e.to;
    j.cfi = 0;
    for (MInst& m : B.insts)
      if (!(m.flags & MF_DBG) && blockJump(T, m) && m.sym == e.to) {
        m.sym = n;
        j.line = m.line;
        j.file = m.file;
        j.site = m.site;
      }
    for (u32 k = 0; k < B.succs.n; k++)
      if (B.succs[k] == e.to) {
        B.succs[k] = n;
        if (B.weight.n == B.succs.n)
          N.weight.push(B.weight[k]);
      }
    N.succs.push(e.to);
    N.insts.push(j);
    f.cfgChanged();
    return n;
  }
  static u8 frameAt(bool act, bool enter, bool leave) {
    return !act ? FA_OUT : enter ? leave ? FA_PASS : FA_SAVE
                       : leave   ? FA_LEAVE
                                 : FA_IN;
  }
  bool frame(const Vec<u8>& need, Vec<u8>& act, Vec<u8>& at, Vec<Edge>& split) {
    Vec<u8> enter, leave;
    region(need, act);
    if (act[0] || !changes(act, enter, leave, split))
      return false;
    at.resize(nb);
    for (u32 b = 0; b < nb; b++)
      at[b] = reach[b] ? frameAt(act[b], enter[b], leave[b]) : (u8)FA_NONE;
    return true;
  }
};
}  // namespace

bool frameBlocks(MFunc& f, Target& T, const Vec<u8>& need, Vec<u8>& at) {
  at.clear();
  if (need[0] || !edgeFrames(f, T))
    return false;
  Regions R(f, T);
  Vec<u8> act;
  Vec<Edge> split;
  if (!R.frame(need, act, at, split)) {
    at.clear();
    return false;
  }
  for (const Edge& e : split) {
    R.splitEdge(e);
    at.push(act[e.from] ? FA_LEAVE : FA_SAVE);
  }
  return true;
}

void savedBlocks(const MFunc& f, const Vec<u8>& need, Vec<u8>& at) {
  const DomTree& D = blockDominators(f);
  u32 s = savePoint(f, need);
  at.clear();
  for (u32 b = 0; b < f.blocks.n; b++)
    at.push(!D.has(b) ? FA_NONE : b == s          ? FA_SAVE
                              : D.dominates(s, b) ? FA_IN
                                                  : FA_OUT);
}

void planFrame(MFunc& f, Target& T, const Vec<u8>& need, const RegSet& regs, SavePlan& p) {
  p.apart.clear();
  p.act.clear();
  p.enter.clear();
  p.leave.clear();
  if (!edgeFrames(f, T)) {
    savedBlocks(f, need, p.at);
    return;
  }
  Regions R(f, T);
  u32 nb = R.nb;
  Vec<u8> act, enter, leave;
  Vec<Edge> fsplit, es;
  if (need[0] || !R.frame(need, act, p.at, fsplit)) {
    fsplit.clear();
    savedBlocks(f, need, p.at);
    act.resize(nb);
    for (u32 b = 0; b < nb; b++)
      act[b] = p.at[b] == FA_SAVE || p.at[b] == FA_IN;
  }
  // the blocks that refer to each register
  Vec<RegSet> refs;
  Vec<u32> uses, defs, cand;
  for (u32 r = 0; r < NPHYS; r++)
    if (regs.has(r))
      cand.push(r);
  if (cand.n) {
    refs.resize(nb);
    bool clob;
    for (u32 b = 0; b < nb; b++)
      for (const MInst& m : f.blocks[b].insts) {
        if (m.flags & MF_DBG)
          continue;
        uses.clear();
        defs.clear();
        instOperands(T, f, m, uses, defs, clob);
        for (const Vec<u32>* v : {&uses, &defs})
          for (u32 r : *v) {
            if (r >= NPHYS)
              continue;
            refs[b].set(r);
            for (u32 a : T.ri.alias[r])
              refs[b].set(a);
          }
      }
  }
  // per register its region where that runs at most APART_PAYS of the saves with the frame's
  double whole = 0;
  if (cand.n) {
    Vec<u8> fen, flv;
    fen.resize(nb);
    flv.resize(nb);
    for (u32 b = 0; b < nb; b++) {
      fen[b] = frameEnters(p.at[b]);
      flv[b] = frameLeaves(p.at[b]);
    }
    for (const Edge& e : fsplit)
      R.have.push(e);
    whole = R.cost(act, fen, flv, fsplit);
  }
  Vec<u8> rneed, ra;
  for (u32 r : cand) {
    rneed.resize(nb);
    bool any = false;
    for (u32 b = 0; b < nb; b++)
      any |= rneed[b] = refs[b].has(r);
    if (!any || rneed[0] || !R.cheapest(rneed, act, whole * APART_PAYS, ra, enter, leave, es))
      continue;
    for (const Edge& e : es)
      if (!R.has(e))
        R.have.push(e);
    if (!p.apart.n) {
      p.act.resize(nb);
      p.enter.resize(nb);
      p.leave.resize(nb);
    }
    p.apart.push(r);
    for (u32 b = 0; b < nb; b++) {
      if (ra[b])
        p.act[b].set(r);
      if (enter[b])
        p.enter[b].set(r);
      if (leave[b])
        p.leave[b].set(r);
    }
  }
  if (!cand.n)
    for (const Edge& e : fsplit)
      R.have.push(e);
  const Vec<Edge>& split = R.have;
  for (const Edge& e : split) {
    // the frame is set up or left on its own edges, else as on both sides
    u8 at = act[e.from] && act[e.to] ? FA_IN : FA_OUT;
    for (const Edge& s : fsplit)
      if (s.from == e.from && s.to == e.to)
        at = act[e.from] ? FA_LEAVE : FA_SAVE;
    R.splitEdge(e);
    p.at.push(at);
    if (!p.apart.n)
      continue;
    // a register that changes on it and not in the blocks at its ends
    RegSet a, en, lv;
    for (u32 r : p.apart) {
      bool from = p.act[e.from].has(r), to = p.act[e.to].has(r);
      if (from == to ? !from : to ? p.enter[e.to].has(r)
                                  : p.leave[e.from].has(r))
        continue;
      a.set(r);
      if (from != to)
        (from ? lv : en).set(r);
    }
    p.act.push(a);
    p.enter.push(en);
    p.leave.push(lv);
  }
}

void popReturns(MFunc& f, u16 retOp, u16 popOp, u16 cfiOp, u32 lr, u32 pc) {
  for (MBlock& b : f.blocks)
    for (u32 k = 0; k < b.insts.n; k++) {
      if (b.insts[k].op != retOp)
        continue;
      u32 j = k;
      while (j > 0 && (b.insts[j - 1].op == cfiOp || (b.insts[j - 1].flags & MF_DBG)))
        j--;
      if (!j || b.insts[j - 1].op != popOp || !(b.insts[j - 1].imm >> lr & 1))
        continue;
      b.insts[j - 1].imm ^= 1u << lr | 1u << pc;
      b.insts[k].imm = 1;
    }
}

void insertFrame(MFunc& f, Target& T, const Vec<MInst>& pro, const Vec<MInst>& epi, u16 retOp, u16 tailOp,
                 const Vec<u8>& need, u16 jmpOp) {
  SavePlan p;
  planFrame(f, T, need, RegSet(), p);
  insertFrame(f, T, pro, epi, retOp, tailOp, p, Vec<RegSave>(), jmpOp);
}

void insertFrame(MFunc& f, Target& T, const Vec<MInst>& pro, const Vec<MInst>& epi, u16 retOp, u16 tailOp,
                 SavePlan& p, const Vec<RegSave>& saves, u16 jmpOp) {
  Vec<u8>& at = p.at;
  u32 nb = f.blocks.n, line = f.line, file = f.file;
  bool apart = p.apart.n;
  Vec<MInst> seq;
  auto regs = [&](const RegSet& s, bool save) {
    for (const RegSave& r : saves)
      if (s.has(r.reg))
        for (const MInst& m : save ? r.save : r.restore)
          seq.push(m);
  };
  auto insert = [&](MBlock& e, u32 k, u32 l, u32 fl) {
    for (MInst& m : seq) {
      m.line = l;
      m.file = fl;
      e.insts.insert(k++, m);
    }
  };
  for (u32 b = 0; b < nb; b++) {
    MBlock& e = f.blocks[b];
    seq.clear();
    if (frameEnters(at[b]))
      for (const MInst& m : pro)
        seq.push(m);
    if (apart)
      regs(p.enter[b], true);
    if (seq.n) {
      u32 bline = line, bfile = file;
      if (b)
        for (MInst& m : e.insts)
          if (!(m.flags & MF_DBG) && m.line) {
            bline = m.line;
            bfile = m.file;
            break;
          }
      insert(e, b ? 0 : 1, bline, bfile);
    }
    seq.clear();
    if (apart)
      regs(p.leave[b], false);
    if (frameLeaves(at[b]))
      for (const MInst& m : epi)
        seq.push(m);
    if (seq.n) {
      u32 j = (u32)lastJump(f, T, b);
      insert(e, j, e.insts[j].line, e.insts[j].file);
    }
  }
  auto isPlainRetBlock = [&](const MBlock& mb) -> u32 {
    if (!mb.insts.n)
      return ~0u;
    if (mb.succs.n > 1 || (mb.succs.n == 1 && (i32)mb.succs[0] != mb.ehPad))
      return ~0u;
    u32 last = mb.insts.n;
    while (last > 0 && (mb.insts[last - 1].flags & MF_DBG))
      last--;
    if (!last)
      return ~0u;
    const MInst& m = mb.insts[last - 1];
    if (m.op == retOp && !m.pred && !m.imm && !m.nd)
      return last - 1;
    return ~0u;
  };
  // Share a single epilogue block when multiple plain returns share a non-trivial epilogue
  u32 sharedEpi = ~0u;
  // the shared return reads what the returns it stands for read: their operands and aux (the result
  // registers on mips), or the delay slot filler takes them for dead; a return that differs stays apart
  MInst sharedRet = mP(retOp);
  auto sharesRet = [&](const MInst& m) {
    if (m.aux != sharedRet.aux || m.nu != sharedRet.nu)
      return false;
    for (u32 j = 0; j < m.nu; j++)
      if (m.r[j] != sharedRet.r[j])
        return false;
    return true;
  };
  if (jmpOp && epi.n >= 3) {
    u32 nPlainRets = 0;
    for (u32 b = 0; b < nb; b++) {
      if (at[b] == FA_OUT || at[b] == FA_NONE)
        continue;
      u32 ri = isPlainRetBlock(f.blocks[b]);
      if (ri == ~0u)
        continue;
      const MInst& m = f.blocks[b].insts[ri];
      if (!nPlainRets) {
        sharedRet.aux = m.aux;
        sharedRet.nu = m.nu;
        for (u32 j = 0; j < m.nu; j++)
          sharedRet.r[j] = m.r[j];
      }
      if (sharesRet(m))
        nPlainRets++;
    }
    if (nPlainRets >= 2) {
      sharedEpi = f.blocks.n;
      MBlock& eb = f.blocks.add();
      for (u32 j = 0; j < epi.n; j++) {
        MInst m = epi[j];
        m.line = line;
        m.file = file;
        if (!j)
          m.cfi |= CFI_REMEMBER;
        eb.insts.push(m);
      }
      MInst rm = sharedRet;
      rm.line = line;
      rm.file = file;
      rm.cfi |= CFI_RESTATE;
      eb.insts.push(rm);
    }
  }
  for (u32 b = 0; b < nb; b++) {
    MBlock& mb = f.blocks[b];
    if (at[b] == FA_OUT || at[b] == FA_NONE || frameLeaves(at[b]))
      continue;
    if (u32 ri = sharedEpi != ~0u ? isPlainRetBlock(mb) : ~0u; ri != ~0u && sharesRet(mb.insts[ri])) {
      MInst& m = mb.insts[ri];
      u32 rline = m.line, rfile = m.file;
      m = mP(jmpOp);
      m.sym = sharedEpi;
      m.line = rline;
      m.file = rfile;
      mb.succs.push(sharedEpi);
      if (mb.weight.n)
        mb.weight.push(1.0);
      f.cfgChanged();
      // the block's registers are restored before the jump: it leaves them
      seq.clear();
      if (apart) {
        regs(p.act[b], false);
        p.leave[b] = p.act[b];
      }
      insert(mb, ri, rline, rfile);
      continue;
    }
    for (u32 k = 0; k < mb.insts.n; k++) {
      if ((mb.insts[k].op != retOp && mb.insts[k].op != tailOp) || (mb.insts[k].flags & MF_DBG))
        continue;
      seq.clear();
      if (apart)
        regs(p.act[b], false);
      for (const MInst& m : epi)
        seq.push(m);
      if (!seq.n)
        continue;
      mb.insts[k].cfi |= CFI_RESTATE;
      seq[0].cfi |= CFI_REMEMBER;
      insert(mb, k, mb.insts[k].line, mb.insts[k].file);
      k += seq.n;
    }
  }
  // the CFI's saved registers at each block's start and end, by their place in saves
  f.savedSets.clear();
  f.savedCfi.clear();
  if (apart) {
    f.savedSets.push(RegSet());
    for (u32 k = 0; k < saves.n; k++)
      for (const MInst& m : saves[k].save)
        if (m.cfi & CFI_SAVE)
          f.savedCfi.push(CfiEvent{k, CFI_SAVE, m.creg, m.coff});
    auto setOf = [&](const RegSet& in, const RegSet& not_) {
      RegSet s;
      bool any = false;
      for (u32 k = 0; k < saves.n; k++)
        if (in.has(saves[k].reg) && !not_.has(saves[k].reg)) {
          s.set(k);
          any = true;
        }
      for (u32 k = any ? 1 : 0; k < f.savedSets.n; k++) {
        bool same = true;
        for (u32 w = 0; w < countof(s.w); w++)
          same &= s.w[w] == f.savedSets[k].w[w];
        if (same)
          return k;
      }
      f.savedSets.push(s);
      return f.savedSets.n - 1;
    };
    for (u32 b = 0; b < p.act.n; b++) {
      f.blocks[b].savedIn = setOf(p.act[b], p.enter[b]);
      f.blocks[b].savedOut = setOf(p.act[b], p.leave[b]);
    }
  }
  f.frameAt.clear();
  f.cfiBody.clear();
  f.cfiEntry.clear();
  if (at[0] == FA_SAVE)
    return;
  if (sharedEpi != ~0u)
    at.push(FA_IN);
  f.frameAt = std::move(at);
  // the events from the entry state to the body's and back
  auto events = [](const Vec<MInst>& seq, Vec<CfiEvent>& out) {
    for (const MInst& m : seq) {
      if (m.cfi & CFI_WINDOW)
        out.push(CfiEvent{0, CFI_WINDOW, m.creg, m.coff});
      if (m.cfi & CFI_DEF)
        out.push(CfiEvent{0, CFI_DEF, 0, m.coff});
      if (m.cfi & CFI_REG)
        out.push(CfiEvent{0, CFI_REG, m.creg, m.coff});
      if (m.cfi & CFI_CFAREG)
        out.push(CfiEvent{0, CFI_CFAREG, m.creg, m.coff});
      if (m.cfi & CFI_SAVE)
        out.push(CfiEvent{0, CFI_SAVE, m.creg, (m.cfi & CFI_DEF) ? -m.coff : m.coff});
      if (m.cfi & CFI_RESTORE)
        out.push(CfiEvent{0, CFI_RESTORE, m.creg, 0});
    }
  };
  events(pro, f.cfiBody);
  events(epi, f.cfiEntry);
}

void markCfiDef(MInst& m, i64 cfaOffset) {
  m.cfi |= CFI_DEF;
  m.coff = (i32)cfaOffset;
}

void markCfiSave(MInst& m, u32 dwarfReg, i64 cfaOffset) {
  m.cfi |= CFI_SAVE;
  m.creg = (u16)dwarfReg;
  m.coff = (i32)cfaOffset;
}

void markCfiReg(MInst& m, u32 dwarfReg, u32 reg) {
  m.cfi |= CFI_REG;
  m.creg = (u16)dwarfReg;
  m.coff = (i32)reg;
}

void markCfiCfaReg(MInst& m, u32 dwarfReg, i64 cfaOffset) {
  m.cfi |= CFI_CFAREG;
  m.creg = (u16)dwarfReg;
  m.coff = (i32)cfaOffset;
}

void markCfiRestore(MInst& m, u32 dwarfReg) {
  m.cfi |= CFI_RESTORE;
  m.creg = (u16)dwarfReg;
}

void pushCfi(Vec<MInst>& out, u16 op, u32 dwarfReg, i64 cfaOffset, bool save) {
  MInst& c = pushP(out, op);
  if (save)
    markCfiSave(c, dwarfReg, cfaOffset);
  else
    markCfiRestore(c, dwarfReg);
}

void Target::computeFrameNeed(MFunc& f, u32 sp, const Vec<Pair<u32, i64>>& saved, Vec<u8>& need) {
  RegSet regs;
  regs.set(sp);
  for (auto& s : saved)
    regs.set(s.first);
  if (ri.ra && f.usedRegs.has(ri.ra))
    regs.set(ri.ra);
  frameNeed(f, *this, regs, need);
}

void Target::reserveRegs(MFunc& f, u32 rc, u32 r, u32 r2) {
  Vec<u32>& o = f.order[rc];
  if (!o.n)
    for (u32 x : ri.order[rc])
      o.push(x);
  u32 k = 0;
  for (u32 x : o)
    if (x != r && x != r2)
      o[k++] = x;
  o.resize(k);
}

void framePointer(MFunc& f, u32 sp, u32 fp) {
  f.usedRegs.set(fp);
  for (MBlock& b : f.blocks)
    for (MInst& m : b.insts)
      if ((m.flags & (MF_FRAME | MF_INARG)) && !(m.flags & MF_DBG) && m.nu && m.r[m.nd] == sp)
        m.r[m.nd] = fp;
}

void Target::computeFrameNeedRegs(MFunc& f, u32 sp, const Vec<u32>& saved, const Vec<u32>* saved2, Vec<u8>& need) {
  RegSet regs;
  if (sp != ~0u)
    regs.set(sp);
  for (u32 r : saved)
    regs.set(r);
  if (saved2)
    for (u32 r : *saved2)
      regs.set(r);
  frameNeed(f, *this, regs, need);
}

void Target::markCalleeSavedDefs(MFunc& f, u32 watchReg, bool* watchSeen) {
  static thread_local Vec<u32> uses, defs;
  uses.clear();
  defs.clear();
  bool clob;
  auto mark = [&](u32 r) {
    if (ri.calleeSaved.has(r))
      f.usedRegs.set(r);
    if (watchSeen && r == watchReg)
      *watchSeen = true;
  };
  for (MBlock& b : f.blocks)
    for (MInst& m : b.insts) {
      if (m.flags & MF_DBG)
        continue;
      uses.clear();
      defs.clear();
      instOperands(*this, f, m, uses, defs, clob);
      for (u32 r : defs) {
        mark(r);
        if (r < NPHYS)
          for (u32 a : ri.alias[r])
            mark(a);
      }
    }
}

i64 placeSlots(MFunc& f, i64 off, u32 smallFirst) {
  if (smallFirst == SLOTS_BY_USE) {
    // the most references per byte first (the greedy knapsack order)
    Vec<u32> uses, order;
    uses.assign(f.slots.n, 0);
    for (const MBlock& b : f.blocks)
      for (const MInst& m : b.insts)
        if ((m.flags & (MF_FRAME | MF_DBG)) == MF_FRAME)
          uses[m.sym]++;
    for (u32 k = 0; k < f.slots.n; k++)
      if (f.slots[k].size && !f.slots[k].scalable)
        order.push(k);
    msort(order, [&](u32 x, u32 y) {
      u64 dx = (u64)uses[x] * f.slots[y].size, dy = (u64)uses[y] * f.slots[x].size;
      return dx > dy || (dx == dy && x < y);
    });
    for (u32 k : order) {
      MSlot& s = f.slots[k];
      off = alignUp(off, s.align);
      s.offset = off;
      off += s.size;
    }
    return off;
  }
  u32 passes = smallFirst + 1;
  for (u32 pass = 0; pass < passes; pass++)
    for (MSlot& s : f.slots) {
      if (!s.size || s.scalable)
        continue;
      u32 p = !smallFirst ? 0 : s.size <= 8                    ? 0
                            : (smallFirst > 1 && s.size <= 16) ? 1
                                                               : smallFirst;
      if (p != pass)
        continue;
      off = alignUp(off, s.align);
      s.offset = off;
      off += s.size;
    }
  return off;
}

void checkFrameSize(const MFunc& f, i64 F, i64 maxFrame) {
  if (F > maxFrame)
    fatal("stack frame of '%s' too large", S(f.name));
}

void Target::layoutFrame(MFunc& f, const FrameSpec& spec, FrameResult& res) {
  i64 off = spec.baseOff + alignUp(f.outArgs, spec.outAlign);
  f.hasCalls |= ri.ra && f.usedRegs.has(ri.ra);
  auto slots = [&]() { off = ::placeSlots(f, off); };
  auto placeSaved = [&]() {
    if (f.jitCC)
      return;
    for (u32 r = 0; r < spec.nPhys; r++) {
      if (!ri.calleeSaved.has(r) || !f.usedRegs.has(r))
        continue;
      u32 sz = ri.cls[r] == RC_VEC ? spec.vecSize : ri.cls[r] == RC_FP ? spec.fpSize
                                                                       : spec.intSize;
      off = alignUp(off, sz);
      res.saved.push(makePair(r, off));
      off += sz;
    }
  };
  auto placeRA = [&]() {
    if (spec.raSize && f.hasCalls) {
      off = alignUp(off, spec.raSize);
      res.raOff = off;
      off += spec.raSize;
    }
  };
  if (spec.order == FO_SLOTS_SAVED_RA) {
    slots();
    placeSaved();
    placeRA();
  } else if (spec.order == FO_SAVED_RA_SLOTS) {
    placeSaved();
    placeRA();
    slots();
  } else {
    placeRA();
    placeSaved();
    slots();
  }
  bool leaf = spec.leafZero && !f.hasCalls && !f.slots.n && !res.saved.n && !f.argHome;
  i64 F = leaf ? 0 : alignUp(off, spec.frameAlign) + f.argHome;
  checkFrameSize(f, F, spec.maxFrame);
  f.frameSize = F;
  res.F = F;
  if (F)
    computeFrameNeed(f, spec.sp, res.saved, res.need);
  if (spec.patch)
    patchFrame(f, F, spec.keepFlags);
}

void Target::savedCfi(Vec<MInst>& out, u32 r, u32 dw, i64 off, bool save) {
  if (save)
    markCfiSave(out.back(), dw, off);
  else
    markCfiRestore(out.back(), dw);
}

void Target::emitStandardFrame(MFunc& f, const FrameResult& res, const StdFrameOps& ops, const Vec<MInst>* proTail,
                               const Vec<MInst>* epiHead) {
  i64 F = res.F;
  if (!F)
    return;
  auto dw = [&](u32 r) { return ops.useDwarfReg ? dwarfReg(r) : r; };
  Vec<MInst> pro, epi;
  // the registers needed in a part of the function are saved there (planFrame);
  // not where the stack pointer moves after the saves
  SavePlan plan;
  Vec<RegSave> apart;
  RegSet cand;
  if (saveApart && !(proTail && proTail->n) && !(epiHead && epiHead->n))
    for (auto& s : res.saved)
      cand.set(s.first);
  planFrame(f, *this, res.need, cand, plan);
  auto own = [&](u32 r) {
    for (u32 a : plan.apart)
      if (a == r)
        return true;
    return false;
  };
  markCfiDef(pushI(pro, ops.addi, ops.sp, ops.sp, -F), F);
  if (res.raOff >= 0)
    markCfiSave(pushS(pro, ops.stRa, ops.sp, ops.ra, res.raOff), dw(ops.ra), res.raOff - F);
  for (auto& s : res.saved) {
    Vec<MInst>& to = own(s.first) ? (apart.add().reg = s.first, apart.back().save) : pro;
    pushS(to, ri.cls[s.first] == RC_FP ? ops.stFp : ops.stInt, ops.sp, s.first, s.second);
    savedCfi(to, s.first, dw(s.first), s.second - F, true);
  }
  for (u32 k = 0; proTail && k < proTail->n; k++)
    pro.push((*proTail)[k]);
  for (u32 k = 0; epiHead && k < epiHead->n; k++)
    epi.push((*epiHead)[k]);
  u32 na = 0;
  for (auto& s : res.saved) {
    Vec<MInst>& to = own(s.first) ? apart[na++].restore : epi;
    pushI(to, ri.cls[s.first] == RC_FP ? ops.ldFp : ops.ldInt, s.first, ops.sp, s.second);
    savedCfi(to, s.first, dw(s.first), 0, false);
  }
  if (res.raOff >= 0)
    markCfiRestore(pushI(epi, ops.ldRa, ops.ra, ops.sp, res.raOff), dw(ops.ra));
  markCfiDef(pushI(epi, ops.addi, ops.sp, ops.sp, F), 0);
  insertFrame(f, *this, pro, epi, ops.retOp, ops.tailOp, plan, apart, ops.jmpOp);
}
