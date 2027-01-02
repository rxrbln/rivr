// rivr - RISC-V target: RV64IMFD, RV32I with M, F and D optional
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/target.h"

namespace riscv {

enum Reg : u32 {
  ZERO = 0,
  RA = 1,
  SP = 2,
  GP = 3,
  TP = 4,
  T0 = 5,
  T1 = 6,
  T2 = 7,
  S0 = 8,
  S1 = 9,
  A0 = 10,
  A7 = 17,
  S2 = 18,
  S11 = 27,
  T3 = 28,
  T6 = 31,
  F0 = 64,
  FA0 = 74,
  FT10 = 94,
  FT11 = 95,  // f0..f31 as their own class
  V0 = 96,    // RVV v0..v31, the vector class
};

enum Op : u16 {
#define OP(op, ...) op,
#include "codegen/riscv/ops.def"
  OP_COUNT
};

enum FpFmt : u8 { FMT_S = 0,
                  FMT_D = 1,
                  FMT_H = 2,
                  FMT_Q = 3 };
inline u8 fpFmt(u8 ty) { return ty == IT_F32 ? FMT_S : ty == IT_F64 ? FMT_D
                                                   : ty == IT_F16   ? FMT_H
                                                                    : FMT_Q; }

// F_R1: R-type with one source and a fixed rs2 field
// F_THA: R-type with imm added to funct7, F_THX: imm as the whole immediate, F_THT: sources r[2], r[3]
// F_VSET vsetvli, F_VL/F_VS vector loads and stores, F_V OP-V arithmetic, F_VU splats
// F_VM a mask unary (vs1 field fixed in rs2), F_VLS/F_VSS strided loads and stores (stride rs2 last)
// F_VWR whole register loads and stores (nf from imm)
enum Fmt : u8 { F_R = 1,
                F_I,
                F_SH,
                F_LD,
                F_S,
                F_B,
                F_U,
                F_JALR,
                F_SYS,
                F_FP,
                F_R1,
                F_THA,
                F_THX,
                F_THT,
                F_VSET,
                F_VL,
                F_VS,
                F_V,
                F_VU,
                F_VM,
                F_R4,
                F_VLS,
                F_VSS,
                F_VWR };
// optional extensions
enum Ext : u32 { EXT_ZBA = 1u << 0,
                 EXT_ZBB = 1u << 1,
                 EXT_V = 1u << 2,
                 EXT_ZVBB = 1u << 3,
                 EXT_C = 1u << 4,
                 EXT_ZBS = 1u << 5,
                 EXT_ZICOND = 1u << 6,
                 EXT_ZICBOP = 1u << 7,
                 EXT_ZFA = 1u << 8,
                 EXT_ZVFHMIN = 1u << 9,
                 EXT_ZVFH = 1u << 10,
                 EXT_XTHEADVECTOR = 1u << 11,
                 EXT_ZBC = 1u << 12,
                 EXT_ZCB = 1u << 13,
                 EXT_ZVE32F = 1u << 14,  // vector lanes of at most 32 bits
                 EXT_THBA = 1u << 15,
                 EXT_THBB = 1u << 16,
                 EXT_THCONDMOV = 1u << 17,
                 EXT_THMAC = 1u << 18,
                 EXT_THMEMIDX = 1u << 19,
                 EXT_THFMEMIDX = 1u << 20,
                 EXT_F = 1u << 21,
                 EXT_D = 1u << 22,
                 EXT_ZVL128B = 1u << 23,
                 EXT_ZCA = 1u << 24,
                 EXT_ZACAS = 1u << 25,
                 EXT_ZABHA = 1u << 26,
                 EXT_ZVBC = 1u << 27,
                 EXT_ZBKB = 1u << 28 };

inline MInst mB(u16 op, u32 a, u32 b, u32 blk) {
  MInst m;
  m.op = op;
  m.nu = 2;
  m.r[0] = a;
  m.r[1] = b;
  m.sym = blk;
  return m;
}
inline MInst mU(u16 op, u32 rd, i64 imm) {
  MInst m;
  m.op = op;
  m.nd = 1;
  m.r[0] = rd;
  m.imm = imm;
  return m;
}
inline MInst mMV(u32 rd, u32 rs) { return mI(P_MV, rd, rs, 0); }

// auipc and addi, jalr, a load (I-type low part) or a store (S-type), or a 4-byte jal
enum RelKind : u16 { REL_PCREL_PAIR,
                     REL_CALL_PAIR,
                     REL_PCREL_LD,
                     REL_PCREL_ST,
                     REL_JAL,
                     REL_ALIGN,
                     REL_GP_I,
                     REL_GP_S,
                     REL_CJAL,  // RV32's c.jal
                     REL_TPREL,
                     REL_TLS_GOT };  // auipc and a load of a thread-local variable's offset (PIC objects)
// byte d of global g is in reach of gp
inline bool nearGp(const Global& g, i64 d) { return g.near && d >= 0 && (u64)d < g.size; }
// a pair the linker may shorten to an access from gp
const u16 REL_RELAX = 0x100;

void li(Vec<MInst>& out, u32 rd, i64 v, u32 exts, bool w64);

struct RISCV : Target {
  bool w64, krnl;
  explicit RISCV(bool rv64, bool krnl = false);
  u32 constCost(i64 v) const override {
    Vec<MInst> t;
    li(t, 0, v, ext, w64);
    return t.n;
  }
  u32 immCost(::Op op, i64 v) const override { return fits12(v) ? 0 : constCost(v); }
  void isel(IRModule& m, IRFunc& f, MFunc& mf) override;
  void operands(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) override;
  void schedInfo(const MInst& m, SchedInfo& s) override;
  bool addImm(const MInst& m, u32& r, i64& k) override {
    if (m.op != ADDI || m.r[0] != m.r[1] || !m.r[0] || (m.flags & (MF_FRAME | MF_INARG | MF_DATA)))
      return false;
    r = m.r[0];
    k = m.imm;
    return true;
  }
  bool dispFits(const MInst& m, i64 d) override;
  SpillForm spillForm(u32 reg, u8 cls) override;
  u32 spillSize(u8 cls) override { return cls == RC_VEC ? 0 : (cls == RC_FP ? ext & EXT_D : w64) ? 8
                                                                                                 : 4; }
  // their addresses take mul (finalize)
  bool scalableSpills() override { return (ext & EXT_V) && !(ext & EXT_XTHEADVECTOR) && (features & FT_MUL); }
  void reserveScalable(MFunc& f) override;
  bool reloadCopy(u32 d, u32 s, MInst& m) override;
  bool fullCopy(const MInst& m) override;
  bool isCopy(const MInst& m, u32& d, u32& s) override;
  bool earlyDef(const MInst& m) override {
    return (m.op >= VZEXT_VF2 && m.op <= VNCLIPU_WI) || (m.op >= VWADDU_VV && m.op <= VWSLL_VI) ||
           m.op == VFWMUL_VV || m.op == VSLIDE1UP_VX || m.op == VFSLIDE1UP_VF;
  }
  bool remat(const MInst& m) override {
    if (m.nd != 1)
      return false;
    if (!m.nu && (m.op == LUI || m.op == P_LA || m.op == P_LAF || m.op == FLI))
      return true;
    if (m.nu == 1 && m.r[1] == ZERO && (m.op == ADDI || m.op == BSETI))
      return true;
    if (m.nu == 1 && m.r[1] == SP &&
        ((m.op == ADDI && (m.flags & MF_FRAME)) || ((m.flags & MF_INARG) && (m.op == LD || m.op == FLD || (!w64 && (m.op == LW || m.op == FLW))))))
      return true;
    return false;
  }
  u32 rematCost(const MInst& m) override { return m.op == P_LA || m.op == P_LAF ? 2 : 1; }
  bool invariant(const MInst& m) override;
  bool enableExt(ExtQuery q) override;
  // the letter after the Z names the extension it belongs to (zvbb: v, zcb: c)
  bool extOf(std::string_view ext, std::string_view base) override { return base.size() == 1 && ext.size() > 2 && ext[0] == 'z' && ext[1] == base[0]; }
  void floatAbi();
  void archNames();
  void archAttribute();
  void afterAlloc(MFunc& f) override;
  void finalize(MFunc& f) override;
  void emit(MFunc& f, Obj& o) override;
  void emitStart(Obj& o, u32 mainIdx, u8 mainTy, bool args) override;
  void applyReloc(Obj& o, const Reloc& r, u64 P, u64 S) override;
  u64 relocValue(const Obj& o, const Reloc& r, u64 P, u64 S) override;
  void elfRelocs(const Reloc& r, Vec<ElfReloc>& out) override;
  void elfBranches(const Obj& o, u32 start, u32 end, Vec<ElfBranch>& out) override;
  const char* opName(u16 op) override;
  const char* regName(u32 r, char* buf) override;
  u8 symKind(u16 op) override;
  u32 dwarfReg(u32 r) override;
};

RIVR_NOINLINE void elimRedundantVsetvli(MFunc& f, bool preAlloc);

}  // namespace riscv
