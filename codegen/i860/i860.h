// rivr - Intel i860XR target, Linux/i860 ABI
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/target.h"

namespace i860 {

// r0 reads zero, r1 holds the return address, r2 is sp, r30 the thread
// pointer, r31 the encoder's temporary. f0/f1 read zero; F0 + k is fk:
// doubles and singles live in even registers (a pair), odd ones are only
// calling convention locations and the high words of pairs
enum Reg : u32 {
  R0 = 0,
  R1 = 1,
  SP = 2,
  R16 = 16,
  R28 = 28,
  R29 = 29,
  R30 = 30,
  R31 = 31,
  F0 = 32,
  F8 = 40,
};
inline bool isFOdd(u32 r) { return r >= F0 && r < F0 + 32 && ((r - F0) & 1); }
inline bool isFP(u32 r) { return r >= F0 && r < F0 + 32; }

// compare instructions setting CC, a and b in operand order: CK_XOR (CC:
// a == b), CK_SUBS (a < b signed), CK_SUBSR (a > b), CK_SUBU (a >= b
// unsigned), CK_SUBUR (a <= b), CK_AND ((a & b) == 0); the FP ones pfeq
// (a == b), pfgt (a > b), pfgtr (a < b), and CK_PFLE (a <= b) as pfgt b, a or
// pfeq: the kernel emulates pfle of NaNs like pfgt, the hardware sets CC
enum CmpKind : u8 { CK_XOR,
                    CK_SUBS,
                    CK_SUBSR,
                    CK_SUBU,
                    CK_SUBUR,
                    CK_AND,
                    CK_PFEQ,
                    CK_PFGT,
                    CK_PFGTR,
                    CK_PFLE };

// r[0] is the destination, r[1], r[2] the sources
enum Op : u16 {
#define OP(op, ...) op,
#include "codegen/i860/ops.def"
  OP_COUNT
};

// call; orh and or of an address; orh of the adjusted high half; the low
// half in a load's field (keeping its low 0 to 3 bits) or st.x's split one
enum RelKind : u16 { REL_PC26,
                     REL_ABS,
                     REL_HA,
                     REL_LO0,
                     REL_LO1,
                     REL_LO2,
                     REL_LO3,
                     REL_SPLIT0,
                     REL_SPLIT1,
                     REL_PC_HL };

const u32 AUX_D = 1u << 30, AUX_UPD = 1u << 29, AUX_UREG = 1u << 28;

struct I860 : Target {
  I860();
  RuntimeHelpers helpers() override;
  void isel(IRModule& m, IRFunc& f, MFunc& mf) override;
  void operands(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) override;
  void schedInfo(const MInst& m, SchedInfo& s) override;
  MInst spillLoad(u32 reg, u32 slot, u8 cls) override;
  MInst spillStore(u32 reg, u32 slot, u8 cls) override;
  u32 spillSize(u8 cls) override { return cls == RC_INT ? 4 : 8; }
  bool isCopy(const MInst& m, u32& d, u32& s) override;
  bool earlyDef(const MInst& m) override { return m.op >= PFADD && m.op <= PFSM; }
  bool branchDef(const MInst& m) override { return m.op == BLA; }
  // pic addresses come from call .+8 (r1)
  bool writesRA(const MInst& m) override { return pic && (m.op == P_LA || m.op == P_LAF || m.op == P_LAB); }
  MInst addIndex(u32 d, u32 base, u32 index, u32 shift) override { return mR(ADDU, d, base, index); }
  bool remat(const MInst& m) override { return (m.op == LI || m.op == P_LA || m.op == P_LAF || m.op == P_HA) && m.nd == 1 && !m.nu; }
  bool invariant(const MInst& m) override;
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

// software pipelining of the counted loops of a function (pipe.cc)
void pipelineLoops(MFunc& f, I860& T);

}  // namespace i860
