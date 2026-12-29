// rivr - Motorola 68k target: 68020 with a 68881/68882 FPU or 68000, Linux ABI
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/target.h"

namespace m68k {

// data registers d0-d7 (RC_INT), address registers a0-a7 (RC_ADDR, a7 the
// stack pointer), floating-point registers fp0-fp7 (RC_FP)
enum Reg : u32 { D0 = 0,
                 D1 = 1,
                 D6 = 6,
                 D7 = 7,
                 A0 = 8,
                 A1 = 9,
                 A5 = 13,
                 A6 = 14,
                 SP = 15,
                 FP0 = 16,
                 FP1 = 17,
                 FP6 = 22,
                 FP7 = 23 };
constexpr u32 NFILE = 8;  // the registers of each file
// trap #0: the number in d0, arguments in d1-d5 and a0, the result in d0
inline constexpr u32 sysRegs[] = {D0 + 1, D0 + 2, D0 + 3, D0 + 4, D0 + 5, A0};
inline bool isD(u32 r) { return r < 8; }
inline bool isA(u32 r) { return r >= 8 && r < 16; }

// Memory operands: loads r[0] = d, r[1] = base; stores r[0] = base, r[1] =
// value; MF_DATA has no base register (absolute global sym + imm), the
// operands after it move up; an index r[m.index] << shift is the last use.
// Two-address operations have r[0] = def and r[1] = use of the same vreg.
enum Op : u16 {
#define OP(op, ...) op,
#include "codegen/m68k/ops.def"
  OP_COUNT
};

// condition codes of Bcc, Scc
enum Cond : u8 { CT = 0,
                 CF = 1,
                 CHI = 2,
                 CLS = 3,
                 CCC = 4,
                 CCS = 5,
                 CNE = 6,
                 CEQ = 7,
                 CGE = 12,
                 CLT = 13,
                 CGT = 14,
                 CLE = 15 };
// 68881 predicates, the inverse is pred ^ 0xf
enum FCond : u8 { FEQ = 1,
                  FOGT = 2,
                  FOGE = 3,
                  FOLT = 4,
                  FOLE = 5,
                  FNE = 14 };
// implicit register bits of P_ENTRY, P_CALL and P_RET (aux)
enum : u32 { B_D0 = 1,
             B_D1 = 2,
             B_A0 = 4,
             B_FP0 = 8,
             B_FP1 = 16,
             B_A1 = 32 };
enum RelKind : u16 { REL_ABS32,
                     REL_TLS32,
                     REL_PC32 };
const u32 RA_DWARF = 24;
// aux of a load or store: (an)+ and -(an), the address register stepped by the size
const u32 AUX_POST = 1u << 30, AUX_PRE = 1u << 29;
// aux of FADD to FDIV, FSQRT, FFIX and the memory forms: at double precision in a
// function at extended precision (M68K::extended)
const u32 AUX_F64 = 1u << 28;
// 68040: rounded to single, to double by the instruction itself (fsadd, fdadd)
const u32 AUX_FS = 1u << 27, AUX_FD = 1u << 26;

inline MInst m2(u16 op, u32 d, u32 s) { return mR(op, d, d, s); }
inline MInst m2i(u16 op, u32 d, i64 imm) { return ::mI(op, d, d, imm); }
inline MInst m1(u16 op, u32 d, u32 s) { return ::mI(op, d, s, 0); }
inline MInst mI(u32 d, i64 imm) {
  MInst m;
  m.op = MOVEI;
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

// extensions of the 68000, the first two in the baseline
enum : u32 { EXT_FPU = 1,
             EXT_020 = 2,
             EXT_040 = 4,
             EXT_060 = 8 };

struct M68K : Target {
  M68K(bool amiga = false);
  // the function has f128 values: at extended precision, but for its calls
  bool extended = false;
  bool fpuAfter = false;  // "fpu" named before "020"
  u32 spillSize(u8 cls) override { return cls != RC_FP ? 4 : extended ? 12
                                                                      : 8; }
  u32 spillAlign(u8 cls) override { return cls == RC_FP && !extended ? 8 : 4; }
  bool enableExt(ExtQuery q) override;
  // the 68000 has no coprocessor interface for the FPU
  const char* extNeeds(std::string_view name) override { return ext & EXT_020 || name == "all" ? nullptr : "020"; }
  RuntimeHelpers helpers() override;
  // calls a function in start code: bsr.l, jsr of the 68000
  void startCall(Obj& o, u32 fn);
  void isel(IRModule& m, IRFunc& f, MFunc& mf) override;
  // -mieee: subnormal double products and quotients rounded once
  bool ieee = false;
  bool machineOption(std::string_view name) override {
    if (name == "ieee")
      ieee = true;
    else if (name == "no-ieee")
      ieee = false;
    else
      return false;
    return true;
  }
  void operands(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) override;
  SpillForm spillForm(u32 reg, u8 cls) override;
  bool foldSpill(const MFunc& f, MInst& m, u32 j, u32 slot) override;
  bool isCopy(const MInst& m, u32& d, u32& s) override;
  bool remat(const MInst& m) override {
    return (m.op == MOVEI || m.op == FMOVEI || m.op == P_LA || m.op == P_LAF) && m.nd == 1 && m.nu == 0;
  }
  void finalize(MFunc& f) override;
  void emit(MFunc& f, Obj& o) override;
  void emitStart(Obj& o, u32 mainIdx, u8 mainTy, bool args) override;
  void startAmiga(Obj& o, u32 mainIdx, u8 mainTy, bool args);
  void applyReloc(Obj& o, const Reloc& r, u64 P, u64 S) override;
  void elfRelocs(const Reloc& r, Vec<ElfReloc>& out) override;
  const char* opName(u16 op) override;
  const char* regName(u32 r, char* buf) override;
  u8 symKind(u16 op) override;
  u32 dwarfReg(u32 r) override;
};

// read-modify-write: the Dn,<ea> word and the immediate one (addi, subi,
// andi, ori, eori); size bits 6-7 added by the emitter
inline constexpr RmwForm rmwForms[] = {
    {::Op::Add, true, ADDMR, ADDMI, 0xD000, 0x0600},
    {::Op::Sub, false, SUBMR, SUBMI, 0x9000, 0x0400},
    {::Op::And, true, ANDMR, ANDMI, 0xC000, 0x0200},
    {::Op::Or, true, ORMR, ORMI, 0x8000, 0x0000},
    {::Op::Xor, true, EORMR, EORMI, 0xB000, 0x0A00},
};

}  // namespace m68k
