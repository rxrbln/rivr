// rivr - prologue and epilogue insertion with call frame information
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/target.h"

// CFI annotations of frame instructions, see CfiFlag
inline MInst cfiDef(MInst m, i64 cfaOffset) { m.cfi |= CFI_DEF; m.coff = (i32)cfaOffset; return m; }
inline MInst cfiSave(MInst m, u32 dwarfReg, i64 cfaOffset) {
  m.cfi |= CFI_SAVE;
  m.creg = (u16)dwarfReg;
  m.coff = (i32)cfaOffset;
  return m;
}
inline MInst cfiRestore(MInst m, u32 dwarfReg) { m.cfi |= CFI_RESTORE; m.creg = (u16)dwarfReg; return m; }

// The prologue goes after P_ENTRY at the function's line, an epilogue from
// epilogue(Vec<MInst>&) before every return at the return's line. Each
// epilogue remembers the body state and the return restores it, so code
// after an early return unwinds like the body.
template<class F> void insertFrame(MFunc& f, Vec<MInst>& pro, u16 retOp, F epilogue) {
  for (MInst& m : pro) { m.line = f.line; m.file = f.file; }
  MBlock& e = f.blocks[0];
  for (u32 k = 0; k < pro.n; k++) e.insts.insert(1 + k, pro[k]);
  for (MBlock& b : f.blocks)
    for (u32 k = 0; k < b.insts.n; k++) {
      if (b.insts[k].op != retOp) continue;
      Vec<MInst> epi;
      epilogue(epi);
      if (!epi.n) continue;
      for (MInst& m : epi) { m.line = b.insts[k].line; m.file = b.insts[k].file; }
      epi[0].cfi |= CFI_REMEMBER;
      b.insts[k].cfi |= CFI_RESTATE;
      for (u32 j = 0; j < epi.n; j++) b.insts.insert(k + j, epi[j]);
      k += epi.n;
    }
}
