// rivr - AArch64 target
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/target.h"

namespace arm {

// x0..x30, SP and XZR share encoding 31 but are distinct here
enum Reg : u32 {
  X0 = 0,
  X8 = 8,
  X15 = 15,
  X16 = 16,
  X17 = 17,
  X29 = 29,
  X30 = 30,
  SP = 31,
  XZR = 32,
  V0 = 64,
  V30 = 94,
  V31 = 95,  // FP/SIMD registers as their own class
};

// integer operations: aux = 1 for the 32-bit (W register) form
enum Op : u16 {
#define OP(op, ...) op,
#include "codegen/arm/ops.def"
  OP_COUNT
};

enum Ext : u32 { EXT_SVE = 1u << 0,
                 EXT_SVE2 = 1u << 1,
                 EXT_FP16 = 1u << 2,
                 EXT_FHM = 1u << 3,
                 EXT_MOPS = 1u << 4,
                 EXT_DOTPROD = 1u << 5,
                 EXT_LSE = 1u << 6,
                 EXT_I8MM = 1u << 7,
                 EXT_CSSC = 1u << 8,
                 EXT_SHA3 = 1u << 9 };

enum Cond : u8 { EQ = 0,
                 NE = 1,
                 HS = 2,
                 LO = 3,
                 MI = 4,
                 HI = 8,
                 LS = 9,
                 GE = 10,
                 LT = 11,
                 GT = 12,
                 LE = 13 };
inline u32 ftype(u8 ty) { return ty == IT_F32 ? 0 : ty == IT_F64 ? 1
                                                                 : 3; }
// ADD and SUB take their second operand shifted (imm = amount | lsl 0, lsr 1,
// asr 2 << 8) or extended (imm = AEXT | left shift 0..4 | option << 8: uxtb 0,
// uxth 1, uxtw 2, sxtb 4, sxth 5, sxtw 6)
enum : u32 { AEXT = 0x1000 };
// REL_ADRP: adrp alone; REL_ADRP_ADD: adrp + add :lo12:; REL_ADRP_GOT:
// adrp + ldr of the GOT's word (Mach-O objects); REL_TLSIE: of a thread-local
// variable's offset (PIC objects); REL_ABS32: an address of 32 bits
// (a jump table's entry); REL_LO12 + log2 of
// the access size: a load or store with the low 12 bits scaled (the last kind)
enum RelKind : u16 { REL_CALL26,
                     REL_JUMP26,
                     REL_ADRP,
                     REL_ADRP_ADD,
                     REL_ADRP_GOT,
                     REL_TLSLE,
                     REL_TLSIE,
                     REL_ABS32,
                     REL_LO12 };

inline MInst mMV(u32 rd, u32 rs) { return mI(P_MV, rd, rs, 0); }

// emits movz/movn/movk for a 64-bit constant through cb(op, imm16, hw)
template <class F>
void liGen(u64 v, F cb) {
  u32 c[sizeof v / sizeof(u16)], zeros = 0, ones = 0;
  for (u32 k = 0; k < countof(c); k++) {
    c[k] = (v >> (16 * k)) & 0xffff;
    zeros += c[k] == 0;
    ones += c[k] == 0xffff;
  }
  bool inv = ones > zeros;
  u32 skip = inv ? 0xffff : 0;
  bool first = true;
  for (u32 k = 0; k < countof(c); k++) {
    if (c[k] == skip)
      continue;
    if (first)
      cb(inv ? MOVN : MOVZ, inv ? ~c[k] & 0xffff : c[k], k);
    else
      cb(MOVK, c[k], k);
    first = false;
  }
  if (first)
    cb(inv ? MOVN : MOVZ, 0, 0);
}

// the float bits of type ty as fmov's 8-bit immediate (VFPExpandImm: sign,
// exponent NOT(b):b..b:cd, fraction efgh, the rest zero), 0x100 | imm8, or 0
inline u32 fpImm8(u64 v, u8 ty) {
  u32 fb = ty == IT_F64 ? 52 : ty == IT_F32 ? 23
                                            : 0,
      rep = ty == IT_F64 ? 8 : 5;
  if (!fb || v & ((1ull << (fb - 4)) - 1))
    return 0;
  u32 top = fb + rep + 3, b = (u32)(v >> (top - 2)) & 1;
  u64 run = (v >> (fb + 2)) & ((1ull << rep) - 1);
  if (((v >> (top - 1)) & 1) == b || run != (b ? (1ull << rep) - 1 : 0))
    return 0;
  return 0x100 | (u32)(v >> top & 1) << 7 | b << 6 | (u32)(v >> (fb - 4) & 0x3f);
}

void li(Vec<MInst>& out, u32 rd, i64 v);
// the N:immr:imms encoding of v as a logical immediate of the 64-bit form
// (w32: of the 32-bit form, from v's low half), -1 if it has none: a
// rotated run of ones in an element of 2 to 64 bits, repeated
inline i32 logImm(u64 v, bool w32) {
  if (w32)
    v = (v & 0xffffffffull) | v << 32;
  if (!v || v == ~0ull)
    return -1;
  u32 size = 64;
  while (size > 2) {
    u32 h = size / 2;
    u64 m = (1ull << h) - 1;
    if ((v & m) != (v >> h & m))
      break;
    size = h;
  }
  u64 mask = lowMask(size);
  v &= mask;
  auto shifted = [](u64 x) { return x && !(((x | (x - 1)) + 1) & (x | (x - 1))); };
  u32 rot, ones = (u32)__builtin_popcountll(v);
  if (shifted(v)) {
    rot = (u32)__builtin_ctzll(v);
  } else {
    // the ones wrap around: the zeros are the run
    if (!shifted(~v & mask))
      return -1;
    rot = (u32)__builtin_ctzll(~v & mask) + size - ones;
  }
  u32 immr = (size - rot) & (size - 1);
  u32 imms = ((~(size - 1) << 1) | (ones - 1)) & 0x3f;
  u32 n = size == 64;
  return (i32)(n << 12 | immr << 6 | imms);
}

struct ARM : Target {
  bool krnl = false;
  explicit ARM(bool macos = false, bool krnl = false);
  u32 constCost(i64 v) const override {
    Vec<MInst> t;
    li(t, 0, v);
    return t.n;
  }
  u32 immCost(::Op op, i64 v) const override {
    bool imm = op == ::Op::Add ? v > -4096 && v < 4096 : logImm((u64)v, false) >= 0;
    return imm ? 0 : constCost(v);
  }
  void isel(IRModule& m, IRFunc& f, MFunc& mf) override;
  void operands(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) override;
  void schedInfo(const MInst& m, SchedInfo& s) override;
  bool addImm(const MInst& m, u32& r, i64& k) override;
  bool dispFits(const MInst& m, i64 d) override;
  u32 flagsRes() override { return RES0; }
  SpillForm spillForm(u32 reg, u8 cls) override;
  bool reloadCopy(u32 d, u32 s, MInst& m) override;
  bool fullCopy(const MInst& m) override;
  // NEON's q registers (16 bytes); SVE's slots are sized at run time (size 0, MSlot::scalable),
  // addressed in vector lengths without registers reserved for it
  u32 saveInsns(u8 cls, u32 n, bool calls) override { return (n + (cls != RC_FP && calls)) & 1 ? 0 : 2; }
  u32 spillSize(u8 cls) override { return cls == RC_VEC ? (ext & EXT_SVE ? 0 : 16) : 8; }
  u32 spillAlign(u8 cls) override { return cls == RC_VEC ? 16 : 8; }
  bool vecSpills() override { return true; }
  bool isCopy(const MInst& m, u32& d, u32& s) override;
  bool earlyDef(const MInst& m) override { return (m.aux & 3) && m.op >= STRB && m.op <= STRX; }
  bool remat(const MInst& m) override {
    if ((m.op == MOVZ || m.op == MOVN || m.op == ORRI || m.op == FMOVI || m.op == ZDUPZ || m.op == P_LA || m.op == P_ADRP || m.op == P_LAF) &&
        m.nd == 1 && m.nu == 0)
      return true;
    if (m.op == ADDI && (m.flags & MF_FRAME) && m.nd == 1 && m.nu == 1 && m.r[1] == SP)
      return true;
    if ((m.flags & MF_INARG) && m.nd == 1 && m.nu == 1 && m.r[1] == SP && (m.op == LDRX || m.op == LDRD))
      return true;
    return false;
  }
  u32 rematCost(const MInst& m) override { return m.op == P_LA || m.op == P_LAF ? 2 : 1; }
  bool invariant(const MInst& m) override;
  bool enableExt(ExtQuery q) override;
  MInst addIndex(u32 d, u32 base, u32 index, u32 shift) override;
  void afterAlloc(MFunc& f) override;
  void finalize(MFunc& f) override;
  void emit(MFunc& f, Obj& o) override;
  void emitStart(Obj& o, u32 mainIdx, u8 mainTy, bool args) override;
  u64 relocValue(const Obj& o, const Reloc& r, u64 P, u64 S) override;
  const char* opName(u16 op) override;
  const char* regName(u32 r, char* buf) override;
  u8 symKind(u16 op) override;
  u32 dwarfReg(u32 r) override;
};

}  // namespace arm
