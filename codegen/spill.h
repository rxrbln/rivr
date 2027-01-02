// rivr - spill code after the register allocation
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/mir.h"

struct Target;

// the spill slot (from first on) m accesses, -1 for none
i32 slotOf(const MFunc& f, const MInst& m, u32 first);

// m is a spill load of r[0], or a spill store of the register returned (-1: none),
// not an instruction with a memory operand folded from a slot
inline bool isSpillLoad(const MInst& m) { return (m.flags & MF_SPILL) && m.nd; }
inline i32 spillStoreReg(const MInst& m) { return (m.flags & MF_SPILL) && !m.nd ? (i32)m.r[m.nu - 1] : -1; }

// slots copied into each other, and with many of them any that are not live
// at once, become one
void coalesceSlots(MFunc& f, Target& T, u32 first);

// removes the spill code, across blocks, that moves a value to where it is
// on all paths, and what no path reads
void cleanSpills(MFunc& f, Target& T, u32 first);

// with MFunc::zero: registers that calls keep and slots do not hold a value after its end
// while the function calls others
void clearStale(MFunc& f, Target& T, u32 first);

// load r, [s]; op r, r, x; store [s], r with r dead after it becomes
// op [s], x where the target has it (Target::foldSpill)
void fuseSpills(MFunc& f, Target& T, u32 first);
