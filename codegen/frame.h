// rivr - prologue and epilogue insertion with call frame information
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/target.h"

// CFI annotations of frame instructions, see CfiFlag
inline MInst cfiDef(MInst m, i64 cfaOffset) {
  m.cfi |= CFI_DEF;
  m.coff = (i32)cfaOffset;
  return m;
}
inline MInst cfiSave(MInst m, u32 dwarfReg, i64 cfaOffset) {
  m.cfi |= CFI_SAVE;
  m.creg = (u16)dwarfReg;
  m.coff = (i32)cfaOffset;
  return m;
}
inline MInst cfiReg(MInst m, u32 dwarfReg, u32 reg) {
  m.cfi |= CFI_REG;
  m.creg = (u16)dwarfReg;
  m.coff = (i32)reg;
  return m;
}
inline MInst cfiRestore(MInst m, u32 dwarfReg) {
  m.cfi |= CFI_RESTORE;
  m.creg = (u16)dwarfReg;
  return m;
}

// the predecessors of each block
inline void blockPreds(const MFunc& f, Vec<Vec<u32>>& preds) {
  preds.clear();
  preds.resize(f.blocks.n);
  for (u32 b = 0; b < f.blocks.n; b++)
    for (u32 s : f.blocks[b].succs)
      preds[s].push(b);
}

// Shrink-wrapping (Chow, "Minimizing register usage penalty at procedure
// calls", PLDI 1988; LLVM's ShrinkWrap): a part of the frame the blocks
// marked in need use is saved in their nearest common dominator and
// restored before the returns it dominates, when no path leaves its
// region and enters it again (every block it reaches is one it dominates)
// and it lies in no loop, else in the first of its dominators that holds
// this, at worst the entry. idom: immediate dominators; place: the blocks'
// places in reverse postorder (-1: unreachable)
inline void blockDominators(const MFunc& f, Vec<i32>& idom, Vec<i32>* place = nullptr) {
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
inline bool blockDominates(const Vec<i32>& idom, u32 a, u32 b) {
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
// natural loops: per header the blocks reaching a back edge to it (from a
// block it dominates; Muchnick 1997, 7.4), the header first
inline void naturalLoops(const Vec<i32>& idom, const Vec<Vec<u32>>& preds, Vec<Vec<u32>>& loops) {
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

inline u32 savePoint(const MFunc& f, const Vec<i32>& idom, const Vec<u8>& need) {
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
    while (!blockDominates(idom, x, b))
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
  anc.resize(n);
  anc.fill(-1);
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

// The blocks that need the frame: accesses to its slots and the stack
// arguments, calls, writes of the return address register, and every use
// of the stack pointer or of a register it saves (regs), implicit operands
// included; debug markers do not count
inline void frameNeed(MFunc& f, Target& T, const RegSet& regs, Vec<u8>& need) {
  need.resize(f.blocks.n);
  need.fill(0);
  Vec<u32> uses, defs;
  for (u32 b = 0; b < f.blocks.n; b++)
    for (const MInst& m : f.blocks[b].insts) {
      if (m.flags & MF_DBG)
        continue;
      bool clob = false;
      uses.clear();
      defs.clear();
      T.operands(m, uses, defs, clob);
      bool n = clob || (m.flags & (MF_FRAME | MF_INARG)) || T.writesRA(m);
      for (u32 r : uses)
        n |= regs.has(r);
      for (u32 r : defs)
        n |= regs.has(r);
      if (n) {
        need[b] = 1;
        break;
      }
    }
}

// The prologue goes into the save point of the blocks in need (after
// P_ENTRY at the function's line in the entry), an epilogue from
// epilogue(Vec<MInst>&) before every return it dominates, at the return's
// line, and before every sibling call's jump (tailOp). Each epilogue
// remembers the body state and the return restores it, so code after an
// early return unwinds like the body; blocks laid out across the frame's
// region switch the CFI state (MFunc::frameAt).
template <class F>
void insertFrame(MFunc& f, Vec<MInst>& pro, u16 retOp, u16 tailOp, const Vec<u8>& need, F epilogue) {
  Vec<i32> idom;
  blockDominators(f, idom);
  u32 s = savePoint(f, idom, need), nb = f.blocks.n;
  MBlock& e = f.blocks[s];
  u32 line = f.line, file = f.file;
  if (s)
    for (MInst& m : e.insts)
      if (!(m.flags & MF_DBG) && m.line) {
        line = m.line;
        file = m.file;
        break;
      }
  for (MInst& m : pro) {
    m.line = line;
    m.file = file;
  }
  for (u32 k = 0; k < pro.n; k++)
    e.insts.insert((s ? 0 : 1) + k, pro[k]);
  Vec<MInst> epi;
  for (u32 b = 0; b < nb; b++) {
    MBlock& mb = f.blocks[b];
    if (!blockDominates(idom, s, b))
      continue;
    for (u32 k = 0; k < mb.insts.n; k++) {
      if ((mb.insts[k].op != retOp && mb.insts[k].op != tailOp) || (mb.insts[k].flags & MF_DBG))
        continue;
      epi.clear();
      epilogue(epi);
      if (!epi.n)
        continue;
      for (MInst& m : epi) {
        m.line = mb.insts[k].line;
        m.file = mb.insts[k].file;
      }
      epi[0].cfi |= CFI_REMEMBER;
      mb.insts[k].cfi |= CFI_RESTATE;
      for (u32 j = 0; j < epi.n; j++)
        mb.insts.insert(k + j, epi[j]);
      k += epi.n;
    }
  }
  f.frameAt.clear();
  f.cfiBody.clear();
  f.cfiEntry.clear();
  if (!s)
    return;
  for (u32 b = 0; b < nb; b++)
    f.frameAt.push(idom[b] < 0 ? FA_NONE : b == s                   ? FA_SAVE
                                       : blockDominates(idom, s, b) ? FA_IN
                                                                    : FA_OUT);
  // the events from the entry state to the body's and back
  auto events = [](const Vec<MInst>& seq, Vec<CfiEvent>& out) {
    for (const MInst& m : seq) {
      if (m.cfi & CFI_DEF)
        out.push(CfiEvent{0, CFI_DEF, 0, m.coff});
      if (m.cfi & CFI_SAVE)
        out.push(CfiEvent{0, CFI_SAVE, m.creg, m.coff});
      if (m.cfi & CFI_RESTORE)
        out.push(CfiEvent{0, CFI_RESTORE, m.creg, 0});
    }
  };
  events(pro, f.cfiBody);
  epi.clear();
  epilogue(epi);
  events(epi, f.cfiEntry);
}
template <class F>
void insertFrame(MFunc& f, Vec<MInst>& pro, u16 retOp, const Vec<u8>& need, F epilogue) {
  insertFrame(f, pro, retOp, retOp, need, epilogue);
}
