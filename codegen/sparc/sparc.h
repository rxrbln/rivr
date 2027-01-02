// rivr - SPARC targets: V7 and V8 (32-bit SysV ABI) and V9 (64-bit, stack bias 2047)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/target.h"

namespace sparc {

// integer registers by hardware number; the FPRs as their 16 double
// registers %d0-%d30, F0 + k is %f2k:%f2k+1, a single in the even half
enum Reg : u32 {
  G0 = 0,
  G1 = 1,
  G2 = 2,
  G3 = 3,
  G4 = 4,
  O0 = 8,
  SP = 14,
  O7 = 15,
  L0 = 16,
  I0 = 24,
  FP = 30,
  I7 = 31,
  F0 = 32,
  F14 = 46,
  F15 = 47,
};

// argument and result registers %o0-%o5, argument doubles %d0-%d30 (a bit
// each in the aux of P_ENTRY, P_CALL and P_RET), result doubles %d0-%d14
constexpr u32 ARG_GPRS = 6, ARG_FPRS = 16, RET_FPRS = 8;
// V8: instructions after wr %y before its value may be read
constexpr u32 WRY_DELAY = 3;

// r[0] is the destination, r[1], r[2] the sources; ALU forms with nu 1
// take imm (simm13) as their second operand
enum Op : u16 {
#define OP(op, ...) op,
#include "codegen/sparc/ops.def"
  OP_COUNT
};

// condition: the Bicc/FBfcc code | CC_X (64-bit compare, xcc) | CC_F (fcc0);
// CB_NOP: a CBcond the emitter follows by a nop (a transfer after it)
const u32 CC_X = 0x10, CC_F = 0x20, CB_NOP = 0x40;
enum Cond : u8 { C_NEVER = 0,
                 C_E = 1,
                 C_LE = 2,
                 C_L = 3,
                 C_LEU = 4,
                 C_CS = 5,
                 C_ALWAYS = 8,
                 C_NE = 9,
                 C_G = 10,
                 C_GE = 11,
                 C_GU = 12,
                 C_CC = 13 };
enum FCond : u8 { FC_NE = 1,
                  FC_L = 4,
                  FC_G = 6,
                  FC_UGE = 12,
                  FC_E = 9,
                  FC_GE = 11,
                  FC_LE = 13 };
enum RCond : u8 { RC_Z = 1,
                  RC_LEZ = 2,
                  RC_LZ = 3,
                  RC_NZ = 5,
                  RC_GZ = 6,
                  RC_GEZ = 7 };
const u32 MOV_IMM = 0x100;
// P_FMV flags
const u32 FMV_SINGLE = 1, FMV_ODDSRC = 2, FMV_ODDDST = 4, FMV_MERGE = 8;
// P_RET and P_ENTRY flags
const u32 RET_LEAF = 1, RET_AGG = 2, RET_MV = 4, RET_IMM = 8;
const i64 BIAS64 = 2047;

enum RelKind : u16 { REL_WDISP30,
                     REL_WPLT30,
                     REL_PC22_PC10,  // the last relative one
                     REL_HI22_LO10,
                     REL_H44,
                     REL_HH,
                     REL_TLS_HIX,
                     REL_TLS_LOX };

// address forms of the 64-bit ABI's absolute code models (SPARC Compliance
// Definition 2.4.1, 3P-29 to 3P-31, figure 3.35b; GCC's -mcmodel names):
// medlow below 4 GB (sethi %hi, or %lo), medmid below 2^44 (sethi %h44, or
// %m44, sllx 12, or %l44), medany anywhere (sethi %hh, sethi %lm, or %hm,
// sllx 32, or, or %lo, a temporary); position-independent code PC-relative
enum AddrModel : u8 { AM_LOW,
                      AM_MID,
                      AM_ANY,
                      AM_PC };

struct SPARC : Target {
  explicit SPARC(bool v9, bool krnl = false);
  bool enableExt(ExtQuery q) override;
  u32 constCost(i64 v) const override;
  u32 immCost(::Op op, i64 v) const override { return fits13(v) ? 0 : constCost(v); }
  u32 mulHighCost() const override { return v9 && !vis3 ? 16 : 1; }  // V9: four mulx (Sel::mulhu64)
  // v9: the 64-bit ABI; v8: the V8 multiply and divide instructions (V9
  // has them; V7 multiplies by steps in its own helpers); v8plus: V9
  // instructions in the 32-bit ABI, its registers' values 32-bit words
  bool v9, v8, krnl = false, v8plus = false, vis2 = false, vis3 = false, vis4 = false, cbcond = false, prefetch = false;
  bool isa9() const { return v9 || v8plus; }
  void visUnit();
  RuntimeHelpers helpers() override;
  u32 hazard(const MInst* a, const MInst* b) override;
  // V9 has no rd %pc outside --pic: it flushes the UltraSPARC pipeline
  AddrModel addrModel() const {
    if (pic)
      return AM_PC;
    if (!v9 || loadAddr < 1ull << 32)
      return AM_LOW;
    return loadAddr < 1ull << 44 ? AM_MID : AM_ANY;
  }
  // a temporary of the address forms
  bool laTemp() const { return v9 && (addrModel() == AM_PC || addrModel() == AM_ANY); }
  // the instructions of the address forms (V8 pic: call .+8, sethi, or, add)
  u32 rematCost(const MInst& m) override {
    static const u8 n[] = {2, 4, 6, 5};
    return m.op == P_LA || m.op == P_LAF ? (!v9 && pic ? 4 : n[addrModel()]) : 1;
  }
  // Sel::maskTable's tables of the module being compiled
  const IRModule* tabMod = nullptr;
  u32 tabGlobal[2] = {};
  // V8+: whole registers, the 64-bit values of %g and %o (mulx, udivx)
  u32 spillSize(u8 cls) override { return cls == RC_INT && !isa9() ? 4 : 8; }
  void isel(IRModule& m, IRFunc& f, MFunc& mf) override;
  void operands(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) override;
  void schedInfo(const MInst& m, SchedInfo& s) override;
  u32 flagsRes() override { return RES0; }
  bool addImm(const MInst& m, u32& r, i64& k) override {
    if (m.op != ADD || m.nu != 1 || m.r[0] != m.r[1] || !m.r[0] || m.flags)
      return false;
    r = m.r[0];
    k = m.imm;
    return true;
  }
  bool dispFits(const MInst& m, i64 d) override {
    if (m.flags || m.index || m.aux == 0x88 || !fits13(d))
      return false;
    return (m.op >= LDUB && m.op <= STDF) || m.op == PREFETCH;
  }
  SpillForm spillForm(u32 reg, u8 cls) override;
  bool reloadCopy(u32 d, u32 s, MInst& m) override {
    if (ri.cls[d] != ri.cls[s])
      return false;
    setI(m, ri.cls[d] == RC_FP ? P_FMV : P_MV, d, s, 0);
    return true;
  }
  bool isCopy(const MInst& m, u32& d, u32& s) override;
  bool remat(const MInst& m) override { return (m.op == MOVI || m.op == SETHI || m.op == FZERO) && m.nd == 1 && m.nu == 0; }
  bool invariant(const MInst& m) override;
  MInst addIndex(u32 d, u32 base, u32 index, u32 shift) override;
  void finalize(MFunc& f) override;
  void emit(MFunc& f, Obj& o) override;
  void emitStart(Obj& o, u32 mainIdx, u8 mainTy, bool args) override;
  u64 relocValue(const Obj& o, const Reloc& r, u64 P, u64 S) override;
  const char* opName(u16 op) override;
  const char* regName(u32 r, char* buf) override;
  u8 symKind(u16 op) override;
  u32 dwarfReg(u32 r) override;
};

}  // namespace sparc
