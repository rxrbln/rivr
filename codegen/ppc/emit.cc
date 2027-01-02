// rivr - PowerPC frame layout, branch relaxation and binary encoding (32/64-bit, BE/LE)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "ppc.h"
#include "codegen/emit.h"
#include "codegen/frame.h"

namespace ppc {

static constexpr char names[] =
#define OP(op, name, ...) name "\0"
#include "codegen/ppc/ops.def"
    ;

enum EncFmt : u8 { EF_X = 1,
                   EF_MEM,
                   EF_D,
                   EF_DSWAP,
                   EF_DI,
                   EF_DCMP,
                   EF_XCMP,
                   EF_FP1,
                   EF_FP2,
                   EF_RLD,
                   EF_RLW,
                   EF_ROTR,
                   EF_MVVSR,
                   EF_VX,
                   EF_VC,
                   EF_VA,
                   EF_VX1,
                   EF_VXI,
                   EF_VXI1,
                   EF_XX2,
                   EF_XX3,
                   EF_SPR,
                   EF_BRX };
static constexpr u32 px(u32 xo, u32 fl) { return xo | fl << 10; }
static constexpr u32 pm(u32 xop, u32 dop, u32 ds, u32 lo, u32 fl) { return xop | dop << 10 | ds << 16 | lo << 17 | fl << 19; }
static constexpr OpRow<u32> ops[OP_COUNT + 1] = {
#define OP(op, name, ...) {__VA_ARGS__},
#include "codegen/ppc/ops.def"
};
// a row past the opcodes (OP_ASM, OP_TABLE, markers): zeros
static const OpRow<u32>& row(u32 op) { return ops[std::min<u32>(op, OP_COUNT)]; }

// R_PPC_REL24, ADDR16_HA, LO, R_PPC64_REL16_HA, LO (of the field, the pair is of
// the mflr 4 and 8 bytes before), TOC16_HA, LO, LO_DS
static const RelocRow relocRows[] = {
    {REL_REL24, 0, 10, 0x3fffffc, 2},
    {REL_ADDR_HA_LO, 0, 6, 0xffff, 16, 0x8000, 0, RR_HALF},
    {REL_ADDR_HA_LO, 4, 4, 0xffff, 0, 0, 0, RR_HALF},
    {REL_PCREL_HA_LO, 0, 252, 0xffff, 16, 0x8000, 4, RR_HALF},
    {REL_PCREL_HA_LO, 4, 250, 0xffff, 0, 0, 8, RR_HALF},
    {REL_TOC_HA_LO, 0, 50, 0xffff, 16, 0x8000, 0, RR_HALF},
    {REL_TOC_HA_LO, 4, 48, 0xffff, 0, 0, 0, RR_HALF},
    {REL_TPREL_HA_LO, 0, 72, 0xffff, 16, 0x8000, 0, RR_HALF},
    {REL_TPREL_HA_LO, 4, 70, 0xffff, 0, 0, 0, RR_HALF},
    {REL_TOC_HA_DS, 0, 50, 0xffff, 16, 0x8000, 0, RR_HALF},
    {REL_TOC_HA_DS, 4, 64, 0xfffc, 2, 0, 0, RR_HALF},
};

PPC::PPC(bool be, bool word32, bool krnl, bool macos) : w32(word32), krnl(krnl) {
  setRelocs(relocRows);
  stackOps = true;
  hasWritesRA = w32;
  frameEdges = saveApart = true;
  fminmaxModes = 0;    // VSX enables FMM_NUM (and FMM_IEEE on ISA 3.0) in enableExt
  froundModes = 0x0f;  // frin rounds halves away from zero, none to even
  trap = 0x7fe00008;   // trap
  trapBytes = 4;
  name = w32 ? (krnl ? "ppc-krnl" : "ppc") : be ? (krnl ? "ppc64-krnl" : "ppc64be")
                                                : (krnl ? "ppc64le-krnl" : "ppc64");
  dwarfSP = R1;
  dwarfRA = LR_DWARF;
  bigEndian = be;
  is64 = !w32;
  elfMachine = w32 ? 20 : 21;  // EM_PPC, EM_PPC64
  // 64-bit rotates of 32-bit PowerPC become word pairs in legalization;
  // isel, fsqrt and direct moves are extensions (enableExt); fmadd on all
  // without a vector unit: lanes in integer words
  wordLanes = 12;
  fences = FENCES_ALL & ~(1u << FENCE_POST_STORE);
  features = FT_PREFETCH_OP | FT_FRINT | (w32 ? (u64)FT_UITOF : 0ull) | FT_ATOMIC | FT_ANDN | FT_FIELD | FT_MUL | FT_DIV | FT_ROT32 | (w32 ? 0u : (u32)(FT_ROT64 | FT_CMP32 | FT_DIV32)) | FT_BSWAP_MEM | FT_MISALIGNED | FT_FMA |
             FT_FDIV | FT_INDEXED | FT_CLOOP | FT_CLZ | FT_COUNT32 | FT_MULHS | (w32 ? (u64)(FT_CARRY | FT_CARRY_SIGN) : 0ull);
  // X-form indexed accesses: the index unscaled
  addr.index(1);
  // update forms (lwzu, stfdu): pre-increments by 16 bits or a register
  addr.pre = addr.preReg = 0xff;
  addr.updLo = -32768;
  addr.updHi = 32767;
  // counted loops in ctr, bdnz decrements before its test (ctr 0 counts
  // 2^64, 32-bit: 2^32); calls, system calls and bctr of jump tables change it
  cloop = CL_DEC | CL_NOCALL | CL_NOJUMP;
  mulImm = 16;
  elfAbs32 = 1;               // R_PPC_ADDR32, R_PPC64_ADDR32
  elfAbsWord = w32 ? 1 : 38;  // R_PPC64_ADDR64
  elfTlsWord = 78;            // R_PPC_DTPREL32, R_PPC64_DTPREL64
  elfTlsBias = 0x8000;
  elfRelative = 22;        // R_PPC_RELATIVE, R_PPC64_RELATIVE (32-bit: with pic)
  elfFlags = w32 ? 0 : 2;  // ELFv2 ABI for 64-bit
  gpSym = w32 ? nullptr : ".TOC.";
  pageSize = krnl ? 4096 : 0x10000;
  // cache lines of the 603e and 7400 (their user's manuals), of POWER4 and
  // its successors (POWER4 Redbook table 2-3); the e5500 and e6500 models' 64 bytes
  prefetchLine = w32 ? 32 : 128;
  prefetchAhead = 256;
  cc = w32 ? CC_PPC32 : CC_ELFV2;
  longDouble = RF_IBM;
  baseAddr = (!w32 && krnl) ? 0x1000000000ULL : 0x10000000ULL;
  if (macos) {
    // the kernel's calls are a runtime function's (lib/sys/ppc-macos.rv)
    name = "ppc-macos";
    macho = true;
    symPrefix = "_";
    syscallFn = "__rv_syscall";
    libCalls = true;
    argsFn = "__rv_libraries";
    pageSize = 4096;
  }
  // the 64-bit baseline (POWER4 level) scheduled for the 970, 32-bit for the 7400 (README.md, CPU models)
  schedModel = w32 ? "7400" : "970";
  addRange(RC_INT, 3, 10, true, true, 1);
  addRange(RC_INT, 14, 31, false, true, -1);
  ri.callerSaved.set(0);
  setRange(ri.callerSaved, 11, 12);
  // ppc64: r12 holds the global entry's address and the high part of TOC-relative accesses
  setScratch(RC_INT, R11, R12, w32 ? 3 : 1);
  // f1..f13 volatile arguments, f14..f31 callee saved; f0 and f31 are spill scratch
  addRange(RC_FP, F0 + 1, F0 + 13, true, true, 1);
  addRange(RC_FP, F0 + 14, F0 + 30, false, true, -1);
  addRange(RC_FP, F0, F0, false, false, 1);
  addRange(RC_FP, F31, F31, false, false, -1);
  setScratch(RC_FP, F0, F31, 3);
  // v0..v19 volatile, v20..v31 callee saved (stvx, lvx); v2..v31 for
  // vectors, v0 and v1 for their spill code
  addRange(RC_VEC, V0, V0 + 1, false, false, 1);
  addRange(RC_VEC, V0 + 2, V0 + 19, false, true, 1);
  addRange(RC_VEC, V0 + 20, V0 + 31, false, true, -1);
  setScratch(RC_VEC, V0, V0 + 1, 3);
  if (!macos)
    tls = {w32 ? "asm volatile(0x7c621b78 as u32 : : \"r3\"(tp));" : "asm volatile(0x7c6d1b78 as u32 : : \"r3\"(tp));", krnl ? 0u : 90u, 0, 0x7000};  // mr r2 (r13), r3
  if (!krnl) {
    // r0 is the emitter's scratch; r11-r12 are ri.scratch / ELFv2 TOC
    setRange(ri.localRegs, R3, R3 + 7);
    setRange(ri.localRegs, F0 + 1, F0 + 13);
    setRange(ri.localRegs, V0 + 2, V0 + 19);
    ri.directCall = P_CALL;
    ri.entry = P_ENTRY;
  }
  ri.tailCall = P_TAIL;
  static constexpr ImpOpBits imp = ops;
  impOpBits = imp.w;
}

void PPC::operands(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) {
  for (u32 j = 0; j < m.nd; j++)
    defs.push(m.r[j]);
  for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++)
    if (m.r[j] != R0 || m.op != ISEL || j != 1)
      uses.push(m.r[j]);
  // aux: bits 0-7 for r3-r10, bits 8-20 for f1-f13; call results: r3-r10, f1-f8
  static constexpr u8 regs[] = {R3, R3 + 1, R3 + 2, R3 + 3, R3 + 4, R3 + 5, R3 + 6, R3 + 7,
                                F1, F1 + 1, F1 + 2, F1 + 3, F1 + 4, F1 + 5, F1 + 6, F1 + 7,
                                F1 + 8, F1 + 9, F1 + 10, F1 + 11, F1 + 12};
  static constexpr CallOps co = {P_ENTRY, P_CALL, P_CALLR, P_TAIL, P_RET, countof(regs), regs, 0xffffu};
  if (stdOperands(m, co, uses, defs, clobber, false)) {
    // imm of 64-bit code: the vectors in v2 and up; results in v2-v9
    if (!w32)
      for (u32 k = 0; k < (u32)m.imm >> 1; k++)
        (m.op == P_ENTRY ? defs : uses).push(V0 + 2 + k);
    if (!w32 && ext & EXT_ALTIVEC && (m.op == P_CALL || m.op == P_CALLR))
      for (u32 k = 0; k < RET_VRS; k++)
        defs.push(V0 + 2 + k);
    return;
  }
  if (m.op == SC) {
    // the kernel may clobber all volatile registers
    for (u32 k = 0; k < m.aux; k++)
      uses.push(R3 + k);
    defs.push(R3);
    clobber = true;
  } else if (m.op == ATOMIC_RMW) {
    if (m.imm != AO_FENCE) {
      uses.push(R3);
      uses.push(R3 + 1);
      defs.push(R3);
      defs.push(R3 + 2);
      defs.push(R3 + 3);
      if (m.aux < 4) {
        defs.push(R3 + 4);
        defs.push(R3 + 5);
        defs.push(R3 + 6);
        defs.push(R3 + 7);
      }
    }
  } else if (m.op == ATOMIC_CAS) {
    uses.push(R3);
    uses.push(R3 + 1);
    uses.push(R3 + 2);
    defs.push(R3);
    defs.push(R3 + 3);
    if (m.aux < 4) {
      defs.push(R3 + 4);
      defs.push(R3 + 5);
      defs.push(R3 + 6);
      defs.push(R3 + 7);
    }
  }
}

// CR0 as the scheduler's implicit resource (compares, andi., setcr's cror;
// isel and setcr read it); transfers and frame operations are barriers
bool PPC::addImm(const MInst& m, u32& r, i64& k) {
  if ((m.op != ADDI && !(m.op == PADDI && m.nu == 1)) || m.r[0] != m.r[1] || !m.r[0] || m.flags)
    return false;
  r = m.r[0];
  k = m.imm;
  return true;
}

// D and DS forms (ld, std, lwa: multiples of 4), not the update or indexed ones
bool PPC::dispFits(const MInst& m, i64 d) {
  if (m.flags || m.index || (m.aux & (AUX_UPD | AUX_UREG)))
    return false;
  bool p10 = !w32 && (ext & EXT_ISA31);
  if (m.op == PLD || m.op == PSTD)
    return fits34(d);
  if (!fits16(d))
    return p10 && fits34(d) &&
           (m.op == LD || m.op == STD || m.op == LWA || m.op == LBZ || m.op == LHZ || m.op == LHA || m.op == LWZ ||
            m.op == STB || m.op == STH || m.op == STW || m.op == LFS || m.op == LFD || m.op == STFS || m.op == STFD);
  switch (m.op) {
  case LD:
  case STD:
  case LWA: return !(d & 3) || p10;
  case LXV:
  case STXV: return !(d & 15);
  case LBZ:
  case LHZ:
  case LHA:
  case LWZ:
  case STB:
  case STH:
  case STW:
  case LFS:
  case LFD:
  case STFS:
  case STFD: return true;
  default: return false;
  }
}

static bool ppcRecordable(u16 op) {
  switch (op) {
  case ADD:
  case SUBF:
  case MULLD:
  case MULLW:
  case MULHWU:
  case MULHW:
  case MULHDU:
  case MULHD:
  case AND:
  case OR:
  case XOR:
  case NOR:
  case ANDC:
  case ORC:
  case EQV:
  case NAND:
  case NEG:
  case EXTSB:
  case EXTSH:
  case EXTSW:
  case CNTLZW:
  case CNTLZD:
  case CNTTZW:
  case CNTTZD:
  case SUBFC:
  case SUBFE:
  case ADDE:
  case ADDZE:
  case ADDC:
  case ADDME:
  case ADDIC:
  case SLD:
  case SRD:
  case SRAD:
  case SLDI:
  case SRDI:
  case SRADI:
  case CLRLDI:
  case CLRRDI:
  case SLW:
  case SRW:
  case SRAW:
  case SLWI:
  case SRWI:
  case SRAWI:
  case CLRLWI:
  case RLWINM:
  case ROTLW:
  case ROTLD:
  case ROTLWI:
  case ROTLDI:
  case RLWIMI:
  case RLDIMI:
  case P_MV: return true;
  default: return false;
  }
}

void PPC::schedInfo(const MInst& m, SchedInfo& s) {
  // RES0: CR0 (1), RES0+1: CTR (2), RES0+2: CA (4)
  const u32 CR0 = RES0, CTR = RES0 + 1;
  if (applySched(m, s, row(m.op).sched)) {
    if ((s.load || s.store) && (m.aux & AUX_UREG))
      s.bytes = 0;
    if (m.op >= VCMPEQUB && m.op <= VCMPGTUD && m.aux)
      s.defs.push(CR0);
  } else if (m.op == BC) {
    if (m.imm & 0x40) {
      s.uses.push(CTR);
      s.defs.push(CTR);
    } else
      s.uses.push(CR0);
  } else if (m.op == DCBT) {
    s.cls = OC_LOAD;
    s.addr = (u8)(1 | (m.index ? 1 << m.index : 0));
  }
  if ((m.aux & 1) && ppcRecordable(m.op))
    s.defs.push(CR0);
  if (m.op == ATOMIC_RMW || m.op == ATOMIC_CAS)
    s.defs.push(CR0);
  // dispatch groups (970FX User's Manual 2.2.7.3, 6.1, 6.2): cracked update
  // forms, X-form integer stores, algebraic loads, andi., divides, addc and
  // subfc; divides, addc, subfc, mtspr, mfspr and CR logicals first in a
  // group; mfcr microcoded; addis before TOC-relative accesses, lis and ori
  // of large displacements
  bool acc = s.load || s.store || m.op == STDU || m.op == STWU;
  bool upd = acc && ((m.aux & (AUX_UPD | AUX_UREG)) || m.op == STDU || m.op == STWU);
  // an update form's new base is its add's result (loads define the value first)
  if (upd && (s.load || s.store)) {
    if (s.load)
      s.defCls.push(OC_NONE);
    s.defCls.push(OC_ALU);
  }
  bool p10 = !w32 && (ext & EXT_ISA31);
  bool far = acc && !upd && !m.index && !(m.flags & MF_DATA) && !fits16(m.imm) && !(p10 && fits34(m.imm));
  bool xst = (m.op == STB || m.op == STH || m.op == STW || m.op == STD) && (m.index || far);
  if (m.flags & MF_DATA)
    s.slots++;
  if (far || (m.op == ADDI && !fits16(m.imm) && !(p10 && fits34(m.imm))))
    s.slots += 2;
  switch (m.op) {
  case DIVW:
  case DIVWU:
  case DIVD:
  case DIVDU:
  case ADDC:
  case SUBFC: s.group = GF_FIRST | GF_CRACK; break;
  case LHA:
  case LWA:
  case ANDI:
  case STHBRX:
  case STWBRX:
  case STDBRX: s.group = GF_CRACK; break;
  case MTCTR:
  case MTLR:
  case MFLR: s.group = GF_FIRST; break;
  case SETCR:
    s.slots = (m.imm & 0x20 ? 3 : 2) + (m.imm & 0x10 ? 1 : 0);
    s.group = w32 ? GF_ALONE : m.imm & 0x20 ? GF_FIRST
                                            : 0;
    break;
  case P_LA:
  case P_TLS:
  case P_LAF:
  case P_LAI:
  case P_LAB: s.slots = 2; break;
  case BC:
  case SC:
  case P_J:
  case P_JR:
  case P_CALL:
  case P_CALLR:
  case P_RET:
  case P_TAIL: s.group = GF_END; break;
  default: break;
  }
  if (upd || xst)
    s.group |= GF_CRACK;
  if (s.group & GF_CRACK)
    s.slots++;
}

void PPC::afterAlloc(MFunc& f) {
  const u32 CR0 = RES0, CA = RES0 + 2;
  struct Fold : CmpFold {
    PPC& T;
    u16 cmpOp;
    SchedInfo si;
    Fold(PPC& t, u16 c) : T(t), cmpOp(c) { scanUses = false; }
    bool isCmp(const MBlock& mb, u32 k, u32& r0, u32&) override {
      const MInst& m = mb.insts[k];
      if (m.op != cmpOp || m.imm != 0)
        return false;
      r0 = m.r[0];
      return true;
    }
    bool isBarrier(u16 op) override {
      return op == P_CALL || op == P_CALLR || op == SC || op == P_TAIL || op == P_RET || op == P_J || op == BC ||
             op == P_JR || op == OP_ASM || op == ATOMIC_RMW || op == ATOMIC_CAS;
    }
    int tryFold(MBlock& mb, const Vec<u8>& kill, u32 j, u32 k, bool defsFlags) override {
      MInst& p = mb.insts[j];
      const MInst& m = mb.insts[k];
      if (p.op == ANDI && p.nd == 1 && p.r[0] == m.r[0] && !(p.flags & MF_FRAME))
        return 1;
      if (defsFlags)
        return -1;
      if (p.nd == 1 && p.r[0] == m.r[0] && !(p.flags & MF_FRAME)) {
        if (ppcRecordable(p.op)) {
          p.aux |= 1;
          return 1;
        }
        if (p.op == ADDI && p.r[1] != R0 && fits16(p.imm)) {
          bool caDead = true;
          for (u32 t = j + 1; t < mb.insts.n; t++) {
            const MInst& u = mb.insts[t];
            if (kill[t] || (u.flags & MF_DBG))
              continue;
            si = SchedInfo{};
            T.schedInfo(u, si);
            if (hasSchedRes(si.uses, CA)) {
              caDead = false;
              break;
            }
            if (hasSchedRes(si.defs, CA))
              break;
          }
          if (caDead) {
            p.op = ADDIC;
            p.aux |= 1;
            return 1;
          }
        }
      }
      return 0;
    }
  } cf(*this, w32 ? CMPWI : CMPDI);
  foldCmpZero(*this, f, CR0, cf);
}

// li sequences, addresses, float constants (aux 1: a load from the pool),
// vector splats of immediates
bool PPC::invariant(const MInst& m) {
  return row(m.op).flags & OF_INV || ((m.op == ADDI || m.op == PADDI) && (m.flags & MF_FRAME)) ||
         (m.op == PADDI && !m.nu) || ((m.op == LFS || m.op == LFD) && m.aux == 1) ||
         ((m.op == VXOR || m.op == VADDUBM || m.op == VAND) && m.aux == 1);
}

SpillForm PPC::spillForm(u32, u8 cls) {
  if (cls == RC_VEC)
    return ext & EXT_ISA3 ? SpillForm{LXV, STXV, R1} : SpillForm{LVX, STVX, R1};
  if (cls == RC_FP)
    return {LFD, STFD, R1};
  return w32 ? SpillForm{LWZ, STW, R1} : SpillForm{LD, STD, R1};
}

// indexed forms take no shift
MInst PPC::addIndex(u32 d, u32 base, u32 index, u32 shift) {
  if (shift)
    fatal("internal: shifted index");
  return mR(ADD, d, base, index);
}

// AltiVec (G4, 970): aligned accesses (search loops too), integer lanes up to 32 bits, 16- and
// 32-bit multiplication; f32 add, sub and mul (vmaddfp with -0), division and
// square root only by refined estimates (-ffast-math);
// AltiVec may flush denormals. POWER8's VMX and VSX: misaligned accesses,
// 64-bit lanes, 32-bit multiplication, f32 and f64 with division. Both:
// integer lane compares, extending loads and truncating stores (VC_WIDEN);
// f32 lane compares, min, max and conversions (VMX, following the unit);
// unsigned absolute differences (vabsdu*) of the e6500 and ISA 3.0.
// The 32-bit target has AltiVec, isel and popcntw.
bool PPC::enableExt(ExtQuery q) {
  static constexpr ExtEntry exts32[] = {
      {"altivec", EXT_ALTIVEC, 0},
      {"isel", EXT_ISEL, FT_SELECT},
      {"popcntd", 0, FT_POPCNT},
      {"prefetch", 0, FT_PREFETCH},
      {"absdu", EXT_ABSDU, 0},
  };
  static constexpr ExtEntry exts64[] = {
      {"altivec", EXT_ALTIVEC, 0},
      {"vsx", EXT_VSX | EXT_ALTIVEC, FT_FMOVE | FT_CLMUL},
      {"isel", EXT_ISEL, FT_SELECT},
      {"fpcvt", EXT_FPCVT, FT_UITOF | FT_UFTOI},
      {"popcntd", 0, FT_POPCNT},
      {"ldbrx", EXT_LDBRX, 0},
      {"fsqrt", EXT_FSQRT, FT_FSQRT},
      {"fprnd", EXT_FPRND, FT_FROUND},
      {"isa3", EXT_ISA3 | EXT_ABSDU, FT_REM | FT_CTZ},
      {"isa31", EXT_ISA31 | EXT_ISA3 | EXT_ABSDU, FT_REM | FT_CTZ | FT_BSWAP},
      {"prefetch", 0, FT_PREFETCH},
      {"absdu", EXT_ABSDU, 0},
  };
  if (!enableExtTable(q, w32 ? exts32 : exts64, w32 ? countof(exts32) : countof(exts64)))
    return false;
  if (!(ext & EXT_ALTIVEC))
    return true;
  features |= FT_VEC;
  vec = VecUnit();
  vec.bytes = 16;
  vec.avg = vec.shiftBy = true;
  vec.shiftVar[0] = vec.shiftVar[1] = ext & EXT_VSX ? 1 | 2 | 4 | 8 : 1 | 2 | 4;
  vec.abd = ext & EXT_ABSDU ? 1 | 2 | 4 : 0;
  vec.accw = 4;
  vec.dotw = true;
  vec.mulhi = vec.mulhs = ext & EXT_VSX ? 2 | 4 : 2;  // vmuleuh, vmulouh; vmuleuw, vmulouw
  vec.mulhrs = VecUnit::SATURATES;
  vec.perm = 16;  // vperm
  vec.reverse = true;
  vec.zip[0] = vec.zip[1] = ext & EXT_VSX ? 1 | 2 | 4 | 8 : 1 | 2 | 4;
  vec.dot4 = VecUnit::U8U8;
  // AltiVec and VSX: v2..v31 (v20..v31 saved by the callees)
  vec.regs = 30;
  vec.casts = !w32;
  if (ext & EXT_VSX) {
    vec.lanes = w32 ? 0 : 16;
    vec.splatLane = !w32;
    vec.bitops = true;
    vec.clmul = 8;
    for (u32 k = 0; k < 4; k++)
      vec.caps[k] = VC_INT | VC_ROT | VC_CMP | VC_LT | VC_LTU | VC_SMIN | VC_UMIN | (k < 3 ? (u32)(VC_USAT | VC_RED) : 0u) | (k == 1 || k == 2 ? (u32)VC_MUL : 0u) | (k ? (u32)VC_WIDEN : 0u);
    vec.caps[4] = vec.caps[5] = VC_FLOAT | VC_FSQRT | VC_FMA | VC_LOGIC;
    // f32 elements in f64 lanes (xvcvspdp, xvcvdpsp)
    vec.caps[5] |= VC_HALF | VC_CMP | VC_LT | VC_FMIN;
    vec.caps[4] |= VC_CMP | VC_LT | VC_FMIN | VC_CVT | VC_FTOI;
    vec.fround[0] = vec.fround[1] = 0x1f;
    // misaligned loads (lxvd2x) of the permuted blocks
    vec.permPart = vec.unpack = vec.earlyUnroll = vec.slp = true;
    features |= FT_FMINMAX;
    // xsmaxdp prefers the operand that is no NaN, +0 over -0
    fminmaxModes = (1u << FMM_NUM) | (ext & EXT_ISA3 ? (1u << FMM_IEEE) : 0u);
    if (ext & EXT_ISA3) {
      features |= FT_F16CVT;
      vec.bswap = true;
      vec.caps[4] |= VC_HALF;
    }
    return true;
  }
  vec.align = 16;
  vec.alignSearch = true;
  vec.realign = vec.unpack = true;
  for (u32 k = 0; k < 3; k++)
    vec.caps[k] = VC_INT | VC_ROT | VC_CMP | VC_LT | VC_LTU | VC_USAT | VC_SMIN | VC_UMIN | VC_RED | (k ? (u32)(VC_MUL | VC_WIDEN) : 0u) | (k < 2 ? (u32)VC_NARROW : 0u);
  vec.caps[4] = VC_FADD | VC_FMUL | VC_FMA | VC_LOGIC | VC_CMP | VC_LT | VC_FMIN | VC_CVT | VC_FTOI | VC_FAPPROX;
  vec.flushes = true;
  vec.fround[0] = 0x17;
  return true;
}

bool PPC::reloadCopy(u32 d, u32 s, MInst& m) {
  if (ri.cls[d] != ri.cls[s])
    return false;
  if (ri.cls[d] == RC_VEC)
    setR(m, VOR, d, s, s);
  else
    setI(m, P_MV, d, s, 0);
  if (ri.cls[d] == RC_FP)
    m.op = P_FMV;
  return true;
}

bool PPC::fullCopy(const MInst& m) {
  return m.op == P_FMV || (m.op == VOR && m.r[1] == m.r[2]);
}

bool PPC::isCopy(const MInst& m, u32& d, u32& s) {
  // vector moves: vor of a register with itself
  if (!(m.op == P_MV || m.op == P_FMV || (m.op == VOR && m.r[1] == m.r[2])))
    return false;
  d = m.r[0];
  s = m.r[1];
  return true;
}

// ELFv2 frame: back chain, CR, LR (written by callees), TOC save, then
// the parameter save area, locals and saved registers
void PPC::finalize(MFunc& f) {
  // the callee saved f31 doubles as spill scratch
  for (MBlock& b : f.blocks)
    for (MInst& m : b.insts)
      for (u32 j = 0; j < (u32)m.nd + m.nu; j++)
        if (m.r[j] == F31)
          f.usedRegs.set(F31);
  if (f.hasAlloca)
    framePointer(f, R1, R31);
  FrameSpec spec;
  spec.sp = R1;
  spec.nPhys = NPHYS;
  spec.baseOff = w32 ? 8 : 32;
  spec.intSize = w32 ? 4 : 8;
  spec.raSize = 0;
  spec.leafZero = true;
  spec.patch = w32;
  spec.keepFlags = MF_HERE | MF_DBG;
  FrameResult fr;
  layoutFrame(f, spec, fr);
  i64 F = fr.F;
  if (!w32) {
    // TOC-relative addresses and direct calls (to local entry points) need r2:
    // the global entry point (the leading P_ENTRY) sets it up from r12
    bool toc = false;
    for (MBlock& b : f.blocks)
      for (MInst& m : b.insts) {
        if (m.flags & MF_FRAME)
          m.imm += f.slots[m.sym].offset;
        else if (m.flags & MF_INARG)
          m.imm += F;
        toc |= !(m.flags & MF_DBG) && ((m.flags & MF_DATA) || m.op == P_LA || m.op == P_LAF || m.op == P_LAB || m.op == P_CALL || m.op == P_TAIL);
        m.flags &= MF_HERE | MF_DBG | MF_DATA;
      }
    if (f.blocks[0].insts[0].op != P_ENTRY)
      fatal("internal: '%s' does not start with its entry", S(f.name));
    f.blocks[0].insts[0].imm |= toc;
  }
  if (!F)
    return;
  SavePlan plan;
  Vec<RegSave> apart;
  RegSet cand;
  if (saveApart && !f.hasAlloca)
    for (auto& s : fr.saved)
      cand.set(s.first);
  planFrame(f, *this, fr.need, cand, plan);
  auto own = [&](u32 r) {
    for (u32 a : plan.apart)
      if (a == r)
        return true;
    return false;
  };
  i64 lrOff = w32 ? 4 : 16;
  Vec<MInst> pro, epi;
  if (f.hasCalls) {
    MInst& mf = pushP(pro, MFLR);
    mf.nd = 1;
    mf.r[0] = R0;
    // the LR save word is in the caller's frame, above the CFA
    markCfiSave(pushS(pro, w32 ? STW : STD, R1, R0, lrOff), LR_DWARF, lrOff);
  }
  markCfiDef(pushS(pro, w32 ? STWU : STDU, R1, R1, -F), F);
  for (auto& s : fr.saved) {
    Vec<MInst>& to = own(s.first) ? (apart.add().reg = s.first, apart.back().save) : pro;
    saveReg(to, s.first, s.second, F, false);
  }
  if (f.hasAlloca) {
    markCfiCfaReg(pushI(pro, P_MV, R31, R1, 0), dwarfReg(R31), F);
    markCfiCfaReg(pushI(epi, P_MV, R1, R31, 0), dwarfReg(R1), F);
  }
  u32 na = 0;
  for (auto& s : fr.saved) {
    Vec<MInst>& to = own(s.first) ? apart[na++].restore : epi;
    saveReg(to, s.first, s.second, F, true);
  }
  markCfiDef(pushI(epi, ADDI, R1, R1, F), 0);
  if (f.hasCalls) {
    pushI(epi, w32 ? LWZ : LD, R0, R1, lrOff);
    MInst& mt = pushP(epi, MTLR);
    mt.nu = 1;
    mt.r[0] = R0;
    markCfiRestore(mt, LR_DWARF);
  }
  insertFrame(f, *this, pro, epi, P_RET, P_TAIL, plan, apart, P_J);
}

// a callee saved register at r1 + off of a frame of F bytes stored or
// restored (vector registers by stvx and lvx, their offset in r0)
void PPC::saveReg(Vec<MInst>& out, u32 r, i64 off, i64 F, bool restore) {
  u8 c = ri.cls[r];
  if (restore)
    markCfiRestore(pushI(out, c == RC_VEC ? (ext & EXT_ISA3 ? LXV : LVX) : c == RC_FP ? LFD
                                                                       : w32          ? LWZ
                                                                                      : LD,
                         r, R1, off),
                   dwarfReg(r));
  else
    markCfiSave(pushS(out, c == RC_VEC ? (ext & EXT_ISA3 ? STXV : STVX) : c == RC_FP ? STFD
                                                                      : w32          ? STW
                                                                                     : STD,
                      R1, r, off),
                dwarfReg(r), off - F);
}

// r0..r31 are 0..31, f0..f31 32..63, the link register 65
// v0..v31 are DWARF 77..108
u32 PPC::dwarfReg(u32 r) { return r >= V0 ? 77 + r - V0 : r >= F0 ? 32 + r - F0
                                                                  : r; }

// SysV 32-bit frame: back chain and the LR save word of callees, the
// outgoing argument area, locals and saved registers (words, FPRs 8 bytes)
static constexpr u32 dform(u32 op, u32 rt, u32 ra, i64 d) { return op << 26 | rt << 21 | ra << 16 | ((u32)d & 0xffff); }
static u32 xform(u32 rt, u32 ra, u32 rb, u32 xo) { return 31u << 26 | rt << 21 | ra << 16 | rb << 11 | xo << 1; }
static u32 rlwinm(u32 rs, u32 ra, u32 sh, u32 mb, u32 me) {
  return 21u << 26 | rs << 21 | ra << 16 | (sh & 31) << 11 | (mb & 31) << 6 | (me & 31) << 1;
}
static u32 rld(u32 xo, u32 rs, u32 ra, u32 sh, u32 mb) {
  return 30u << 26 | rs << 21 | ra << 16 | (sh & 31) << 11 | ((mb & 31) << 1 | ((mb >> 5) & 1)) << 5 | xo << 2 |
         ((sh >> 5) & 1) << 1;
}

// the VSX register number of a v register or an FPR
static u32 vsr(u32 r) { return r >= V0 ? 32 + r - V0 : r - F0; }

namespace {
struct PpcEmitter : Emitter {
  bool w32, pic;        // 32-bit: absolute addresses, with pic from the PC
  bool obj, krnl, jit;  // a relocatable object / krnl microkernel / in-process JIT
  bool isa31;
  bool usedPrefix = false;
  u8 curReach = 0;
  i64 curHere = 0;
  PpcEmitter(MFunc& fn, Obj& ob, bool bigEndian, bool word32, bool p, bool object, bool k, bool j, bool p10)
      : Emitter(fn, ob, bigEndian), w32(word32), pic(p), obj(object), krnl(k), jit(j), isa31(p10) {}
  void nops(u32 bytes) override {
    for (u32 k = 0; k < bytes; k += 4)
      b32(0x60000000);
  }
  // Power ISA 3.1 prefixed instructions must not cross a 64-byte boundary
  RIVR_NOINLINE void prefix(u32 p, u32 s) {
    usedPrefix = true;
    if (((base + curHere) & 63) == 60 || curReach == 2)
      b32(0x60000000);
    b32(p);
    b32(s);
  }

  bool isJump(const MInst& m) override { return m.op == P_J; }
  bool isCondBr(const MInst& m) override { return m.op == BC; }
  void invert(MInst& m) override { m.imm ^= 0x10; }
  u8 relax(const MInst& m, i64 d) override {
    if (m.op == P_J) {
      if (d < -(1 << 25) || d >= (1 << 25))
        fatal("branch out of range in '%s'", S(f.name));
      return 0;
    }
    if (fits16(d))
      return 0;
    if (d - 4 < -(1 << 25) || d - 4 >= (1 << 25))
      fatal("branch out of range in '%s'", S(f.name));
    return 1;
  }

  // r0 = v for a signed 32-bit (or 34-bit on ISA 3.1) v
  RIVR_NOINLINE void loadR0(i64 v) {
    if (isa31 && fits34(v)) {
      prefix(0x06000000u | ((u32)(v >> 16) & 0x3ffffu), dform(14, R0, 0, v));
      return;
    }
    if (v != (i32)v)
      fatal("offset out of range in '%s'", S(f.name));
    b32(dform(15, R0, 0, v >> 16));
    b32(dform(24, R0, R0, v & 0xffff));
  }

  // BO 12/4: cr0 bit set/clear; 16/18: ctr - 1 nonzero/zero (bdnz, bdz)
  RIVR_NOINLINE void bc(u32 imm, i64 d) {
    u32 bo = imm & 0x40 ? (imm & 0x10 ? 16 : 18) : imm & 0x10 ? 12
                                                              : 4;
    b32(16u << 26 | bo << 21 | (imm & 0x40 ? 0 : crBit(imm)) << 16 | ((u32)d & 0xfffc));
  }

  // D or DS form, indexed through r0 for large or misaligned offsets
  // the index register of the access being encoded, NONE without
  static const u32 NONE = ~0u;
  u32 xreg = NONE;
  const MInst* cur = nullptr;
  RIVR_NOINLINE void mem(u32 dop, bool ds, u32 dsxo, u32 xxo, u32 rt, u32 ra, i64 d) {
    // a global (MF_DATA): addis of r2 into an integer load's destination,
    // else r12, the access at the low part
    if (cur->flags & MF_DATA) {
      bool gpr = dop == 32 || dop == 34 || dop == 40 || dop == 42 || dop == 58;
      u32 t = gpr ? rt : R12;
      reloc(ds ? REL_TOC_HA_DS : REL_TOC_HA_LO, RS_DATA, cur->sym, d);
      b32(dform(15, t, R2, 0));
      b32(dop << 26 | rt << 21 | t << 16 | dsxo);
      return;
    }
    // update forms: the D or DS form's update opcode, X forms' 32 above
    if (cur->aux & AUX_UREG) {
      b32(xform(rt, ra, cur->r[cur->nd + cur->nu - 1], xxo + 32));
      return;
    }
    if (cur->aux & AUX_UPD) {
      b32(ds ? dop << 26 | rt << 21 | ra << 16 | ((u32)d & 0xfffc) | 1 : dform(dop + 1, rt, ra, d));
      return;
    }
    if (xreg != NONE) {
      b32(xform(rt, ra, xreg, xxo));
      return;
    }
    if (fits16(d) && (!ds || !(d & 3))) {
      if (ds)
        b32(dop << 26 | rt << 21 | ra << 16 | ((u32)d & 0xfffc) | dsxo);
      else
        b32(dform(dop, rt, ra, d));
      return;
    }
    if (isa31 && fits34(d)) {
      u32 pdop = !ds ? dop : dsxo ? 41u
                                  : dop - 1u;
      prefix((ds ? 0x04000000u : 0x06000000u) | ((u32)(d >> 16) & 0x3ffffu), dform(pdop, rt, ra, d));
      return;
    }
    loadR0(d);
    b32(xform(rt, ra, R0, xxo));
  }

  void encode(const MInst& m, u8 reach, i64 here) override {
    u32 d = m.r[0], a = m.r[1], b = m.r[2];
    xreg = m.index ? m.r[m.index] : NONE;
    cur = &m;
    curReach = reach;
    curHere = here;
    // an update form's store: the value after the base
    if ((m.aux & AUX_UPD) && (m.op == STB || m.op == STH || m.op == STW || m.op == STD || m.op == STFS || m.op == STFD))
      a = m.r[2];
    u32 rc = m.aux & 1u;
    if (m.op < OP_COUNT && ops[m.op].fmt) {
      u32 v = ops[m.op].base, w = 0;
      // the rounding mode's extended opcode: toward zero, down, up, away, to even
      // (xvrspi*, xvrdpi* 64 on; vrfi*: none away; Power ISA 3.1C, VSX and Vector Round)
      if (m.op == XVRPI || m.op == VRFI) {
        static const u16 xvr[] = {153, 185, 169, 137, 171}, vrfi[] = {586, 714, 650, 0, 522};
        v = m.op == VRFI ? vrfi[m.imm & 7] : xvr[m.imm & 7] + (m.imm >> 3) * 64;
      }
      switch (ops[m.op].fmt) {
      case EF_MEM: {
        u32 fl = v >> 19, r = fl & 1 ? a : d;
        mem((v >> 10) & 63, (v >> 16) & 1, (v >> 17) & 3, v & 1023, fl & 2 ? r & 31 : r, fl & 1 ? d : a, m.imm);
        return;
      }
      case EF_X: {
        u32 fl = v >> 10;
        u32 rb = fl & 16 ? a : fl & 8 ? (u32)m.imm & 31
                           : fl & 4   ? 0
                                      : b;
        w = xform(fl & 2 ? a : d, fl & 2 ? d : a, rb, v & 1023) | (fl & 1 ? rc : 0);
        break;
      }
      case EF_D: w = dform(v, d, a, m.imm); break;
      case EF_DSWAP: w = dform(v, a, d, m.imm); break;
      case EF_DI: w = dform(v, d, 0, m.imm); break;
      case EF_DCMP: w = dform(v & 63, v >> 6, d, m.imm); break;
      case EF_XCMP: w = xform(v >> 10, d, a, v & 1023); break;
      case EF_FP1: {
        u32 fl = v >> 10, xo = (v & 1023) + (fl & 2 && (m.imm & 2) ? 128u : 0u) + (fl & 4 ? 32u * (u32)m.imm : 0u);
        w = ((fl & 1) && (m.imm & 1) ? 59u : 63u) << 26 | (d & 31) << 21 | (a & 31) << 11 | xo << 1;
        break;
      }
      case EF_FP2:
        if (v >> 10 & 2)
          w = 63u << 26 | (d & 31) << 16 | (a & 31) << 11;
        else
          w = (m.imm ? 59u : 63u) << 26 | (d & 31) << 21 | (a & 31) << 16 | (b & 31) << (v >> 10 & 1 ? 6 : 11) | (v & 1023) << 1;
        break;
      case EF_RLD: {
        u32 im = (u32)m.imm;
        u32 xo = v == 0 || v == 3 ? 1u : v == 5 ? 3u
                                                : 0u;
        u32 rs = v == 5 ? b : a;
        u32 sh = v == 1 ? 64 - im : v == 2 ? (im >> 8) & 63
                                : v == 3   ? 0u
                                           : im & 63;
        u32 mb = v == 0 || v == 3 ? 63 - im : v == 4 ? 0u
                                          : v == 5   ? (im >> 8) & 63
                                                     : im & 63;
        w = rld(xo, rs, d, sh, mb) | rc;
        break;
      }
      case EF_RLW: {
        u32 im = (u32)m.imm;
        u32 sh = v == 1 ? 32 - im : v == 2 ? 0u
                                : v == 3   ? (im >> 16) & 31
                                           : im;
        u32 mb = v == 0 || v == 4 ? 0u : im & 31;
        u32 me = v == 0 ? 31 - im : v == 3 ? (im >> 8) & 31
                                           : 31u;
        w = rlwinm(a, d, sh, mb, me) | rc;
        break;
      }
      case EF_ROTR: w = v | a << 21 | d << 16 | b << 11 | rc; break;
      case EF_MVVSR: {
        bool from = v >> 10;
        u32 t = vsr(from ? a : d), g = from ? d : a;
        w = 31u << 26 | (t & 31) << 21 | (g & 31) << 16 | (v & 1023) << 1 | t >> 5;
        break;
      }
      case EF_VX: w = 4u << 26 | (d & 31) << 21 | (a & 31) << 16 | (b & 31) << 11 | v; break;
      case EF_VC: w = 4u << 26 | (d & 31) << 21 | (a & 31) << 16 | (b & 31) << 11 | (m.aux ? 1024u : 0u) | v; break;
      case EF_VA: w = 4u << 26 | (d & 31) << 21 | (a & 31) << 16 | (b & 31) << 11 | (m.r[3] & 31) << 6 | v; break;
      case EF_VX1: w = 4u << 26 | (d & 31) << 21 | (a & 31) << 11 | v; break;
      case EF_VXI: w = 4u << 26 | (d & 31) << 21 | ((u32)m.imm & 31) << 16 | v; break;
      case EF_VXI1: w = 4u << 26 | (d & 31) << 21 | ((u32)m.imm & 31) << 16 | (a & 31) << 11 | v; break;
      case EF_XX2: {
        u32 t = vsr(d), xb = vsr(a);
        w = 60u << 26 | (t & 31) << 21 | ((v >> 10) & 31) << 16 | (xb & 31) << 11 | (v & 511) << 2 | (xb >> 5) << 1 | t >> 5;
        break;
      }
      case EF_XX3: {
        u32 t = vsr(d), xa = vsr(a), xb = vsr(b);
        w = 60u << 26 | (t & 31) << 21 | (xa & 31) << 16 | (xb & 31) << 11 | v << 3 | (xa >> 5) << 2 | (xb >> 5) << 1 | t >> 5;
        break;
      }
      case EF_SPR: w = v | d << 21; break;
      case EF_BRX: {
        bool st = v >> 10;
        u32 r0 = st ? a : d, r1 = st ? d : a;
        w = xform(r0, m.index ? r1 : 0, m.index ? m.r[m.index] : r1, v & 1023);
        break;
      }
      }
      b32(w);
      return;
    }
    switch (m.op) {
    case ADDIC: b32(dform(rc ? 13 : 12, d, a, m.imm)); break;
    // TH (CT on Book E) 0: into the L1 cache; RA 0 reads as zero
    case DCBT: b32(31u << 26 | (m.index ? d : 0) << 16 | (m.index ? m.r[m.index] : d) << 11 | (m.aux ? 246u : 278u) << 1); break;
    case ADDI:
      if (fits16(m.imm))
        b32(dform(14, d, a, m.imm));
      else if (isa31 && fits34(m.imm))
        prefix(0x06000000u | ((u32)(m.imm >> 16) & 0x3ffffu), dform(14, d, a, m.imm));
      else {
        loadR0(m.imm);
        b32(xform(d, a, R0, 266));
      }
      break;
    case PADDI:
      prefix(0x06000000u | ((u32)(m.imm >> 16) & 0x3ffffu), dform(14, d, m.nu ? a : 0u, m.imm));
      break;
    case PLD:
      prefix(0x04000000u | ((u32)(m.imm >> 16) & 0x3ffffu), dform(57, d, a, m.imm));
      break;
    case PSTD:
      prefix(0x04000000u | ((u32)(m.imm >> 16) & 0x3ffffu), dform(61, a, d, m.imm));
      break;
    case SRADI: {
      u32 sh = (u32)m.imm;
      b32(31u << 26 | a << 21 | d << 16 | (sh & 31) << 11 | 413u << 2 | ((sh >> 5) & 1) << 1 | rc);
      break;
    }
    case SETCR:
      if (m.imm & 0x20)
        b32(19u << 26 | CR_EQ << 21 | CR_LT << 16 | CR_EQ << 11 | 449u << 1);  // cror eq, lt, eq
      // 64-bit (ISA 2.01): mfocrf of the bit's field (G5: 2 cycles, mfcr 5)
      b32(31u << 26 | d << 21 | 19u << 1 | (w32 ? 0u : 1u << 20 | (0x80u >> crBit((u32)m.imm) / 4) << 12));
      b32(21u << 26 | d << 21 | d << 16 | (crBit((u32)m.imm) + 1) << 11 | 31u << 6 | 31u << 1);  // rlwinm
      if (m.imm & 0x10)
        b32(dform(26, d, d, 1));  // xori
      break;
    case ISEL: b32(31u << 26 | d << 21 | a << 16 | (m.r[2] & 31) << 11 | (u32)m.imm << 6 | 15u << 1); break;
    case SETBC: {
      u32 xo = 384u + (m.imm & 16 ? 32u : 0u) + (m.imm & 32 ? 64u : 0u);
      b32(31u << 26 | d << 21 | (u32)(m.imm & 15) << 16 | xo << 1);
      break;
    }
    case MTVSRDD: {
      u32 t = vsr(d), ra = m.nu > 1 ? a : 0u, rb = m.nu > 1 ? b : a;
      b32(31u << 26 | (t & 31) << 21 | ra << 16 | rb << 11 | 435u << 1 | t >> 5);
      break;
    }
    case LXSIHZX:
    case STXSIHX: {
      bool st = m.op == STXSIHX;
      u32 t = vsr(st ? a : d), base = st ? d : a;
      u32 ra = m.index ? base : 0u, rb = m.index ? m.r[m.index] : base;
      if (!m.index && m.imm) {
        if (fits16(m.imm))
          b32(dform(14, R0, 0, m.imm));
        else
          loadR0(m.imm);
        ra = base;
        rb = R0;
      }
      b32(31u << 26 | (t & 31) << 21 | ra << 16 | rb << 11 | (st ? 941u : 813u) << 1 | t >> 5);
      break;
    }
    // Power ISA 3.1 prefixed splats and 3-input bitwise evaluate
    case XXSPLTIW:
    case XXSPLTIDP: {
      u32 t = vsr(d), u = (u32)m.imm;
      prefix(0x05000000u | (u >> 16), 32u << 26 | (t & 31) << 21 | (m.op == XXSPLTIW ? 6u : 4u) << 16 | (t >> 5) << 16 | (u & 0xffffu));
      break;
    }
    case XXEVAL: {
      u32 t = vsr(d), xa = vsr(a), xb = vsr(b), xc = vsr(m.r[3]);
      prefix(0x05000000u | ((u32)m.imm & 0xffu),
             34u << 26 | (t & 31) << 21 | (xa & 31) << 16 | (xb & 31) << 11 | (xc & 31) << 6 | 1u << 4 |
                 (xc >> 5) << 3 | (xa >> 5) << 2 | (xb >> 5) << 1 | (t >> 5));
      break;
    }
    // frD = frA * frC + frB
    case FMADD:
      b32((m.imm ? 59u : 63u) << 26 | (d & 31) << 21 | (a & 31) << 16 | (m.r[3] & 31) << 11 | (b & 31) << 6 | (29u - m.aux) << 1);
      break;
    case RLWIMI: b32(20u << 26 | b << 21 | d << 16 | ((u32)m.imm & 31) << 11 | ((u32)m.imm >> 8 & 31) << 6 | ((u32)m.imm >> 16 & 31) << 1 | rc); break;
    // VSX: 6-bit VSR numbers, v registers are VSRs 32-63, FPRs 0-31
    case LXVD2X:
    case STXVD2X: {
      bool st = m.op == STXVD2X;
      u32 t = vsr(st ? a : d), base = st ? d : a;
      // indexed: RA base, RB index; else RA 0, RB the address
      u32 ra = m.index ? base : 0, rb = m.index ? m.r[m.index] : base;
      b32(31u << 26 | (t & 31) << 21 | ra << 16 | rb << 11 | (st ? 972u : 844u) << 1 | t >> 5);
      break;
    }
    // ISA 3.0: DQ-form lxv/stxv (16-byte aligned disp), X-form lxvx/stxvx
    case LXV:
    case STXV: {
      bool st = m.op == STXV;
      u32 t = vsr(st ? a : d), base = st ? d : a;
      if (m.index) {
        b32(31u << 26 | (t & 31) << 21 | base << 16 | m.r[m.index] << 11 | (st ? 396u : 268u) << 1 | t >> 5);
      } else if (fits16(m.imm) && !(m.imm & 15)) {
        b32(61u << 26 | (t & 31) << 21 | base << 16 | ((u32)m.imm & 0xfff0) | (t >> 5) << 3 | (st ? 5u : 1u));
      } else {
        if (fits16(m.imm))
          b32(dform(14, R0, 0, m.imm));
        else
          loadR0(m.imm);
        b32(31u << 26 | (t & 31) << 21 | base << 16 | R0 << 11 | (st ? 396u : 268u) << 1 | t >> 5);
      }
      break;
    }
    // xvmaddasp 65, xvmsubasp 81, xvmaddadp 97, xvmsubadp 113: XT = XA * XB +- XT
    case XVMADDA: {
      u32 t = vsr(d), xa = vsr(m.r[2]), xb = vsr(m.r[3]), xo = 65 + 32 * (u32)m.imm + 16 * m.aux;
      b32(60u << 26 | (t & 31) << 21 | (xa & 31) << 16 | (xb & 31) << 11 | xo << 3 | (xa >> 5) << 2 | (xb >> 5) << 1 | t >> 5);
      break;
    }
    case XXSPLTW: {
      u32 t = vsr(d), xb = vsr(a);
      b32(60u << 26 | (t & 31) << 21 | ((u32)m.imm & 3) << 16 | (xb & 31) << 11 | 164u << 2 | (xb >> 5) << 1 | t >> 5);
      break;
    }
    case XXSPLTIB: {
      u32 t = vsr(d);
      b32(60u << 26 | (t & 31) << 21 | ((u32)m.imm & 0xff) << 11 | 360u << 1 | t >> 5);
      break;
    }
    case XXPERMDI:
    case XXSLDWI: {
      u32 t = vsr(d), xa = vsr(a), xb = vsr(b);
      b32(60u << 26 | (t & 31) << 21 | (xa & 31) << 16 | (xb & 31) << 11 | ((u32)m.imm & 3) << 8 | (m.op == XXSLDWI ? 2u : 10u) << 3 |
          (xa >> 5) << 2 | (xb >> 5) << 1 | t >> 5);
      break;
    }
    // VA-form: vmaddfp computes A * C + B
    case VMADDFP:
    case VNMSUBFP: b32(4u << 26 | (d & 31) << 21 | (a & 31) << 16 | (m.r[3] & 31) << 11 | (b & 31) << 6 | (m.op == VMADDFP ? 46u : 47u)); break;
    case LVSL:
    case LVSR: b32(31u << 26 | (d & 31) << 21 | (a & 31) << 11 | (m.op == LVSL ? 6u : 38u) << 1); break;
    case LVX:
    case STVX:
    case STVEWX: {
      static const u16 xo[] = {103, 231, 199};
      bool st = m.op != LVX;
      u32 vt = (st ? a : d) & 31, base = st ? d : a;
      u32 ra = m.index ? base : 0, rb = m.index ? m.r[m.index] : base;
      // a displacement (stack slots): base + r0
      if (!m.index && m.imm) {
        if (fits16(m.imm))
          b32(dform(14, R0, 0, m.imm));
        else
          loadR0(m.imm);
        ra = base;
        rb = R0;
      }
      b32(31u << 26 | vt << 21 | ra << 16 | rb << 11 | (u32)xo[m.op - LVX] << 1);
      break;
    }
    case BC: {
      i64 dd = dest(m) - here;
      if (reach == 0) {
        bc((u32)m.imm, dd);
        break;
      }
      // inverted condition skips an unconditional branch
      bc((u32)m.imm ^ 0x10, 8);
      b32(18u << 26 | ((u32)(dd - 4) & 0x3fffffc));
      break;
    }
    case SC:
      // Keep the number out of r0 until after spills using r0 for offsets.
      b32(xform(d, R0, d, 444));  // mr r0, d
      b32(0x44000002);
      if (!krnl) {
        bc(CR_SO, 8);  // bns: errors return -errno like on other targets
        b32(xform(R3, R3, 0, 104));
      }
      break;
    case ATOMIC_RMW: {
      // sync before sequentially consistent accesses, else lwsync
      bool light = m.imm == AO_FENCE && m.aux != FENCE_SEQ_CST && m.aux != FENCE_PRE_LOAD && m.aux != FENCE_PRE_STORE_SC;
      b32(light ? 0x7C2004AC : 0x7C0004AC);
      if (m.imm == AO_FENCE)
        break;
      u32 sz = m.aux;
      if (sz < 4 || (w32 && sz == 8))
        fatal("internal: unsupported atomic size %u on ppc", sz);
      u32 r4 = R3 + 1, r5 = R3 + 2, r6 = R3 + 3;
      bool d64 = sz == 8;
      b32(xform(r5, 0, R3, d64 ? 84 : 20));  // ldarx/lwarx r5, 0, r3
      if (m.imm == AO_ADD)
        b32(xform(r6, r5, r4, 266));  // add r6, r5, r4
      else if (m.imm == AO_OR)
        b32(xform(r5, r6, r4, 444));  // or r6, r5, r4
      else if (m.imm == AO_AND)
        b32(xform(r5, r6, r4, 28));  // and r6, r5, r4
      else if (m.imm == AO_XOR)
        b32(xform(r5, r6, r4, 316));  // xor r6, r5, r4
      else
        b32(xform(r4, r6, r4, 444));               // mr r6, r4
      b32(xform(r6, 0, R3, d64 ? 214 : 150) | 1);  // stdcx./stwcx. r6, 0, r3
      bc(CR_EQ, -12);                              // bne- -12
      b32(0x4C00012C);                             // isync
      b32(xform(r5, R3, r5, 444));                 // mr r3, r5
      break;
    }
    case ATOMIC_CAS: {
      u32 sz = m.aux;
      if (sz < 4 || (w32 && sz == 8))
        fatal("internal: unsupported atomic size %u on ppc", sz);
      u32 r4 = R3 + 1, r5 = R3 + 2, r6 = R3 + 3;
      b32(0x7C0004AC);  // sync
      bool d64 = sz == 8;
      b32(xform(r6, 0, R3, d64 ? 84 : 20));              // ldarx/lwarx r6, 0, r3
      b32(xform(0, r6, r4, 0) | (d64 ? 1u << 21 : 0u));  // cmpd/cmpw r6, r4
      bc(CR_EQ, 12);                                     // bne +12 (.done)
      b32(xform(r5, 0, R3, d64 ? 214 : 150) | 1);        // stdcx./stwcx. r5, 0, r3
      bc(CR_EQ, -16);                                    // bne- -16 (.loop)
      b32(0x4C00012C);                                   // isync
      b32(xform(r6, R3, r6, 444));                       // mr r3, r6
      break;
    }
    // ELFv2: the callee may set up its TOC from r12 and change r2 (in objects/PIC)
    case P_CALLR:
      if (w32 && m.imm)
        b32(m.imm > 0 ? 0x4CC63242 : 0x4CC63182);  // creqv/crxor 6, 6, 6
      if (w32) {
        b32(0x7C0903A6 | d << 21);
        b32(0x4E800421);
        break;
      }  // mtctr, bctrl
      if (d != R12)
        b32(xform(d, R12, d, 444));  // mr r12, d
      b32(0x7C0903A6 | R12 << 21);   // mtctr r12
      if (obj || pic || jit)
        b32(62u << 26 | R2 << 21 | R1 << 16 | 24);  // std r2, 24(r1)
      b32(0x4E800421);                              // bctrl
      if (obj || pic || jit) {
        b32(58u << 26 | R2 << 21 | R1 << 16 | 24);  // ld r2, 24(r1)
        behindCall = 4;
      }
      break;
    case P_LA:
    case P_LAF:
      if (w32 && !pic) {
        reloc(REL_ADDR_HA_LO, m.op == P_LAF ? RS_FUNC : RS_DATA, m.sym);
        b32(dform(15, d, 0, 0));
        b32(dform(14, d, d, 0));
        break;
      }
      if (!w32) {
        reloc(REL_TOC_HA_LO, m.op == P_LAF ? RS_FUNC : RS_DATA, m.sym);
        b32(dform(15, d, R2, 0));
        b32(dform(14, d, d, 0));
        break;
      }
      // PC-relative: bcl 20,31 gets the address of the next instruction
      b32(0x429F0005);
      b32(0x7C0802A6 | d << 21);  // mflr d
      reloc(REL_PCREL_HA_LO, m.op == P_LAF ? RS_FUNC : RS_DATA, m.sym);
      b32(dform(15, d, d, 0));
      b32(dform(14, d, d, 0));
      break;
    case P_TLS:
      reloc(REL_TPREL_HA_LO, RS_DATA, m.sym);
      b32(dform(15, d, w32 ? (u32)R2 : 13u, 0));
      b32(dform(14, d, d, 0));
      break;
    case P_LAI:
      reloc(REL_ADDR_HA_LO, RS_IMPORT, m.sym);
      b32(dform(15, d, 0, 0));
      b32(dform(32, d, d, 0));  // lwz
      break;
    case P_J: b32(18u << 26 | ((u32)(dest(m) - here) & 0x3fffffc)); break;
    case P_LAB: {
      if (!w32) {
        reloc(REL_TOC_HA_LO, RS_FUNC, f.index, dest(m));
        b32(dform(15, d, R2, 0));
        b32(dform(14, d, d, 0));
        break;
      }
      i64 off = dest(m) - (here + 4);
      b32(0x429F0005);            // bcl 20,31: LR = the next instruction
      b32(0x7C0802A6 | d << 21);  // mflr d
      b32(dform(15, d, d, (off + 0x8000) >> 16));
      b32(dform(14, d, d, off));
      break;
    }
    case P_JR:
      b32(0x7C0903A6 | d << 21);
      b32(0x4E800420);
      break;  // mtctr, bctr
    // an object's call of a global function may go through the linker's
    // PLT stub, which saves r2: the nop becomes ld r2, 24(r1) (ELFv2)
    case P_CALL:
      if (w32 && m.imm)
        b32(m.imm > 0 ? 0x4CC63242 : 0x4CC63182);  // creqv/crxor 6, 6, 6
      reloc(REL_REL24, RS_FUNC, m.sym);
      b32(18u << 26 | 1);
      if (!w32 && jit && !o.ir->funcs[m.sym]->blocks.n) {
        b32(58u << 26 | R2 << 21 | R1 << 16 | 24);  // ld r2, 24(r1) after JIT PLT stub
        behindCall = 4;
      } else if (!w32 && obj && o.ir->funcs[m.sym]->exported) {
        b32(0x60000000);
        behindCall = 4;
      }
      break;
    case P_TAIL:
      if (m.nu) {
        b32(0x7C0903A6 | d << 21);  // mtctr, bctr
        b32(0x4E800420);
        break;
      }
      reloc(REL_REL24, RS_FUNC, m.sym);
      b32(18u << 26);
      break;
    case P_RET: b32(0x4E800020); break;
    // ELFv2 global entry point: r2 = r12 + .TOC. - the function
    case P_ENTRY:
      if (!(m.imm & 1))
        break;
      if (here)
        fatal("internal: '%s': global entry point not first", S(f.name));
      reloc(REL_PCREL_HA_LO, RS_LAYOUT, LS_GP, -4);
      b32(dform(15, R2, R12, 0));
      b32(dform(14, R2, R2, 0));
      break;
    }
  }
};
}  // namespace

void PPC::emit(MFunc& f, Obj& o) {
  PpcEmitter e(f, o, bigEndian, w32, w32 && pic, object, krnl, jit, !w32 && (ext & EXT_ISA31));
  e.run();
  if (e.usedPrefix) {
    o.usedAlign = std::max(o.usedAlign, 64u);
    if (o.funcs[f.index].align && o.funcs[f.index].align < 64)
      o.funcs[f.index].align = 64;
  }
  // st_other 3: the local entry point 8 bytes after the global one
  if (!w32 && f.blocks[0].insts[0].imm & 1)
    o.funcs[f.index].other = 3 << 5;
}

void PPC::emitStart(Obj& o, u32 mainIdx, u8 mainTy, bool args) {
  bool mainRet = mainTy != IT_VOID;
  if (krnl) {
    auto put = [&](u32 w) { putN(o.text, w, 4, bigEndian); };
    if (args) {
      put(dform(w32 ? 32 : 58, R3, R1, 0));     // lwz/ld r3, 0(r1)
      put(dform(14, R3 + 1, R1, w32 ? 4 : 8));  // addi r4, r1, 4/8
    }
    if (w32) {
      put(dform(37, R1, R1, -16));  // stwu r1, -16(r1)
    } else {
      put(0x429F0005u);
      put(0x7C0802A6u | R2 << 21);  // mflr r2
      o.relocs.push(Reloc{o.text.n, REL_PCREL_HA_LO, RS_LAYOUT, LS_GP, 0});
      put(dform(15, R2, R2, 0));
      put(dform(14, R2, R2, 0));
      put(dform(62, R1, R1, -32) | 1);  // stdu r1, -32(r1)
    }
    o.relocs.push(Reloc{o.text.n, REL_REL24, RS_FUNC, mainIdx, 0});
    put(18u << 26 | 1);  // bl main
    if (mainRet) {
      u32 src = (w32 && mainTy == IT_I64) ? 4u : 3u;
      put(31u << 26 | src << 21 | 30u << 16 | src << 11 | 444u << 1);  // mr r30, r3/r4
    } else {
      put(dform(14, 30, 0, 0));  // li r30, 0
    }
    // Align r1 to 64 bytes, allocate & zero 1344-byte abi::IoRing
    put(w32 ? rlwinm(R1, R1, 0, 0, 25) : rld(1, R1, R1, 0, 57));  // clrrwi/clrrdi r1, r1, 6
    static constexpr u32 krnlExit[] = {
        dform(14, R1, R1, -1344),
        dform(14, 5, 0, 0),
        dform(14, 6, 0, 0),
        dform(14, 7, 0, 1344),
        31u << 26 | 5u << 21 | 1u << 16 | 6u << 11 | 151u << 1,
        dform(14, 6, 6, 4),
        31u << 26 | 6u << 16 | 7u << 11,
        16u << 26 | 12u << 21 | 0u << 16 | ((u32)(-12) & 0xFFFCu),
        dform(14, 5, 0, 1),
        dform(36, 5, R1, 4),
        dform(14, 5, 0, 16),
        dform(36, 5, R1, 16),
        dform(14, 5, 0, 15),
        dform(36, 5, R1, 20),
        dform(14, 5, 0, 5),
        dform(38, 5, R1, 64),
        dform(36, 30, R1, 92),
        31u << 26 | 1u << 21 | 3u << 16 | 1u << 11 | 444u << 1,
        dform(14, 4, 0, 0),
        dform(14, R0, 0, 1),
        0x44000002u,
        0x48000000u,
    };
    putWords(o.text, krnlExit, bigEndian);
    return;
  }
  // argc the word at r1, argv above it
  const bool lib = macho && o.imports.n;
  if (lib) {
    // first the libraries (lib/sys/ppc-macos.rv), from the words of MachoImports and the stack
    o.relocs.push(Reloc{o.text.n + 12, REL_ADDR_HA_LO, RS_IMPORT, o.imports.n, 0});
    o.relocs.push(Reloc{o.text.n + 24, REL_REL24, RS_FUNC, startFn(o), 0});
    const u32 words[] = {
        xform(R1, 14, R1, 444),  // mr r14, r1
        rlwinm(R1, R1, 0, 0, 27),
        dform(37, R1, R1, -16),  // stwu r1, -16(r1)
        dform(15, R3, 0, 0),
        dform(14, R3, R3, 0),
        dform(14, R3 + 1, 14, 0),
        18u << 26 | 1,
        dform(14, R1, 14, 0),
    };
    putWords(o.text, words, bigEndian);
  }
  if (args) {
    putN(o.text, dform(w32 ? 32 : 58, R3, R1, 0), 4, bigEndian);     // lwz/ld r3, 0(r1)
    putN(o.text, dform(14, R3 + 1, R1, w32 ? 4 : 8), 4, bigEndian);  // addi r4, r1, 4/8
  }
  if (macho)
    putN(o.text, rlwinm(R1, R1, 0, 0, 27), 4, bigEndian);  // clrrwi r1, r1, 4
  // a frame for main to save its LR in
  if (w32)
    putN(o.text, dform(37, R1, R1, -16), 4, bigEndian);  // stwu r1, -16(r1)
  else {
    // r2 the TOC pointer, from the address bcl 20,31 leaves in LR; main at its local entry
    putN(o.text, 0x429F0005, 4, bigEndian);
    putN(o.text, 0x7C0802A6 | R2 << 21, 4, bigEndian);  // mflr r2
    o.relocs.push(Reloc{o.text.n, REL_PCREL_HA_LO, RS_LAYOUT, LS_GP, 0});
    putN(o.text, dform(15, R2, R2, 0), 4, bigEndian);
    putN(o.text, dform(14, R2, R2, 0), 4, bigEndian);
    putN(o.text, dform(62, R1, R1, -32) | 1, 4, bigEndian);  // stdu r1, -32(r1)
  }
  o.relocs.push(Reloc{o.text.n, REL_REL24, RS_FUNC, mainIdx, 0});
  putN(o.text, 18u << 26 | 1, 4, bigEndian);
  if (w32 && mainTy == IT_I64)
    putN(o.text, 31u << 26 | 4 << 21 | 3 << 16 | 4 << 11 | 444 << 1, 4, bigEndian);  // mr r3, r4: low word
  if (!mainRet)
    putN(o.text, dform(14, R3, 0, 0), 4, bigEndian);
  putN(o.text, dform(14, R0, 0, 1), 4, bigEndian);  // li r0, exit
  putN(o.text, 0x44000002, 4, bigEndian);
}

u64 PPC::relocValue(const Obj& o, const Reloc& r, u64 P, u64 S) {
  if (r.kind == REL_REL24) {
    // calls enter at the local entry point (ELFv2 st_other)
    if (r.skind == RS_FUNC)
      S += (1u << (o.funcs[r.sym].other >> 5 & 7)) >> 2 << 2;
    i64 d = (i64)(S - P);
    if (d < -(1 << 25) || d >= (1 << 25))
      fatal("call relocation out of range");
    return (u64)d;
  }
  // absolute 32-bit addresses wrap, PC-relative ones are from the mflr,
  // TOC-relative ones from the TOC pointer, the start of the text (LS_GP)
  if (r.kind == REL_ADDR_HA_LO || r.kind == REL_TPREL_HA_LO)
    return S;
  i64 d = (i64)(S - (r.kind == REL_PCREL_HA_LO ? P - 4 : P - r.off));
  if (d < INT32_MIN || d > INT32_MAX - 0x8000)
    fatal("data relocation out of range");
  if (r.kind == REL_TOC_HA_DS && (d & 3))
    fatal("internal: TOC-relative DS-form offset not a multiple of 4");
  return (u64)d;
}

const char* PPC::opName(u16 op) { return nthStr(names, op); }

const char* PPC::regName(u32 r, char* buf) {
  if (r >= F0 && r < F0 + 32)
    snprintf(buf, REG_NAME_SIZE, "f%u", r - F0);
  else if (r >= V0 && r < V0 + 32)
    snprintf(buf, REG_NAME_SIZE, "vr%u", r - V0);
  else if (r < 32)
    snprintf(buf, REG_NAME_SIZE, "r%u", r);
  else
    snprintf(buf, REG_NAME_SIZE, "v%u", r - VREG0);
  return buf;
}

u8 PPC::symKind(u16 op) { return stdSymKind(op, op == P_J || op == BC || op == P_LAB, P_CALL, P_TAIL, P_LAF, P_LA, op == P_TLS); }

}  // namespace ppc

Target* targetPPC64() { return new ppc::PPC(false, false); }
Target* targetPPC64BE() { return new ppc::PPC(true, false, false); }
Target* targetPPC64Krnl() { return new ppc::PPC(true, false, true); }
Target* targetPPC64LEKrnl() { return new ppc::PPC(false, false, true); }
Target* targetPPC32() { return new ppc::PPC(true, true, false); }
Target* targetPPC32Krnl() { return new ppc::PPC(true, true, true); }
Target* targetPPC32MacOS() { return new ppc::PPC(true, true, false, true); }
