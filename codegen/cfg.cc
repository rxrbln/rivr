// rivr - machine CFG, dominators, natural loops and backward liveness
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/cfg.h"

void blockPreds(const MFunc& f, Vec<Vec<u32>>& preds) {
  preds.clear();
  preds.resize(f.blocks.n);
  for (u32 b = 0; b < f.blocks.n; b++)
    for (u32 s : f.blocks[b].succs)
      preds[s].push(b);
}

void blockDominators(const MFunc& f, Vec<i32>& idom, Vec<i32>* place) {
  u32 n = f.blocks.n;
  Vec<u32> rpo, order, stack, next;
  Vec<i32> pos;
  pos.resize(n);
  pos.fill(-1);
  next.resize(n);
  next.fill(0);
  stack.push(0);
  pos[0] = 0;
  // postorder by an explicit stack, then reversed
  while (stack.n) {
    u32 b = stack.back();
    if (next[b] < f.blocks[b].succs.n) {
      u32 s = f.blocks[b].succs[next[b]++];
      if (pos[s] < 0) {
        pos[s] = 0;
        stack.push(s);
      }
      continue;
    }
    order.push(b);
    stack.pop();
  }
  for (u32 k = order.n; k-- > 0;)
    rpo.push(order[k]);
  pos.fill(-1);
  for (u32 k = 0; k < rpo.n; k++)
    pos[rpo[k]] = (i32)k;
  Vec<Vec<u32>> preds;
  blockPreds(f, preds);
  idom.resize(n);
  idom.fill(-1);
  idom[0] = 0;
  for (bool again = true; again;) {
    again = false;
    for (u32 k = 1; k < rpo.n; k++) {
      u32 b = rpo[k];
      i32 nd = -1;
      for (u32 p : preds[b]) {
        if (idom[p] < 0)
          continue;
        if (nd < 0) {
          nd = (i32)p;
          continue;
        }
        i32 x = (i32)p, y = nd;
        while (x != y) {
          while (pos[x] > pos[y])
            x = idom[x];
          while (pos[y] > pos[x])
            y = idom[y];
        }
        nd = x;
      }
      if (nd >= 0 && idom[b] != nd) {
        idom[b] = nd;
        again = true;
      }
    }
  }
  if (place)
    *place = std::move(pos);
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

void naturalLoops(const Vec<i32>& idom, const Vec<Vec<u32>>& preds, Vec<Vec<u32>>& loops) {
  u32 nb = preds.n;
  Vec<u32> mark, work;
  mark.resize(nb);
  mark.fill(nb);
  for (u32 h = 0; h < nb; h++) {
    for (u32 p : preds[h])
      if (blockDominates(idom, h, p))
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
        if (mark[p] != h && idom[p] >= 0)
          work.push(p);
    }
  }
}

void loopDepth(const MFunc& f, Vec<u32>& depth) {
  u32 nb = f.blocks.n;
  depth.resize(nb);
  depth.fill(0);
  if (!nb)
    return;
  Vec<Vec<u32>> preds;
  blockPreds(f, preds);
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
  const u32 NONE = UINT32_MAX;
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

void solveLiveness(const MFunc& f, u32 W, const Vec<u64>& gen, const Vec<u64>& kill, Vec<u64>& liveIn, Vec<u64>* liveOut) {
  u32 nb = f.blocks.n;
  liveIn.resize(nb * W);
  liveIn.fill(0);
  if (liveOut) {
    liveOut->resize(nb * W);
    liveOut->fill(0);
  }
  if (!W || !nb)
    return;
  Vec<Vec<u32>> preds;
  blockPreds(f, preds);
  u32 dw = (nb + 63) / 64;
  Vec<u64> dirty;
  dirty.resize(dw);
  dirty.fill(~0ull);
  if (nb & 63)
    dirty[dw - 1] = (1ull << (nb & 63)) - 1;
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
      u64* in = liveIn.p + b * W;
      bool changed = false;
      if (liveOut) {
        u64* out = liveOut->p + b * W;
        for (u32 s : f.blocks[b].succs)
          for (u32 w = 0; w < W; w++)
            out[w] |= liveIn[s * W + w];
        for (u32 w = 0; w < W; w++) {
          u64 v = g[w] | (out[w] & ~k[w]);
          if (v != in[w]) {
            in[w] = v;
            changed = true;
          }
        }
      } else {
        for (u32 w = 0; w < W; w++) {
          u64 out = 0;
          for (u32 s : f.blocks[b].succs)
            out |= liveIn[s * W + w];
          u64 v = g[w] | (out & ~k[w]);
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
}

void vregLiveness(MFunc& f, Target& T, Vec<u64>& liveIn, Vec<u64>* liveOut) {
  u32 nb = f.blocks.n, nv = f.nvregs - VREG0, W = (nv + 63) / 64;
  Vec<u64> gen, kill;
  gen.resize(nb * W);
  gen.fill(0);
  kill.resize(nb * W);
  kill.fill(0);
  Vec<u32> uses, defs;
  bool clob = false;
  for (u32 b = 0; b < nb; b++) {
    u64 *g = gen.p + b * W, *k = kill.p + b * W;
    for (MInst& m : f.blocks[b].insts) {
      if (m.flags & MF_DBG)
        continue;
      uses.clear();
      defs.clear();
      instOperands(T, f, m, uses, defs, clob);
      for (u32 u : uses)
        if (isVreg(u)) {
          u32 x = u - VREG0;
          if (!(k[x >> 6] >> (x & 63) & 1))
            g[x >> 6] |= 1ull << (x & 63);
        }
      for (u32 d : defs)
        if (isVreg(d)) {
          u32 x = d - VREG0;
          k[x >> 6] |= 1ull << (x & 63);
        }
    }
  }
  solveLiveness(f, W, gen, kill, liveIn, liveOut);
}
