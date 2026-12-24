// rivr - AVR target: the ATmega2560, freestanding, avr-gcc's ABI
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/target.h"

namespace avr {

// The 16-bit words live in register pairs; register k is the pair
// r(2k):r(2k+1), low byte first. r0 is a temporary and r1 holds zero
// (pair 0), r2:r3 and X are the spill scratch, Y the frame pointer and Z
// the emitter's temporary and pointer register.
enum Reg : u32 { P0 = 0,
                 P1 = 1,
                 P9 = 9,
                 P12 = 12,
                 X = 13,
                 Y = 14,
                 Z = 15 };
inline u32 lo(u32 p) { return 2 * p; }
inline u32 hi(u32 p) { return 2 * p + 1; }

// Memory operands: loads r[0] = d, r[1] = base; stores r[0] = base, r[1] =
// value; MF_DATA has no base register (global sym + imm), the operands
// after it move up. Frame accesses take Y as base. Two-address operations
// have r[0] = def and r[1] = use of the same vreg.
enum Op : u16 {
#define OP(op, ...) op,
#include "codegen/avr/ops.def"
  OP_COUNT
};

// conditions of BCC and SETCC, the inverse is cond ^ 1
enum Cond : u8 { CEQ,
                 CNE,
                 CLO,
                 CSH,
                 CLT,
                 CGE };
enum RelKind : u16 { REL_CALL,
                     REL_ABS16,
                     REL_LO8,
                     REL_HI8,
                     REL_HH8,
                     REL_LO8_NEG,
                     REL_HI8_NEG,
                     REL_PM_LO8,
                     REL_PM_HI8 };

inline MInst m2(u16 op, u32 d, u32 s) { return mR(op, d, d, s); }
inline MInst m2i(u16 op, u32 d, i64 imm) { return ::mI(op, d, d, imm); }
inline MInst m1(u16 op, u32 d, u32 s) { return ::mI(op, d, s, 0); }
inline MInst mI(u32 d, i64 imm) {
  MInst m;
  m.op = LI;
  m.nd = 1;
  m.r[0] = d;
  m.imm = imm;
  return m;
}
inline MInst mLd(u16 op, u32 d, u32 base, i64 disp) {
  MInst m = m1(op, d, base);
  m.imm = disp;
  m.base = 1;
  return m;
}
inline MInst mSt(u16 op, u32 base, u32 val, i64 disp) { return mS(op, base, val, disp); }
inline MInst mMV(u32 d, u32 s) { return m1(P_MV, d, s); }

struct AVR : Target {
  AVR();
  u32 spillSize(u8) override { return 2; }
  void isel(IRModule& m, IRFunc& f, MFunc& mf) override;
  void operands(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) override;
  MInst spillLoad(u32 reg, u32 slot, u8 cls) override;
  MInst spillStore(u32 reg, u32 slot, u8 cls) override;
  bool isCopy(const MInst& m, u32& d, u32& s) override;
  bool remat(const MInst& m) override { return (m.op == LI || m.op == LA || m.op == LAF) && m.nd == 1 && m.nu == 0; }
  bool invariant(const MInst& m) override { return remat(m) || m.op == LASLOT; }
  void finalize(MFunc& f) override;
  void emit(MFunc& f, Obj& o) override;
  void emitStart(Obj& o, u32 mainIdx, u8 mainTy, bool args) override;
  void applyReloc(Obj& o, const Reloc& r, u64 P, u64 S) override;
  void elfRelocs(const Reloc& r, Vec<ElfReloc>& out) override;
  u64 addrWord(u64 S, u8 skind) override;
  const char* opName(u16 op) override;
  const char* regName(u32 r, char* buf) override;
  u8 symKind(u16 op) override;
  u32 dwarfReg(u32 r) override { return lo(r); }
};

}  // namespace avr
