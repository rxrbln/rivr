// rivr - machine CFG, dominators, natural loops and backward liveness
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "comp/util.h"

struct Target;
struct MFunc;

// The predecessors of each block, one entry per edge, ascending
struct Preds {
  struct List {
    const u32* p;
    u32 n;
    const u32* begin() const { return p; }
    const u32* end() const { return p + n; }
    u32 operator[](u32 k) const { return p[k]; }
  };
  Vec<u32> off, data;
  List operator[](u32 b) const { return List{data.p + off[b], off[b + 1] - off[b]}; }
};

// The dominator tree: immediate dominators (-1: unreachable), the reachable
// blocks in reverse postorder and each block's place there (-1), the tree's
// intervals (graphIntervals)
struct DomTree {
  Vec<i32> idom, place;
  Vec<u32> rpo, in, out;
  bool has(u32 b) const { return idom[b] >= 0; }
  bool dominates(u32 a, u32 b) const { return in[a] && in[a] <= in[b] && in[b] < out[a]; }
  // the nearest common dominator
  u32 common(u32 a, u32 b) const {
    while (!dominates(a, b))
      a = (u32)idom[a];
    return a;
  }
};

// per block its loop nesting depth, from the natural loops of retreating
// edges, and its execution frequency from the edges' weights, else 8^depth
struct Freqs {
  Vec<u32> depth;
  Vec<double> freq;
};

// the vregs live into and out of each block, ascending (sparse: dense sets of
// blocks x vregs take gigabytes in long functions)
struct LiveSets {
  Vec<u32> inOff, in, outOff, out;
  bool liveIn(u32 b, u32 x) const;
  // every vreg x is now to[x]
  void rename(const Vec<u32>& to);
};

struct LoopExit {
  u32 b, target;
  bool atStart;
};

// an edge out of a loop to block to and the place of code on it, none on a critical one
struct ExitEdge {
  LoopExit at;
  u32 to;
  bool critical;
};

// the natural loops' nesting, dedicated preheaders and exits
struct LoopNest {
  const Vec<u32>* body = nullptr;  // naturalLoops: by loop its blocks, the header first
  u32 n = 0, W = 0;
  Vec<u64> in;      // body bits, W words per loop
  Vec<i32> inner;   // by block: its innermost loop, -1 none
  Vec<i32> parent;  // by loop: the loop around it, -1 none
  Vec<i32> pre;     // by loop: its preheader, the only block outside before the header and jumping to it, -1 none
  Vec<Vec<ExitEdge>> exits;
  bool has(u32 l, u32 b) const { return in[l * W + b / 64] >> (b % 64) & 1; }
};

// The analyses of a function, each computed where first asked for and kept
// until its blocks (MFunc::cfgChanged) or, liveness, its instructions change
// (MFunc::codeChanged). MFunc::verify computes a kept one again and compares.
struct Analyses {
  enum Part : u8 { PREDS = 1,
                   DOMS = 2,
                   LOOPS = 4,
                   FREQS = 8,
                   LIVE = 16,
                   NEST = 32 };
  u8 valid = 0;
  Preds preds;
  DomTree doms;
  Vec<Vec<u32>> loops;
  Freqs freqs;
  LiveSets live;
  LoopNest nest;
};

const Preds& blockPreds(const MFunc& f);
const DomTree& blockDominators(const MFunc& f);
const Freqs& blockFreqs(const MFunc& f);
const LiveSets& vregLiveness(const MFunc& f, Target& T);

// natural loops: per header the blocks reaching a back edge to it (from a
// block it dominates; Muchnick 1997, 7.4), the header first
const Vec<Vec<u32>>& naturalLoops(const MFunc& f);

const LoopNest& loopNest(const MFunc& f, Target& T);

// the index of block p's jump to h, -1 if it ends otherwise
i32 jumpAt(const MFunc& f, Target& T, u32 p, u32 h);

// backward bitset liveness fixpoint over per-block gen/kill (W 64-bit words per block)
void solveLiveness(const MFunc& f, u32 W, const Vec<u64>& gen, const Vec<u64>& kill, Vec<u64>& liveIn, Vec<u64>* liveOut = nullptr);
