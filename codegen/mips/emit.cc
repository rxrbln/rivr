// rivr - MIPS frame layout, hazards, branch relaxation and binary encoding
// (o32 MIPS II and n64 MIPS IV, both byte orders)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "mips.h"
#include "codegen/emit.h"
#include "codegen/frame.h"

namespace mips {

static constexpr char names[] =
#define OP(op, name, ...) name "\0"
#include "codegen/mips/ops.def"
    ;

enum EncFmt : u8 { EF_R = 1,
                   EF_RSH,
                   EF_I,
                   EF_LD,
                   EF_ST,
                   EF_FLD,
                   EF_FST,
                   EF_F2,
                   EF_F1,
                   EF_SPEC3,
                   EF_MTC,
                   EF_MFC,
                   EF_V3R,
                   EF_VVEC,
                   EF_VBIT,
                   EF_V3RF,
                   EF_V2RF,
                   EF_VELM,
                   EF_V2R };
static constexpr OpRow<u16> ops[OP_COUNT + 1] = {
#define OP(op, name, ...) {__VA_ARGS__},
#include "codegen/mips/ops.def"
};
// a row past the opcodes (OP_ASM, OP_TABLE, markers): zeros
static const OpRow<u16>& row(u32 op) { return ops[std::min<u32>(op, OP_COUNT)]; }

// R_MIPS_26, PCHI16, PCLO16, HI16, LO16; n64: HIGHEST, HIGHER, HI16, LO16
static const RelocRow relocRows32[] = {
    {REL_26, 0, 4, 0x3ffffff, 2},
    {REL_PCHL, 0, 64, 0xffff, 16, 0x8000},
    {REL_PCHL, 4, 65, 0xffff, 0, 0, 4},
    {REL_TPREL, 0, 49, 0xffff, 16, 0x8000},
    {REL_TPREL, 4, 50, 0xffff},
    {REL_ABS, 0, 5, 0xffff, 16, 0x8000},
    {REL_ABS, 4, 6, 0xffff},
};
static const RelocRow relocRows64[] = {
    {REL_26, 0, 4, 0x3ffffff, 2},
    {REL_PCHL, 0, 64, 0xffff, 16, 0x8000},
    {REL_PCHL, 4, 65, 0xffff, 0, 0, 4},
    {REL_TPREL, 0, 49, 0xffff, 16, 0x8000},
    {REL_TPREL, 4, 50, 0xffff},
    {REL_ABS, 0, 29, 0xffff, 48, 0x8000},
    {REL_ABS, 4, 28, 0xffff, 32, 0x8000},
    {REL_ABS, 12, 5, 0xffff, 16, 0x8000},
    {REL_ABS, 20, 6, 0xffff},
};

MIPS::MIPS(bool be, bool n64, bool krnl) : w64(n64), krnl(krnl) {
  if (n64)
    setRelocs(relocRows64);
  else
    setRelocs(relocRows32);
  stackAlign = n64 ? 16 : 8;
  frameEdges = saveApart = true;
  trap = 0x0000000d;  // break
  trapBytes = 4;
  name = n64  ? (krnl ? "mips64-krnl" : be ? "mips64"
                                           : "mips64el")
         : be ? (krnl ? "mips-krnl" : "mips")
              : (krnl ? "mipsel-krnl" : "mipsel");
  bigEndian = be;
  is64 = n64;
  dwarfSP = SP;
  dwarfRA = RA;
  elfMachine = 8;  // EM_MIPS
  // EF_MIPS_ARCH_2 with EF_MIPS_ABI_O32, or EF_MIPS_ARCH_4 (n64 is the
  // 64-bit class); EF_MIPS_NOREORDER
  elfFlags = n64 ? 0x30000001 : 0x10001001;
  elfAbs32 = 2;                // R_MIPS_32
  elfAbsWord = n64 ? 18 : 2;   // R_MIPS_64
  elfTlsWord = n64 ? 41 : 39;  // R_MIPS_TLS_DTPREL64, 32
  elfTlsBias = 0x8000;
  // shared objects: R_MIPS_REL32 (n64: with R_MIPS_64 as its second type),
  // without a symbol by the load address, REL; EF_MIPS_PIC | EF_MIPS_CPIC
  elfRelative = elfDynWord = 3 | (n64 ? 18u << 8 : 0u);
  dynRel = true;
  mipsDynamic = true;
  elfFlagsShared = 6;
  picObjects = false;
  startSym = "__start";  // the default entry of MIPS linkers
  cc = n64 ? CC_N64 : CC_O32;
  longDouble = n64 ? RF_QUAD : RF_64;
  // n64 keeps 32-bit values sign extended, also unsigned ones
  abiExt = n64 ? ABI_EXT_SEXT32 : ABI_EXT_TYPE;
  // MIPS IV has conditional moves; misaligned words need lwl/lwr pairs.
  // madd.fmt rounds the product except on the R8000 (MIPS IV manual rev.
  // 3.2, B 6.2): contraction only (FT_MADD), not fma()
  // without a vector unit: lanes in integer words
  wordLanes = 12;
  features = FT_ATOMIC | FT_MUL | FT_DIV | FT_REM | FT_FSQRT | FT_FDIV | FT_FMOVE | (n64 ? (u64)(FT_PREFETCH_OP | FT_SELECT | FT_FSELECT | FT_FMINMAX | FT_DIV32 | FT_MADD | FT_INDEXED) : 0ull);
  // pref (--cpu +pref): the R10000's 32-byte D-cache lines (Linux c-r4k.c),
  // 256 bytes ahead as Linux's page copy on it (mm/page.c, tuned on an Origin 200)
  prefetchAhead = 256;
  prefetchLine = 32;
  // MIPS IV: float loads and stores at base + index (lwxc1, sdxc1, ...)
  if (n64) {
    addr.index(1);
    addr.fpIndex = true;
  }
  // constant products: what CpuModel::mulDigits gives for the R4000 and R10000
  mulDigits = 4;
  pageSize = krnl ? 4096 : 0x10000;
  baseAddr = !krnl ? 0x400000 : n64 ? 0x1000000000ull
                                    : 0x10000000;
  // temporaries ($8-$11 are a4-a7 on n64), results, arguments, then s0-s7, s8
  addRange(RC_INT, n64 ? 12 : 8, 15, false, true, 1);
  addRange(RC_INT, V0, V1, true, true, 1);
  addRange(RC_INT, A0, n64 ? 11 : 7, true, true, 1);
  addRange(RC_INT, 16, 23, false, true, -1);
  addRange(RC_INT, S8, S8, false, true, -1);
  ri.callerSaved.set(1);
  ri.callerSaved.set(T8);
  ri.callerSaved.set(T9);
  ri.callerSaved.set(RA);
  ri.ra = RA;
  setScratch(RC_INT, T8, T9, 3);
  // o32 (FR=0): doubles in even/odd pairs, only even registers; f20-f30
  // callee saved. n64: 32 registers, f24-f31 callee saved
  addRange(RC_FP, F0, F0 + (n64 ? 23 : 19), false, false, 1);
  addRange(RC_FP, F0 + (n64 ? 24 : 20), F0 + 31, false, false, n64 ? -1 : 0);
  if (!n64)
    for (u32 r = 20; r < 32; r += 2)
      ri.calleeSaved.set(F0 + r);
  static constexpr u8 o32[] = {2, 4, 6, 8, 10, 14, 12, 0, 20, 22, 24, 26, 28, 30};
  static constexpr u8 n64o[] = {1, 3, 4, 5, 6, 7, 8, 9, 10, 11, 20, 21, 19, 18, 17, 16, 15, 14, 13, 12, 2, 0,
                                24, 25, 26, 27, 28, 29, 30, 31};
  initRegs(RC_FP, n64 ? n64o : o32, n64 ? countof(n64o) : countof(o32), F0, F0 + (n64 ? 22 : 16), F0 + (n64 ? 23 : 18), 3);
  // set_thread_area; rdhwr $3, $29 (the register the kernel's emulation of it is fast with)
  tls = {n64 ? "syscall(5242, tp);" : "syscall(4283, tp);", krnl ? 0u : n64 ? 5009u
                                                                            : 4090u,
         0, 0x7000, 0x802,
         "asm volatile(0x7c03e83b as u32 : \"$3\"(tp));"};
  if (!krnl) {
    // $1 (at) is emitter scratch; t8-t9 are ri.scratch / PIC call target
    setRange(ri.localRegs, 2, 15);
    if (n64)
      setRange(ri.localRegs, F0, F0 + 21);
    else
      for (u32 r = 0; r < 16; r += 2)
        ri.localRegs.set(F0 + r);
    ri.directCall = P_CALL;
    ri.tailCall = P_TAIL;
    ri.entry = P_ENTRY;
  }
  static constexpr ImpOpBits imp = ops;
  impOpBits = imp.w;
}

// MIPS32r1/r2 and MIPS64r1/r2: r1 adds 3-register mul, clz, conditional moves
// and hardware FPU interlocks; r2 adds rotates, byte swaps, seb/seh, ext/ins,
// FP madd and indexed FP loads; msa adds the 128-bit SIMD module (w0-w31
// aliased onto f0-f31); pref enables -O3 prefetching
bool MIPS::enableExt(ExtQuery q) {
  bool hadMsa = ext & EXT_MSA;
  static constexpr ExtEntry exts[] = {
      {"pref", 0, FT_PREFETCH},
      {"r1", EXT_R1, FT_SELECT | FT_FSELECT | FT_FMINMAX | FT_CLZ | FT_COUNT32},
      {"r2", EXT_R1 | EXT_R2, FT_ROT32 | FT_BSWAP | FT_SELECT | FT_FSELECT | FT_FMINMAX | FT_CLZ | FT_COUNT32 | FT_MADD | FT_INDEXED | FT_FIELD},
      {"msa", EXT_MSA, FT_VEC},
  };
  if (!enableExtTable(q, exts, countof(exts)))
    return false;
  if (ext & EXT_R2) {
    if (w64)
      features |= FT_ROT64;
    mulDigits = 2;
    addr.index(1);
    addr.fpIndex = true;
    elfFlags = (elfFlags & 0x0fffffff) | (w64 ? 0x80000000u : 0x70000000u);  // EF_MIPS_ARCH_64R2, 32R2
  } else if (ext & EXT_R1) {
    mulDigits = 2;
    elfFlags = (elfFlags & 0x0fffffff) | (w64 ? 0x60000000u : 0x50000000u);  // EF_MIPS_ARCH_64, 32
  }
  if ((ext & EXT_MSA) && !hadMsa) {
    if (!(ext & EXT_R2))
      elfFlags = (elfFlags & 0x0fffffff) | (w64 ? 0x80000000u : 0x70000000u);  // EF_MIPS_ARCH_64R2, 32R2
    if (!w64)
      elfFlags |= 0x400u;  // EF_MIPS_NAN2008: MIPS32 MSA (P5600, r5+) requires IEEE 754-2008 NaN
    vec.bytes = 16;
    vec.regs = 30;
    vec.splatLocal = vec.splatLane = true;
    vec.avg = vec.reverse = vec.bswap = vec.bitops = vec.shiftBy = vec.unpack = vec.sad = vec.dotw = vec.slp = true;
    vec.abd = 1 | 2 | 4;
    vec.accw = 2;
    vec.perm = 16;
    vec.zip[0] = vec.zip[1] = 1 | 2 | 4 | 8;
    vec.lanes = 16;
    vec.ownLanes = bigEndian;
    vec.casts = !bigEndian;
    vec.shiftVar[0] = vec.shiftVar[1] = (u8)(1 | 2 | 4 | (w64 ? 8 : 0));
    vec.own16 = O16_ZIP | O16_PERM | O16_SHUFFLE | O16_SELECT | (w64 && !bigEndian ? (u16)O16_LANES : 0u);
    u32 nInt = w64 ? 4u : 3u;
    for (u32 k = 0; k < nInt; k++)
      vec.caps[k] = VC_INT | VC_MUL | VC_CMP | VC_LT | VC_LTU | VC_SMIN | VC_UMIN | VC_USAT | VC_ABS | VC_RED | VC_EXTRACT |
                    (k + 1 < nInt ? (u32)VC_NARROW : 0u);
    vec.caps[4] = VC_FLOAT | VC_FSQRT | VC_FMA | VC_FMIN | VC_RED | VC_LOGIC | VC_CMP | VC_LT | VC_CVT | VC_FTOI;
    vec.caps[5] = VC_FLOAT | VC_FSQRT | VC_FMA | VC_FMIN | VC_RED | VC_LOGIC | VC_CMP | VC_LT | (w64 ? (u32)(VC_CVT | VC_FTOI) : 0u);
    vec.fround[0] = vec.fround[1] = 1u << FR_EVEN;
    // w0-w31 alias f0-f31 (FR=1): callee-saved FPRs preserve only their low 64 bits
    if (w64) {
      static constexpr u8 n64v[] = {1, 3, 4, 5, 6, 7, 8, 9, 10, 11, 20, 21, 0, 2, 19, 18, 17, 16, 15, 14, 13, 12,
                                    24, 25, 26, 27, 28, 29, 30, 31};
      for (u8 r : n64v)
        ri.order[RC_VEC].push(F0 + r);
      setRange(ri.vecClobbered, F0 + 24, F0 + 31);
      setScratch(RC_VEC, F0 + 22, F0 + 23, 3);
    } else {
      static constexpr u8 o32v[] = {1, 3, 5, 7, 9, 11, 13, 15, 17, 19, 21, 23, 25, 27, 29, 31,
                                    2, 4, 6, 8, 10, 14, 12, 0, 20, 22, 24, 26, 28, 30};
      for (u8 r : o32v) {
        ri.allocatable.set(F0 + r);
        ri.order[RC_VEC].push(F0 + r);
      }
      for (u32 r = 21; r < 32; r += 2)
        ri.callerSaved.set(F0 + r);
      for (u32 r = 20; r < 32; r += 2)
        ri.vecClobbered.set(F0 + r);
      setScratch(RC_VEC, F0 + 16, F0 + 18, 3);
    }
  }
  return true;
}

// implicit operands: P_ENTRY and P_CALL aux bits 0-7 for $4-$11, 8-15 for
// f12-f19; P_RET's bits the result registers (v0, v1, a0..; f0, f2, ..., f1)
void MIPS::operands(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) {
  static constexpr u8 regs[] = {A0, A0 + 1, A0 + 2, A0 + 3, A0 + 4, A0 + 5, A0 + 6, A0 + 7,
                                F12, F12 + 1, F12 + 2, F12 + 3, F12 + 4, F12 + 5, F12 + 6, F12 + 7};
  static constexpr u8 rets[] = {V0, V0 + 1, A0, A0 + 1, A0 + 2, A0 + 3, A0 + 4, A0 + 5,
                                F0, F0 + 2, F0 + 4, F0 + 6, F0 + 8, F0 + 10, F0 + 12, F0 + 14, F0 + 1};
  static constexpr CallOps co = {P_ENTRY, P_CALL, P_CALLR, P_TAIL, P_RET, countof(regs), regs, 0x1ffffu, countof(rets), rets};
  if (stdOperands(m, co, uses, defs, clobber)) {
    // pic: t9 holds the function's address at its entry
    if (m.op == P_ENTRY && pic)
      defs.push(T9);
    return;
  }
  switch (m.op) {
  case MUL:
    defs.push(HI);
    defs.push(LO);
    break;
  case SYSCALL:
    uses.push(V0);
    for (u32 k = 0; k < m.aux && k < (w64 ? 8u : 4u); k++)
      uses.push(A0 + k);
    defs.push(V0);
    clobber = true;
    break;
  case ATOMIC_RMW:
  case ATOMIC_CAS:
    if (m.op == ATOMIC_RMW && m.imm == AO_FENCE)
      break;
    for (u32 k = 0; k < (m.op == ATOMIC_CAS ? 3u : 2u); k++)
      uses.push(A0 + k);
    defs.push(V0);
    defs.push(V1);
    break;
  default: break;
  }
}

// FCC0 as the scheduler's implicit resource (HI and LO are operands); hazard
// nops come later
void MIPS::schedInfo(const MInst& m, SchedInfo& s) {
  if (applySched(m, s, row(m.op).sched))
    return;
  if (m.op == MULT || m.op == MULTU)
    s.cls = w64 && !m.aux ? OC_MUL64 : OC_MUL;
  else if (m.op == DIV || m.op == DIVU)
    s.cls = w64 && !m.aux ? OC_DIV64 : OC_DIV;
}

// li sequences, addresses, float/vector constants (aux 1 / 4: load from the pool)
bool MIPS::invariant(const MInst& m) {
  return row(m.op).flags & OF_INV || (m.op == LDC1 && m.aux == 1) || (m.op == V_LD && (m.aux & 4));
}

SpillForm MIPS::spillForm(u32, u8 cls) {
  if (cls == RC_VEC)
    return {V_LD, V_ST, SP, 3};
  if (cls == RC_FP)
    return {LDC1, SDC1, SP};
  return w64 ? SpillForm{LD, SD, SP} : SpillForm{LW, SW, SP};
}
bool MIPS::reloadCopy(u32 d, u32 s, MInst& m) {
  if (m.op == V_LD && ri.cls[d] == RC_FP && ri.cls[s] == RC_FP) {
    setI(m, V_MV, d, s, 0);
    return true;
  }
  return false;
}
bool MIPS::isCopy(const MInst& m, u32& d, u32& s) { return isCopyOp(m, d, s, P_MV, P_FMV, V_MV); }

// r0..r31 are 0..31, f0..f31 32..63, hi and lo 64 and 65 (as GCC)
u32 MIPS::dwarfReg(u32 r) { return r >= F0 ? 32 + r - F0 : r == HI || r == LO ? 64 + r - HI
                                                                              : r; }

// Frame: the outgoing arguments (o32: from the 16-byte home area of a0-a3
// on), locals, saved registers and ra; sp 8-byte aligned on o32, 16 on n64
void MIPS::finalize(MFunc& f) {
  FrameSpec spec;
  spec.sp = SP;
  spec.nPhys = NPHYS;
  spec.intSize = w64 ? 8 : 4;
  spec.raSize = w64 ? 8 : 4;
  spec.frameAlign = w64 ? 16 : 8;
  spec.keepFlags = MF_HERE | MF_DBG | MF_DATA | MF_VOL;
  FrameResult fr;
  layoutFrame(f, spec, fr);
  if (w64)
    emitStandardFrame(f, fr, StdFrameOps{ADDIU, SD, LD, SDC1, LDC1, SD, LD, P_RET, P_TAIL, SP, RA, true, P_J});
  else
    emitStandardFrame(f, fr, StdFrameOps{ADDIU, SW, LW, SDC1, LDC1, SW, LW, P_RET, P_TAIL, SP, RA, true, P_J});
}

// an o32 double register is a pair (FR=0; FR=1 with MSA): the even one holds
// the low word (the second on big endian), the odd one the high word
void MIPS::savedCfi(Vec<MInst>& out, u32 r, u32 dw, i64 off, bool save) {
  bool pair = !w64 && !(ext & EXT_MSA) && ri.cls[r] == RC_FP;
  Target::savedCfi(out, r, dw, off + (pair && bigEndian ? 4 : 0), save);
  if (pair) {
    pushCfi(out, P_NOP, dw + 1, off + (bigEndian ? 0 : 4), save);
    out.back().imm = 1;
  }
}

// Hazards of MIPS II to IV (MIPS IV manual, appendix on instruction
// hazards; the load delay slot ended with MIPS II): the instructions needed
// between a and b, a or b null for any instruction. mult and div must not
// follow mfhi or mflo within two instructions; on MIPS II (o32) the GPR of
// mfc1 and the FPR of mtc1 are not ready for the next instruction, nor
// FCC0 of c.cond for bc1t or bc1f. Each instruction counts once, its own
// first and last word being what matters.
static bool hiloW(const MInst& m) { return m.op >= MULT && m.op <= DIVU; }
static bool bc1(const MInst& m) { return m.op == BC1T || m.op == BC1F; }
const u32 HAZARD_WINDOW = 2;
const u32 FCC = NPHYS - 1;  // FCC0 as a register of the delay slot filler
u32 MIPS::hazard(const MInst* a, const MInst* b) { return hazardIn(nullptr, a, b); }
u32 MIPS::hazardIn(const MFunc* f, const MInst* a, const MInst* b) {
  if ((!a || a->op == MFHI || a->op == MFLO) && (!b || hiloW(*b)))
    return 2;
  if (w64 || (ext & (EXT_R1 | EXT_MSA)))
    return 0;
  if (!b)
    return a->op == MFC1 || a->op == MTC1 || a->op == FCMP ? 1 : 0;
  if (a && !(a->op == MFC1 || a->op == MTC1))
    return a->op == FCMP && bc1(*b) ? 1 : 0;
  if (bc1(*b))
    return !a ? 1 : 0;
  if (!f && b->op == OP_ASM)
    return 1;
  Vec<u32> uses, defs;
  bool clob;
  if (f)
    instOperands(*this, *f, *b, uses, defs, clob);
  else
    operands(*b, uses, defs, clob);
  for (u32 r : uses)
    if (!a || r == a->r[0])
      return 1;
  return 0;
}

// Nops where hazards need them, in layout order: a transfer and its delay
// slot separate the code before it from its target, a jump that emission
// may drop counts nothing.
void MIPS::hazards(MFunc& f) {
  Vec<MInst> win;  // the last instructions, latest last
  auto add = [&](const MInst& m) {
    if (win.n == HAZARD_WINDOW)
      win.erase(0);
    win.push(m);
  };
  for (MBlock& b : f.blocks) {
    Vec<MInst> out;
    out.reserve(b.insts.n);
    for (const MInst& m : b.insts) {
      bool none = (m.flags & MF_DBG) || m.op == OP_TABLE || m.op == P_ENTRY || m.op == P_J || (m.op == P_NOP && m.imm);
      if (none) {
        out.push(m);
        continue;
      }
      u32 need = 0;
      for (u32 j = 0; j < win.n; j++) {
        u32 h = hazardIn(&f, &win[win.n - 1 - j], &m);
        if (h > j + need)
          need = h - j;
      }
      for (u32 k = 0; k < need; k++) {
        MInst& n = pushP(out, P_NOP);
        n.line = m.line;
        n.file = m.file;
        n.site = m.site;
        add(n);
      }
      out.push(m);
      add(m);
    }
    b.insts = std::move(out);
  }
}

// --- encoding ---

static u32 gpr(u32 r) { return r & 31; }
static u32 fpr(u32 r) { return (r - F0) & 31; }
static constexpr u32 rtype(u32 rs, u32 rt, u32 rd, u32 sa, u32 fn) { return rs << 21 | rt << 16 | rd << 11 | (sa & 31) << 6 | fn; }
static constexpr u32 itype(u32 op, u32 rs, u32 rt, i64 imm) { return op << 26 | rs << 21 | rt << 16 | ((u32)imm & 0xffff); }
static u32 cop1(u32 fmt, u32 ft, u32 fs, u32 fd, u32 fn) { return 0x11u << 26 | fmt << 21 | ft << 16 | fs << 11 | fd << 6 | fn; }
// COP1X (MIPS IV): fr, ft, fs, fd fields; madd.fmt fd, fr, fs, ft is fs * ft
// + fr; the indexed accesses have the base in fr, the index in ft
static u32 cop1x(u32 fr, u32 ft, u32 fs, u32 fd, u32 fn) { return 0x13u << 26 | fr << 21 | ft << 16 | fs << 11 | fd << 6 | fn; }
static bool fitsBranch(i64 d) { return d - 4 >= -131072 && d - 4 <= 131068; }
static bool fitsVDisp(i64 off, u32 df) { return !(off & ((1 << df) - 1)) && fits10(off >> df); }

namespace {
struct MipsEmitter : Emitter {
  MIPS& T;
  bool w64;
  MipsEmitter(MIPS& t, MFunc& fn, Obj& ob) : Emitter(fn, ob, t.bigEndian), T(t), w64(t.w64) {}
  const RegInfo* regInfo() override { return &T.ri; }
  void nops(u32 bytes) override {
    for (u32 k = 0; k < bytes; k += 4)
      b32(0);
  }

  bool isJump(const MInst& m) override { return m.op == P_J; }
  bool isCondBr(const MInst& m) override { return m.op >= BEQ && m.op <= VBNZ; }
  // beq/bne, blez/bgtz, bltz/bgez, bc1t/bc1f, bz.df/bnz.df are pairs
  void invert(MInst& m) override { m.op = (u16)(BEQ + ((m.op - BEQ) ^ 1)); }
  u8 relax(const MInst& m, i64 d) override { return fitsBranch(d) ? 0 : 1; }

  // Delay slots: every transfer's, branches predicted taken from their
  // target by branch likely (the R10000 predicts it taken, a not taken one
  // costs ~7 cycles; MIPS32/MIPS64 deprecate it, so not with r2, as GCC;
  // MSA branches have no likely form)
  bool xfer(const MInst& m) { return isJump(m) || isCondBr(m) || (m.op >= P_JR && m.op <= P_RET); }
  u8 delaySlot(const MInst& m) override {
    if (isCondBr(m))
      return FILL_BEFORE | FILL_FALL | FILL_TARGET | ((T.ext & (EXT_R1 | EXT_MSA)) || m.op >= VBZ ? FILL_ALWAYS : FILL_TAKEN);
    if (isJump(m))
      return FILL_BEFORE | FILL_TARGET;
    return xfer(m) ? FILL_BEFORE : 0;
  }
  u32 memBytes(const MInst& m) override {
    SchedInfo s;
    T.schedInfo(m, s);
    return s.bytes;
  }
  void dsInfo(const MInst& m, DsInfo& d) override {
    bool clob;
    instOperands(T, f, m, d.uses, d.defs, clob);
    dsEarly(m, d.uses, d.defs);
    if (m.op == FCMP || m.op == FSET || m.op == FMINMAX)
      d.defs.push(FCC);
    if (m.op == FCMOV)
      d.uses.push(FCC);
    d.barrier = clob || xfer(m) || m.op == P_ENTRY || m.op == SYSCALL || m.op == ATOMIC_RMW || m.op == ATOMIC_CAS || m.op == OP_ASM;
    d.call = clob;
    d.load = row(m.op).sched & SC_LOAD;
    d.store = row(m.op).sched & SC_STORE;
    bool vmemBad = (m.op == V_LD || m.op == V_ST) && !fitsVDisp(m.imm, m.aux & 3);
    d.slot = !d.barrier && m.op != P_NOP && m.op != VALL_SET && !vmemBad && !(m.flags & MF_DATA);
    // FPU arithmetic may trap; non-indexed, non-volatile loads from the frame cannot
    d.spec = d.slot && !d.store && !(m.flags & MF_VOL) && !(m.op >= FADD && m.op <= TRUNC) &&
             !(m.op >= V_FADD && m.op <= V_FTRUNC_U) && (!d.load || (!m.index && m.r[1] == SP));
  }
  void dsEarly(const MInst& m, Vec<u32>& uses, Vec<u32>& defs) override {
    if (isCondBr(m)) {
      for (u32 j = 0; j < m.nu; j++)
        uses.push(m.r[j]);
      if (m.op == BC1T || m.op == BC1F)
        uses.push(FCC);
    }
    if (m.op == P_JR || m.op == P_CALLR)
      uses.push(m.r[0]);
    if (m.op == P_RET)
      uses.push(RA);
    if (m.op == P_CALLR || (m.op == P_CALL && T.pic))
      defs.push(T9);
    if (m.op == P_CALL || m.op == P_CALLR)
      defs.push(RA);
    // pic: calls read the function's address, long jumps keep ra in t8
    if (m.op == P_CALL && m.nu)
      uses.push(m.r[0]);
    if (T.pic && (m.op == P_J || isCondBr(m)))
      defs.push(T8);
  }
  bool dsBaseAdd(const MInst& m, u32& r, i64& d) override {
    if (m.op != ADDIU || m.r[0] != m.r[1] || !fits16(m.imm))
      return false;
    r = m.r[0];
    d = m.imm;
    return true;
  }
  bool dsAdjMem(MInst& m, u32 r, i64 d) override {
    if ((m.flags & MF_DATA) || m.index)
      return false;
    if (m.op == V_LD || m.op == V_ST) {
      u32 base = m.op == V_ST ? m.r[0] : m.r[1];
      if (base != r || !fitsVDisp(m.imm + d, m.aux & 3) || (r == SP && m.imm + d < 0))
        return false;
      m.imm += d;
      return true;
    }
    u8 fmt = row(m.op).fmt;
    bool ld = fmt == EF_LD || fmt == EF_FLD, st = fmt == EF_ST || fmt == EF_FST;
    if (!ld && !st)
      return false;
    u32 base = st ? m.r[0] : m.r[1];
    if (base != r || (st && m.r[1] == r) || !fits16(m.imm + d) || (r == SP && m.imm + d < 0))
      return false;
    m.imm += d;
    return true;
  }
  u32 hazard(const MInst* a, const MInst* b) override { return T.hazardIn(&f, a, b); }
  u32 hazardWindow() override { return HAZARD_WINDOW; }
  void beforeDelaySlots() override { T.hazards(f); }

  void nop() { b32(0); }
  RIVR_NOINLINE void slotNop(const MInst& m) {
    if (!(m.ds & DS_SLOT))
      nop();
  }
  // the absolute address of sym into d: lui and addiu, on n64 from the
  // highest 16 bits down with shifts (R_MIPS_HIGHEST, HIGHER, HI16, LO16)
  RIVR_NOINLINE void la(u32 d, u16 skind, u32 sym, i64 addend) {
    reloc(REL_ABS, (u8)skind, sym, addend);
    b32(itype(15, 0, d, 0));
    if (!w64) {
      b32(itype(9, d, d, 0));
      return;
    }
    b32(itype(25, d, d, 0));
    b32(rtype(0, d, d, 16, 0x38));
    b32(itype(25, d, d, 0));
    b32(rtype(0, d, d, 16, 0x38));
    b32(itype(25, d, d, 0));
  }
  // pic: at = the function's address in base plus S - it (lui, addiu, addu)
  RIVR_NOINLINE void pcAddr(u32 d, u32 base, u16 skind, u32 sym, i64 here) {
    reloc(REL_PCHL, (u8)skind, sym, here);
    b32(itype(15, 0, AT, 0));
    b32(itype(w64 ? 25 : 9, AT, AT, 0));
    addu(d, AT, base);
  }
  // a jump beyond the branch range: through at to the block's address, its
  // delay slot the next instruction or a nop; pic: from the PC of bal,
  // ra kept in t8 (at: the jump's offset in the function)
  RIVR_NOINLINE void longJump(i64 blockOff, bool slot, i64 at = 0) {
    if (T.pic) {
      i64 v = blockOff - (at + 12);
      b32(rtype(RA, 0, T8, 0, 0x25));
      b32(0x04110001);
      b32(itype(15, 0, AT, (u32)((v + 0x8000) >> 16)));
      b32(itype(w64 ? 25 : 9, AT, AT, (u32)v));
      addu(AT, AT, RA);
      b32(rtype(T8, 0, RA, 0, 0x25));
      b32(rtype(AT, 0, 0, 0, 8));
      if (!slot)
        nop();
      return;
    }
    la(AT, RS_FUNC, f.index, blockOff);
    b32(rtype(AT, 0, 0, 0, 8));
    if (!slot)
      nop();
  }
  u32 longWords() { return T.pic ? 8 : w64 ? 8
                                           : 4; }
  void addu(u32 d, u32 a, u32 b) { b32(rtype(a, b, d, 0, w64 ? 0x2d : 0x21)); }
  // base + offset, through at beyond 16 bits; MF_DATA: lui + lo16(sym + off)
  RIVR_NOINLINE void mem(u32 op, u32 rt, u32 base, const MInst& m) {
    if (m.flags & MF_DATA) {
      u32 t = m.op >= LB && m.op <= LD ? rt : AT;
      reloc(REL_ABS, RS_DATA, m.sym, m.imm);
      b32(itype(15, 0, t, 0));
      b32(itype(op, t, rt, 0));
      return;
    }
    i64 off = m.imm;
    if (fits16(off)) {
      b32(itype(op, base, rt, off));
      return;
    }
    b32(itype(15, 0, AT, (off + 0x8000) >> 16));
    addu(AT, AT, base);
    b32(itype(op, AT, rt, off));
  }
  // MSA MI10 load/store: s10 scaled by 1 << df; out-of-range or unaligned offsets through AT
  RIVR_NOINLINE void memV(bool st, u32 df, u32 wd, u32 base, const MInst& m) {
    u32 op = (st ? 0x24u : 0x20u) | df;
    i64 off = m.imm;
    if (fitsVDisp(off, df)) {
      b32(0x1eu << 26 | ((u32)(off >> df) & 0x3ffu) << 16 | base << 11 | wd << 6 | op);
      return;
    }
    if (fits16(off)) {
      b32(itype(w64 ? 25 : 9, base, AT, off));
    } else {
      b32(itype(15, 0, AT, (off + 0x8000) >> 16));
      addu(AT, AT, base);
      b32(itype(w64 ? 25 : 9, AT, AT, off));
    }
    b32(0x1eu << 26 | AT << 11 | wd << 6 | op);
  }
  // c.cond.fmt a, b on FCC0
  void fcmp(const MInst& m, u32 a, u32 b) { b32(cop1(m.imm & 0x10 ? FMT_S : FMT_D, fpr(b), fpr(a), 0, 0x30 | (m.imm & 15))); }
  // a conditional branch by offset in words from its delay slot; likely:
  // the slot annulled when not taken (beql, ...)
  RIVR_NOINLINE void branch(u16 op, const MInst& m, i64 words, bool likely = false) {
    u32 a = gpr(m.r[0]), b = gpr(m.r[1]), o = (u32)words & 0xffff, l = likely;
    switch (op) {
    case BEQ: b32((4u + 16 * l) << 26 | a << 21 | b << 16 | o); break;
    case BNE: b32((5u + 16 * l) << 26 | a << 21 | b << 16 | o); break;
    case BLEZ: b32((6u + 16 * l) << 26 | a << 21 | o); break;
    case BGTZ: b32((7u + 16 * l) << 26 | a << 21 | o); break;
    case BLTZ: b32(1u << 26 | a << 21 | (2 * l) << 16 | o); break;
    case BGEZ: b32(1u << 26 | a << 21 | (1 + 2 * l) << 16 | o); break;
    case BC1T: b32(0x11u << 26 | 8u << 21 | (1 + 2 * l) << 16 | o); break;
    case BC1F: b32(0x11u << 26 | 8u << 21 | (2 * l) << 16 | o); break;
    case VBZ: b32(0x11u << 26 | (m.imm == 4 ? 0x0bu : 0x18u | (u32)(m.imm & 3)) << 21 | fpr(m.r[0]) << 16 | o); break;
    case VBNZ: b32(0x11u << 26 | (m.imm == 4 ? 0x0fu : 0x1cu | (u32)(m.imm & 3)) << 21 | fpr(m.r[0]) << 16 | o); break;
    }
  }

  void encode(const MInst& m, u8 reach, i64 here) override {
    u32 d = gpr(m.r[0]), a = gpr(m.r[1]), b = gpr(m.r[2]);
    u32 fmt = m.imm & 1 ? FMT_S : FMT_D;
    i64 im = m.imm;
    if ((m.op == MOVN || m.op == MOVZ) && m.aux) {
      b32(cop1(m.aux == 1 ? FMT_S : FMT_D, b, fpr(m.r[1]), fpr(m.r[0]), m.op == MOVN ? 0x13 : 0x12));
      return;
    }
    if (const OpRow<u16>& in = row(m.op); in.fmt) {
      u32 v = in.base;
      switch (in.fmt) {
      case EF_R: b32(rtype(a, b, d, 0, v)); break;
      case EF_RSH: b32(rtype(b, a, d, (v >> 9) & 1, (v & 0xff) | (w64 && (v & 0x100) ? 0x10u : 0u))); break;
      case EF_I: b32(itype(v, a, d, im)); break;
      case EF_LD: mem(v, d, a, m); break;
      case EF_ST: mem(v, a, d, m); break;
      case EF_FLD: mem(v, fpr(m.r[0]), a, m); break;
      case EF_FST: mem(v, fpr(m.r[1]), d, m); break;
      case EF_F2: b32(cop1(fmt, fpr(m.r[2]), fpr(m.r[1]), fpr(m.r[0]), v)); break;
      case EF_F1: b32(cop1(fmt, 0, fpr(m.r[1]), fpr(m.r[0]), v)); break;
      case EF_SPEC3: b32(31u << 26 | a << 16 | d << 11 | v); break;
      case EF_MTC: b32(0x11u << 26 | v << 21 | a << 16 | fpr(m.r[0]) << 11); break;
      case EF_MFC: b32(0x11u << 26 | v << 21 | d << 16 | fpr(m.r[1]) << 11); break;
      case EF_V3R: b32(0x1eu << 26 | (v >> 8) << 23 | ((u32)im & 3) << 21 | fpr(m.r[2]) << 16 | fpr(m.r[1]) << 11 | fpr(m.r[0]) << 6 | (v & 0x3f)); break;
      case EF_VVEC: b32(0x1eu << 26 | v << 21 | fpr(m.r[2]) << 16 | fpr(m.r[1]) << 11 | fpr(m.r[0]) << 6 | 0x1eu); break;
      case EF_VBIT: {
        static constexpr u32 bitDf[4] = {0x70, 0x60, 0x40, 0x00};
        u32 df = m.aux & 3, amt = (u32)im & ((8u << df) - 1);
        b32(0x1eu << 26 | v << 23 | (bitDf[df] | amt) << 16 | fpr(m.r[1]) << 11 | fpr(m.r[0]) << 6 | 0x09u);
        break;
      }
      case EF_V3RF: b32(0x1eu << 26 | (v >> 8) << 22 | ((u32)im & 1) << 21 | fpr(m.r[2]) << 16 | fpr(m.r[1]) << 11 | fpr(m.r[0]) << 6 | (v & 0x3f)); break;
      case EF_V2RF: b32(0x1eu << 26 | 0x19u << 21 | v << 17 | ((u32)im & 1) << 16 | fpr(m.r[1]) << 11 | fpr(m.r[0]) << 6 | 0x1eu); break;
      case EF_VELM: {
        static constexpr u32 elmDf[4] = {0x00, 0x20, 0x30, 0x38};
        u32 df = m.aux & 3, idx = (u32)im & ((16u >> df) - 1);
        u32 rd = (v & 16) ? d : fpr(m.r[0]), rs = (v & 32) ? a : fpr(m.r[1]);
        b32(0x1eu << 26 | (v & 15) << 22 | (elmDf[df] | idx) << 16 | rs << 11 | rd << 6 | 0x19u);
        break;
      }
      case EF_V2R: {
        u32 rs = (v & 16) ? a : fpr(m.r[1]);
        b32(0x1eu << 26 | 0x18u << 21 | (v & 7) << 18 | ((u32)im & 3) << 16 | rs << 11 | fpr(m.r[0]) << 6 | 0x1eu);
        break;
      }
      }
      return;
    }
    switch (m.op) {
    case ADDU: addu(d, a, b); break;
    case SUBU: b32(rtype(a, b, d, 0, w64 ? 0x2f : 0x23)); break;
    case ADDIU:
      if (fits16(im)) {
        b32(itype(w64 ? 25 : 9, a, d, im));
        break;
      }
      b32(itype(15, 0, AT, im >> 16));
      b32(itype(13, AT, AT, im));
      addu(d, a, AT);
      break;
    // n64: dsll, dsrl, dsra below 32, the 32 forms above
    case SLL:
    case SRL:
    case SRA: {
      static const u32 fn[] = {0, 2, 3};
      u32 k = m.op - SLL, s = (u32)im;
      if (!w64)
        b32(rtype(0, a, d, s, fn[k]));
      else
        b32(rtype(0, a, d, s & 31, (s >= 32 ? 0x3c : 0x38) + fn[k]));
      break;
    }
    case SLL32: b32(rtype(0, a, d, (u32)im, 0)); break;
    case LUI: b32(itype(15, 0, d, im)); break;
    // mult, multu, div, divu (n64: dmult, ...)
    case MULT:
    case MULTU:
    case DIV:
    case DIVU: b32(rtype(b, gpr(m.r[3]), 0, 0, 0x18 + (m.op - MULT) + (w64 && !m.aux ? 4 : 0))); break;
    case MFHI: b32(rtype(0, 0, d, 0, 0x10)); break;
    case MFLO: b32(rtype(0, 0, d, 0, 0x12)); break;
    // lwxc1 fd, index(base) 0, ldxc1 1, swxc1 fs 8, sdxc1 9
    case LWXC1:
    case LDXC1: b32(cop1x(a, b, 0, fpr(m.r[0]), m.op - LWXC1)); break;
    case SWXC1:
    case SDXC1: b32(cop1x(d, b, fpr(m.r[1]), 0, 8 + m.op - SWXC1)); break;
    case BEQ:
    case BNE:
    case BLEZ:
    case BGTZ:
    case BLTZ:
    case BGEZ:
    case BC1T:
    case BC1F:
    case VBZ:
    case VBNZ: {
      i64 dd = dest(m) - here;
      if (reach == 0) {
        branch(m.op, m, (dd - 4) >> 2, m.ds & DS_ANNUL);
        slotNop(m);
        break;
      }
      // the inverted condition skips the long jump, onto an instruction
      // from before or the fall-through in its slot, past a target's copy
      branch((u16)(BEQ + ((m.op - BEQ) ^ 1)), m, 1 + longWords() - ((m.ds & (DS_SLOT | DS_ANNUL)) == DS_SLOT));
      nop();
      longJump(dest(m), m.ds & DS_SLOT, here + 8);
      break;
    }
    // madd.s 0x20, madd.d 0x21; msub, nmadd, nmsub 8 apart
    case FMADD:
    case FMSUB:
    case FNMADD:
    case FNMSUB:
      b32(cop1x(fpr(m.r[3]), fpr(m.r[2]), fpr(m.r[1]), fpr(m.r[0]), 0x20 + 8 * (m.op - FMADD) + (fmt == FMT_D)));
      break;
    case FCMP: fcmp(m, m.r[0], m.r[1]); break;
    // 1, then 0 where FCC0 disagrees: movf/movt on MIPS IV, else a branch
    // over it (the li parts c.cond and bc1t, a MIPS II hazard)
    case FSET: {
      bool inv = im & 0x20;
      fcmp(m, m.r[1], m.r[2]);
      b32(itype(9, 0, d, 1));
      if (w64 || (T.ext & EXT_R1)) {
        b32(rtype(0, inv ? 1 : 0, d, 0, 0x01));
        break;
      }
      b32(0x11u << 26 | 8u << 21 | (inv ? 0u : 1u) << 16 | 2);
      nop();
      b32(itype(9, 0, d, 0));
      break;
    }
    case FMINMAX: {
      bool isMax = im & 2;
      u32 fd = fpr(m.r[0]), fa = fpr(m.r[1]), fb = fpr(m.r[2]);
      if (fd == fa && fd == fb)
        break;
      b32(cop1(fmt, isMax ? fa : fb, isMax ? fb : fa, 0, 0x30 | C_OLT));
      if (fd == fa) {
        b32(cop1(fmt, 0, fb, fd, 0x11));
      } else {
        if (fd != fb)
          b32(cop1(fmt, 0, fb, fd, 6));
        b32(cop1(fmt, 1, fa, fd, 0x11));
      }
      break;
    }
    case FCMOV: {
      bool inv = im;
      if (m.aux)
        b32(cop1(m.aux == 1 ? FMT_S : FMT_D, inv ? 0u : 1u, fpr(m.r[1]), fpr(m.r[0]), 0x11));
      else
        b32(rtype(a, inv ? 0 : 1, d, 0, 0x01));
      break;
    }
    case CVT: {
      u32 to = (u32)im & 0xff, from = (u32)(im >> 8) & 0xff;
      b32(cop1(from, 0, fpr(m.r[1]), fpr(m.r[0]), to == FMT_S ? 32 : to == FMT_D ? 33
                                                                 : to == FMT_W   ? 36
                                                                                 : 37));
      break;
    }
    case TRUNC: b32(cop1((u32)im & 0xff, 0, fpr(m.r[1]), fpr(m.r[0]), im & 0x100 ? 9 : 13)); break;
    case PREF: mem(51, m.aux, d, m); break;
    // errors come back as a positive errno with a3 set: -errno like elsewhere
    case SYSCALL:
      b32(0x0000000c);
      if (!T.krnl) {
        b32(4u << 26 | A3 << 21 | 2);
        nop();
        b32(rtype(0, V0, V0, 0, w64 ? 0x2f : 0x23));
      }
      break;
    // ll/sc loops between syncs (MIPS II; lld/scd and the doubleword operations on n64)
    case ATOMIC_RMW:
    case ATOMIC_CAS: {
      b32(0x0000000f);  // sync
      if (m.op == ATOMIC_RMW && im == AO_FENCE)
        break;
      bool dw = m.aux == 8;
      u32 ll = (dw ? 0x34u : 0x30u) << 26 | A0 << 21, sc = (dw ? 0x3cu : 0x38u) << 26 | A0 << 21;
      if (m.op == ATOMIC_RMW) {
        u32 fn = im == AO_ADD ? (w64 ? 0x2du : 0x21u) : im == AO_AND ? 0x24u
                                                    : im == AO_XOR   ? 0x26u
                                                                     : 0x25u;
        b32(ll | V0 << 16);                                                                 // ll v0, 0(a0)
        b32(rtype(im == AO_XCHG ? A0 + 1 : V0, im == AO_XCHG ? ZERO : A0 + 1, V1, 0, fn));  // op v1, v0, a1; xchg: or v1, a1, zero
        b32(sc | V1 << 16);                                                                 // sc v1, 0(a0)
        b32(4u << 26 | V1 << 21 | 0xfffc);                                                  // beq v1, zero, the ll
        nop();
      } else {
        u32 cmp = A0 + 1;
        if (w64 && !dw) {
          b32(rtype(0, A0 + 1, AT, 0, 0));  // sll $at, a1, 0
          cmp = AT;
        }
        b32(ll | V0 << 16);                        // ll v0, 0(a0)
        b32(5u << 26 | V0 << 21 | cmp << 16 | 4);  // bne v0, cmp, past the loop
        b32(rtype(A0 + 2, ZERO, V1, 0, 0x25));     // or v1, a2, zero
        b32(sc | V1 << 16);                        // sc v1, 0(a0)
        b32(4u << 26 | V1 << 21 | 0xfffb);         // beq v1, zero, the ll
        nop();
      }
      b32(0x0000000f);  // sync
      if (w64 && !dw) {
        b32(rtype(0, V0, V0, 0, 0x3c));  // dsll32 v0, v0, 0
        b32(rtype(0, V0, V0, 0, 0x3e));  // dsrl32 v0, v0, 0
      }
      break;
    }
    case MUL: b32(28u << 26 | a << 21 | b << 16 | d << 11 | 2); break;
    case CLZ: b32(28u << 26 | a << 21 | d << 16 | d << 11 | (w64 && !m.aux ? 0x24 : 0x20)); break;
    case ROTR: {
      u32 s = (u32)im;
      if (!w64)
        b32(rtype(1, a, d, s, 0x02));
      else
        b32(rtype(1, a, d, s & 31, s >= 32 ? 0x3e : 0x3a));
      break;
    }
    case ROTR32: b32(rtype(1, a, d, (u32)im, 0x02)); break;
    // ext / dext / dextm / dextu rt, rs, pos, size
    case DEXT: {
      u32 pos = (u32)im & 0xff, size = (u32)(im >> 8) & 0xff;
      if (!w64)
        b32(31u << 26 | a << 21 | d << 16 | (size - 1) << 11 | pos << 6 | 0);
      else if (pos >= 32)
        b32(31u << 26 | a << 21 | d << 16 | (size - 1) << 11 | (pos - 32) << 6 | 2);
      else if (size > 32)
        b32(31u << 26 | a << 21 | d << 16 | (size - 33) << 11 | pos << 6 | 1);
      else
        b32(31u << 26 | a << 21 | d << 16 | (size - 1) << 11 | pos << 6 | 3);
      break;
    }
    // ins / dins / dinsm / dinsu rt, rs, pos, size: msb = pos + size - 1
    case DINS: {
      u32 pos = (u32)im & 0xff, size = (u32)(im >> 8) & 0xff, msb = pos + size - 1;
      if (!w64)
        b32(31u << 26 | a << 21 | d << 16 | msb << 11 | pos << 6 | 4);
      else if (pos >= 32)
        b32(31u << 26 | a << 21 | d << 16 | (msb - 32) << 11 | (pos - 32) << 6 | 6);
      else
        b32(31u << 26 | a << 21 | d << 16 | (msb >= 32 ? (msb - 32) << 11 | pos << 6 | 5 : msb << 11 | pos << 6 | 7));
      break;
    }
    case V_LD: memV(false, m.aux & 3, fpr(m.r[0]), a, m); break;
    case V_ST: memV(true, m.aux & 3, fpr(m.r[1]), d, m); break;
    case V_MV: b32(0x1eu << 26 | 2u << 22 | 0x3eu << 16 | fpr(m.r[1]) << 11 | fpr(m.r[0]) << 6 | 0x19u); break;
    case V_LDI: b32(0x1eu << 26 | 6u << 23 | (m.aux & 3) << 21 | ((u32)im & 0x3ffu) << 11 | fpr(m.r[0]) << 6 | 0x07u); break;
    case V_SHF: b32(0x1eu << 26 | (m.aux & 3) << 24 | ((u32)im & 0xffu) << 16 | fpr(m.r[1]) << 11 | fpr(m.r[0]) << 6 | 0x02u); break;
    case VALL_SET: {
      u32 df = m.aux & 3;
      b32(0x11u << 26 | (0x1cu | df) << 21 | fpr(m.r[1]) << 16 | 2u);
      b32(itype(9, 0, d, 1));
      b32(itype(9, 0, d, 0));
      break;
    }
    case P_MV: b32(rtype(a, 0, d, 0, 0x25)); break;
    case P_FMV: b32(cop1(m.imm ? FMT_S : FMT_D, 0, fpr(m.r[1]), fpr(m.r[0]), 6)); break;
    case P_TLS:  // the offset
      reloc(REL_TPREL, RS_DATA, m.sym);
      b32(itype(15, 0, d, 0));
      b32(itype(w64 ? 25 : 9, d, d, 0));
      break;
    case P_LA:
    case P_LAF:
    case P_LAB: {
      u16 sk = m.op == P_LA ? RS_DATA : RS_FUNC;
      u32 sym = m.op == P_LAB ? f.index : m.sym;
      i64 add = m.op == P_LAB ? dest(m) : 0;
      if (m.nu)
        pcAddr(d, gpr(m.r[1]), sk, sym, here + add);
      else
        la(d, sk, sym, add);
      break;
    }
    case P_J:
      if (reach == 0) {
        b32(4u << 26 | ((u32)((dest(m) - here - 4) >> 2) & 0xffff));
        slotNop(m);
        break;
      }
      longJump(dest(m), m.ds & DS_SLOT, here);
      break;
    case P_JR:
      b32(rtype(gpr(m.r[0]), 0, 0, 0, 8));
      slotNop(m);
      break;
    // pic: through t9, its address from the function's (m.r[0])
    case P_CALL:
      if (m.nu) {
        pcAddr(T9, gpr(m.r[0]), RS_FUNC, m.sym, here);
        b32(rtype(T9, 0, RA, 0, 9));
        slotNop(m);
        break;
      }
      reloc(REL_26, RS_FUNC, m.sym);
      b32(3u << 26);
      slotNop(m);
      break;
    // through t9, which position-independent callees expect to hold their address
    case P_CALLR:
      if (gpr(m.r[0]) != T9)
        b32(rtype(gpr(m.r[0]), 0, T9, 0, 0x25));
      b32(rtype(T9, 0, RA, 0, 9));
      slotNop(m);
      break;
    case P_TAIL:
      reloc(REL_26, RS_FUNC, m.sym);
      b32(2u << 26);
      slotNop(m);
      break;
    case P_RET:
      b32(rtype(RA, 0, 0, 0, 8));
      slotNop(m);
      break;
    case P_ENTRY: break;
    case P_NOP:
      if (!im)
        nop();
      break;
    }
  }
};
}  // namespace

void MIPS::emit(MFunc& f, Obj& o) {
  MipsEmitter e(*this, f, o);
  e.run();
}

// the o32 home area for main's a0-a3 (argc the word at sp before it, argv
// in the call's delay slot); exit with main's result (the low word of an
// o32 i64: v1 on big endian)
void MIPS::emitStart(Obj& o, u32 mainIdx, u8 mainTy, bool args) {
  auto put = [&](u32 w) { putN(o.text, w, 4, bigEndian); };
  if (krnl) {
    // add, load and store of a pointer: daddiu/ld/sd on n64, addiu/lw/sw on o32
    const u32 addp = w64 ? 25 : 9, ldp = w64 ? 55 : 35, stp = w64 ? 63 : 43, ptr = w64 ? 8 : 4;
    if (args)
      put(itype(ldp, SP, A0, 0));   // a0 = argc, the word at sp
    put(itype(addp, SP, SP, -16));  // also the o32 home area
    o.relocs.push(Reloc{o.text.n, REL_26, RS_FUNC, mainIdx, 0});
    put(3u << 26);                                       // jal main
    put(args ? itype(addp, SP, A0 + 1, 16 + ptr) : 0u);  // delay slot: a1 = argv above argc, or nop
    // Save exit code in s0 ($16): the low word of an o32 i64 is v1 on big endian
    u32 res = !w64 && mainTy == IT_I64 && bigEndian ? V1 : V0;
    put(mainTy == IT_VOID ? itype(9, 0, 16, 0) : rtype(res, 0, 16, 0, 0x25));
    // Align sp to 64 bytes, allocate & zero 1344-byte abi::IoRing on sp, submit kExit
    const u32 krnlExit[] = {
        itype(addp, 0, 12, -64),
        rtype(SP, 12, SP, 0, 0x24),
        itype(addp, SP, SP, -1344),
        rtype(SP, 0, 12, 0, 0x25),
        itype(addp, SP, 13, 1344),
        itype(stp, 12, 0, 0),
        itype(addp, 12, 12, ptr),
        itype(5, 12, 13, -3),
        0u,
        itype(9, 0, 12, 1),
        itype(43, SP, 12, 4),
        itype(9, 0, 12, 16),
        itype(43, SP, 12, 16),
        itype(9, 0, 12, 15),
        itype(43, SP, 12, 20),
        itype(9, 0, 12, 5),
        itype(40, SP, 12, 64),
        itype(43, SP, 16, 92),
        rtype(SP, 0, A0, 0, 0x25),
        rtype(0, 0, A0 + 1, 0, 0x25),
        itype(9, 0, V0, 1),
        0x0000000cu,
        0x1000FFFFu,
        0u,
    };
    putWords(o.text, krnlExit, bigEndian);
    return;
  }
  if (args)
    put(itype(w64 ? 55 : 35, SP, A0, 0));  // ld/lw a0, 0(sp)
  put(itype(w64 ? 25 : 9, SP, SP, -16));
  u32 slot = args ? itype(w64 ? 25 : 9, SP, A0 + 1, 16 + (w64 ? 8 : 4)) : 0;  // a1 = argv
  // pic: main through t9 (bal for the PC: t9 = main - 1f + ra)
  if (pic) {
    put(0x04110001);
    put(0);
    o.relocs.push(Reloc{o.text.n, REL_PCHL, RS_FUNC, mainIdx, 0});
    put(itype(15, 0, T9, 0));
    put(itype(w64 ? 25 : 9, T9, T9, 0));
    put(rtype(T9, RA, T9, 0, w64 ? 0x2d : 0x21));
    put(rtype(T9, 0, RA, 0, 9));
    put(slot);
  } else {
    o.relocs.push(Reloc{o.text.n, REL_26, RS_FUNC, mainIdx, 0});
    put(3u << 26);
    put(slot);
  }
  u32 r = !w64 && mainTy == IT_I64 && bigEndian ? V1 : V0;
  put(mainTy == IT_VOID ? itype(9, 0, A0, 0) : rtype(r, 0, A0, 0, 0x25));
  put(itype(9, 0, V0, w64 ? 5058 : 4001));  // exit
  put(0x0000000c);
}

// jal reaches its 256 MB region; addresses are absolute
u64 MIPS::relocValue(const Obj&, const Reloc& r, u64 P, u64 S) {
  // S - P: the addend makes it relative to the function or the bal
  if (r.kind == REL_PCHL) {
    i64 v = (i64)(S - P);
    if (v < INT32_MIN || v > INT32_MAX - 0x8000)
      fatal("data out of the PC-relative range of 2 GB");
    return (u64)v;
  }
  if (r.kind == REL_26 && ((S >> 28) != ((P + 4) >> 28) || (S & 3)))
    fatal("call relocation out of the 256 MB region");
  if (r.kind == REL_ABS && !is64 && S > 0xffffffffull)
    fatal("data relocation out of range");
  return S;
}

// ELF64 MIPS r_info: the symbol, then ssym, type3, type2 and type bytes
// in this order, whatever the byte order
u64 MIPS::elfRelInfo(u32 sym, u32 type) {
  if (!is64)
    return sym << 8 | (type & 0xff);
  return bigEndian ? (u64)sym << 32 | type : (u64)(type & 0xff) << 56 | (u64)(type >> 8 & 0xff) << 48 | (u64)(type >> 16 & 0xff) << 40 | sym;
}

const char* MIPS::opName(u16 op) { return nthStr(names, op); }

const char* MIPS::regName(u32 r, char* buf) {
  if (r >= F0 && r < F0 + 32)
    snprintf(buf, REG_NAME_SIZE, "$f%u", r - F0);
  else if (r == HI || r == LO)
    snprintf(buf, REG_NAME_SIZE, r == HI ? "$hi" : "$lo");
  else if (r < 32)
    snprintf(buf, REG_NAME_SIZE, "$%u", r);
  else
    snprintf(buf, REG_NAME_SIZE, "v%u", r - VREG0);
  return buf;
}

u8 MIPS::symKind(u16 op) {
  return stdSymKind(op, op == P_J || op == P_LAB || (op >= BEQ && op <= VBNZ), P_CALL, P_TAIL, P_LAF, P_LA, op == P_TLS);
}

}  // namespace mips

Target* targetMIPS(bool bigEndian, bool n64) { return new mips::MIPS(bigEndian, n64, false); }
Target* targetMIPS64Krnl() { return new mips::MIPS(true, true, true); }
Target* targetMIPSKrnl(bool bigEndian) { return new mips::MIPS(bigEndian, false, true); }
