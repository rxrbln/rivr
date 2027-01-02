// rivr - 32-bit ARM target: ARMv7-A, A32 encoding, VFPv3-D16, AAPCS-VFP
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/target.h"

namespace arm32 {

// d0-d15 hold doubles, and singles in their low half (s0, s2, ...); the odd
// singles exist only as calling convention locations. NEON vectors are q8-q15
// (d16-d31, which only NEON's D32 register file has)
enum Reg : u32 {
  R0 = 0,
  R7 = 7,
  R12 = 12,
  SP = 13,
  LR = 14,
  PC = 15,
  D0 = 64,
  D8 = 72,
  D14 = 78,
  D15 = 79,
  S0 = 96,  // S0 + k for odd k: s1, s3, ..., s31
  Q0 = 128,
  Q8 = 136,
};
inline bool isSOdd(u32 r) { return r >= S0 && r < S0 + 32; }
inline u32 dOf(u32 r) { return isSOdd(r) ? D0 + (r - S0) / 2 : r; }
inline bool isQ(u32 r) { return r >= Q0 && r < Q0 + 16; }
// the low d register of q register r
inline u32 qLow(u32 r) { return D0 + 2 * (r - Q0); }

enum Ext : u32 { EXT_IDIV = 1u << 0,
                 EXT_VFPV4 = 1u << 1,
                 EXT_NEON = 1u << 2,
                 EXT_V6 = 1u << 3,
                 EXT_FPV8 = 1u << 4,     // the VFP of ARMv8-A's AArch32: vrint*, vcvtb.f64.f16
                 EXT_DOTPROD = 1u << 5,  // ARMv8.2-A A32 dotprod: vudot.u8, vsdot.s8
                 EXT_FP16 = 1u << 6,     // ARMv8.2-A A32 FP16: scalar VFP and NEON f16
                 EXT_CRC = 1u << 7,      // ARMv8-A A32 CRC32: crc32{,c}{b,h,w}
                 EXT_I8MM = 1u << 8,     // ARMv8.2-A A32 I8MM: vusdot.s8
                 EXT_PMULL = 1u << 9 };  // ARMv8-A A32 PMULL: vmull.p64

enum Cond : u8 { EQ,
                 NE,
                 HS,
                 LO,
                 MI,
                 PL,
                 VS,
                 VC,
                 HI,
                 LS,
                 GE,
                 LT,
                 GT,
                 LE,
                 AL };

// shifted register operands: imm = type | amount << 2
enum Shift : u8 { LSL,
                  LSR,
                  ASR,
                  ROR };

enum Op : u16 {
#define OP(op, ...) op,
#include "codegen/arm32/ops.def"
  OP_COUNT
};

const u32 DWARF_D0 = 256;
// aux of ldr, str, ldrh, ...: post-indexed [rn], #c and pre-indexed [rn, #c]!;
// UREG: by the register of the last use, [rn], rm and [rn, rm]!
const u32 AUX_POST = 1u << 30, AUX_PRE = 1u << 29, AUX_UREG = 1u << 28;
enum RelKind : u16 { REL_CALL,
                     REL_JUMP,
                     REL_MOVWT,
                     REL_MOVWT_ABS,
                     REL_WORD,
                     REL_WORD_ABS,
                     REL_WORD_TLS };

// an encodable modified immediate: rotation << 8 | imm8, or -1
inline i32 armImm(u32 v) {
  for (u32 r = 0; r < 16; r++) {
    u32 x = r ? v << (2 * r) | v >> (32 - 2 * r) : v;
    if (x <= 0xff)
      return (i32)(r << 8 | x);
  }
  return -1;
}

struct ARM32 : Target {
  bool krnl = false;
  explicit ARM32(bool krnl = false);
  void isel(IRModule& m, IRFunc& f, MFunc& mf) override;
  void operands(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) override;
  void schedInfo(const MInst& m, SchedInfo& s) override;
  u32 flagsRes() override { return RES0; }
  bool addImm(const MInst& m, u32& r, i64& k) override;
  bool dispFits(const MInst& m, i64 d) override;
  SpillForm spillForm(u32 reg, u8 cls) override;
  u32 spillSize(u8 cls) override {
    return cls == RC_INT ? 4 : cls == RC_VEC ? 16
                                             : 8;
  }
  u32 spillAlign(u8 cls) override { return cls == RC_INT ? 4 : 8; }
  bool vecSpills() override { return true; }
  bool reloadCopy(u32 d, u32 s, MInst& m) override {
    if (ri.cls[d] != ri.cls[s] || isSOdd(d) || isSOdd(s))
      return false;
    setI(m, ri.cls[d] == RC_FP ? P_FMV : P_MV, d, s, 0);
    return true;
  }
  bool isCopy(const MInst& m, u32& d, u32& s) override;
  bool earlyDef(const MInst& m) override { return (m.aux & (AUX_POST | AUX_PRE)) && m.op >= STR && m.op <= STRH; }
  bool remat(const MInst& m) override { return (m.op == P_LI || m.op == P_LA || m.op == P_LAF) && m.nd == 1; }
  bool invariant(const MInst& m) override;
  // movw, movt (plus add pc when PIC)
  u32 rematCost(const MInst& m) override { return m.op == P_LA || m.op == P_LAF ? (pic ? 3 : 2) : 1; }
  MInst addIndex(u32 d, u32 base, u32 index, u32 shift) override;
  bool enableExt(ExtQuery q) override;
  void afterAlloc(MFunc& f) override;
  void finalize(MFunc& f) override;
  void emit(MFunc& f, Obj& o) override;
  const char* atomic64() override;
  void emitStart(Obj& o, u32 mainIdx, u8 mainTy, bool args) override;
  u64 relocValue(const Obj& o, const Reloc& r, u64 P, u64 S) override;
  void relAddend(u32 type, u8* p, i64 addend, u32 size) override;
  const char* opName(u16 op) override;
  const char* regName(u32 r, char* buf) override;
  u8 symKind(u16 op) override;
  u32 dwarfReg(u32 r) override;
};

}  // namespace arm32
