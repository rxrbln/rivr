// rivr - DEC Alpha target (Linux, EV56 with BWX; FIX, CIX, MVI optional)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/target.h"

namespace alpha {

// $0..$31 are 0..31, $f0..$f31 32..63 (also their DWARF numbers)
enum Reg : u32 {
  V0 = 0,
  T0 = 1,
  S0 = 9,
  S6 = 15,
  A0 = 16,
  A3 = 19,
  A5 = 21,
  T8 = 22,
  T9 = 23,
  RA = 26,
  PV = 27,
  AT = 28,
  GP = 29,
  SP = 30,
  ZERO = 31,
  F0 = 32,
  F1 = 33,
  FA0 = 48,
  FTMP = 60,
  FS0 = 61,
  FS1 = 62,
  FZERO = 63,
};

enum Op : u16 {
#define OP(op, ...) op,
#include "codegen/alpha/ops.def"
  OP_COUNT
};

enum Fmt : u8 { F_MEM = 1,
                F_OPR,
                F_CMOV,
                F_FOP,
                F_BR,
                F_MISC };
// optional extensions of EV6 and later
enum Ext : u32 { EXT_FIX = 1u << 0,
                 EXT_CIX = 1u << 1,
                 EXT_MVI = 1u << 2 };

inline bool fitsLit(i64 v) { return v >= 0 && v <= 255; }
// v = hi << 16 + lo with signed 16-bit halves, false beyond them
inline bool hiLo(i64 v, i64& hi, i64& lo) {
  lo = (i64)(i16)v;
  hi = (i64)((u64)v - (u64)lo) >> 16;
  return fits16(hi);
}
// a float operation with a trap qualifier (software completion)
inline bool traps(u16 op) { return (op >= ADDS && op <= CVTTQ) || op == CVTTS || op == CVTST || op == SQRTS || op == SQRTT; }

// aux masks of argument and result registers: a0-a5 bits 0-5, v0 6,
// $f16-$f21 8-13, $f0 14, $f1 15
inline u32 maskBit(u32 r) { return r == V0 ? 6 : r == F0 ? 14
                                             : r == F1   ? 15
                                             : r >= FA0  ? 8 + r - FA0
                                                         : r - A0; }
inline u32 maskReg(u32 k) { return k < 6 ? A0 + k : k == 6 ? V0
                                                : k < 14   ? FA0 + k - 8
                                                           : F0 + k - 14; }

inline MInst mB(u16 op, u32 a, u32 blk) {
  MInst m;
  m.op = op;
  m.nu = 1;
  m.r[0] = a;
  m.sym = blk;
  return m;
}
inline MInst mMV(u32 d, u32 s) { return mI(P_MV, d, s, 0); }

enum RelKind : u16 { REL_GPDISP,
                     REL_GPREL_PAIR,
                     REL_BRADDR,
                     REL_LITERAL };

void li(Vec<MInst>& out, u32 rd, i64 v);

struct Alpha : Target {
  bool krnl;
  explicit Alpha(bool krnl = false);
  u32 constCost(i64 v) const override {
    Vec<MInst> t;
    li(t, 0, v);
    return t.n;
  }
  // 8-bit literals, of the complement through bic, ornot, eqv
  u32 immCost(::Op op, i64 v) const override { return fitsLit(v) || fitsLit(op == ::Op::Add ? (i64)(0 - (u64)v) : ~v) ? 0 : constCost(v); }
  void isel(IRModule& m, IRFunc& f, MFunc& mf) override;
  void operands(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) override;
  void schedInfo(const MInst& m, SchedInfo& s) override;
  MInst spillLoad(u32 reg, u32 slot, u8 cls) override;
  MInst spillStore(u32 reg, u32 slot, u8 cls) override;
  bool isCopy(const MInst& m, u32& d, u32& s) override;
  // gp is the same wherever P_GP computes it
  bool remat(const MInst& m) override {
    return m.nd == 1 && ((m.nu == 1 && (m.op == LDA || m.op == LDAH) && m.r[1] == ZERO) || (m.op == P_GP && !m.nu));
  }
  u32 rematCost(const MInst& m) override {
    return m.op == P_LA || m.op == P_LAF || (m.flags & MF_DATA) ? 2 : 1;
  }
  bool invariant(const MInst& m) override;
  bool enableExt(ExtQuery q) override;
  // -mieee: IEEE floats by software completion (/SU qualifiers, trap
  // shadows), else GCC's default: no qualifiers, special operands trap
  bool ieee = false;
  bool machineOption(std::string_view name) override;
  void finalize(MFunc& f) override;
  void emit(MFunc& f, Obj& o) override;
  void emitStart(Obj& o, u32 mainIdx, u8 mainTy, bool args) override;
  void applyReloc(Obj& o, const Reloc& r, u64 P, u64 S) override;
  void elfRelocs(const Reloc& r, Vec<ElfReloc>& out) override;
  const char* opName(u16 op) override;
  const char* regName(u32 r, char* buf) override;
  u8 symKind(u16 op) override;
  u32 dwarfReg(u32 r) override { return r; }
  void trapShadows(MFunc& f);
};

}  // namespace alpha
