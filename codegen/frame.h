// rivr - prologue and epilogue insertion with call frame information
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/cfg.h"

// CFI annotations of frame instructions, see CfiFlag
void markCfiDef(MInst& m, i64 cfaOffset);
void markCfiSave(MInst& m, u32 dwarfReg, i64 cfaOffset);
void markCfiReg(MInst& m, u32 dwarfReg, u32 reg);
void markCfiCfaReg(MInst& m, u32 dwarfReg, i64 cfaOffset);
void markCfiRestore(MInst& m, u32 dwarfReg);
void pushCfi(Vec<MInst>& out, u16 op, u32 dwarfReg, i64 cfaOffset, bool save);

// Shrink-wrapping (Chow, "Minimizing register usage penalty at procedure
// calls", PLDI 1988; LLVM's ShrinkWrap): a part of the frame the blocks
// marked in need use is saved in their nearest common dominator and
// restored before the returns it dominates, when no path leaves its
// region and enters it again (every block it reaches is one it dominates)
// and it lies in no loop, else in the first of its dominators that holds
// this, at worst the entry.
u32 savePoint(const MFunc& f, const Vec<i32>& idom, const Vec<u8>& need, const Vec<u32>* domIn = nullptr,
              const Vec<u32>* domOut = nullptr);

// Or in several places: the frame is there in the blocks of need, in those
// between them (so no path, and no loop, saves twice) and where all ways lead
// into or come out of it; saved on the edges into these blocks and restored on
// those out of them, critical ones split (Lupo and Wilken, "Post Register
// Allocation Spill Code Optimization", CGO 2006). Each block's FrameAt; false:
// from the entry, or edges that cannot be split
bool frameBlocks(MFunc& f, Target& T, const Vec<u8>& need, Vec<u8>& at);

// whether frameBlocks applies to f at all
bool edgeFrames(const MFunc& f, const Target& T);

// the last instruction of b if it is only a jump to another block, -1 else
i32 lastJump(const MFunc& f, Target& T, u32 b);

// A register is saved apart where that runs at most this much of the saves
// with the frame, by the estimated frequencies (which are no measurements)
constexpr double APART_PAYS = 0.5;

// Callee-saved registers saved apart from the frame: each around the region
// of the blocks that refer to it (frameBlocks by register; Chow, PLDI 1988)
struct SavePlan {
  Vec<u8> at;                     // each block's FrameAt
  Vec<u32> apart;                 // the registers saved apart
  Vec<RegSet> act, enter, leave;  // by block: those saved in it, saved at its start, restored at its end
};

// a register's store into the frame and its load, with their CFI
struct RegSave {
  static constexpr bool relocatable = true;
  u32 reg;
  Vec<MInst> save, restore;
};

// the same for need's region where registers are saved apart, as planFrame
// chooses it (need may grow); false: no better than at the entry
bool apartBlocks(MFunc& f, Target& T, Vec<u8>& need, Vec<u8>& at);

// the frame's blocks (frameBlocks, else savedBlocks) and of regs those to save apart
void planFrame(MFunc& f, Target& T, const Vec<u8>& need, const RegSet& regs, SavePlan& p);

// each block's estimated frequency: of its edges' weights, 8^depth without
void blockFreqs(const MFunc& f, const Vec<u32>& depth, Vec<double>& bfreq);

// the same for one save point
void savedBlocks(const MFunc& f, const Vec<u8>& need, Vec<u8>& at);

// The blocks that need the frame: accesses to its slots and the stack
// arguments, calls, writes of the return address register, and every use
// of the stack pointer or of a register it saves (regs), implicit operands
// included; debug markers do not count
void frameNeed(MFunc& f, Target& T, const RegSet& regs, Vec<u8>& need, bool stopOnEntry = false);

// With alloca sp moves: frame slots and stack arguments are addressed from
// fp (their base operand r[nd]), which holds sp after the prologue
void framePointer(MFunc& f, u32 sp, u32 fp);

// stack slot placement from off (smallFirst: 0 order, 1 <=8 first, 2 <=8
// then <=16 first, SLOTS_BY_USE by references per byte for short
// displacements; slots sized at run time are not placed), its end; size check
constexpr u32 SLOTS_BY_USE = ~0u;
i64 placeSlots(MFunc& f, i64 off, u32 smallFirst = 0);
void checkFrameSize(const MFunc& f, i64 F, i64 maxFrame = INT32_MAX - 0x10000);

// Resolve MF_FRAME and MF_INARG immediate offsets and mask instruction flags
void patchFrame(MFunc& f, i64 inargOff, u32 keepFlags);

// The prologue goes to the start of the blocks that enter the frame
// (frameBlocks, else the save point of the blocks in need; after P_ENTRY at
// the function's line in the entry), epi before the jump of those that leave
// it, before every return in it, at the return's line, and before every
// sibling call's jump (tailOp). Epilogues of returns remember the body state
// and the return restores it, so code after an early return unwinds like the
// body; blocks laid out across the frame switch the CFI state (MFunc::frameAt).
void insertFrame(MFunc& f, Target& T, const Vec<MInst>& pro, const Vec<MInst>& epi, u16 retOp, u16 tailOp,
                 const Vec<u8>& need, u16 jmpOp = 0);
// the same for a plan, with the saves of its registers
void insertFrame(MFunc& f, Target& T, const Vec<MInst>& pro, const Vec<MInst>& epi, u16 retOp, u16 tailOp, SavePlan& p,
                 const Vec<RegSave>& saves, u16 jmpOp = 0);

enum FrameOrder : u8 {
  FO_SLOTS_SAVED_RA,
  FO_SAVED_RA_SLOTS,
  FO_RA_SAVED_SLOTS,
};

struct FrameSpec {
  u32 sp = 0;
  u32 nPhys = NPHYS;
  u32 outAlign = 8;
  i64 baseOff = 0;
  u32 intSize = 8;
  u32 fpSize = 8;
  u32 vecSize = 16;
  u32 raSize = 8;
  u32 frameAlign = 16;
  i64 maxFrame = INT32_MAX - 0x10000;
  u32 keepFlags = MF_HERE | MF_DBG | MF_DATA;
  u8 order = FO_SLOTS_SAVED_RA;
  bool leafZero = false;
  bool patch = true;
};

struct FrameResult {
  i64 F = 0;
  i64 raOff = -1;
  Vec<Pair<u32, i64>> saved;
  Vec<u8> need;
};

struct StdFrameOps {
  u16 addi = 0;
  u16 stInt = 0, ldInt = 0;
  u16 stFp = 0, ldFp = 0;
  u16 stRa = 0, ldRa = 0;
  u16 retOp = 0, tailOp = 0;
  u32 sp = 0, ra = 0;
  bool useDwarfReg = true;
};
