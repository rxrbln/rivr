// rivr - MIPS targets: o32 (MIPS II) and n64 (MIPS IV), both byte orders
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/target.h"

namespace mips {

enum Reg : u32 {
  ZERO = 0,
  AT = 1,
  V0 = 2,
  V1 = 3,
  A0 = 4,
  A3 = 7,
  T8 = 24,
  T9 = 25,
  GP = 28,
  SP = 29,
  S8 = 30,
  RA = 31,
  HI = 32,
  LO = 33,  // never allocated: written by mult and div, read by mfhi and mflo
  F0 = 64,
  F12 = 76,  // FPRs as their own class
};

enum Op : u16 {
#define OP(op, ...) op,
#include "codegen/mips/ops.def"
  OP_COUNT
};

enum Fmt : u8 { FMT_S = 16,
                FMT_D = 17,
                FMT_W = 20,
                FMT_L = 21 };
// c.cond.fmt condition codes: ordered quiet compares
enum Cond : u8 { C_EQ = 2,
                 C_OLT = 4,
                 C_OLE = 6 };
enum RelKind : u16 { REL_26,
                     REL_ABS,
                     REL_TPREL,
                     REL_PCHL };  // jal; the address by lui, addiu (n64: 6 instructions)
enum Ext : u32 { EXT_R1 = 1u << 0,
                 EXT_R2 = 1u << 1,
                 EXT_MSA = 1u << 2 };

inline MInst mMV(u32 d, u32 s) { return mI(P_MV, d, s, 0); }

// registers per file in the aux masks of P_ENTRY, P_CALL and P_RET: the
// argument registers $4-$11 and f12-f19, the result registers
constexpr u32 AUX_REGS = 8;

void li(Vec<MInst>& out, u32 rd, i64 v, bool w64);

struct MIPS : Target {
  MIPS(bool bigEndian, bool n64, bool krnl = false);
  bool w64;           // n64 (MIPS IV), else o32 (MIPS II)
  bool krnl = false;  // krnl microkernel IoRing ABI
  const IRModule* brevMod = nullptr;
  u32 brevGlobal = ~0u;
  u32 constCost(i64 v) const override {
    Vec<MInst> t;
    li(t, 0, v, w64);
    return t.n;
  }
  u32 immCost(::Op op, i64 v) const override { return (op == ::Op::Add ? fits16(v) : fitsU16(v)) ? 0 : constCost(v); }
  u32 spillSize(u8 cls) override { return cls == RC_VEC ? 16 : cls == RC_INT && !w64 ? 4
                                                                                     : 8; }
  u32 spillAlign(u8 cls) override { return cls == RC_VEC ? (w64 ? 16 : 8) : spillSize(cls); }
  bool vecSpills() override { return true; }
  bool enableExt(ExtQuery q) override;
  void isel(IRModule& m, IRFunc& f, MFunc& mf) override;
  void operands(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) override;
  void schedInfo(const MInst& m, SchedInfo& s) override;
  SpillForm spillForm(u32 reg, u8 cls) override;
  bool reloadCopy(u32 d, u32 s, MInst& m) override;
  bool fullCopy(const MInst& m) override { return m.op == V_MV; }
  bool isCopy(const MInst& m, u32& d, u32& s) override;
  bool remat(const MInst& m) override {
    return m.nd == 1 && ((m.nu == 1 && m.r[1] == ZERO && (m.op == ADDIU || m.op == ORI)) || ((m.op == LUI || m.op == V_LDI) && m.nu == 0));
  }
  bool invariant(const MInst& m) override;
  // P_LA, P_LAF: lui, addiu (n64 lui, then daddiu and dsll by 16 twice and
  // daddiu); pic lui, addiu, addu from the function's address
  u32 rematCost(const MInst& m) override { return m.op == P_LA || m.op == P_LAF ? (m.nu ? 3 : w64 ? 6
                                                                                                  : 2)
                                                                                : 1; }
  void finalize(MFunc& f) override;
  void savedCfi(Vec<MInst>& out, u32 r, u32 dw, i64 off, bool save) override;
  u32 hazard(const MInst* a, const MInst* b) override;
  u32 hazardIn(const MFunc* f, const MInst* a, const MInst* b);
  void hazards(MFunc& f);
  void emit(MFunc& f, Obj& o) override;
  void emitStart(Obj& o, u32 mainIdx, u8 mainTy, bool args) override;
  u64 relocValue(const Obj& o, const Reloc& r, u64 P, u64 S) override;
  u64 elfRelInfo(u32 sym, u32 type) override;
  const char* opName(u16 op) override;
  const char* regName(u32 r, char* buf) override;
  u8 symKind(u16 op) override;
  u32 dwarfReg(u32 r) override;
};

}  // namespace mips
