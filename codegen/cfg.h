// rivr - machine CFG, dominators, natural loops and backward liveness
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/target.h"

// the predecessors of each block
void blockPreds(const MFunc& f, Vec<Vec<u32>>& preds);

// immediate dominators; place: the blocks' places in reverse postorder (-1: unreachable)
void blockDominators(const MFunc& f, Vec<i32>& idom, Vec<i32>* place = nullptr);

bool blockDominates(const Vec<i32>& idom, u32 a, u32 b);

// natural loops: per header the blocks reaching a back edge to it (from a
// block it dominates; Muchnick 1997, 7.4), the header first
void naturalLoops(const Vec<i32>& idom, const Vec<Vec<u32>>& preds, Vec<Vec<u32>>& loops);

// loop nesting depth of each block, from the natural loops of retreating edges
void loopDepth(const MFunc& f, Vec<u32>& depth);

// backward bitset liveness fixpoint over per-block gen/kill (W 64-bit words per block)
void solveLiveness(const MFunc& f, u32 W, const Vec<u64>& gen, const Vec<u64>& kill, Vec<u64>& liveIn, Vec<u64>* liveOut = nullptr);

// vreg liveness across f's blocks (one pass for gen/kill, then solveLiveness)
void vregLiveness(MFunc& f, Target& T, Vec<u64>& liveIn, Vec<u64>* liveOut = nullptr);
