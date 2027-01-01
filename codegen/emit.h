// rivr - target independent machine code emission driver
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/mir.h"

struct Target;

// ways a transfer's delay slot may be filled (codegen/delay.cc): from
// before it, by a copy of its target's first instruction (a conditional
// branch needs its annulling form), from the fall-through (conditional);
// FILL_TAKEN: the target's copy only where the branch is predicted taken
// (loop heuristics, else backward), its annulling form costing where it is
// not; FILL_ALWAYS: a conditional branch whose slot always runs, the
// target's copy harmless on the fall-through
enum FillWay : u8 { FILL_BEFORE = 1,
                    FILL_TARGET = 2,
                    FILL_FALL = 4,
                    FILL_TAKEN = 8,
                    FILL_ALWAYS = 16 };

// an instruction as the delay slot filler sees it
struct DsInfo {
  Vec<u32> uses, defs;   // registers, implicit ones (condition codes) as pseudo registers below NPHYS
  bool barrier = false;  // transfers, calls, system calls: nothing moves across it
  bool call = false;     // a call or system call: execution comes back after it (and its slot)
  bool load = false, store = false;
  bool slot = false;  // may sit in a slot (no transfer, not PC-relative); one word is checked by encoding
  bool spec = false;  // may run on a path that did not run it: no store, cannot trap
};

// Branch relaxation by encoding: every instruction is sized by encoding it
// into a scratch buffer, branches start short and only ever grow.
struct Emitter {
  MFunc& f;
  Obj& o;
  Vec<MInst*> list;
  Vec<u32> off, size, boff, pad;
  Vec<u8> reaches;  // per instruction, as relax() chose
  Vec<u8>* buf = nullptr;
  Vec<Reloc>* rel = nullptr;
  u32 base = 0;
  u32 behindCall = 0;  // bytes the instruction encoded last has behind its call (where the callee returns to)
  // linker relaxation (shrink: the function may have shortened pairs, by
  // words): code before placed, and from where a loop's padding stands to its
  // head (fixed), keeps its size; loops after such code align again (mark)
  bool shrink = false;
  u32 placed = 0;
  Vec<Pair<u32, u32>> fixed;
  bool be;

  Emitter(MFunc& fn, Obj& ob, bool bigEndian = false);
  virtual ~Emitter();

  virtual bool isJump(const MInst& m) = 0;
  virtual bool isCondBr(const MInst& m) = 0;
  virtual void invert(MInst& m) = 0;
  virtual bool invertible(const MInst& m) { return true; }
  virtual u8 relax(const MInst& m, i64 dist) = 0;  // the reach (branch form) a distance needs, 0 the shortest
  virtual void encode(const MInst& m, u8 reach, i64 here) = 0;
  virtual u32 funcAlign() { return 4; }
  virtual u32 codeAlign() { return 4; }  // what instructions need
  virtual u8 padByte() { return 0; }
  // the alignment of a function with loop heads, and the bytes before one at
  // a multiple of align, emitted by leadIn (linker relaxation)
  virtual u32 loopFuncAlign(u32 align) { return align; }
  virtual bool isPair(const MInst& m) { return false; }
  virtual void alignMark(u32 bytes) {}
  bool movable(u32 here) const {
    for (const Pair<u32, u32>& r : fixed)
      if (here >= r.first && here < r.second)
        return false;
    return shrink && here >= placed;
  }
  virtual u32 lead(u32 align) { return (align - o.text.n % align) % align; }
  virtual void leadIn(u32 bytes, u32 align) {
    for (; bytes; bytes--)
      o.text.push(padByte());
  }
  // loop heads (a natural loop's first block in the layout) start at a
  // multiple of loopAlign() when that takes at most loopPad() bytes of
  // nops(), which run once where the loop is entered by falling into it
  virtual u32 loopAlign() { return 0; }
  // an innermost loop of at most loopLine() bytes that would cross a
  // multiple of it starts at the next one (fetch lines; 0: none)
  virtual u32 loopLine() { return 0; }
  // max instructions packed into one loopLine() op-cache window (0: unlimited)
  virtual u32 loopLineOps() { return 0; }
  virtual u32 loopPad() { return 0; }
  // of it at most this where no place before the loop takes the padding and entering runs it
  virtual u32 fallPad() { return ~0u; }
  // a block only jumps reach starts at a multiple of this where that takes at
  // most jumpPad() bytes nobody runs, else of its half (0: none)
  virtual u32 jumpAlign() { return 0; }
  virtual u32 jumpPad() { return 0; }
  // a block that must start at a multiple of this (0: none), whatever the padding costs
  virtual u32 blockAlign(u32 b) { return 0; }
  virtual void nops(u32 bytes) { (void)bytes; }
  // a jump table entry (OP_TABLE imm 1) of the absolute address of the
  // function's code at off
  virtual void tableAbs(u32 off) { fatal("internal: no absolute jump tables"); }
  virtual u32 tableAbsSize() { return o.ir && o.ir->wordBits == 64 ? 8 : 4; }
  // delay slots: the FillWay set of transfer m (0: none to fill), m as the
  // filler sees it, the registers transfer m reads and writes before its
  // slot runs (condition, link register), and the instructions needed
  // between a and b that the hardware does not interlock (a or b null: any
  // instruction), at most hazardWindow()
  virtual u8 delaySlot(const MInst& m) { return 0; }
  virtual void dsInfo(const MInst& m, DsInfo& d) {}
  virtual void dsEarly(const MInst& m, Vec<u32>& uses, Vec<u32>& defs) {}
  // the bytes a load or store accesses (0 unknown) and the stack pointer's
  // bias: a load runs speculatively in a delay slot only where aligned
  virtual u32 memBytes(const MInst& m) { return 0; }
  virtual i64 stackBias() { return 0; }
  // base register increment r += d, and adjusting a load/store's displacement by d
  virtual bool dsBaseAdd(const MInst& m, u32& r, i64& d) { return false; }
  virtual bool dsAdjMem(MInst& m, u32 r, i64 d) { return false; }
  virtual u32 hazard(const MInst* a, const MInst* b) { return 0; }
  virtual u32 hazardWindow() { return 0; }
  virtual u32 slotBytes() { return 4; }
  virtual const RegInfo* regInfo() { return nullptr; }
  // after fallthrough(), before delaySlots() (target hazard padding)
  virtual void beforeDelaySlots() {}
  // after delaySlots(), before the layout: code the target inserts
  // (SuperH literal pools)
  virtual void prepare() {}
  // at the start of every sizing pass and the final emission pass
  virtual void startPass() {}
  // optional leading NOP pad before an MF_PATCH instruction at byte offset addr
  virtual u32 patchAlignPad(u32 addr) {
    (void)addr;
    return 0;
  }
  // true if an instruction's encoded byte length cannot change after sizing round 0
  virtual bool fixedSize(const MInst&) { return false; }

  void b8(u32 v);
  void b16(u32 v);
  void b32(u32 v);
  void b64(u64 v);
  void reloc(u16 kind, u8 skind, u32 sym, i64 addend = 0);
  i64 dest(const MInst& m) { return boff[m.sym] + (m.ds & DS_SKIP ? slotBytes() : 0); }

  // a bound of the function's size: every instruction in its longest form, before
  // the delay slots. Branch islands reach no further than half T.callReach into it
  u64 maxBytes();
  void fallthrough();
  void delaySlots();
  void run();
};

void printMFunc(Target& T, IRModule& M, MFunc& f, FILE* out);

inline bool hasSchedRes(const Vec<u32>& v, u32 r) {
  for (u32 x : v)
    if (x == r)
      return true;
  return false;
}

// Post-RA compare folding driver (ARM, PPC, SPARC, x86): a compare whose
// flags an equal one before it still holds goes, others tryFold may fold into
// an earlier ALU operation of the block. Before tryFold the driver scans the
// compare's flag users up to the next writer: are all of them EQ/NE tests,
// all signed or equality ones.
enum CmpUse : u8 { CU_OTHER,
                   CU_EQNE,
                   CU_SIGNED };
struct CmpFold {
  bool allEqNe = false, allSignedOrEq = false;
  bool scanUses = true;  // classify the flags' users (condUse) for allEqNe and allSignedOrEq
  u32 r0 = 0, r1 = 0;    // the registers compared, tryFold may follow a copy of r0
  // the blocks the flags are live into: compares hold for the only successor
  // too; null: the flags live in one block
  const Vec<u64>* liveIn = nullptr;
  bool setsAlways = false;  // the ALU operations write the flags anyway
  // u reads (1) and writes (2) the flags, -1: as its schedInfo says
  virtual int flagsRW(const MInst& u) { return -1; }
  // u's condition for a compare of swapped operands (set: changed), false: none
  virtual bool swapUse(MInst& u, bool set) { return false; }
  // the condition flags user u tests
  virtual u8 condUse(const MInst& u) { return CU_OTHER; }
  // op ends the compare's flags (calls, system calls, returns)
  virtual bool endsFlags(u16 op) { return false; }
  virtual bool isCmp(const MBlock& mb, u32 k, u32& r0, u32& r1) = 0;
  virtual bool isBarrier(u16 op) = 0;
  // returns 1 if folded (kills k), -1 to stop scanning, 0 to continue
  virtual int tryFold(MBlock& mb, const Vec<u8>& kill, u32 j, u32 k, bool defsFlags) = 0;
};

bool foldCmpZero(Target& t, MFunc& f, u32 flagsRes, CmpFold& cf);

// branch islands for calls of short reach (codegen/emit.cc)
void callIslands(Target& T, Obj& o, bool last, bool now = false);
