// rivr - 32-bit ARM frame layout, branch range and A32/VFP encoding
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "arm32.h"
#include "codegen/emit.h"
#include "codegen/frame.h"

namespace arm32 {

static constexpr u32 AUX_S = 1u << 27;

static constexpr char names[] =
    "and\0"
    "eor\0"
    "sub\0"
    "rsb\0"
    "add\0"
    "orr\0"
    "bic\0"
    "and\0"
    "eor\0"
    "sub\0"
    "rsb\0"
    "add\0"
    "orr\0"
    "bic\0"
    "mvn\0"
    "lsl\0"
    "lsr\0"
    "asr\0"
    "ror\0"
    "lsl\0"
    "lsr\0"
    "asr\0"
    "ror\0"
    "cmp\0"
    "cmp\0"
    "cmn\0"
    "mul\0"
    "mulhu\0"
    "umull\0"
    "sdiv\0"
    "udiv\0"
    "mla\0"
    "mls\0"
    "sxtb\0"
    "sxth\0"
    "uxtb\0"
    "uxth\0"
    "rev\0"
    "ubfx\0"
    "sbfx\0"
    "bfi\0"
    "bfc\0"
    "ldr\0"
    "ldrb\0"
    "ldrh\0"
    "ldrsb\0"
    "ldrsh\0"
    "str\0"
    "strb\0"
    "strh\0"
    "vldr.32\0"
    "vldr.64\0"
    "vstr.32\0"
    "vstr.64\0"
    "vadd\0"
    "vsub\0"
    "vmul\0"
    "vdiv\0"
    "vfma\0"
    "vmla\0"
    "vmls\0"
    "vnmls\0"
    "vneg\0"
    "vabs\0"
    "vsqrt\0"
    "vrint\0"
    "vcmp\0"
    "vcvt.f64.f32\0"
    "vcvt.f32.f64\0"
    "vcvtb.f32.f16\0"
    "vcvtb.f16.f32\0"
    "vcvt.f.i\0"
    "vcvt.i.f\0"
    "vmov.sr\0"
    "vmov.rs\0"
    "vmov.drr\0"
    "vmov.imm\0"
    "vadd.i\0"
    "vrhadd.u\0"
    "vabd.u\0"
    "vsub.i\0"
    "vmul.i\0"
    "vand\0"
    "vorr\0"
    "veor\0"
    "vceq.i\0"
    "vcgt.s\0"
    "vcgt.u\0"
    "vqadd.u\0"
    "vadd.f32\0"
    "vsub.f32\0"
    "vmul.f32\0"
    "vceq.f32\0"
    "vcgt.f32\0"
    "vcge.f32\0"
    "vmin.f32\0"
    "vmax.f32\0"
    "vrev.8\0"
    "vrev64\0"
    "vext.8\0"
    "vmla.i\0"
    "vmls.i\0"
    "vmull\0"
    "vmlal\0"
    "vmlsl\0"
    "vabal\0"
    "vpadal.u\0"
    "vaddl\0"
    "vaddw\0"
    "vsubl\0"
    "vsubw\0"
    "vmla.f32\0"
    "vmls.f32\0"
    "vmvn\0"
    "vneg.s\0"
    "vshl.s\0"
    "vshl.u\0"
    "vabs.s\0"
    "vneg.f32\0"
    "vabs.f32\0"
    "vcvt.f32.s32\0"
    "vcvt.s32.f32\0"
    "vmin.s\0"
    "vmax.s\0"
    "vmin.u\0"
    "vmax.u\0"
    "vceq.i0\0"
    "vclt.s0\0"
    "vshl.i\0"
    "vshr.u\0"
    "vshr.s\0"
    "vsri\0"
    "vsra.u\0"
    "vdup\0"
    "vdup.32\0"
    "vld1.8\0"
    "vst1.8\0"
    "vmovl\0"
    "vmovn\0"
    "vqmovun\0"
    "vorr.d\0"
    "vshrn.i16\0"
    "vmov.rrd\0"
    "clz\0"
    "rbit\0"
    "sel\0"
    "fsel\0"
    "setcc\0"
    "b.cc\0"
    "svc\0"
    "atomic.rmw\0"
    "atomic.cas\0"
    "push\0"
    "pop\0"
    "vpush\0"
    "vpop\0"
    "adds\0"
    "subs\0"
    "adc\0"
    "sbc\0"
    "adds\0"
    "subs\0"
    "adc\0"
    "sbc\0"
    "mov\0"
    "vmov\0"
    "li\0"
    "la\0"
    "laf\0"
    "lab\0"
    "bx\0"
    "blx\0"
    "b\0"
    "bl\0"
    "tail\0"
    "ret\0"
    "entry\0"
    "cfi\0";
static_assert(countStrs(names) == OP_COUNT, "names out of sync");

enum : u32 { DP_AND = 0,
             DP_EOR = 1,
             DP_SUB = 2,
             DP_RSB = 3,
             DP_ADD = 4,
             DP_ADC = 5,
             DP_SBC = 6,
             DP_CMP = 10,
             DP_CMN = 11,
             DP_ORR = 12,
             DP_MOV = 13,
             DP_BIC = 14,
             DP_MVN = 15 };

ARM32::ARM32(bool krnl) : krnl(krnl) {
  stackAlign = 8;     // AAPCS at public interfaces
  trap = 0xe7f000f0;  // udf #0
  trapBytes = 4;
  name = krnl ? "arm-krnl" : "arm";
  is64 = false;
  elfMachine = 40;        // EM_ARM
  elfFlags = 0x05000400;  // EABI version 5, hard-float
  dwarfSP = SP;
  dwarfRA = LR;
  pageSize = 4096;
  baseAddr = krnl ? 0x10000000u : 0x10000u;
  elfAbs32 = elfAbsWord = 2;  // R_ARM_ABS32
  elfRelative = 23;           // R_ARM_RELATIVE, in REL dynamic relocations
  dynRel = true;
  codeMap = "$a";
  // objects too: the AAELF's REL relocations, which GNU ld needs (it took a
  // RELA call's addend from the bl, 0, and jumped past the prologue)
  elfRel = true;
  cc = CC_AAPCS32;
  // no integer division in ARMv7-A (the idiv extension), no fused
  // multiply-add in VFPv3 (vfpv4)
  schedModel = "armv6";
  shAdd = 0xfffffffe;  // add with a shifted register
  shAddCls = OC_SHIFT;
  // without a vector unit: lanes in integer words
  wordLanes = 8;
  fpAligned = true;  // vldr and vstr trap (DDI 0406C A3.2.1)
  features = FT_UITOF | FT_UFTOI | FT_ATOMIC | FT_ATOMIC_NARROW | FT_MUL | FT_ROT32 | FT_BSWAP | FT_MISALIGNED | FT_SELECT | FT_FSQRT | FT_FMINMAX | FT_FMOVE |
             FT_INDEXED | FT_FDIV | FT_CARRY | FT_CLZ | FT_CTZ | FT_BITREV | FT_ANDN | FT_FIELD;
  // ldr/ldrb any shift of the index, ldrh unscaled; immediates of ldrh, ldrd: 8 bits
  addr.index(0);
  addr.shifts[0] = addr.shifts[2] = 0xff;
  addr.shifts[1] = 1;
  addr.dispLo = -255;
  addr.dispHi = 255;
  // post- and pre-indexed ldr, ldrb, ldrh, ...: 8 bits (12 for words and
  // bytes); floats: vldmia/vstmia rn! and vldmdb/vstmdb rn! of one register
  addr.post = addr.pre = 0xff;
  addr.postReg = addr.preReg = 0x77;
  addr.updLo = -255;
  addr.updHi = 255;
  addr.fpStep = true;
  // r0-r3 and r12 caller saved, r4-r11 callee saved; r12 and lr spill scratch
  addRange(RC_INT, 0, 3, false, true, 1);
  addRange(RC_INT, 4, 11, false, true, -1);
  ri.callerSaved.set(R12);
  ri.callerSaved.set(LR);
  // r12 is the emitter's temporary (unencodable immediates, umull); lr in use makes a frame save it
  setScratch(RC_INT, R12, LR, 2);
  // d0-d7 caller saved arguments, d8-d15 callee saved; d14 and d15 spill scratch
  addRange(RC_FP, D0, D0 + 7, false, true, 1);
  addRange(RC_FP, D0 + 8, D0 + 13, false, true, -1);
  addRange(RC_FP, D14, D15, false, false, -1);
  // an odd single is the upper half of its d register
  for (u32 k = 1; k < 32; k += 2) {
    ri.cls[S0 + k] = RC_FP;
    ri.alias[S0 + k].push(D0 + k / 2);
    ri.alias[D0 + k / 2].push(S0 + k);
  }
  setScratch(RC_FP, D14, D15, 3);
  if (!krnl) {
    // r12 and lr are scratch; d0-d7 alias odd singles s1-s15
    setRange(ri.localRegs, R0, R0 + 3);
    ri.directCall = P_CALL;
    ri.tailCall = P_TAIL;
    ri.entry = P_ENTRY;
  }
  static_assert(OP_COUNT <= 512, "arm32ImpOps covers opcodes 0..511");
  static constexpr ImpOpBits arm32ImpOps = {
      P_ENTRY, P_CALL, P_CALLR, P_TAIL, P_RET,
      SVC, ATOMIC_RMW, ATOMIC_CAS,
      // VFP ops may reference odd single registers (isSOdd) aliasing a D register
      VLDRS, VLDRD, VSTRS, VSTRD, VADD, VSUB, VMUL, VDIV, VFMA, VMLA, VMLS, VNMLS,
      VNEG, VABS, VSQRT, VRINT, VCMP, VCVTDS, VCVTSD, VCVTSH, VCVTHS, VCVTFI, VCVTIF,
      VMOVSR, VMOVRS, VMOVDRR, VMOVI, NDUPS, FSEL, P_FMV};
  impOpBits = arm32ImpOps.w;
}

// ldrexd and strexd between barriers (ARM DDI 0406C, A3.4); a lone ldrexd is
// a single-copy atomic load. ARMv6 has neither dmb nor, before v6K, ldrexd
const char* ARM32::atomic64() {
  if (ext & EXT_V6)
    return nullptr;
  return "fn u64 __rv_cas_8(*u64 p, u64 e, u64 d) {\n"
         "    u32 lo = 0, hi = 0;\n"
         "    // dmb ish; 0: ldrexd r4, r5, [r0]; cmp r4, r2; cmpeq r5, r3; bne 1f;\n"
         "    // strexd r1, r6, r7, [r0]; cmp r1, #0; bne 0b; 1: dmb ish\n"
         "    asm volatile(0xf57ff05b as u32, 0xe1b04f9f as u32, 0xe1540002 as u32, 0x01550003 as u32,\n"
         "        0x1a000002 as u32, 0xe1a01f96 as u32, 0xe3510000 as u32, 0x1afffff8 as u32,\n"
         "        0xf57ff05b as u32 : \"r4\"(lo), \"r5\"(hi) : \"r0\"(p), \"r2\"(e as u32),\n"
         "        \"r3\"((e >> 32) as u32), \"r6\"(d as u32), \"r7\"((d >> 32) as u32) : \"r1\", \"cc\", \"memory\");\n"
         "    return hi as u64 << 32 | lo as u64;\n"
         "}\n"
         "fn u64 __rv_load_8(*u64 p) {\n"
         "    u32 lo = 0, hi = 0;\n"
         "    // ldrexd r2, r3, [r0]; dmb ish\n"
         "    asm volatile(0xe1b02f9f as u32, 0xf57ff05b as u32 : \"r2\"(lo), \"r3\"(hi) : \"r0\"(p) : \"memory\");\n"
         "    return hi as u64 << 32 | lo as u64;\n"
         "}\n";
}

// idiv: sdiv and udiv (Cortex-A7, A15 and later); vfpv4: vfma, vcvtb; neon: the
// ARMv7 Advanced SIMD unit with 32 d registers (ARM DDI 0406C, A7.4): integer
// lanes of 8 to 32 bits (64-bit ones do not arise on 32-bit words), f32 add,
// sub and mul (flushing denormals, no IEEE division), rotates as vshl and
// vsri, lane masks by vceq; vectors in q8-q15, caller saved, apart from the
// VFP registers d0-d15
bool ARM32::enableExt(ExtQuery q) {
  if (q.match("v6")) {
    ext |= EXT_V6;
    features &= ~(FT_CTZ | FT_BITREV | FT_ATOMIC_NARROW);  // ldrexb, ldrexh: ARMv6K
    return true;
  }
  bool hadNeon = ext & EXT_NEON;
  static const ExtEntry exts[] = {
      {"idiv", EXT_IDIV, FT_DIV},
      {"vfpv4", EXT_VFPV4, FT_FMA | FT_F16CVT},
      {"neon", EXT_NEON, FT_VEC},
      {"fpv8", EXT_FPV8, FT_FROUND},
  };
  if (!enableExtTable(q, exts, countof(exts)))
    return false;
  if (ext & EXT_VFPV4)
    halfFromDouble = false;
  if ((ext & EXT_NEON) && !hadNeon) {
    vec.bytes = 16;
    vec.avg = vec.shiftBy = vec.reverse = vec.bswap = true;
    vec.abd = 1 | 2 | 4;
    vec.mulhi = 2 | 4;  // vmull, vshrn
    // byte sums in halfwords (vpadal.u8, vabal.u8)
    vec.accw = 2;
    vec.sad = true;
    vec.regs = 8;
    vec.splatLocal = true;
    for (u32 k = 0; k < 3; k++)
      vec.caps[k] = VC_INT | VC_MUL | VC_ROT | VC_CMP | VC_LT | VC_LTU | VC_USAT | VC_ABS | VC_SMIN | VC_UMIN | (k ? (u32)VC_WIDEN : 0u);
    vec.caps[4] = VC_FADD | VC_FMUL | VC_LOGIC | VC_CMP | VC_LT | VC_FMIN | VC_CVT | VC_FTOI;
    for (u32 r = Q8; r < Q0 + 16; r++) {
      ri.cls[r] = RC_VEC;
      if (r < Q0 + 14) {
        ri.allocatable.set(r);
        ri.order[RC_VEC].push(r);
      }
      ri.callerSaved.set(r);
    }
    ri.scratch[RC_VEC][0] = Q0 + 14;
    ri.scratch[RC_VEC][1] = Q0 + 15;
    ri.scratchFree[RC_VEC] = 3;
    setRange(ri.localRegs, Q8, Q0 + 13);
  }
  return true;
}

void ARM32::operands(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) {
  // aux: bits 0-3 r0-r3, 4-19 s0-s15
  static constexpr u8 regs[] = {R0, R0 + 1, R0 + 2, R0 + 3,
                                D0, D0, D0 + 1, D0 + 1, D0 + 2, D0 + 2, D0 + 3, D0 + 3,
                                D0 + 4, D0 + 4, D0 + 5, D0 + 5, D0 + 6, D0 + 6, D0 + 7, D0 + 7};
  static constexpr CallOps co = {P_ENTRY, P_CALL, P_CALLR, P_TAIL, P_RET, countof(regs), regs, 0x5555fu};
  bool handled = stdOperands(m, co, uses, defs, clobber);
  // an odd single is half of a d register: written, the other half stays
  for (u32 j = 0; j < (u32)m.nd + m.nu; j++)
    if (isSOdd(m.r[j])) {
      uses.push(dOf(m.r[j]));
      if (j < m.nd)
        defs.push(dOf(m.r[j]));
    }
  if (handled)
    return;
  // the kernel keeps every register but r0
  if (m.op == SVC) {
    for (u32 k = 0; k < m.aux; k++)
      uses.push(R0 + k);
    uses.push(R7);
    defs.push(R0);
  } else if (m.op == ATOMIC_RMW && m.imm == FENCE_OP) {
    defs.push(R12);
  } else if (m.op == ATOMIC_CAS || m.op == ATOMIC_RMW) {
    u32 n = m.op == ATOMIC_CAS ? 3 : 2;
    for (u32 k = 0; k < n; k++)
      uses.push(R0 + k);
    for (u32 k = n; k < 4; k++)
      defs.push(R0 + k);
    defs.push(R0);
    defs.push(R12);
    if (m.op == ATOMIC_CAS && m.aux < 4)
      defs.push(R0 + 1);  // zero extended
  }
}

// in-place adds of a constant to a register other than sp
bool ARM32::addImm(const MInst& m, u32& r, i64& k) {
  if (m.pred || (m.op != ADDI && m.op != SUBI) || m.r[0] != m.r[1] || m.r[0] == SP || m.flags)
    return false;
  r = m.r[0];
  k = m.op == ADDI ? m.imm : -m.imm;
  return true;
}

// immediate offsets: 12 bits of ldr, ldrb, str, strb, 8 of the halfword
// forms, word multiples up to 1020 of vldr and vstr; not the update forms
bool ARM32::dispFits(const MInst& m, i64 d) {
  if (m.flags || m.index || (m.aux & (AUX_POST | AUX_PRE | AUX_UREG)))
    return false;
  switch (m.op) {
  case LDR:
  case LDRB:
  case STR:
  case STRB: return d >= -4095 && d <= 4095;
  case LDRH:
  case LDRSB:
  case LDRSH:
  case STRH: return d >= -255 && d <= 255;
  case VLDRS:
  case VSTRS: return d >= -1020 && d <= 1020 && !(d & 3);
  case VLDRD:
  case VSTRD: return d >= -1020 && d <= (isQ(m.r[m.op == VLDRD ? 0 : 1]) ? 1012 : 1020) && !(d & 3);
  default: return false;
  }
}

// the flags as the scheduler's implicit resource (compares, vcmp's vmrs;
// conditional moves and branches read them); umull's scratch low word
void ARM32::schedInfo(const MInst& m, SchedInfo& s) {
  const u32 FLAGS = RES0;
  static constexpr SchedTable<OP_COUNT> tbl = {
      {CMPI, scOp(OC_ALU, 0, 1)},
      {CMNI, scOp(OC_ALU, 0, 1)},
      {ADDSI, scOp(OC_ALU, 0, 1)},
      {SUBSI, scOp(OC_ALU, 0, 1)},
      {ADCI, scOp(OC_ALU, 1, 0)},
      {SBCI, scOp(OC_ALU, 1, 0)},
      {ANDI, scOp(OC_ALU)},
      {EORI, scOp(OC_ALU)},
      {SUBI, scOp(OC_ALU)},
      {RSBI, scOp(OC_ALU)},
      {ADDI, scOp(OC_ALU)},
      {ORRI, scOp(OC_ALU)},
      {BICI, scOp(OC_ALU)},
      {LSLI, scOp(OC_ALU)},
      {LSRI, scOp(OC_ALU)},
      {ASRI, scOp(OC_ALU)},
      {RORI, scOp(OC_ALU)},
      {LSLR, scOp(OC_ALU)},
      {LSRR, scOp(OC_ALU)},
      {ASRR, scOp(OC_ALU)},
      {RORR, scOp(OC_ALU)},
      {REV, scOp(OC_ALU)},
      {UBFX, scOp(OC_ALU)},
      {SBFX, scOp(OC_ALU)},
      {BFI, scOp(OC_ALU)},
      {BFC, scOp(OC_ALU)},
      {CLZ, scOp(OC_ALU)},
      {RBIT, scOp(OC_ALU)},
      {P_LI, scOp(OC_ALU)},
      {P_LA, scOp(OC_ALU)},
      {P_LAF, scOp(OC_ALU)},
      {P_LAB, scOp(OC_ALU)},
      {SXTB, scOp(OC_SHIFT)},
      {SXTH, scOp(OC_SHIFT)},
      {UXTB, scOp(OC_SHIFT)},
      {UXTH, scOp(OC_SHIFT)},
      {MUL, scOp(OC_MUL)},
      {MLA, scOp(OC_MUL)},
      {MLS, scOp(OC_MUL)},
      {UMULL, scOp(OC_MUL64)},
      {SDIV, scOp(OC_DIV)},
      {UDIV, scOp(OC_DIV)},
      {SEL, scOp(OC_ALU, 1, 0)},
      {SETCC, scOp(OC_ALU, 1, 0)},
      {FSEL, scOp(OC_FADD, 1, 0)},
      {BCC, scOp(OC_NONE, 1, 0)},
      {VADD, scOp(OC_FADD)},
      {VSUB, scOp(OC_FADD)},
      {VNEG, scOp(OC_FADD)},
      {VABS, scOp(OC_FADD)},
      {VCVTDS, scOp(OC_FADD)},
      {VCVTSD, scOp(OC_FADD)},
      {VCVTSH, scOp(OC_FADD)},
      {VCVTHS, scOp(OC_FADD)},
      {VCVTFI, scOp(OC_FADD)},
      {VCVTIF, scOp(OC_FADD)},
      {VMOVSR, scOp(OC_FADD)},
      {VMOVRS, scOp(OC_FADD)},
      {VMOVDRR, scOp(OC_FADD)},
      {VMOVRRD, scOp(OC_FADD)},
      {VMOVI, scOp(OC_FADD)},
      {P_FMV, scOp(OC_FADD)},
      {VCMP, scOp(OC_FADD, 0, 1)},
      {VMUL, scOp(OC_FMUL)},
      {VFMA, scOp(OC_FMA)},
      {VMLA, scOp(OC_FMA)},
      {VMLS, scOp(OC_FMA)},
      {VNMLS, scOp(OC_FMA)},
      {VDIV, scOp(OC_FDIV)},
      {VSQRT, scOp(OC_FDIV)},
      {VRINT, scOp(OC_FADD)},
      {NADD, scOp(OC_VALU)},
      {NRHADDU, scOp(OC_VALU)},
      {NABDU, scOp(OC_VALU)},
      {NSUB, scOp(OC_VALU)},
      {NADDL, scOp(OC_VALU)},
      {NADDW, scOp(OC_VALU)},
      {NSUBL, scOp(OC_VALU)},
      {NSUBW, scOp(OC_VALU)},
      {NAND, scOp(OC_VALU)},
      {NORR, scOp(OC_VALU)},
      {NEOR, scOp(OC_VALU)},
      {NCEQ, scOp(OC_VALU)},
      {NCGT, scOp(OC_VALU)},
      {NCGTU, scOp(OC_VALU)},
      {NQADDU, scOp(OC_VALU)},
      {NMVN, scOp(OC_VALU)},
      {NNEG, scOp(OC_VALU)},
      {NSHLS, scOp(OC_VALU)},
      {NSHLU, scOp(OC_VALU)},
      {NABS, scOp(OC_VALU)},
      {NMIN, scOp(OC_VALU)},
      {NMAX, scOp(OC_VALU)},
      {NMINU, scOp(OC_VALU)},
      {NMAXU, scOp(OC_VALU)},
      {NCEQZ, scOp(OC_VALU)},
      {NCLTZ, scOp(OC_VALU)},
      {NSHL, scOp(OC_VALU)},
      {NSHRU, scOp(OC_VALU)},
      {NSHRS, scOp(OC_VALU)},
      {NSRI, scOp(OC_VALU)},
      {NSRAU, scOp(OC_VALU)},
      {NDUP, scOp(OC_VALU)},
      {NDUPS, scOp(OC_VALU)},
      {NMOVL, scOp(OC_VALU)},
      {NMOVN, scOp(OC_VALU)},
      {NQMOVUN, scOp(OC_VALU)},
      {NFOLD, scOp(OC_VALU)},
      {NSHRN, scOp(OC_VALU)},
      {NMUL, scOp(OC_VMUL)},
      {NMLA, scOp(OC_VMUL)},
      {NMLS, scOp(OC_VMUL)},
      {NMULL, scOp(OC_VMUL)},
      {NMLAL, scOp(OC_VMUL)},
      {NMLSL, scOp(OC_VMUL)},
      {NABAL, scOp(OC_VALU)},
      {NPADAL, scOp(OC_VALU)},
      {NFADD, scOp(OC_VFP)},
      {NFSUB, scOp(OC_VFP)},
      {NFMUL, scOp(OC_VFP)},
      {NFMLA, scOp(OC_VFP)},
      {NFMLS, scOp(OC_VFP)},
      {NFNEG, scOp(OC_VFP)},
      {NFABS, scOp(OC_VFP)},
      {NFCEQ, scOp(OC_VFP)},
      {NFCGT, scOp(OC_VFP)},
      {NFCGE, scOp(OC_VFP)},
      {NFMIN, scOp(OC_VFP)},
      {NFMAX, scOp(OC_VFP)},
      {NREVB, scOp(OC_VALU)},
      {NREV, scOp(OC_VALU)},
      {NEXT8, scOp(OC_VALU)},
      {NCVTFS, scOp(OC_VFP)},
      {NCVTSF, scOp(OC_VFP)},
  };
  if (!applySched(m, s, tbl.e, OP_COUNT)) {
    auto mem = [&](u8 cls, bool st, u8 bytes) {
      bool upd = m.aux & (AUX_POST | AUX_PRE);
      s.cls = cls;
      s.load = !st;
      s.store = st;
      // an update form's displacement is its step: the bytes are unknown
      s.base = (i8)((st ? 0 : 1) + upd);
      s.bytes = upd ? 0 : bytes;
      s.addr = (u8)(1 << s.base | (m.index ? 1 << m.index : 0));
      // the written back base is an add's result (loads define the value first)
      if (upd) {
        if (!st)
          s.defCls.push(OC_NONE);
        s.defCls.push(OC_ALU);
      }
    };
    bool shifted = m.imm >> 2 & 31;
    switch (m.op) {
    case ANDR:
    case EORR:
    case SUBR:
    case RSBR:
    case ADDR:
    case ORRR:
    case BICR:
    case MVNR: s.cls = shifted ? OC_SHIFT : OC_ALU; break;
    case CMPR:
    case ADDSR:
    case SUBSR:
      s.cls = shifted ? OC_SHIFT : OC_ALU;
      s.defs.push(FLAGS);
      break;
    case ADCR:
    case SBCR:
      s.cls = shifted ? OC_SHIFT : OC_ALU;
      s.uses.push(FLAGS);
      break;
    case MULHU:
      s.cls = OC_MUL64;
      s.defs.push(m.r[0] == R12 ? LR : R12);
      break;
    case P_MV: s.cls = isQ(m.r[0]) ? OC_VALU : OC_ALU; break;
    case LDRB:
    case LDRSB: mem(OC_LOAD, false, 1); break;
    case LDRH:
    case LDRSH: mem(OC_LOAD, false, 2); break;
    case LDR: mem(OC_LOAD, false, 4); break;
    case STRB: mem(OC_STORE, true, 1); break;
    case STRH: mem(OC_STORE, true, 2); break;
    case STR:
    case VSTRS: mem(OC_STORE, true, 4); break;
    case VSTRD: mem(OC_STORE, true, isQ(m.r[1]) ? 16 : 8); break;
    case VLDRS: mem(OC_FLOAD, false, 4); break;
    case VLDRD: mem(OC_FLOAD, false, isQ(m.r[0]) ? 16 : 8); break;
    case NLD1: mem(OC_FLOAD, false, (m.aux & 31) == 4 || (m.aux & 31) == 8 ? (u8)(m.aux & 31) : 16); break;
    case NST1: mem(OC_STORE, true, (m.aux & 31) == 4 || (m.aux & 31) == 8 ? (u8)(m.aux & 31) : 16); break;
    default: break;
    }
  }
  if (m.pred)
    s.uses.push(FLAGS);
  if ((m.aux & AUX_S) || m.op == ATOMIC_CAS || (m.op == ATOMIC_RMW && m.imm != FENCE_OP))
    s.defs.push(FLAGS);
}

MInst ARM32::spillLoad(u32 reg, u32 slot, u8 cls) {
  return mFrameLd(cls == RC_INT ? LDR : isSOdd(reg) ? VLDRS
                                                    : VLDRD,
                  reg, SP, slot);
}
MInst ARM32::spillStore(u32 reg, u32 slot, u8 cls) {
  return mFrameSt(cls == RC_INT ? STR : isSOdd(reg) ? VSTRS
                                                    : VSTRD,
                  SP, reg, slot);
}
bool ARM32::isCopy(const MInst& m, u32& d, u32& s) { return !m.pred && isCopyOp(m, d, s, P_MV, P_FMV); }

// A32 instruction count if m can be predicated safely, 0 if not
static u32 predCost(const MInst& m) {
  if (m.pred || m.cfi || m.creg || (m.flags & (MF_VOL | MF_HERE)))
    return 0;
  switch (m.op) {
  case ANDR:
  case EORR:
  case SUBR:
  case RSBR:
  case ADDR:
  case ORRR:
  case BICR:
  case ANDI:
  case EORI:
  case SUBI:
  case RSBI:
  case ADDI:
  case ORRI:
  case BICI:
  case MVNR:
  case LSLI:
  case LSRI:
  case ASRI:
  case RORI:
  case LSLR:
  case LSRR:
  case ASRR:
  case RORR:
  case MUL:
  case MLA:
  case MLS:
  case SXTB:
  case SXTH:
  case UXTB:
  case UXTH:
  case REV:
  case UBFX:
  case SBFX:
  case BFI:
  case BFC:
  case CLZ:
  case RBIT:
  case LDR:
  case LDRB:
  case LDRH:
  case LDRSB:
  case LDRSH:
  case STR:
  case STRB:
  case STRH:
  case VLDRS:
  case VSTRS: return 1;
  case VLDRD: return isQ(m.r[0]) ? 0 : 1;
  case VSTRD: return isQ(m.r[1]) ? 0 : 1;
  case VADD:
  case VSUB:
  case VMUL:
  case VFMA:
  case VMLA:
  case VMLS:
  case VNMLS:
  case VNEG:
  case VABS:
  case VCVTDS:
  case VCVTSD:
  case VCVTSH:
  case VCVTHS:
  case VCVTFI:
  case VCVTIF:
  case VMOVSR:
  case VMOVRS:
  case VMOVDRR:
  case VMOVI:
  case P_FMV: return 1;
  case P_MV: return isQ(m.r[0]) ? 0 : 1;
  case P_LI: return armImm((u32)m.imm) >= 0 || armImm(~(u32)m.imm) >= 0 ? 1 : 2;
  case P_LA:
  case P_LAF: return 3;
  default: return 0;
  }
}

static bool purePredOp(const MInst& m) {
  if (!predCost(m) || m.nd != 1 || m.r[0] == SP || m.r[0] == PC || isQ(m.r[0]) || isSOdd(m.r[0]))
    return false;
  if (m.op >= LDR && m.op <= VSTRD)
    return false;
  switch (m.op) {
  case BFI:
  case BFC:
  case VFMA:
  case VMLA:
  case VMLS:
  case VNMLS: return false;
  default: return true;
  }
}

static i32 lastNonDbg(const Vec<MInst>& in, i32 before) {
  for (i32 i = before - 1; i >= 0; i--)
    if (!(in[(u32)i].flags & MF_DBG))
      return i;
  return -1;
}

static void countRefs(const MFunc& f, Vec<u32>& refs) {
  refs.clear();
  refs.assign(f.blocks.n, 0);
  for (const MBlock& b : f.blocks)
    for (const MInst& m : b.insts)
      if (!(m.flags & MF_DBG) && (m.op == BCC || m.op == P_J || m.op == OP_TABLE || m.op == P_LAB))
        refs[m.sym]++;
}

void ARM32::afterAlloc(MFunc& f) {
  if (!f.level)
    return;
  Vec<u32> us, ds, refs;
  bool clob;
  // 1. machine-level short triangle and diamond if-conversion
  countRefs(f, refs);
  auto side = [&](u32 b, u32 maxCost, u32& to) -> bool {
    if (!b || refs[b] != 1)
      return false;
    const Vec<MInst>& in = f.blocks[b].insts;
    i32 ji = lastNonDbg(in, (i32)in.n);
    if (ji < 0 || in[(u32)ji].op != P_J || in[(u32)ji].pred)
      return false;
    u32 cost = 0;
    for (u32 k = 0; k < (u32)ji; k++) {
      if (in[k].flags & MF_DBG)
        continue;
      u32 c = predCost(in[k]);
      if (!c)
        return false;
      cost += c;
    }
    return cost <= maxCost && (to = in[(u32)ji].sym, true);
  };
  auto conflict = [&](u32 b1, u32 b2) -> bool {
    RegSet d1;
    const Vec<MInst>& in1 = f.blocks[b1].insts;
    i32 j1 = lastNonDbg(in1, (i32)in1.n);
    for (u32 k = 0; k < (u32)j1; k++) {
      if (in1[k].flags & MF_DBG)
        continue;
      us.clear();
      ds.clear();
      operands(in1[k], us, ds, clob);
      for (u32 r : ds)
        if (r < NPHYS)
          d1.set(r);
    }
    const Vec<MInst>& in2 = f.blocks[b2].insts;
    i32 j2 = lastNonDbg(in2, (i32)in2.n);
    for (u32 k = 0; k < (u32)j2; k++) {
      if (in2[k].flags & MF_DBG)
        continue;
      us.clear();
      ds.clear();
      operands(in2[k], us, ds, clob);
      for (u32 r : us)
        if (r < NPHYS && d1.has(r))
          return true;
    }
    return false;
  };
  for (bool changed = true; changed;) {
    changed = false;
    for (u32 a = 0; a < f.blocks.n; a++) {
      Vec<MInst>& in = f.blocks[a].insts;
      i32 ji = lastNonDbg(in, (i32)in.n);
      i32 bi = lastNonDbg(in, ji);
      if (bi < 0 || in[(u32)ji].op != P_J || in[(u32)bi].op != BCC || in[(u32)ji].pred || in[(u32)bi].pred)
        continue;
      MInst br = in[(u32)bi], j = in[(u32)ji];
      u32 t = br.sym, e = j.sym, cc = (u32)br.imm, tt = 0, et = 0;
      if (t == a || e == a || t == e)
        continue;
      auto take = [&](u32 b, u32 q) {
        Vec<MInst>& s = f.blocks[b].insts;
        i32 sj = lastNonDbg(s, (i32)s.n);
        for (u32 k = 0; k < (u32)sj; k++) {
          MInst m = s[k];
          if (!(m.flags & MF_DBG))
            m.pred = (u8)(q + 1);
          in.push(m);
        }
        s.clear();
        f.blocks[b].succs.clear();
        f.blocks[b].weight.clear();
        refs[b] = 0;
      };
      u32 join = 0;
      bool ts3 = side(t, 3, tt), es3 = side(e, 3, et);
      if (ts3 && es3 && tt == et && (!conflict(e, t) || !conflict(t, e))) {
        in.erase((u32)ji);
        in.erase((u32)bi);
        if (!conflict(e, t)) {
          take(e, cc ^ 1);
          take(t, cc);
        } else {
          take(t, cc);
          take(e, cc ^ 1);
        }
        refs[tt]--;
        join = tt;
      } else if (side(e, 4, et) && et == t) {
        in.erase((u32)ji);
        in.erase((u32)bi);
        take(e, cc ^ 1);
        refs[t]--;
        join = t;
      } else if (side(t, 4, tt) && tt == e) {
        in.erase((u32)ji);
        in.erase((u32)bi);
        take(t, cc);
        refs[e]--;
        join = e;
      } else
        continue;
      j.sym = join;
      in.push(j);
      f.blocks[a].succs.clear();
      f.blocks[a].succs.push(join);
      f.blocks[a].weight.clear();
      changed = true;
    }
  }

  // 2. fold ALU/VFP op + sel into predicated op when the temp result is dead
  u32 nb = f.blocks.n;
  const u32 W = NPHYS / 64;
  Vec<u64> gen, kill, liveIn, liveOut;
  gen.resize(nb * W);
  kill.resize(nb * W);
  gen.fill(0);
  kill.fill(0);
  for (u32 b = 0; b < nb; b++)
    for (const MInst& m : f.blocks[b].insts) {
      if (m.flags & MF_DBG)
        continue;
      us.clear();
      ds.clear();
      operands(m, us, ds, clob);
      for (u32 r : us)
        if (r < NPHYS && !(kill[b * W + (r >> 6)] >> (r & 63) & 1))
          gen[b * W + (r >> 6)] |= 1ull << (r & 63);
      if (!m.pred)
        for (u32 r : ds)
          if (r < NPHYS)
            kill[b * W + (r >> 6)] |= 1ull << (r & 63);
    }
  solveLiveness(f, W, gen, kill, liveIn, &liveOut);
  auto isBr = [](const MInst& m) {
    return m.op == BCC || m.op == P_J || m.op == P_JR || m.op == P_TAIL || m.op == P_RET || m.op == SVC;
  };
  for (u32 b = 0; b < nb; b++) {
    Vec<MInst>& in = f.blocks[b].insts;
    if (in.n < 2)
      continue;
    RegSet live;
    for (u32 w = 0; w < W; w++)
      live.w[w] = liveOut[b * W + w];
    for (u32 k = in.n; k-- > 0;) {
      MInst& m = in[k];
      if (m.flags & MF_DBG)
        continue;
      if ((m.op == SEL || m.op == FSEL) && !m.pred) {
        u32 d = m.r[0], a = m.r[1], b2 = m.r[2];
        if ((d == b2) != (d == a) && !isSOdd(d)) {
          u32 src = d == b2 ? a : b2;
          u32 cc = (m.op == FSEL ? (u32)m.imm & 15 : (u32)m.imm) ^ (d == a ? 1u : 0u);
          if (!live.has(src) && !isSOdd(src)) {
            RegSet written;
            for (i32 j = (i32)k - 1; j >= 0; j--) {
              MInst& x = in[(u32)j];
              if (x.flags & MF_DBG)
                continue;
              us.clear();
              ds.clear();
              operands(x, us, ds, clob);
              bool defsSrc = false;
              for (u32 r : ds)
                defsSrc |= r == src;
              if (defsSrc) {
                bool ok = purePredOp(x) && ds.n == 1 && !clob && ri.cls[d] == ri.cls[src];
                for (u32 r : us)
                  if (r < NPHYS && written.has(r))
                    ok = false;
                if (ok) {
                  MInst op = x;
                  op.r[0] = d;
                  op.pred = (u8)(cc + 1);
                  in[k] = op;
                  in.erase((u32)j);
                  k--;
                }
                break;
              }
              if (clob || isBr(x))
                break;
              bool readsSrc = false;
              for (u32 r : us)
                readsSrc |= r == src;
              if (readsSrc)
                break;
              for (u32 r : ds)
                if (r < NPHYS)
                  written.set(r);
            }
          }
        }
      }
      MInst& cur = in[k];
      us.clear();
      ds.clear();
      operands(cur, us, ds, clob);
      if (!cur.pred)
        for (u32 r : ds)
          if (r < NPHYS)
            live.clr(r);
      for (u32 r : us)
        if (r < NPHYS)
          live.set(r);
    }
  }

  // 3. fold cmp r, #0 (or cmp a, b) into a preceding flag-setting ALU/shift op
  const u32 FLAGS = RES0;
  struct Fold : CmpFold {
    u8 condUse(const MInst& u) override {
      u8 cc = 0xff;
      if (u.op == BCC || u.op == SETCC || u.op == SEL)
        cc = (u8)u.imm;
      else if (u.op == FSEL)
        cc = (u8)(u.imm & 15);
      else if (u.pred)
        cc = (u8)(u.pred - 1);
      return cc == EQ || cc == NE ? CU_EQNE : CU_OTHER;
    }
    bool endsFlags(u16 op) override { return op == P_CALL || op == P_CALLR || op == SVC || op == P_TAIL || op == P_RET; }
    bool isCmp(const MBlock& mb, u32 k, u32& r0, u32& r1) override {
      const MInst& m = mb.insts[k];
      if ((m.op != CMPR && m.op != CMPI && m.op != CMNI) || m.pred)
        return false;
      r0 = m.r[0];
      if (m.op == CMPR)
        r1 = m.r[1];
      return true;
    }
    bool isBarrier(u16 op) override {
      return op == P_CALL || op == P_CALLR || op == SVC || op == P_TAIL || op == P_RET || op == P_J || op == BCC ||
             op == P_JR || op == OP_ASM || op == ATOMIC_RMW || op == ATOMIC_CAS;
    }
    int tryFold(MBlock& mb, const Vec<u8>&, u32 j, u32 k, bool defsFlags) override {
      if (defsFlags)
        return -1;
      MInst& p = mb.insts[j];
      const MInst& m = mb.insts[k];
      if (p.pred || p.nd != 1 || p.r[0] == SP || p.r[1] == SP || (p.flags & MF_FRAME))
        return 0;
      bool p1 = false, p2 = false;
      if (m.op == CMPI && m.imm == 0 && p.r[0] == m.r[0] && allEqNe) {
        if ((p.op >= ANDR && p.op <= BICR) || (p.op >= ANDI && p.op <= BICI && p.op != ADDI && p.op != SUBI) ||
            p.op == MVNR || (p.op >= LSLI && p.op <= RORR))
          p1 = true;
        else if ((p.op == ADDI || p.op == SUBI) && (armImm((u32)p.imm) >= 0 || armImm(-(u32)p.imm) >= 0))
          p1 = true;
      }
      if (!p1) {
        if (m.op == CMPR && p.op == SUBR && p.imm == m.imm && p.r[1] == m.r[0] && p.r[2] == m.r[1] &&
            p.r[0] != m.r[0] && p.r[0] != m.r[1])
          p2 = true;
        else if (m.op == CMPI && p.op == SUBI && p.r[1] == m.r[0] && p.imm == m.imm && armImm((u32)p.imm) >= 0 &&
                 p.r[0] != m.r[0])
          p2 = true;
        else if (m.op == CMNI && p.op == ADDI && p.r[1] == m.r[0] && p.imm == m.imm && armImm((u32)p.imm) >= 0 &&
                 p.r[0] != m.r[0])
          p2 = true;
      }
      if (p1 || p2) {
        p.aux |= AUX_S;
        return 1;
      }
      return 0;
    }
  } cf;
  foldCmpZero(*this, f, FLAGS, cf);
}

MInst ARM32::addIndex(u32 d, u32 base, u32 index, u32 shift) {
  MInst m = mR(ADDR, d, base, index);
  m.imm = LSL | shift << 2;
  return m;
}

// The frame from the CFA down: push {r4-r11 used, lr}, vpush of the used
// callee saved d registers (one per run), locals and the outgoing
// arguments at sp. lr is saved with every frame, so it is free in the body
// (spill scratch, the emitter's temporary for large offsets); the epilogue's
// pop returns.
void ARM32::finalize(MFunc& f) {
  // physical registers written outside the allocation: r7 of system calls,
  // the spill scratch d14 and d15, lr
  bool lrUsed = false;
  markCalleeSavedDefs(f, LR, &lrUsed);
  // slots of up to 8 bytes first (within ldrh), then 16-byte vector spills (within vldr), then arrays
  i64 off = placeSlots(f, alignUp(f.outArgs, 8), 2);
  u32 mask = 0;
  Vec<u32> dregs;
  for (u32 r = 4; r <= 11; r++)
    if (f.usedRegs.has(r))
      mask |= 1u << r;
  for (u32 r = D8; r <= D15; r++)
    if (f.usedRegs.has(r))
      dregs.push(r);
  bool frame = f.hasCalls || f.slots.n || mask || dregs.n || lrUsed;
  i64 P = 0, V = 8 * (i64)dregs.n, L = 0;
  if (frame) {
    mask |= 1u << LR;
    for (u32 r = 0; r < 16; r++)
      P += 4 * (mask >> r & 1);
    L = alignUp(P + V + off, 8) - P - V;
    // a frame of only saved registers pads to 8 bytes by pushing one more
    for (u32 r = 4; r <= 11 && L == 4 && !off; r++)
      if (!(mask >> r & 1)) {
        mask |= 1u << r;
        P += 4;
        L = 0;
      }
  }
  i64 F = P + V + L;
  checkFrameSize(f, F);
  f.frameSize = F;
  Vec<u8> need;
  if (F) {
    RegSet regs;
    regs.set(SP);
    for (u32 r = 0; r < 16; r++)
      if (mask >> r & 1)
        regs.set(r);
    for (u32 r : dregs)
      regs.set(r);
    frameNeed(f, *this, regs, need);
  }
  patchFrame(f, F, MF_HERE | MF_DBG);
  if (F) {
    // runs of consecutive d registers, one vpush or vpop each
    Vec<Pair<u32, u32>> runs;
    for (u32 k = 0; k < dregs.n; k++)
      if (runs.n && runs.back().first + runs.back().second == dregs[k])
        runs.back().second++;
      else
        runs.push(makePair(dregs[k], 1u));
    Vec<MInst> pro, epi;
    MInst& pu = pushP(pro, PUSH);
    pu.imm = mask;
    markCfiDef(pu, P);
    for (u32 r = 0, k = 0; r < 16; r++)
      if (mask >> r & 1)
        pushCfi(pro, P_CFI, dwarfReg(r), 4 * (i64)k++ - P, true);
    i64 at = P;
    for (auto& run : runs) {
      MInst& v = pushP(pro, VPUSH);
      v.imm = (run.first - D0) | run.second << 8;
      at += 8 * run.second;
      markCfiDef(v, at);
      for (u32 k = 0; k < run.second; k++)
        pushCfi(pro, P_CFI, dwarfReg(run.first + k), 8 * (i64)k - at, true);
    }
    if (L)
      markCfiDef(pushI(pro, SUBI, SP, SP, L), F);
    if (L)
      markCfiDef(pushI(epi, ADDI, SP, SP, L), P + V);
    at = P + V;
    for (u32 k = runs.n; k-- > 0;) {
      MInst& v = pushP(epi, VPOP);
      v.imm = (runs[k].first - D0) | runs[k].second << 8;
      at -= 8 * runs[k].second;
      markCfiDef(v, at);
      for (u32 j = 0; j < runs[k].second; j++)
        pushCfi(epi, P_CFI, dwarfReg(runs[k].first + j), 0, false);
    }
    MInst& po = pushP(epi, POP);
    po.imm = mask;
    markCfiDef(po, 0);
    for (u32 r = 0; r < 16; r++)
      if (mask >> r & 1)
        pushCfi(epi, P_CFI, dwarfReg(r), 0, false);
    insertFrame(f, *this, pro, epi, P_RET, P_TAIL, need);
    // pop {..., lr}; bx lr is pop {..., pc}
    for (MBlock& b : f.blocks)
      for (u32 k = 0; k < b.insts.n; k++) {
        if (b.insts[k].op != P_RET)
          continue;
        u32 j = k;
        while (j > 0 && (b.insts[j - 1].op == P_CFI || (b.insts[j - 1].flags & MF_DBG)))
          j--;
        if (!j || b.insts[j - 1].op != POP || !(b.insts[j - 1].imm >> LR & 1))
          continue;
        b.insts[j - 1].imm ^= 1u << LR | 1u << PC;
        b.insts[k].imm = 1;
      }
  }
  // conditional early returns: bx<cc> lr or pop<cc> {..., pc} with <= 2 setup insns
  if (!f.level)
    return;
  Vec<u32> refs;
  countRefs(f, refs);
  auto retSide = [&](u32 b, i32& end) -> bool {
    if (!b || refs[b] != 1)
      return false;
    const Vec<MInst>& s = f.blocks[b].insts;
    i32 ri = (i32)s.n - 1;
    while (ri >= 0 && ((s[(u32)ri].flags & MF_DBG) || s[(u32)ri].op == P_CFI))
      ri--;
    if (ri < 0 || s[(u32)ri].op != P_RET || s[(u32)ri].pred)
      return false;
    if (!s[(u32)ri].imm) {
      end = ri;
    } else {
      i32 pi = ri - 1;
      while (pi >= 0 && (s[(u32)pi].op == P_CFI || (s[(u32)pi].flags & MF_DBG)))
        pi--;
      if (pi < 0 || s[(u32)pi].op != POP || !(s[(u32)pi].imm >> PC & 1) || s[(u32)pi].pred)
        return false;
      end = pi;
    }
    u32 cost = 0;
    for (u32 k = 0; k < (u32)end; k++) {
      if (s[k].flags & MF_DBG)
        continue;
      u32 c = predCost(s[k]);
      if (!c)
        return false;
      cost += c;
    }
    return cost <= 2;
  };
  for (u32 a = 0; a < f.blocks.n; a++) {
    Vec<MInst>& in = f.blocks[a].insts;
    i32 ji = lastNonDbg(in, (i32)in.n);
    i32 bi = lastNonDbg(in, ji);
    if (bi < 0 || in[(u32)ji].op != P_J || in[(u32)bi].op != BCC || in[(u32)ji].pred || in[(u32)bi].pred)
      continue;
    MInst br = in[(u32)bi], j = in[(u32)ji];
    u32 t = br.sym, e = j.sym, cc = (u32)br.imm;
    if (t == a || e == a || t == e)
      continue;
    i32 end = 0;
    u32 sideBlk = 0, other = 0, q = 0;
    if (retSide(t, end)) {
      sideBlk = t;
      other = e;
      q = cc;
    } else if (retSide(e, end)) {
      sideBlk = e;
      other = t;
      q = cc ^ 1;
    } else
      continue;
    in.erase((u32)ji);
    in.erase((u32)bi);
    Vec<MInst>& s = f.blocks[sideBlk].insts;
    for (u32 k = 0; k <= (u32)end; k++) {
      MInst m = s[k];
      if (!(m.flags & MF_DBG)) {
        m.pred = (u8)(q + 1);
        m.cfi = 0;
        m.creg = 0;
        m.coff = 0;
      }
      in.push(m);
    }
    s.clear();
    f.blocks[sideBlk].succs.clear();
    f.blocks[sideBlk].weight.clear();
    refs[sideBlk] = 0;
    j.sym = other;
    in.push(j);
    f.blocks[a].succs.clear();
    f.blocks[a].succs.push(other);
    f.blocks[a].weight.clear();
  }
}

// r0..r15 are 0..15, d0..d31 256..287, s0..s31 64..95; q registers have no
// number of their own, their low d register's
u32 ARM32::dwarfReg(u32 r) {
  return isQ(r) ? DWARF_D0 + qLow(r) - D0 : isSOdd(r) ? 64 + r - S0
                                        : r >= D0     ? DWARF_D0 + r - D0
                                                      : r;
}

// register fields: core registers, singles (Vd:D, Vn:N, Vm:M) and doubles (D:Vd)
static u32 sIdx(u32 r) { return isSOdd(r) ? r - S0 : 2 * (r - D0); }
static u32 sd(u32 r) {
  u32 s = sIdx(r);
  return (s >> 1) << 12 | (s & 1) << 22;
}
static u32 sn(u32 r) {
  u32 s = sIdx(r);
  return (s >> 1) << 16 | (s & 1) << 7;
}
static u32 sm(u32 r) {
  u32 s = sIdx(r);
  return (s >> 1) | (s & 1) << 5;
}
static u32 dd(u32 r) {
  u32 d = r - D0;
  return (d & 15) << 12 | (d >> 4) << 22;
}
static u32 dn(u32 r) {
  u32 d = r - D0;
  return (d & 15) << 16 | (d >> 4) << 7;
}
static u32 dm(u32 r) {
  u32 d = r - D0;
  return (d & 15) | (d >> 4) << 5;
}

namespace {
struct A32Emitter : Emitter {
  bool pic, v6;
  A32Emitter(MFunc& fn, Obj& ob, const ARM32& t) : Emitter(fn, ob), pic(t.pic), v6(t.ext & EXT_V6) {}

  bool isJump(const MInst& m) override { return m.op == P_J; }
  bool isCondBr(const MInst& m) override { return m.op == BCC; }
  void invert(MInst& m) override { m.imm ^= 1; }
  u8 relax(const MInst& m, i64 d) override {
    if (d - 8 < -(1 << 25) || d - 8 >= (1 << 25))
      fatal("branch out of range in '%s'", S(f.name));
    return 0;
  }
  void nops(u32 bytes) override {
    for (u32 k = 0; k < bytes; k += 4)
      b32(v6 ? 0xE1A00000 : 0xE320F000);
  }

  RIVR_NOINLINE void w(u32 cond, u32 bits) { b32(cond << 28 | bits); }
  // data processing, register (shifted by sh = type | amount << 2) and immediate forms
  RIVR_NOINLINE void dpr(u32 op, u32 d, u32 n, u32 m, u32 sh = 0, u32 cond = AL, u32 s = 0) {
    w(cond, op << 21 | s << 20 | n << 16 | d << 12 | (sh >> 2 & 31) << 7 | (sh & 3) << 5 | m);
  }
  RIVR_NOINLINE void dpi(u32 op, u32 d, u32 n, u32 imm12, u32 cond = AL, u32 s = 0) {
    w(cond, 1u << 25 | op << 21 | s << 20 | n << 16 | d << 12 | imm12);
  }
  // ARMv6 has no movw/movt. The pc of the load points at the literal.
  RIVR_NOINLINE void literal(u32 d, u32 cond) {
    w(cond, 0x059F0000 | d << 12);
    w(AL, 0x0A000000);
    if (buf == &o.text)
      o.literalWords.push(buf->n);
  }
  RIVR_NOINLINE void li(u32 d, u32 v, u32 cond = AL) {
    i32 e = armImm(v);
    if (e >= 0) {
      dpi(DP_MOV, d, 0, (u32)e, cond);
      return;
    }
    e = armImm(~v);
    if (e >= 0) {
      dpi(DP_MVN, d, 0, (u32)e, cond);
      return;
    }
    if (v6) {
      literal(d, cond);
      b32(v);
      return;
    }
    w(cond, 0x03000000 | (v >> 12 & 15) << 16 | d << 12 | (v & 0xfff));  // movw
    if (v >> 16)
      w(cond, 0x03400000 | (v >> 28) << 16 | d << 12 | (v >> 16 & 0xfff));  // movt
  }
  // d = n + v for any v (op ADD or SUB); a temporary for an unencodable v
  RIVR_NOINLINE void addImm(u32 op, u32 d, u32 n, u32 v, u32 cond = AL, u32 s = 0) {
    i32 e = armImm(v);
    if (e >= 0) {
      dpi(op, d, n, (u32)e, cond, s);
      return;
    }
    e = armImm(-v);
    if (e >= 0) {
      dpi(op == DP_ADD ? DP_SUB : DP_ADD, d, n, (u32)e, cond, s);
      return;
    }
    if (d == n && d == R12) {
      if (op == DP_SUB)
        v = -v;
      u32 last = 0;
      for (u32 sh = 0; sh < 32; sh += 8)
        if (v & (0xffu << sh))
          last = sh;
      for (u32 sh = 0; sh < 32; sh += 8)
        if (u32 part = v & (0xffu << sh))
          dpi(DP_ADD, d, d, (u32)armImm(part), cond, sh == last ? s : 0);
      return;
    }
    u32 t = d != n && d != SP ? d : R12;
    li(t, v, cond);
    dpr(op, d, n, t, 0, cond, s);
  }

  // a temporary for an offset that does not fit (only of frame accesses):
  // an integer load's destination, else r12 or lr when the access does not
  // read it and no reload pending for the next instruction holds it (aux,
  // see ARM32::emit); lr only with r12 taken, by spill code: in a frame
  RIVR_NOINLINE u32 temp(const MInst& m, u32 t, u32 n, bool load) {
    if (load && t < 16 && t != n)
      return t;
    u32 busy = m.aux | (t == R12 || n == R12) | (t == LR || n == LR) << 1;
    if (!(busy & 1))
      return R12;
    if (busy & 2 || n != SP)
      fatal("internal: no temporary for an offset in '%s'", S(f.name));
    return LR;
  }
  // ldr, ldrb, str, strb: 12-bit offsets or a shifted index
  RIVR_NOINLINE void memW(u32 bits, u32 t, u32 n, const MInst& m, u32 cond = AL) {
    if (m.index) {
      w(cond, 0x07000000 | 1u << 23 | bits | n << 16 | t << 12 | m.shift << 7 | m.r[m.index]);
      return;
    }
    i64 o = m.imm;
    u64 ao = o >= 0 ? (u64)o : -(u64)o;
    u32 u = o >= 0, a = (u32)ao;
    // post-indexed: P 0, pre-indexed: P 1 and W 1
    if (m.aux & AUX_UREG) {
      w(cond, (m.aux & AUX_PRE ? 0x07200000u : 0x06000000u) | 1u << 23 | bits | n << 16 | t << 12 | m.r[m.nd + m.nu - 1]);
      return;
    }
    if (m.aux & (AUX_POST | AUX_PRE)) {
      w(cond, (m.aux & AUX_PRE ? 0x05200000u : 0x04000000u) | u << 23 | bits | n << 16 | t << 12 | a);
      return;
    }
    if (ao <= 4095) {
      w(cond, 0x05000000 | u << 23 | bits | n << 16 | t << 12 | a);
      return;
    }
    u32 x = temp(m, t, n, bits >> 20 & 1);
    li(x, (u32)o, cond);
    w(cond, 0x07000000 | 1u << 23 | bits | n << 16 | t << 12 | x);
  }
  // ldrh, ldrsb, ldrsh, strh (bits: L and SH): 8-bit offsets or an index
  RIVR_NOINLINE void memH(u32 bits, u32 t, u32 n, const MInst& m, u32 cond = AL) {
    if (m.index) {
      w(cond, 0x01000090 | 1u << 23 | bits | n << 16 | t << 12 | m.r[m.index]);
      return;
    }
    i64 o = m.imm;
    u64 ao = o >= 0 ? (u64)o : -(u64)o;
    u32 u = o >= 0, a = (u32)ao;
    if (m.aux & AUX_UREG) {
      w(cond, (m.aux & AUX_PRE ? 0x01200090u : 0x00000090u) | 1u << 23 | bits | n << 16 | t << 12 | m.r[m.nd + m.nu - 1]);
      return;
    }
    if (m.aux & (AUX_POST | AUX_PRE)) {
      w(cond, (m.aux & AUX_PRE ? 0x01600090u : 0x00400090u) | u << 23 | bits | n << 16 | t << 12 | (a >> 4) << 8 | (a & 15));
      return;
    }
    if (ao <= 255) {
      w(cond, 0x01400090 | u << 23 | bits | n << 16 | t << 12 | (a >> 4) << 8 | (a & 15));
      return;
    }
    u32 x = temp(m, t, n, bits >> 20 & 1);
    li(x, (u32)o, cond);
    w(cond, 0x01000090 | 1u << 23 | bits | n << 16 | t << 12 | x);
  }
  // vldr, vstr: word multiples up to 1020; the update forms vldmia rn!
  // and vldmdb rn! (vstm) of one register
  RIVR_NOINLINE void memV(const MInst& m, u32 bits, u32 n, i64 o, u32 cond = AL) {
    if (m.aux & (AUX_POST | AUX_PRE)) {
      w(cond, (m.aux & AUX_PRE ? 0x0D200A00u : 0x0CA00A00u) | bits | n << 16 | (bits & 0x100 ? 2 : 1));
      return;
    }
    u64 ao = o >= 0 ? (u64)o : -(u64)o;
    u32 u = o >= 0, a = (u32)ao;
    if (ao <= 1020 && !(ao & 3)) {
      w(cond, 0x0D000A00 | u << 23 | bits | n << 16 | a >> 2);
      return;
    }
    u32 x = temp(m, D0, n, false);
    li(x, (u32)o, cond);
    dpr(DP_ADD, x, n, x, 0, cond);
    w(cond, 0x0D800A00 | bits | x << 16);
  }
  void mov(u32 d, u32 m, u32 cond = AL) { dpr(DP_MOV, d, 0, m, 0, cond); }
  RIVR_NOINLINE void fmov(u32 d, u32 m, bool single, u32 cond = AL) {
    if (single)
      w(cond, 0x0EB00A40 | sd(d) | sm(m));
    else
      w(cond, 0x0EB00B40 | dd(d) | dm(m));
  }
  void movw(u32 d, u32 v, u32 cond = AL) { w(cond, 0x03000000 | (v >> 12 & 15) << 16 | d << 12 | (v & 0xfff)); }
  void movt(u32 d, u32 v, u32 cond = AL) { w(cond, 0x03400000 | (v >> 28) << 16 | d << 12 | (v >> 16 & 0xfff)); }
  // VFP data processing of singles or doubles
  RIVR_NOINLINE void vdp(u32 sbits, bool dbl, u32 d, u32 n, u32 m, u32 cond = AL) {
    if (dbl)
      w(cond, sbits | 0x100 | dd(d) | dn(n) | dm(m));
    else
      w(cond, sbits | sd(d) | sn(n) | sm(m));
  }
  // NEON of q registers (Q set), unconditional (ARM DDI 0406C, A7.4)
  RIVR_NOINLINE void nq(u32 bits, u32 d, u32 n, u32 m) { b32(bits | 0x40 | dd(qLow(d)) | dn(qLow(n)) | dm(qLow(m))); }
  // shifts: imm6 (with L for 64-bit lanes) is lane bits + count left, 2 * lane bits - count right
  RIVR_NOINLINE void nshift(u32 bits, u32 d, u32 a, u32 imm6) { b32(bits | 0x40 | imm6 << 16 | dd(qLow(d)) | dm(qLow(a))); }

  void encode(const MInst& m, u8 reach, i64 here) override {
    u32 d = m.r[0], a = m.r[1], b = m.r[2];
    u32 cc = m.pred ? (u32)(m.pred - 1) : (u32)AL;
    // an update form's store: the value after the base
    if ((m.aux & (AUX_POST | AUX_PRE)) &&
        (m.op == STR || m.op == STRB || m.op == STRH || m.op == VSTRS || m.op == VSTRD || m.op == NST1))
      a = m.r[2];
    enum : u8 { EF_MUL = 1,
                EF_UN,
                EF_VDP,
                EF_VDP1,
                EF_NQ,
                EF_NQ_SZ,
                EF_NQ1,
                EF_NQ1_SZ,
                EF_NWIDE,
                EF_DPR,
                EF_DPI,
                EF_SHI,
                EF_SHR,
                EF_MLA,
                EF_BFX,
                EF_MEMW,
                EF_MEMH,
                EF_SS,
                EF_NQ_N,
                EF_CARRYR,
                EF_CARRYI,
                EF_NSH,
                EF_CMPI,
                EF_VCVT,
                EF_RAW,
                EF_STK,
                EF_VSTK,
                EF_BX };
    static constexpr EncTable<OP_COUNT> encTab = {
        {MUL, 0x00000090, EF_MUL},
        {SDIV, 0x0710F010, EF_MUL},
        {UDIV, 0x0730F010, EF_MUL},
        {SXTB, 0x06AF0070, EF_UN},
        {SXTH, 0x06BF0070, EF_UN},
        {UXTB, 0x06EF0070, EF_UN},
        {UXTH, 0x06FF0070, EF_UN},
        {REV, 0x06BF0F30, EF_UN},
        {CLZ, 0x016F0F10, EF_UN},
        {RBIT, 0x06FF0F30, EF_UN},
        {VADD, 0x0E300A00, EF_VDP},
        {VSUB, 0x0E300A40, EF_VDP},
        {VMUL, 0x0E200A00, EF_VDP},
        {VDIV, 0x0E800A00, EF_VDP},
        {VFMA, 0x0EA00A00, EF_VDP},
        {VMLA, 0x0E000A00, EF_VDP},
        {VMLS, 0x0E000A40, EF_VDP},
        {VNMLS, 0x0E100A00, EF_VDP},
        {VNEG, 0x0EB10A40, EF_VDP1},
        {VABS, 0x0EB00AC0, EF_VDP1},
        {VSQRT, 0x0EB10AC0, EF_VDP1},
        {NADD, 0xF2000800, EF_NQ_SZ},
        {NRHADDU, 0xF3000100, EF_NQ_SZ},
        {NABDU, 0xF3000700, EF_NQ_SZ},
        {NSUB, 0xF3000800, EF_NQ_SZ},
        {NMUL, 0xF2000910, EF_NQ_SZ},
        {NCEQ, 0xF3000810, EF_NQ_SZ},
        {NCGT, 0xF2000300, EF_NQ_SZ},
        {NCGTU, 0xF3000300, EF_NQ_SZ},
        {NQADDU, 0xF3000010, EF_NQ_SZ},
        {NAND, 0xF2000110, EF_NQ},
        {NORR, 0xF2200110, EF_NQ},
        {NEOR, 0xF3000110, EF_NQ},
        {NFADD, 0xF2000D00, EF_NQ},
        {NFSUB, 0xF2200D00, EF_NQ},
        {NFMUL, 0xF3000D10, EF_NQ},
        {NMLA, 0xF2000900, EF_NQ_SZ},
        {NMLS, 0xF3000900, EF_NQ_SZ},
        {NFMLA, 0xF2000D10, EF_NQ},
        {NFMLS, 0xF2200D10, EF_NQ},
        {NMVN, 0xF3B00580, EF_NQ1},
        {NNEG, 0xF3B10380, EF_NQ1_SZ},
        {NABS, 0xF3B10300, EF_NQ1_SZ},
        {NFNEG, 0xF3B90780, EF_NQ1},
        {NFABS, 0xF3B90700, EF_NQ1},
        {NFCEQ, 0xF2000E00, EF_NQ},
        {NFCGT, 0xF3200E00, EF_NQ},
        {NFCGE, 0xF3000E00, EF_NQ},
        {NFMIN, 0xF2200F00, EF_NQ},
        {NFMAX, 0xF2000F00, EF_NQ},
        {NREV, 0xF3B00000, EF_NQ1_SZ},
        {NEXT8, 0xF2B00800, EF_NQ},
        {NCVTFS, 0xF3BB0600, EF_NQ1},
        {NCVTSF, 0xF3BB0700, EF_NQ1},
        {NMIN, 0xF2000610, EF_NQ_SZ},
        {NMAX, 0xF2000600, EF_NQ_SZ},
        {NMINU, 0xF3000610, EF_NQ_SZ},
        {NMAXU, 0xF3000600, EF_NQ_SZ},
        {NSHLS, 0xF2000400, EF_NQ_SZ},
        {NSHLU, 0xF3000400, EF_NQ_SZ},
        {NCEQZ, 0xF3B10100, EF_NQ1_SZ},
        {NCLTZ, 0xF3B10200, EF_NQ1_SZ},
        {NMULL, 0xF2800C00, EF_NWIDE},
        {NMLAL, 0xF2800800, EF_NWIDE},
        {NMLSL, 0xF2800A00, EF_NWIDE},
        {NABAL, 0xF2800500, EF_NWIDE},
        {NPADAL, 0xF3B00680, EF_NQ1_SZ},
        {NADDL, 0xF2800000, EF_NWIDE},
        {NADDW, 0xF2800100, EF_NWIDE},
        {NSUBL, 0xF2800200, EF_NWIDE},
        {NSUBW, 0xF2800300, EF_NWIDE},
        {ANDR, DP_AND, EF_DPR},
        {EORR, DP_EOR, EF_DPR},
        {SUBR, DP_SUB, EF_DPR},
        {RSBR, DP_RSB, EF_DPR},
        {ADDR, DP_ADD, EF_DPR},
        {ORRR, DP_ORR, EF_DPR},
        {BICR, DP_BIC, EF_DPR},
        {ANDI, DP_AND, EF_DPI},
        {EORI, DP_EOR, EF_DPI},
        {RSBI, DP_RSB, EF_DPI},
        {ORRI, DP_ORR, EF_DPI},
        {BICI, DP_BIC, EF_DPI},
        {LSLI, 0, EF_SHI},
        {LSRI, 1, EF_SHI},
        {ASRI, 2, EF_SHI},
        {RORI, 3, EF_SHI},
        {LSLR, 0, EF_SHR},
        {LSRR, 1, EF_SHR},
        {ASRR, 2, EF_SHR},
        {RORR, 3, EF_SHR},
        {MLA, 0x00200090, EF_MLA},
        {MLS, 0x00600090, EF_MLA},
        {UBFX, 0x07E00050, EF_BFX},
        {SBFX, 0x07A00050, EF_BFX},
        {LDR, 1u << 20, EF_MEMW},
        {LDRB, 1u << 22 | 1u << 20, EF_MEMW},
        {STR, 0, EF_MEMW},
        {STRB, 1u << 22, EF_MEMW},
        {LDRH, 1u << 20 | 1u << 5, EF_MEMH},
        {LDRSB, 1u << 20 | 2u << 5, EF_MEMH},
        {LDRSH, 1u << 20 | 3u << 5, EF_MEMH},
        {STRH, 1u << 5, EF_MEMH},
        {VCVTSH, 0x0EB20A40, EF_SS},
        {VCVTHS, 0x0EB30A40, EF_SS},
        {NMOVN, 0xF3B20200, EF_NQ_N},
        {NQMOVUN, 0xF3B20240, EF_NQ_N},
        {ADDSR, DP_ADD | 16, EF_CARRYR},
        {SUBSR, DP_SUB | 16, EF_CARRYR},
        {ADCR, DP_ADC, EF_CARRYR},
        {SBCR, DP_SBC, EF_CARRYR},
        {ADDSI, DP_ADD | 16, EF_CARRYI},
        {SUBSI, DP_SUB | 16, EF_CARRYI},
        {ADCI, DP_ADC, EF_CARRYI},
        {SBCI, DP_SBC, EF_CARRYI},
        {NSHL, 0xF2800510, EF_NSH},
        {NSHRU, 0xF3800010, EF_NSH},
        {NSHRS, 0xF2800010, EF_NSH},
        {NSRI, 0xF3800410, EF_NSH},
        {NSRAU, 0xF3800110, EF_NSH},
        {CMPI, DP_CMP, EF_CMPI},
        {CMNI, DP_CMN, EF_CMPI},
        {VCVTDS, 0x0EB70AC0, EF_VCVT},
        {VCVTSD, 0x0EB70BC0, EF_VCVT},
        {VCVTFI, 0x0EB80A40, EF_VCVT},
        {VCVTIF, 0x0EBC0AC0, EF_VCVT},
        {SVC, 0x0F000000, EF_RAW},
        {PUSH, 0x092D0000, EF_STK},
        {POP, 0x08BD0000, EF_STK},
        {VPUSH, 0x0D2D0B00, EF_VSTK},
        {VPOP, 0x0CBD0B00, EF_VSTK},
        {P_JR, 0x012FFF10, EF_BX},
        {P_CALLR, 0x012FFF30, EF_BX},
    };
    // vrintz, of ARMv8 as vrintm, vrintp, vrinta and vrintn, which have no
    // condition (ARM DDI 0487, F6.1: VRINTZ, VRINTA and the others)
    if (m.op == VRINT) {
      static const u32 dir[] = {0, 0x0EBB0A40, 0x0EBA0A40, 0x0EB80A40, 0x0EB90A40};
      u32 mode = (u32)m.imm >> 1;
      if (mode == FR_TRUNC)
        vdp(0x0EB60AC0, m.imm & 1, d, D0, a, cc);
      else
        vdp(dir[mode], m.imm & 1, d, D0, a, 15);
      return;
    }
    if (m.op < OP_COUNT && encTab.fmt[m.op]) {
      u32 base = encTab.base[m.op];
      switch (encTab.fmt[m.op]) {
      case EF_MUL: w(cc, base | d << 16 | b << 8 | a); break;
      case EF_UN: w(cc, base | d << 12 | a); break;
      case EF_VDP: vdp(base, m.imm, d, a, b, cc); break;
      case EF_VDP1: vdp(base, m.imm, d, D0, a, cc); break;
      case EF_NQ: nq(base, d, a, b); break;
      case EF_NQ_SZ: nq(base | (u32)m.imm << 20, d, a, b); break;
      case EF_NQ1: nq(base, d, Q0, a); break;
      case EF_NQ1_SZ: nq(base | (u32)m.imm << 18, d, Q0, a); break;
      case EF_NWIDE:
        b32(base | ((u32)m.imm >> 2 & 1) << 24 | ((u32)m.imm & 3) << 20 | dd(qLow(d)) | dn(qLow(a) + (m.imm >> 3 & 1)) |
            dm(qLow(b) + (m.imm >> 3 & 1)));
        break;
      case EF_DPR: dpr(base, d, a, b, (u32)m.imm, cc, (m.aux & AUX_S) != 0); break;
      case EF_DPI: dpi(base, d, a, (u32)armImm((u32)m.imm), cc, (m.aux & AUX_S) != 0); break;
      case EF_SHI: dpr(DP_MOV, d, 0, a, base | (u32)m.imm << 2, cc, (m.aux & AUX_S) != 0); break;
      case EF_SHR: w(cc, DP_MOV << 21 | ((m.aux & AUX_S) ? 1u << 20 : 0u) | d << 12 | b << 8 | base << 5 | 1u << 4 | a); break;
      case EF_MLA: w(cc, base | d << 16 | m.r[3] << 12 | b << 8 | a); break;
      case EF_BFX: w(cc, base | (((u32)m.imm - 1) & 31) << 16 | ((u32)m.imm >> 8 & 31) << 7 | d << 12 | a); break;
      case EF_MEMW: {
        bool st = !(base & (1u << 20));
        memW(base, st ? a : d, st ? d : a, m, cc);
        break;
      }
      case EF_MEMH: {
        bool st = !(base & (1u << 20));
        memH(base, st ? a : d, st ? d : a, m, cc);
        break;
      }
      case EF_SS: w(cc, base | sd(d) | sm(a)); break;
      case EF_NQ_N: b32(base | (u32)m.imm << 18 | dd(qLow(d)) | dm(qLow(a))); break;
      case EF_CARRYR: dpr(base & 15, d, a, b, (u32)m.imm, AL, base >> 4); break;
      case EF_CARRYI: dpi(base & 15, d, a, (u32)armImm((u32)m.imm), AL, base >> 4); break;
      case EF_NSH:
        nshift(base, d, m.nu == 2 ? b : a, (m.op == NSHL ? m.aux + (u32)m.imm : 2 * m.aux - (u32)m.imm));
        break;
      case EF_CMPI: dpi(base, 0, d, (u32)armImm((u32)m.imm), AL, 1); break;
      case EF_VCVT: {
        bool dstD = m.op == VCVTDS || (m.op == VCVTFI && (m.imm & 1));
        bool srcD = m.op == VCVTSD || (m.op == VCVTIF && (m.imm & 1));
        u32 extra = m.op == VCVTFI   ? ((m.imm & 1 ? 0x100u : 0u) | (m.imm & 2 ? 0u : 0x80u))
                    : m.op == VCVTIF ? ((m.imm & 1 ? 0x100u : 0u) | (m.imm & 2 ? 0u : 0x10000u))
                                     : 0u;
        w(cc, base | extra | (dstD ? dd(d) : sd(d)) | (srcD ? dm(a) : sm(a)));
        break;
      }
      case EF_RAW: w(AL, base); break;
      case EF_STK: w(m.op == POP ? cc : (u32)AL, base | (u32)m.imm); break;
      case EF_VSTK: w(AL, base | dd(D0 + ((u32)m.imm & 0xff)) | 2 * ((u32)m.imm >> 8)); break;
      case EF_BX: w(m.op == P_JR ? cc : (u32)AL, base | d); break;
      }
      return;
    }
    switch (m.op) {
    case ADDI:
    case SUBI: addImm(m.op == ADDI ? DP_ADD : DP_SUB, d, a, (u32)m.imm, cc, (m.aux & AUX_S) != 0); break;
    case MVNR: dpr(DP_MVN, d, 0, a, (u32)m.imm, cc, (m.aux & AUX_S) != 0); break;
    case CMPR: dpr(DP_CMP, 0, d, a, (u32)m.imm, AL, 1); break;
    // umull into a scratch low word: r12, else lr (r12 is the result only as spill scratch, in a frame)
    case MULHU: w(cc, 0x00800090 | d << 16 | (d == R12 ? LR : R12) << 12 | b << 8 | a); break;
    case UMULL: w(cc, 0x00800090 | a << 16 | d << 12 | m.r[3] << 8 | b); break;
    // msb = lsb + width - 1; bfc is bfi from r15
    case BFI:
    case BFC: {
      u32 lsb = (u32)m.imm >> 8 & 31, msb = lsb + ((u32)m.imm & 63) - 1;
      w(cc, 0x07C00010 | msb << 16 | d << 12 | lsb << 7 | (m.op == BFC ? 15 : b));
      break;
    }
    case VLDRS:
    case VLDRD:
    case VSTRS:
    case VSTRD: {
      bool ld = m.op == VLDRS || m.op == VLDRD, dbl = m.op == VLDRD || m.op == VSTRD;
      u32 r = ld ? d : a, base = ld ? a : d, lb = ld ? 1u << 20 : 0u;
      if (dbl && isQ(r)) {
        memV(m, lb | 0x100 | dd(qLow(r)), base, m.imm, cc);
        memV(m, lb | 0x100 | dd(qLow(r) + 1), base, m.imm + 8, cc);
      } else
        memV(m, lb | (dbl ? 0x100 | dd(r) : sd(r)), base, m.imm, cc);
      break;
    }
    case VCMP:
      vdp(0x0EB40A40, m.imm, d, D0, a);
      w(AL, 0x0EF1FA10);  // vmrs APSR_nzcv, fpscr
      break;
    case VMOVSR: w(cc, 0x0E000A10 | sn(d) | a << 12); break;
    case VMOVRS: w(cc, 0x0E100A10 | sn(a) | d << 12); break;
    case VMOVDRR: w(cc, 0x0C400B10 | b << 16 | a << 12 | dm(d)); break;
    case VMOVI: {
      u32 e = (u32)m.imm & 0xff;
      if (m.imm & 0x100)
        w(cc, 0x0EB00B00 | dd(d) | (e >> 4) << 16 | (e & 15));
      else
        w(cc, 0x0EB00A00 | sd(d) | (e >> 4) << 16 | (e & 15));
      break;
    }
    // ldrex/strex loops between barriers: dmb ish, ARMv6's CP15 c7, c10, 5 of a zero
    case ATOMIC_RMW:
    case ATOMIC_CAS: {
      auto barrier = [&]() {
        if (v6) {
          w(AL, 0x03A0C000);  // mov r12, #0
          w(AL, 0x0E07CFBA);  // mcr p15, 0, r12, c7, c10, 5
        } else
          b32(0xF57FF05B);
      };
      barrier();
      if (m.op == ATOMIC_RMW && m.imm == FENCE_OP)
        break;
      // ldrexb/strexb and ldrexh/strexh (ARMv6K) for bytes and halfwords
      u32 sz = m.aux, ex = sz == 1 ? 0x00400000u : sz == 2 ? 0x00600000u
                                                           : 0u;
      if (m.op == ATOMIC_RMW) {
        u32 op = m.imm == 0x00 ? 0x00800000u : m.imm == 0x40 ? 0x01800000u
                                           : m.imm == 0x50   ? 0x00000000u
                                           : m.imm == 0xa0   ? 0x00200000u
                                                             : 0x01A00000u;
        w(AL, ex | 0x01900F9F | 2 << 12);                              // ldrex r2, [r0]
        w(AL, op | (op == 0x01A00000u ? 0 : 2u << 16) | 3 << 12 | 1);  // add/orr/and/eor r3, r2, r1; mov r3, r1
        w(AL, ex | 0x01800F90 | 12 << 12 | 3);                         // strex r12, r3, [r0]
        w(AL, 0x03500000 | 12 << 16);                                  // cmp r12, #0
        w(NE, 0x0A000000 | (-6 & 0xFFFFFF));                           // bne the ldrex
        barrier();
        w(AL, 0x01A00002);  // mov r0, r2
        break;
      }
      if (sz < 4)
        w(AL, (sz == 1 ? 0x06EF0070u : 0x06FF0070u) | 1 << 12 | 1);  // uxtb, uxth r1, r1
      w(AL, ex | 0x01900F9F | 3 << 12);                              // ldrex r3, [r0]
      w(AL, 0x01500001 | 3 << 16);                                   // cmp r3, r1
      w(NE, 0x0A000002);                                             // bne past the loop
      w(AL, ex | 0x01800F90 | 12 << 12 | 2);                         // strex r12, r2, [r0]
      w(AL, 0x03500000 | 12 << 16);                                  // cmp r12, #0
      w(NE, 0x0A000000 | (-7 & 0xFFFFFF));                           // bne the ldrex
      barrier();
      w(AL, 0x01A00003);  // mov r0, r3
      break;
    }
    // B:E 10 bytes, 01 halves, 00 words
    case NDUP: w(AL, 0x0EA00B10 | (m.imm == 0) << 22 | (m.imm == 1) << 5 | dn(qLow(d)) | a << 12); break;
    case NDUPS: b32(0xF3B40C40 | dd(qLow(d)) | dm(a)); break;
    // two d registers (type 1010), one (0111), or lane 0 of 32 bits
    case NLD1:
    case NST1: {
      bool ld = m.op == NLD1;
      u32 bytes = m.aux & 31;
      u32 op = (bytes == 4 ? 0xF480080Fu : bytes == 8 ? 0xF400070Fu
                                                      : 0xF4000A0Fu) |
               (ld ? 0x00200000u : 0u);
      if (m.aux & AUX_POST)
        op = (op & ~15u) | 0xDu;
      b32(op | dd(qLow(ld ? d : a)) | (ld ? a : d) << 16);
      break;
    }
    case NMOVL:
      b32(((m.aux & 1) ? 0xF2800A10 : 0xF3800A10) | ((8u << (u32)m.imm) | (m.aux >> 1)) << 16 | dd(qLow(d)) | dm(qLow(a)));
      break;
    case NFOLD: b32(0xF2200110 | dd(qLow(d)) | dn(qLow(a)) | dm(qLow(a) + 1)); break;
    case NSHRN: {
      u32 es = m.aux & 63, imm6 = 2 * es - (u32)m.imm;
      b32((m.aux & 64 ? 0xF2800850 : 0xF2800810) | imm6 << 16 | dd(qLow(d) + (m.aux >> 7 & 1)) | dm(qLow(a)));
      break;
    }
    case NREVB: nq(0xF3B00000 | (3 - (u32)m.imm) << 7, d, Q0, a); break;
    case VMOVRRD: w(AL, 0x0C500B10 | m.r[1] << 16 | d << 12 | dm(qLow(m.r[2]))); break;
    // d = cond ? a : b
    case SEL:
    case FSEL: {
      bool fp = m.op == FSEL, single = !(m.imm & 16);
      u32 c = (u32)m.imm & 15;
      auto mv = [&](u32 dst, u32 src, u32 cond = AL) {
        if (fp)
          fmov(dst, src, single, cond);
        else
          mov(dst, src, cond);
      };
      if (d == a && d == b)
        break;
      if (d == a) {
        mv(d, b, c ^ 1);
        break;
      }
      if (d != b)
        mv(d, b);
      mv(d, a, c);
      break;
    }
    case SETCC:
      dpi(DP_MOV, d, 0, 0);
      dpi(DP_MOV, d, 0, 1, (u32)m.imm);
      break;
    case BCC: w((u32)m.imm, 0x0A000000 | ((u32)((dest(m) - here - 8) >> 2) & 0xffffff)); break;
    case P_J: w(AL, 0x0A000000 | ((u32)((dest(m) - here - 8) >> 2) & 0xffffff)); break;
    case P_MV:
      // a copy of q registers (the generic copies of vector values): vorr d, a, a
      if (isQ(d))
        nq(0xF2200110, d, a, a);
      else
        mov(d, a, cc);
      break;
    case P_FMV: fmov(d, a, m.imm || isSOdd(d) || isSOdd(a), cc); break;
    case P_LI: li(d, (u32)m.imm, cc); break;
    // absolute movw/movt unless PIC, where pc reads 8 ahead of add (16 past movw)
    case P_LA:
    case P_LAF:
      if (v6) {
        literal(d, cc);
        reloc(pic ? REL_WORD : REL_WORD_ABS, m.op == P_LAF ? RS_FUNC : RS_DATA, m.sym);
        b32(0);
      } else {
        reloc(pic ? REL_MOVWT : REL_MOVWT_ABS, m.op == P_LAF ? RS_FUNC : RS_DATA, m.sym);
        movw(d, 0, cc);
        movt(d, 0, cc);
      }
      if (pic)
        dpr(DP_ADD, d, PC, d, 0, cc);
      break;
    case P_LAB: {
      u32 off = (u32)(dest(m) - (here + 16));
      if (v6) {
        literal(d, cc);
        b32(off - 4);
      } else {
        movw(d, off, cc);
        movt(d, off, cc);
      }
      dpr(DP_ADD, d, PC, d, 0, cc);
      break;
    }
    case P_CALL:
      reloc(REL_CALL, RS_FUNC, m.sym);
      w(AL, 0x0B000000);
      break;
    case P_TAIL:
      reloc(REL_JUMP, RS_FUNC, m.sym);
      w(AL, 0x0A000000);
      break;
    case P_RET:
      if (!m.imm)
        w(cc, 0x012FFF1E);
      break;
    case P_ENTRY:
    case P_CFI: break;
    default: fatal("internal: cannot encode '%s'", nthStr(names, m.op));
    }
  }
};
}  // namespace

void ARM32::emit(MFunc& f, Obj& o) {
  // the spill scratch registers r12 and lr live after each load and store
  // (reloads for a later instruction), or read by it: aux bits 1 and 2
  Vec<u32> uses, defs;
  bool clob;
  auto bits = [](const Vec<u32>& rs) {
    u32 x = 0;
    for (u32 r : rs)
      x |= r == R12 ? 1 : r == LR ? 2
                                  : 0;
    return x;
  };
  for (MBlock& b : f.blocks) {
    u32 live = 0;
    for (u32 k = b.insts.n; k-- > 0;) {
      MInst& m = b.insts[k];
      if (m.flags & MF_DBG)
        continue;
      uses.clear();
      defs.clear();
      operands(m, uses, defs, clob);
      u32 u = bits(uses);
      if (m.op >= LDR && m.op <= VSTRD)
        m.aux = (m.aux & (AUX_POST | AUX_PRE | AUX_UREG)) | live | u;
      if (!m.pred)
        live &= ~bits(defs);
      live |= u;
    }
  }
  A32Emitter e(f, o, *this);
  e.run();
}

void ARM32::emitStart(Obj& o, u32 mainIdx, u8 mainTy, bool args) {
  o.startOff = o.text.n;
  if (args) {
    putN(o.text, 0xE59D0000, 4, false);  // ldr r0, [sp]: argc
    putN(o.text, 0xE28D1004, 4, false);  // add r1, sp, #4: argv
  }
  o.relocs.push(Reloc{o.text.n, REL_CALL, RS_FUNC, mainIdx, 0});
  putN(o.text, 0xEB000000, 4, false);  // bl main
  if (krnl) {
    putN(o.text, mainTy == IT_VOID ? 0xE3A04000u : 0xE1A04000u, 4, false);  // mov r4, #0 / mov r4, r0
    static constexpr u32 krnlExit[] = {
        0xE3CDD03Fu,  // bic sp, sp, #63
        0xE24DDC05u,  // sub sp, sp, #1280
        0xE24DD040u,  // sub sp, sp, #64 (total 1344 = sizeof(abi::IoRing))
        0xE3A01000u,  // mov r1, #0
        0xE3A02000u,  // mov r2, #0
        0xE3A03C05u,  // mov r3, #1280
        0xE2833040u,  // add r3, r3, #64
        0xE78D1002u,  // str r1, [sp, r2]
        0xE2822004u,  // add r2, r2, #4
        0xE1520003u,  // cmp r2, r3
        0x1AFFFFFBu,  // bne -12
        0xE3A01001u,  // mov r1, #1
        0xE58D1004u,  // str r1, [sp, #4]   (sq_tail = 1)
        0xE3A01010u,  // mov r1, #16
        0xE58D1010u,  // str r1, [sp, #16]  (sq_size = 16)
        0xE3A0100Fu,  // mov r1, #15
        0xE58D1014u,  // str r1, [sp, #20]  (sq_mask = 15)
        0xE3A01005u,  // mov r1, #5         (OpCode::kExit)
        0xE5CD1040u,  // strb r1, [sp, #64] (sq[0].opcode)
        0xE58D405Cu,  // str r4, [sp, #92]  (sq[0].op_flags = exit code)
        0xE1A0000Du,  // mov r0, sp
        0xE3A01000u,  // mov r1, #0
        0xE3A07001u,  // mov r7, #1         (Syscall::kRingEnter)
        0xEF000000u,  // svc #0
        0xEAFFFFFEu,  // b .
    };
    putWords(o.text, krnlExit);
    o.startSize = o.text.n - o.startOff;
    return;
  }
  if (mainTy == IT_VOID)
    putN(o.text, 0xE3A00000, 4, false);  // mov r0, #0
  putN(o.text, 0xE3A07001, 4, false);    // mov r7, #1 (exit)
  putN(o.text, 0xEF000000, 4, false);    // svc #0
  o.startSize = o.text.n - o.startOff;
}

void ARM32::applyReloc(Obj& o, const Reloc& r, u64 P, u64 S) {
  u32 a = (u32)getN(&o.text[r.off], 4, false);
  if (r.kind == REL_CALL || r.kind == REL_JUMP) {
    i64 d = (i64)(S - P) - 8;
    if (d < -(1 << 25) || d >= (1 << 25))
      fatal("call relocation out of range");
    setN(&o.text[r.off], (a & 0xff000000) | ((u32)(d >> 2) & 0xffffff), 4, false);
    return;
  }
  // The add reads the pc 12 bytes past the literal.
  if (r.kind == REL_WORD || r.kind == REL_WORD_ABS) {
    setN(&o.text[r.off], r.kind == REL_WORD ? S - (P + 12) : S, 4, false);
    return;
  }
  // movw and movt of S (absolute) or S - (P + 16), the add's pc (PIC)
  u32 v = (u32)(r.kind == REL_MOVWT_ABS ? S : S - (P + 16)), b = (u32)getN(&o.text[r.off + 4], 4, false);
  setN(&o.text[r.off], (a & 0xfff0f000) | (v >> 12 & 15) << 16 | (v & 0xfff), 4, false);
  setN(&o.text[r.off + 4], (b & 0xfff0f000) | (v >> 28) << 16 | (v >> 16 & 0xfff), 4, false);
}

// R_ARM_CALL from the pc 8 ahead, R_ARM_MOVW_PREL_NC and R_ARM_MOVT_PREL
// of the add's pc, 16 past the movw
void ARM32::elfRelocs(const Reloc& r, Vec<ElfReloc>& out) {
  if (r.kind == REL_CALL || r.kind == REL_JUMP) {
    out.push(ElfReloc{r.off, r.kind == REL_CALL ? 28u : 29u, -8, false});
    return;
  }
  if (r.kind == REL_WORD || r.kind == REL_WORD_ABS) {
    // R_ARM_REL32 or R_ARM_ABS32
    out.push(ElfReloc{r.off, r.kind == REL_WORD ? 3u : 2u, r.kind == REL_WORD ? -12 : 0, false});
    return;
  }
  if (r.kind == REL_MOVWT_ABS) {
    out.push(ElfReloc{r.off, 43, 0, false});
    out.push(ElfReloc{r.off + 4, 44, 0, false});
    return;
  }
  out.push(ElfReloc{r.off, 45, -16, false});
  out.push(ElfReloc{r.off + 4, 46, -12, false});
}

// REL addends in the instruction fields (AAELF 4.6.1.1): bl's word offset,
// movw's and movt's 16 bits as imm4:imm12 (movt's signed); data words as is
void ARM32::relAddend(u32 type, u8* p, i64 addend, u32 size) {
  u32 a = (u32)getN(p, 4, false), v = (u32)addend;
  if (type == 28 || type == 29)
    a = (a & 0xff000000) | (v >> 2 & 0xffffff);
  else if (type >= 43 && type <= 46) {
    if (addend < -32768 || addend > 32767)
      fatal("relocation addend out of range");
    a = (a & 0xfff0f000) | (v >> 12 & 15) << 16 | (v & 0xfff);
  } else
    a = v;
  setN(p, a, size, false);
}

const char* ARM32::opName(u16 op) { return nthStr(names, op); }

const char* ARM32::regName(u32 r, char* buf) {
  if (isQ(r))
    snprintf(buf, REG_NAME_SIZE, "q%u", r - Q0);
  else if (isSOdd(r))
    snprintf(buf, REG_NAME_SIZE, "s%u", r - S0);
  else if (r >= D0 && r < D0 + 16)
    snprintf(buf, REG_NAME_SIZE, "d%u", r - D0);
  else if (r == SP)
    snprintf(buf, REG_NAME_SIZE, "sp");
  else if (r == LR)
    snprintf(buf, REG_NAME_SIZE, "lr");
  else if (r == PC)
    snprintf(buf, REG_NAME_SIZE, "pc");
  else if (r < 16)
    snprintf(buf, REG_NAME_SIZE, "r%u", r);
  else
    snprintf(buf, REG_NAME_SIZE, "v%u", r - VREG0);
  return buf;
}

u8 ARM32::symKind(u16 op) { return stdSymKind(op, op == P_J || op == BCC || op == P_LAB, P_CALL, P_TAIL, P_LAF, P_LA); }

}  // namespace arm32

Target* targetARM32() { return new arm32::ARM32(); }
Target* targetARM32Krnl() { return new arm32::ARM32(true); }
