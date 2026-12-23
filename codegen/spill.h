// rivr - spill code after the register allocation
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/mir.h"

struct Target;

// the spill slot (from first on) m accesses, -1 for none
i32 slotOf(const MFunc& f, const MInst& m, u32 first);

// m is exactly a spill load of r[0], or a spill store of the register
// returned (-1: none), of any class (classes may share registers)
bool isSpillLoad(Target& T, const MInst& m);
i32 spillStoreReg(Target& T, const MInst& m);

// removes the spill code across blocks that moves a value to where it is:
// redundant on all paths, partially redundant at joins (moved into the
// predecessors that need it, by the blocks' frequencies) and dead
void moveSpills(MFunc& f, Target& T, u32 first, const Vec<double>& freq);

// load r, [s]; op r, r, x; store [s], r with r dead after it becomes
// op [s], x where the target has it (Target::foldSpill)
void fuseSpills(MFunc& f, Target& T, u32 first);
