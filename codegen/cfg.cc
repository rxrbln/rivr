// rivr - machine CFG, dominators, natural loops and backward liveness
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include "codegen/frame.h"
#include "codegen/target.h"

Target::Target() = default;
Target::~Target() = default;

template <class T>
static inline void trimVec(Vec<T>& v, u32 maxBytes = 16384) {
  if ((size_t)v.cap * sizeof(T) > maxBytes)
    v.reset();
}

void blockPreds(const MFunc& f, Vec<Vec<u32>>& preds) {
  preds.clear();
  preds.resize(f.blocks.n);
  for (u32 b = 0; b < f.blocks.n; b++)
    for (u32 s : f.blocks[b].succs)
      preds[s].push(b);
}

// Georgiadis: "Linear-Time Algorithms for Dominators and Related Problems" (2005), Semi-NCA.
// A landing pad is entered out of the middle of a block it covers, whose
// predecessors get the edge: what the block defines does not reach the pad.
void blockDominators(const MFunc& f, Vec<i32>& idom, Vec<i32>* place) {
  u32 n = f.blocks.n;
  idom.resize(n);
  if (!n) {
    if (place)
      place->clear();
    return;
  }
  memset(idom.p, -1, (size_t)n * sizeof(i32));
  idom[0] = 0;
  struct SemiNode {
    u32 semi, anc, label, parent;
  };
  struct Frame {
    u32 b, next, dfn;
  };
  static Vec<u32> dfnum, vertex, predHead, predSrc, predNext, order, path;
  static Vec<SemiNode> sn;
  static Vec<Frame> stack;
  dfnum.resize(n);
  memset(dfnum.p, 0, (size_t)n * sizeof(u32));
  u32 cap = n + 1;
  vertex.resize(cap);
  sn.resize(cap);
  predHead.resize(cap);
  predSrc.clear();
  predNext.clear();
  predSrc.push(0);
  predNext.push(0);
  u32* orderP = nullptr;
  u32 orderN = 0;
  if (place) {
    order.reserve(n);
    orderP = order.p;
  }
  u32 *dfnumP = dfnum.p, *vertexP = vertex.p, *predHeadP = predHead.p;
  SemiNode* snP = sn.p;
  stack.reserve(n);
  Frame* stP = stack.p;
  u32 stN = 0;
  snP[0] = SemiNode{0, 0, 0, 0};
  u32 N = 1;
  dfnumP[0] = 1;
  vertexP[1] = 0;
  snP[1] = SemiNode{1, 0, 1, 0};
  predHeadP[1] = 0;
  bool hasJoin = false;
  u32 cur = 0, idx = 0, curD = 1;
  for (;;) {
    const Vec<u32>& succs = f.blocks[cur].succs;
    u32 ns = succs.n * 2;
    const u32* ss = succs.p;
    i32 own = cur ? f.blocks[cur].ehPad : -1;
    bool pushed = false;
    while (idx < ns) {
      u32 s = ss[idx / 2];
      if ((i32)s == own) {
        idx++;
        continue;
      }
      if (idx++ & 1) {
        if (f.blocks[s].ehPad < 0)
          continue;
        s = (u32)f.blocks[s].ehPad;
      }
      u32 sd = dfnumP[s];
      if (!sd) {
        sd = ++N;
        dfnumP[s] = sd;
        vertexP[sd] = s;
        snP[sd] = SemiNode{sd, 0, sd, curD};
        predHeadP[sd] = 0;
        if (f.blocks[s].succs.n) {
          stP[stN++] = Frame{cur, idx, curD};
          cur = s;
          idx = 0;
          curD = sd;
          pushed = true;
          break;
        }
        if (orderP)
          orderP[orderN++] = s;
      } else if (s != cur) {
        hasJoin = true;
        u32 e = predSrc.n;
        predSrc.push(curD);
        predNext.push(predHeadP[sd]);
        predHeadP[sd] = e;
      }
    }
    if (pushed)
      continue;
    if (orderP)
      orderP[orderN++] = cur;
    if (!stN)
      break;
    Frame top = stP[--stN];
    cur = top.b;
    idx = top.next;
    curD = top.dfn;
  }
  if (place) {
    place->resize(n);
    memset(place->p, -1, (size_t)n * sizeof(i32));
    i32* plP = place->p;
    for (u32 k = 0; k < orderN; k++)
      plP[orderP[k]] = (i32)(orderN - 1 - k);
  }
  i32* idomP = idom.p;
  if (N > 1) {
    if (!hasJoin) {
      for (u32 w = 2; w <= N; w++)
        idomP[vertexP[w]] = (i32)vertexP[snP[w].parent];
    } else {
      path.reserve(N);
      u32* pathP = path.p;
      u32 *predSrcP = predSrc.p, *predNextP = predNext.p;
      auto compress = [&](u32 v) {
        if (!snP[snP[v].anc].anc)
          return;
        u32 pn = 0;
        for (u32 u = v; snP[snP[u].anc].anc; u = snP[u].anc)
          pathP[pn++] = u;
        while (pn) {
          u32 u = pathP[--pn], p = snP[u].anc;
          if (snP[p].label < snP[u].label)
            snP[u].label = snP[p].label;
          snP[u].anc = snP[p].anc;
        }
      };
      for (u32 w = N; w >= 2; w--) {
        u32 sw = snP[w].parent;
        for (u32 e = predHeadP[w]; e; e = predNextP[e]) {
          u32 v = predSrcP[e];
          u32 u;
          if (v <= w)
            u = v;
          else {
            compress(v);
            u = snP[v].label;
          }
          if (u < sw)
            sw = u;
        }
        snP[w].semi = sw;
        snP[w].label = sw;
        snP[w].anc = snP[w].parent;
      }
      for (u32 w = 2; w <= N; w++) {
        u32 d = snP[w].parent, sw = snP[w].semi;
        while (d > sw)
          d = snP[d].parent;
        snP[w].parent = d;
        idomP[vertexP[w]] = (i32)vertexP[d];
      }
    }
  }
  trimVec(dfnum);
  trimVec(vertex);
  trimVec(predHead);
  trimVec(predSrc);
  trimVec(predNext);
  trimVec(order);
  trimVec(path);
  trimVec(sn);
  trimVec(stack);
}

bool blockDominates(const Vec<i32>& idom, u32 a, u32 b) {
  if (idom[b] < 0)
    return false;
  for (;;) {
    if (a == b)
      return true;
    if (!b)
      return false;
    b = (u32)idom[b];
  }
}

void blockDomTour(const Vec<i32>& idom, Vec<u32>& domIn, Vec<u32>& domOut) {
  u32 nb = idom.n;
  domIn.resize(nb);
  domOut.resize(nb);
  if (!nb)
    return;
  memset(domIn.p, 0, (size_t)nb * sizeof(u32));
  memset(domOut.p, 0, (size_t)nb * sizeof(u32));
  if (idom[0] < 0)
    return;
  static Vec<u32> firstChild, nextSib, stack;
  firstChild.resize(nb);
  nextSib.resize(nb);
  firstChild.fill(nb);
  u32 *fc = firstChild.p, *ns = nextSib.p;
  const i32* id = idom.p;
  for (u32 b = 1; b < nb; b++) {
    i32 p = id[b];
    if (p >= 0 && (u32)p != b) {
      ns[b] = fc[(u32)p];
      fc[(u32)p] = b;
    }
  }
  u32 *inP = domIn.p, *outP = domOut.p;
  stack.clear();
  stack.reserve(nb);
  stack.push(0);
  u32 timer = 0;
  inP[0] = ++timer;
  while (stack.n) {
    u32 u = stack.back();
    u32 c = fc[u];
    if (c != nb) {
      fc[u] = ns[c];
      inP[c] = ++timer;
      stack.push(c);
    } else {
      outP[u] = timer;
      stack.pop();
    }
  }
  trimVec(firstChild);
  trimVec(nextSib);
  trimVec(stack);
}

template <class ForPreds>
static void collectNaturalLoops(u32 nb, const Vec<i32>& idom, const Vec<u32>& domIn, const Vec<u32>& domOut,
                                Vec<Vec<u32>>& loops, ForPreds&& forPreds) {
  static Vec<u32> mark, work;
  mark.assign(nb, nb);
  work.clear();
  for (u32 h = 0; h < nb; h++) {
    forPreds(h, [&](u32 p) {
      if (blockDominates(domIn, domOut, h, p))
        work.push(p);
    });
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
      forPreds(b, [&](u32 p) {
        if (mark[p] != h && idom[p] >= 0)
          work.push(p);
      });
    }
  }
  trimVec(mark);
  trimVec(work);
}

void naturalLoops(const Vec<i32>& idom, const Vec<Vec<u32>>& preds, Vec<Vec<u32>>& loops) {
  static Vec<u32> domIn, domOut;
  blockDomTour(idom, domIn, domOut);
  collectNaturalLoops(preds.n, idom, domIn, domOut, loops, [&](u32 b, auto&& fn) {
    for (u32 p : preds[b])
      fn(p);
  });
  trimVec(domIn);
  trimVec(domOut);
}

bool hasBackEdge(const MFunc& f) {
  u32 nb = f.blocks.n;
  if (!nb)
    return false;
  static Vec<u8> state;
  static Vec<Pair<u32, u32>> st;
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

static RIVR_NOINLINE void buildPredCSR(const MFunc& f, Vec<u32>& predOff, Vec<u32>& predData, Vec<u32>& fill) {
  u32 nb = f.blocks.n;
  predOff.assign(nb + 1, 0);
  for (u32 b = 0; b < nb; b++)
    for (u32 s : f.blocks[b].succs)
      predOff[s + 1]++;
  for (u32 b = 0; b < nb; b++)
    predOff[b + 1] += predOff[b];
  predData.resize(predOff[nb]);
  fill.resize(nb);
  if (nb)
    memcpy(fill.p, predOff.p, (size_t)nb * sizeof(u32));
  for (u32 b = 0; b < nb; b++)
    for (u32 s : f.blocks[b].succs)
      predData[fill[s]++] = b;
}

void naturalLoops(const MFunc& f, const Vec<i32>& idom, Vec<Vec<u32>>& loops,
                  const Vec<u32>* domInIn, const Vec<u32>* domOutIn) {
  u32 nb = f.blocks.n;
  if (!nb)
    return;
  static Vec<u32> domInBuf, domOutBuf, predOff, predData, fill;
  if (!domInIn || !domOutIn) {
    blockDomTour(idom, domInBuf, domOutBuf);
    domInIn = &domInBuf;
    domOutIn = &domOutBuf;
  }
  const Vec<u32>&domIn = *domInIn, &domOut = *domOutIn;
  bool any = false;
  for (u32 p = 0; p < nb && !any; p++)
    if (idom[p] >= 0)
      for (u32 h : f.blocks[p].succs)
        if (blockDominates(domIn, domOut, h, p)) {
          any = true;
          break;
        }
  if (any) {
    buildPredCSR(f, predOff, predData, fill);
    collectNaturalLoops(nb, idom, domIn, domOut, loops, [&](u32 b, auto&& fn) {
      for (u32 k = predOff[b]; k < predOff[b + 1]; k++)
        fn(predData[k]);
    });
    trimVec(predOff);
    trimVec(predData);
    trimVec(fill);
  }
  trimVec(domInBuf);
  trimVec(domOutBuf);
}

void loopDepth(const MFunc& f, Vec<u32>& depth) {
  u32 nb = f.blocks.n;
  depth.assign(nb, 0);
  if (!nb)
    return;
  // iterative DFS; an edge to a block on the stack enters a loop header
  const u32 NONE = UINT32_MAX;
  static Vec<u8> state;  // 0 new, 1 on stack, 2 done
  static Vec<Pair<u32, u32>> st;
  static Vec<u32> head, next, tail;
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
  static Vec<u32> predOff, predData, fill, mark, work;
  buildPredCSR(f, predOff, predData, fill);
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
      for (u32 k = predOff[b]; k < predOff[b + 1]; k++) {
        u32 p = predData[k];
        if (mark[p] != h)
          work.push(p);
      }
    }
  }
  trimVec(state);
  trimVec(st);
  trimVec(head);
  trimVec(next);
  trimVec(tail);
  trimVec(predOff);
  trimVec(predData);
  trimVec(fill);
  trimVec(mark);
  trimVec(work);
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
  static Vec<u32> predOff, predData, fill;
  buildPredCSR(f, predOff, predData, fill);
  u32 dw = (nb + 63) / 64;
  static Vec<u64> dirty;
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
        for (u32 e = predOff[b], ee = predOff[b + 1]; e < ee; e++) {
          u32 p = predData[e];
          dirty[p >> 6] |= 1ull << (p & 63);
          if (p >= b)
            any = true;
        }
    }
  }
  trimVec(predOff);
  trimVec(predData);
  trimVec(fill);
  trimVec(dirty);
}

bool LiveSets::liveIn(u32 b, u32 x) const {
  const u32 *lo = in.p + inOff[b], *hi = in.p + inOff[b + 1];
  const u32* it = std::lower_bound(lo, hi, x);
  return it != hi && *it == x;
}

// (block, vreg) pairs generated vreg by vreg into per-block lists, ascending
static void pairsToCSR(u32 nb, const Vec<u64>& pairs, Vec<u32>& off, Vec<u32>& data) {
  off.assign(nb + 1, 0);
  for (u64 p : pairs)
    off[(u32)(p >> 32) + 1]++;
  for (u32 b = 0; b < nb; b++)
    off[b + 1] += off[b];
  data.resize(off[nb]);
  static Vec<u32> fill;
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
  list.reset();
}

// one vreg at a time (Appel, "Modern Compiler Implementation", 10.1;
// Brandner et al. 2011): backward from the blocks that read it before any
// write to it, through predecessors until blocks that write it
void vregLiveness(MFunc& f, Target& T, LiveSets& L) {
  u32 nb = f.blocks.n, nv = f.nvregs - VREG0;
  // upward exposed uses and definitions as (vreg, block), counted by vreg
  static Vec<u32> genAt, defAt, genOff, genBlk, defOff, defBlk;
  static Vec<u64> genPairs, defPairs;
  genAt.assign(nv, 0);
  defAt.assign(nv, 0);
  genPairs.clear();
  defPairs.clear();
  Vec<u32> uses, defs;
  for (u32 b = 0; b < nb; b++)
    for (MInst& m : f.blocks[b].insts) {
      if (m.flags & MF_DBG)
        continue;
      InstOpsView ops = instOperandsView(T, f, m, uses, defs);
      for (u32 k = 0; k < ops.un; k++) {
        u32 u = ops.up[k];
        if (isVreg(u) && defAt[u - VREG0] != b + 1 && genAt[u - VREG0] != b + 1) {
          genAt[u - VREG0] = b + 1;
          genPairs.push((u64)(u - VREG0) << 32 | b);
        }
      }
      for (u32 k = 0; k < ops.dn; k++) {
        u32 d = ops.dp[k];
        if (isVreg(d) && defAt[d - VREG0] != b + 1) {
          defAt[d - VREG0] = b + 1;
          defPairs.push((u64)(d - VREG0) << 32 | b);
        }
      }
    }
  pairsToCSR(nv, genPairs, genOff, genBlk);
  pairsToCSR(nv, defPairs, defOff, defBlk);
  static Vec<u32> predOff, predData, fill, inMark, outMark, defMark, work;
  buildPredCSR(f, predOff, predData, fill);
  inMark.assign(nb, 0);
  outMark.assign(nb, 0);
  defMark.assign(nb, 0);
  // by vreg the blocks it is live into and out of
  Vec<u32> ins, outs, insOff, outsOff;
  for (u32 x = 0; x < nv; x++) {
    insOff.push(ins.n);
    outsOff.push(outs.n);
    u32 stamp = x + 1;
    for (u32 k = defOff[x]; k < defOff[x + 1]; k++)
      defMark[defBlk[k]] = stamp;
    work.clear();
    for (u32 k = genOff[x]; k < genOff[x + 1]; k++) {
      inMark[genBlk[k]] = stamp;
      work.push(genBlk[k]);
    }
    while (work.n) {
      u32 b = work.back();
      work.pop();
      ins.push(b);
      for (u32 e = predOff[b]; e < predOff[b + 1]; e++) {
        u32 p = predData[e];
        if (outMark[p] != stamp) {
          outMark[p] = stamp;
          outs.push(p);
        }
        if (defMark[p] != stamp && inMark[p] != stamp) {
          inMark[p] = stamp;
          work.push(p);
        }
      }
    }
  }
  transpose(nb, insOff, ins, L.inOff, L.in);
  transpose(nb, outsOff, outs, L.outOff, L.out);
  for (Vec<u32>* v : {&genAt, &defAt, &genOff, &genBlk, &defOff, &defBlk, &predOff, &predData, &fill, &inMark, &outMark,
                      &defMark, &work})
    trimVec(*v);
  trimVec(genPairs);
  trimVec(defPairs);
}

u32 savePoint(const MFunc& f, const Vec<i32>& idom, const Vec<u8>& need, const Vec<u32>* domIn, const Vec<u32>* domOut) {
  u32 n = f.blocks.n;
  i32 s = -1;
  for (u32 b = 0; b < n; b++) {
    if (!need[b] || idom[b] < 0)
      continue;
    if (s < 0) {
      s = (i32)b;
      continue;
    }
    // the nearest common dominator of s and b
    u32 x = (u32)s;
    while (domIn ? !blockDominates(*domIn, *domOut, x, b) : !blockDominates(idom, x, b))
      x = (u32)idom[x];
    s = (i32)x;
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
  static Vec<u32> uses, defs;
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
      m.flags &= keepFlags | MF_TERM;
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
  if (!blockJump(T, m) || m.nd || m.nu || m.pred)
    return -1;
  const Vec<MInst>& to = f.blocks[m.sym].insts;
  return to.n && to[0].op == OP_TABLE ? -1 : k;
}

bool frameBlocks(MFunc& f, Target& T, const Vec<u8>& need, Vec<u8>& at) {
  u32 nb = f.blocks.n;
  at.clear();
  if (!T.frameEdges || f.size || f.hasAlloca || f.returnsTwice || need[0])
    return false;
  for (const MBlock& b : f.blocks)
    if (b.isEhPad || b.ehPad >= 0)
      return false;
  Vec<Vec<u32>> preds;
  blockPreds(f, preds);
  Vec<u8> reach, act, up, down;
  Vec<u32> work;
  auto flood = [&](Vec<u8>& seen, const Vec<u8>* from, bool fwd) {
    seen.assign(nb, 0);
    for (u32 b = 0; b < nb; b++)
      if (from ? (*from)[b] && reach[b] : !b)
        work.push(b);
    while (work.n) {
      u32 b = work.back();
      work.pop();
      for (u32 s : fwd ? f.blocks[b].succs : preds[b])
        if (!seen[s]) {
          seen[s] = 1;
          work.push(s);
        }
    }
  };
  flood(reach, nullptr, true);
  reach[0] = 1;
  flood(down, &need, true);
  flood(up, &need, false);
  act.resize(nb);
  for (u32 b = 0; b < nb; b++)
    act[b] = reach[b] && (need[b] || (up[b] && down[b]));
  auto any = [&](const Vec<u32>& bs) {
    for (u32 b : bs)
      if (act[b])
        return true;
    return false;
  };
  // blocks all of whose edges in, or out, are of blocks with the frame get it
  // as well: in, out count the edges of others, fed has a predecessor with it
  Vec<u32> in, out;
  Vec<u8> fed;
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
  if (act[0])
    return false;
  struct Edge {
    u32 from, to;
  };
  Vec<Edge> split;
  i32 jb = -1;
  at.assign(nb, FA_OUT);
  for (u32 b = 0; b < nb; b++) {
    if (!reach[b]) {
      at[b] = FA_NONE;
      continue;
    }
    if (jb < 0 && lastJump(f, T, b) >= 0)
      jb = (i32)b;
    const Vec<u32>& to = f.blocks[b].succs;
    bool enters = act[b] && !any(preds[b]), leaves = false;
    for (u32 k = 0; k < to.n; k++) {
      if (act[b] == act[to[k]] || (act[to[k]] && !any(preds[to[k]])))
        continue;
      if (act[b] && to.n == 1) {
        leaves = true;
        if (lastJump(f, T, b) < 0)
          return false;
        continue;
      }
      split.push(Edge{b, to[k]});
      // a jump to the block itself, not through a table
      bool found = false, twice = false;
      for (const MInst& m : f.blocks[b].insts)
        found |= !(m.flags & MF_DBG) && blockJump(T, m) && m.sym == to[k];
      for (u32 j = 0; j < k; j++)
        twice |= to[j] == to[k];
      if (!found || twice)
        return false;
    }
    if (act[b])
      at[b] = enters ? leaves ? FA_PASS : FA_SAVE : leaves ? FA_LEAVE
                                                           : FA_IN;
  }
  if (split.n && jb < 0)
    return false;
  for (const Edge& e : split) {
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
    at.push(act[e.from] ? FA_LEAVE : FA_SAVE);
  }
  return true;
}

void savedBlocks(const MFunc& f, const Vec<u8>& need, Vec<u8>& at) {
  Vec<i32> idom;
  Vec<u32> domIn, domOut;
  blockDominators(f, idom);
  blockDomTour(idom, domIn, domOut);
  u32 s = savePoint(f, idom, need, &domIn, &domOut);
  at.clear();
  for (u32 b = 0; b < f.blocks.n; b++)
    at.push(idom[b] < 0 ? FA_NONE : b == s                            ? FA_SAVE
                                : blockDominates(domIn, domOut, s, b) ? FA_IN
                                                                      : FA_OUT);
}

void insertFrame(MFunc& f, Target& T, const Vec<MInst>& pro, const Vec<MInst>& epi, u16 retOp, u16 tailOp,
                 const Vec<u8>& need, u16 jmpOp) {
  Vec<u8> at;
  if (!frameBlocks(f, T, need, at))
    savedBlocks(f, need, at);
  u32 nb = f.blocks.n, line = f.line, file = f.file;
  for (u32 b = 0; b < nb; b++) {
    MBlock& e = f.blocks[b];
    if (frameEnters(at[b])) {
      u32 bline = line, bfile = file;
      if (b)
        for (MInst& m : e.insts)
          if (!(m.flags & MF_DBG) && m.line) {
            bline = m.line;
            bfile = m.file;
            break;
          }
      for (u32 k = 0; k < pro.n; k++) {
        MInst m = pro[k];
        m.line = bline;
        m.file = bfile;
        e.insts.insert((b ? 0 : 1) + k, m);
      }
    }
    if (frameLeaves(at[b])) {
      u32 j = (u32)lastJump(f, T, b);
      u32 jline = e.insts[j].line, jfile = e.insts[j].file;
      for (u32 k = 0; k < epi.n; k++) {
        MInst m = epi[k];
        m.line = jline;
        m.file = jfile;
        e.insts.insert(j + k, m);
      }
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
  if (jmpOp && epi.n >= 3) {
    u32 nPlainRets = 0;
    for (u32 b = 0; b < nb; b++)
      if (at[b] != FA_OUT && at[b] != FA_NONE && isPlainRetBlock(f.blocks[b]) != ~0u)
        nPlainRets++;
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
      MInst rm = mP(retOp);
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
    if (u32 ri = sharedEpi != ~0u ? isPlainRetBlock(mb) : ~0u; ri != ~0u) {
      MInst& m = mb.insts[ri];
      u32 rline = m.line, rfile = m.file;
      m = mP(jmpOp);
      m.sym = sharedEpi;
      m.line = rline;
      m.file = rfile;
      mb.succs.push(sharedEpi);
      continue;
    }
    for (u32 k = 0; k < mb.insts.n; k++) {
      if ((mb.insts[k].op != retOp && mb.insts[k].op != tailOp) || (mb.insts[k].flags & MF_DBG))
        continue;
      if (!epi.n)
        continue;
      u32 rline = mb.insts[k].line, rfile = mb.insts[k].file;
      mb.insts[k].cfi |= CFI_RESTATE;
      for (u32 j = 0; j < epi.n; j++) {
        MInst m = epi[j];
        m.line = rline;
        m.file = rfile;
        if (!j)
          m.cfi |= CFI_REMEMBER;
        mb.insts.insert(k + j, m);
      }
      k += epi.n;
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
  Vec<u32> uses, defs;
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
  auto slots = [&]() { off = ::placeSlots(f, off); };
  auto placeSaved = [&]() {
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
  bool leaf = spec.leafZero && !f.hasCalls && !f.slots.n && !res.saved.n;
  i64 F = leaf ? 0 : alignUp(off, spec.frameAlign);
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
  markCfiDef(pushI(pro, ops.addi, ops.sp, ops.sp, -F), F);
  if (res.raOff >= 0)
    markCfiSave(pushS(pro, ops.stRa, ops.sp, ops.ra, res.raOff), dw(ops.ra), res.raOff - F);
  for (auto& s : res.saved) {
    pushS(pro, ri.cls[s.first] == RC_FP ? ops.stFp : ops.stInt, ops.sp, s.first, s.second);
    savedCfi(pro, s.first, dw(s.first), s.second - F, true);
  }
  for (u32 k = 0; proTail && k < proTail->n; k++)
    pro.push((*proTail)[k]);
  for (u32 k = 0; epiHead && k < epiHead->n; k++)
    epi.push((*epiHead)[k]);
  for (auto& s : res.saved) {
    pushI(epi, ri.cls[s.first] == RC_FP ? ops.ldFp : ops.ldInt, s.first, ops.sp, s.second);
    savedCfi(epi, s.first, dw(s.first), 0, false);
  }
  if (res.raOff >= 0)
    markCfiRestore(pushI(epi, ops.ldRa, ops.ra, ops.sp, res.raOff), dw(ops.ra));
  markCfiDef(pushI(epi, ops.addi, ops.sp, ops.sp, F), 0);
  insertFrame(f, *this, pro, epi, ops.retOp, ops.tailOp, res.need);
}
