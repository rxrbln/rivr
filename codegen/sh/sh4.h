// rivr - SuperH SH-4 target: little endian, its FPU, Linux SH ABI
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/target.h"

namespace sh4 {

// r0 is the emitter's temporary (the index of @(r0,Rn), literals of
// displacements, mova, FPSCR switches) and the result register, never
// allocated; r1 and r3 are the spill scratch registers, r15 the stack
// pointer. The FPU registers are allocated as pairs dr0-dr14 (D0 + k is
// fr2k:fr2k+1, a double, or a single in fr2k); the odd singles fr2k+1
// exist only as calling convention locations. Vectors of four singles are
// the quads FV0-FV12 (FV0 + k is fr4k-fr4k+3), aliases of their pairs.
enum Reg : u32 {
  R0 = 0,
  R1 = 1,
  R2 = 2,
  R3 = 3,
  R4 = 4,
  R7 = 7,
  R8 = 8,
  R14 = 14,
  SP = 15,
  D0 = 16,
  D4 = 20,
  D5 = 21,
  D6 = 22,
  D7 = 23,
  FO0 = 24,   // FO0 + k: fr2k+1
  FV0 = 32,   // FV0 + k: fr4k-fr4k+3
  TBIT = 36,  // the T bit (schedInfo's RES0) for the delay slot filler
};
constexpr u32 NDR = 8;  // the double registers dr0-dr14, pairs of fr0-fr15
constexpr u32 NFV = 4;  // the quads FV0-FV12
inline bool isFO(u32 r) { return r >= FO0 && r < FO0 + NDR; }
inline bool isFV(u32 r) { return r >= FV0 && r < FV0 + NFV; }
inline bool isFP(u32 r) { return r >= D0 && r < FO0 + NDR; }
inline u32 pairOf(u32 r) { return isFO(r) ? D0 + (r - FO0) : r; }
// the FR number of a single register (its even half for a pair)
inline u32 frOf(u32 r) { return isFO(r) ? 2 * (r - FO0) + 1 : isFV(r) ? 4 * (r - FV0)
                                                                      : 2 * (r - D0); }
// the register of FR n for a single (odd ones are their own) or a pair
inline u32 regOfFR(u32 n) { return n & 1 ? FO0 + n / 2 : D0 + n / 2; }

// Compares set T: CMPxx a, b is T = a op b (cmp/gt Rm,Rn is Rn > Rm).
// Two-address operations have r[0] = def and r[1] = use of the same vreg.
// Loads: d, base [, index]; stores: base, value [, index]; imm displacement;
// the index (no scaling) goes through r0.
enum Op : u16 {
#define OP(op, ...) op,
#include "codegen/sh/ops.def"
  OP_COUNT
};

// implicit registers of P_ENTRY, P_CALL and P_RET (aux): bits 0-7 r0-r7,
// 8 + n for frn
constexpr u32 AUX_GPRS = 8;
inline u32 frBit(u32 n) { return 1u << (AUX_GPRS + n); }
// trapa: the number in r3, arguments in r4-r7, r0, r1
inline constexpr u32 sysRegs[] = {R4, R4 + 1, R4 + 2, R7, R0, R1};
enum RelKind : u16 { REL_DIR32,
                     REL_REL32,
                     REL_TLS32 };
const u32 DWARF_PR = 17, DWARF_FR0 = 25;
// aux of a load or store: the update form, loads @rm+ and stores @-rn
const u32 AUX_UPD = 1u << 30;

inline MInst m2(u16 op, u32 d, u32 s) { return mR(op, d, d, s); }
inline MInst m2i(u16 op, u32 d, i64 imm) { return mI(op, d, d, imm); }
inline MInst mC(u16 op, u32 a, u32 b) {
  MInst m;
  m.op = op;
  m.nu = 2;
  m.r[0] = a;
  m.r[1] = b;
  return m;
}

struct SH4 : Target {
  SH4();
  bool enableExt(ExtQuery q) override;
  void isel(IRModule& m, IRFunc& f, MFunc& mf) override;
  void operands(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) override;
  void schedInfo(const MInst& m, SchedInfo& s) override;
  u32 flagsRes() override { return RES0; }
  SpillForm spillForm(u32 reg, u8 cls) override;
  u32 spillSize(u8 cls) override { return cls == RC_VEC ? 16 : cls == RC_FP ? 8
                                                                            : 4; }
  bool vecSpills() override { return true; }
  bool isCopy(const MInst& m, u32& d, u32& s) override;
  bool remat(const MInst& m) override {
    return (m.op == P_LI || m.op == P_FLI || m.op == P_LA || m.op == P_LAF) && m.nd == 1 && m.nu == 0;
  }
  MInst addIndex(u32 d, u32 base, u32 index, u32 shift) override { return mR(ADD, d, base, index); }
  void finalize(MFunc& f) override;
  void fpscrModes(MFunc& f);
  void emit(MFunc& f, Obj& o) override;
  void emitStart(Obj& o, u32 mainIdx, u8 mainTy, bool args) override;
  void applyReloc(Obj& o, const Reloc& r, u64 P, u64 S) override;
  void elfRelocs(const Reloc& r, Vec<ElfReloc>& out) override;
  const char* opName(u16 op) override;
  const char* regName(u32 r, char* buf) override;
  u8 symKind(u16 op) override;
  u32 dwarfReg(u32 r) override;
};

}  // namespace sh4
