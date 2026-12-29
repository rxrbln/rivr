// rivr - Atmel AVR32 (AP7000 / AVR32A) target, Linux ELF32 big-endian ABI
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/target.h"

namespace avr32 {

// General-purpose registers R0-R12, SP (R13), LR (R14), PC (R15).
// Callee-saved: R0-R7 (R6, R7 reserved as spill/emitter scratch).
// Caller-saved / argument registers (descending): R12, R11, R10, R9, R8.
enum Reg : u32 {
  R0 = 0,
  R3 = 3,
  R5 = 5,
  R6 = 6,
  R7 = 7,
  R8 = 8,
  R9 = 9,
  R10 = 10,
  R11 = 11,
  R12 = 12,
  SP = 13,
  LR = 14,
  PC = 15,
};

// Argument registers in ABI order (r12..r8); Linux syscall: nr in r8, args in r12, r11, r10, r9, r5, r3.
inline constexpr u32 argRegs[] = {R12, R11, R10, R9, R8};
inline constexpr u32 sysRegs[] = {R12, R11, R10, R9, R5, R3};

// Branch / conditional move condition codes (AVR32 Architecture Document, Table 9-1)
enum Cond : u8 {
  EQ = 0,
  NE = 1,
  CC = 2,  // unsigned >= (HS)
  CS = 3,  // unsigned <  (LO)
  GE = 4,  // signed >=
  LT = 5,  // signed <
  MI = 6,
  PL = 7,
  LS = 8,   // unsigned <=
  GT = 9,   // signed >
  LE = 10,  // signed <=
  HI = 11,  // unsigned >
  VS = 12,
  VC = 13,
  QS = 14,
  AL = 15,
};

inline u8 invCond(u8 c) {
  static constexpr u8 inv[16] = {NE, EQ, CS, CC, LT, GE, PL, MI, HI, LE, GT, LS, VC, VS, QS, AL};
  return inv[c & 15];
}

// Relocations (Linux arch/avr32/include/asm/elf.h)
enum RelKind : u16 {
  RK_PCREL22 = 1,  // R_AVR32_22H_PCREL (18)
  RK_HI16 = 2,     // R_AVR32_HI16 (27)
  RK_LO16 = 3,     // R_AVR32_LO16 (28)
  RK_ABS32 = 4,    // R_AVR32_32 (1)
};
constexpr u32 ELF_32 = 1, ELF_22H_PCREL = 18, ELF_HI16 = 27, ELF_LO16 = 28;

inline bool fits21(i64 v) { return v >= -(1 << 20) && v < (1 << 20); }

// aux of a load or store: Rp++ or --Rp by imm, the access size
const u32 AUX_UPD = 1u << 30;

enum Op : u16 {
#define OP(op, ...) op,
#include "codegen/avr32/ops.def"
  OP_COUNT
};

// the form of x & v, x | v or x ^ v whose immediate is one half of v or its single bit, OP_COUNT without one
inline Op maskForm(::Op op, u32 v, u32& half) {
  if (isPow2(op == ::Op::And ? ~v : v) && op != ::Op::Xor) {
    half = (u32)__builtin_ctz(op == ::Op::And ? ~v : v);
    return op == ::Op::And ? CBR : SBR;
  }
  u32 hi = v >> 16, lo = v & 0xffff;
  bool mask = op == ::Op::And, low = !hi || (mask && hi == 0xffff);
  u32 other = low ? hi : lo;
  half = low ? lo : hi;
  if (other && !(mask && other == 0xffff))
    return OP_COUNT;
  if (mask && other)
    return low ? ANDL : ANDH;
  if (mask)
    return low ? ANDLC : ANDHC;
  return op == ::Op::Or ? (low ? ORL : ORH) : (low ? EORL : EORH);
}

struct AVR32 : Target {
  AVR32();
  u32 constCost(i64 v) const override;
  u32 immCost(::Op op, i64 v) const override;
  void isel(IRModule& m, IRFunc& f, MFunc& mf) override;
  void operands(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) override;
  bool addImm(const MInst& m, u32& r, i64& k) override;
  bool dispFits(const MInst& m, i64 d) override;
  SpillForm spillForm(u32 reg, u8 cls) override;
  bool reloadCopy(u32 d, u32 s, MInst& m) override;
  u32 spillSize(u8 cls) override { return 4; }
  bool isCopy(const MInst& m, u32& d, u32& s) override;
  MInst addIndex(u32 d, u32 base, u32 index, u32 shift) override;
  bool remat(const MInst& m) override;
  bool invariant(const MInst& m) override;
  u32 rematCost(const MInst& m) override;
  void finalize(MFunc& f) override;
  void emit(MFunc& f, Obj& o) override;
  void emitStart(Obj& o, u32 mainIdx, u8 mainTy, bool args) override;
  void applyReloc(Obj& o, const Reloc& r, u64 P, u64 S) override;
  void elfRelocs(const Reloc& r, Vec<ElfReloc>& out) override;
  const char* opName(u16 op) override;
  const char* regName(u32 r, char* buf) override;
  u8 symKind(u16 op) override;
  u32 dwarfReg(u32 r) override;
};

}  // namespace avr32
