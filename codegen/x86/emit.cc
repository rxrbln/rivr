// rivr - x86-64 and i386 frame layout, branch relaxation and binary encoding
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "x86.h"
#include "codegen/cfg.h"
#include "codegen/emit.h"
#include "codegen/frame.h"

namespace x86 {

static constexpr char names[] =
#define OP(op, name, ...) name "\0"
#include "codegen/x86/ops.def"
    ;

static constexpr u16 vxB(u8 pp, u8 map, u8 opc) {
  u32 p = pp == 0x66 ? 1u : pp == 0xF3 ? 2u
                        : pp == 0xF2   ? 3u
                                       : 0u;
  return (u16)(opc | p << 8 | (u32)map << 10);
}
// formats: bits 7..4 the form, 3..0 its flags (fl) or opcode extension
// 1: rr(0, !aux, op, r0, r2) [fl: 1=swap r2/r0, 2=+i8, 4=r0/r0]
// 2: rr(0, fl&8 ? true : !aux, op, fl&7, r0)
// 3: rr(0, !aux, op, fl&7, r0); b8(imm)
// 4: rr(fl&8?0xF3:0, w, op, r0, r1, fl&4)
// 5: rm(0, w, op, r0, fl&4 ? mb : r1, imm)
// 6: rm(fl&8?0x66:0, fl&1, op, r1, r0, imm, fl&4)
// 7: aluImm(fl&7, r0, imm, !aux) [fl&8: fits32 check]
// 8: sx scalar ops [fl: 0=rr2, 1=rm_mb, 2=logic, 3=un, 4=un_mb, 5=ucomi, 6=ucomim,
// 7=si2f, 8=si2fm, 9=f2si, 10=f2sim, 11=stf, 12=movqst, 13=fzero, 14=fmv, 15=cmps]
// 9: vx(m, pp, map, opc, r0, un?0:r1, un?r1:r2, mem, imm) [fl: 1=un, 2=mayMem, 4=i8, 8=forceMem]
// 10: 3DNow! [fl: 1=r1, 2=mayMem]
// 11: packed shift imm [fl: ext], by the low quadword of r2 with opcodes D1 to F3
// 12: fixed 1- or 2-byte opcodes
// 13: BMI1/BMI2 vexg(pp=op>>8&3, map=op>>10, !aux, op&0xff, ...) [fl: 0=r0/r1/r2, 1=r0/r2/r1, 2=r0/0/r1+i8, 8|e=e/r0/r1]
// 14: EVEX vpmov narrowing (W0, r1->r0)
static constexpr OpRow<u16> ops[OP_COUNT + 1] = {
#define OP(op, name, ...) {__VA_ARGS__},
#include "codegen/x86/ops.def"
};
// a row past the opcodes (OP_ASM, OP_TABLE, markers): zeros
static const OpRow<u16>& row(u32 op) { return ops[std::min<u32>(op, OP_COUNT)]; }

static const char regNames[] =
    "rax\0rcx\0rdx\0rbx\0rsp\0rbp\0rsi\0rdi\0"
    "r8\0r9\0r10\0r11\0r12\0r13\0r14\0r15\0";
static const char regNames32[] = "eax\0ecx\0edx\0ebx\0esp\0ebp\0esi\0edi\0";

X86::X86(bool i386, bool macos, bool krnl, bool windows, bool ilp32, bool dos) {
  stackOps = true;
  realign = i386 || !windows;  // finalize: slots above stackAlign through RBP
  if (i386 && windows)
    stackAlign = 8;  // (callers keep 4)
  prefetchAhead = 256;
  prefetchLine = 64;
  this->krnl = krnl;
  // Windows: the kernel's interface is its DLLs' functions, the POSIX-like
  // calls of the library a runtime function over them (lib/sys/windows.rv)
  trap = 0x0b0f;  // ud2
  trapBytes = 2;
  if (!i386)  // div rcx
    div21 = "fn u64, u64 __rv_tidiv21(u64 h, u64 l, u64 d) {\n"
            "    u64 q, r;\n"
            "    asm(0x48, 0xf7, 0xf1 : \"rax\"(q), \"rdx\"(r) : \"rax\"(l), \"rdx\"(h), \"rcx\"(d) : \"cc\");\n"
            "    return q, r;\n"
            "}\n";
  pe = windows;
  if (windows) {  // Vista; 95 to XP by --os-version 4.0 to 5.1
    osVersion = 0x0600;
    minOsVersion = i386 ? 0x0400 : 0x0600;
  }
  this->dos = dos;
  if (windows || dos) {
    syscallFn = "__rv_syscall";
    argsFn = "__rv_args";
  }
  if (windows)
    cc = CC_MS_X64;
  raOnStack = true;
  frameEdges = saveApart = !windows;
  ri.tailCall = P_TAIL;
  shAdd = 0xe;  // lea
  // [base + index * 1/2/4/8 + disp32]
  addr.index(15);
  addr.indexDisp = true;
  addr.memOps = true;
  addr.dispLo = INT32_MIN;
  addr.dispHi = INT32_MAX;
  abiExt = ABI_EXT_NONE;
  elfRelative = 8;  // R_X86_64_RELATIVE / R_386_RELATIVE
  exceptions = !windows && !macos && !krnl;
  longDouble = windows || (i386 && krnl) ? RF_64 : RF_X87;
  gotFuncs = !i386 && !windows && !macos;
  if (i386) {
    init32();
    if (windows) {
      name = "i386-windows";
      baseAddr = 0x400000;
    }
    if (dos) {
      name = "i386-dos";
      baseAddr = 0x100000;  // the loader's (codegen/dos.cc)
    }
    initFlagsCache();
    return;
  }
  name = macos ? "x86-64-macos" : krnl  ? "x86-64-krnl"
                              : windows ? "x86-64-windows"
                              : ilp32   ? "x32"
                                        : "x86-64";
  macho = libCalls = macos;
  if (macos) {
    symPrefix = "_";
    syscallFn = "__rv_syscall";
  }
  latFAdd = 4;
  latFMA = 5;
  dwarfSP = 7;
  dwarfRA = 16;
  cfaEntry = 8;
  elfMachine = 62;  // EM_X86_64
  // FT_ANDN: two-operand code gains nothing from the form without it
  fences = FENCES_TSO;
  features = FT_PREFETCH_OP | FT_FRINT | FT_ATOMIC | FT_ATOMIC_NARROW | FT_ANDN | FT_MUL | FT_DIV | FT_REM | FT_ROT32 | FT_ROT64 | FT_BSWAP | FT_MISALIGNED | FT_VEC | FT_SELECT | FT_FSQRT | FT_FMINMAX | FT_FMOVE | FT_CMP32 | FT_DIV32 | FT_FDIV | FT_INDEXED | FT_CLZ | FT_CLZNZ | FT_CTZ | FT_COUNT32 | FT_UADDSAT | FT_ABS | FT_MULHS | FT_REP_MEM | FT_CARRY | FT_CARRY_SIGN;
  sse2Unit();
  ptr32 = ilp32;
  elfAbs32 = 10;                   // R_X86_64_32
  elfAbsWord = ilp32 ? 10u : 1u;   // R_X86_64_64
  elfTlsWord = ilp32 ? 21u : 17u;  // R_X86_64_DTPOFF32 / R_X86_64_DTPOFF64
  pageSize = 4096;
  baseAddr = krnl ? 0x1000000000ull : macos ? 0x100000000ull
                                            : 0x400000ull;
  // Microsoft x64 keeps rsi, rdi and xmm6-xmm15 (their low 128 bits) over calls
  static const u8 order[] = {R9, R8, RDI, RSI, RDX, RCX, RAX, RBX, R14, R15, R12, R13, RBP};
  static const u8 winOrder[] = {R9, R8, RDX, RCX, RAX, RBX, RSI, RDI, R14, R15, R12, R13, RBP};
  initRegs(RC_INT, windows ? winOrder : order, countof(order), 0, R10, R11, 3);
  ri.needsDisp.set(R13);
  ri.needsDisp.set(RBP);
  for (u32 r : {RAX, RCX, RDX, RSI, RDI, R8, R9, R10, R11})
    (windows && (r == RSI || r == RDI) ? ri.calleeSaved : ri.callerSaved).set(r);
  // arch_prctl(ARCH_SET_FS, tp), with the bit of x32's system calls
  if (!windows && !macos)
    tls = {ilp32 ? "syscall(0x4000009e, 0x1002, tp);" : "syscall(158, 0x1002, tp);", krnl ? 0u : ilp32 ? 0x40000009u
                                                                                                       : 9u,
           -1};
  if (!windows && !macos && !krnl) {
    ri.localRegs = ri.callerSaved;
    ri.directCall = P_CALL;
    ri.entry = P_ENTRY;
  }
  if (windows)  // the thread's blocks: mov rax, gs:[0x58]
    tls.get = "asm(0x65, 0x48, 0x8b, 0x04, 0x25, 0x58, 0, 0, 0 : \"rax\"(tp));\ntp = (tp as *usize)[*index];";
  for (u32 r : {RBX, RBP, R12, R13, R14, R15})
    ri.calleeSaved.set(r);
  addRange(RC_X87, FP0 + 1, FP0 + 4, true, true, 1);
  addRange(RC_X87, FP0, FP0, true, true, 1);
  addRange(RC_X87, FP0 + 5, FP0 + NFP - 1, false, false, 1);
  setScratch(RC_X87, FP0 + 5, FP0 + 6, 3);
  // all SSE registers are caller saved in the System V ABI; the spill
  // scratch pair is the last two of those that calls do not keep
  u32 volat = windows ? 6 : 16, scr = volat - 2;
  if (8 < scr)
    addRange(RC_FP, XMM0 + 8, XMM0 + scr - 1, false, true, 1);
  addRange(RC_FP, XMM0, XMM0 + (scr < 8 ? scr : 8) - 1, true, true, 1);
  if (volat < 16) {
    addRange(RC_FP, XMM0 + volat, XMM0 + 15, false, true, -1);
    setRange(ri.vecClobbered, XMM0 + volat, XMM0 + 15);
  }
  addRange(RC_FP, XMM0 + scr, XMM0 + scr + 1, false, false, 1);
  setScratch(RC_FP, XMM0 + scr, XMM0 + scr + 1, 3);
  setScratch(RC_VEC, XMM0 + scr, XMM0 + scr + 1, 3);
  if (!windows && !macos && !krnl)
    setRange(ri.localRegs, XMM0, XMM0 + 15);
  if (!i386) {
    for (u32 r : {RAX, RCX, RDX, RSI, RDI, RBX, RBP})
      ri.shortEnc.set(r);
    setRange(ri.shortEnc, XMM0, XMM0 + 7);
  }
  addRange(RC_VEC, MM0, MM0 + 7, false, false, 1);
  setRange(ri.allocatable, MM0, MM0 + 7);
  addRange(RC_VEC, ZMM16, ZMM16 + 15, false, false, 1);
  setRange(ri.allocatable, ZMM16, ZMM16 + 15);
  setRange(ri.sub[1], XMM0, XMM0 + 15);  // VEX operands with AVX-512 (vpmovmskb)
  static constexpr ImpOpBits imp = ops;
  impOpBits = imp.w;
  initFlagsCache();
}

void X86::sse2Unit() {
  vec = VecUnit();
  // SSE2, baseline x86-64: no byte shifts, no 64-bit multiplication, less
  // than or arithmetic right shift; 32-bit products and 64-bit equality as sequences
  vec.bytes = 16;
  vec.reverse = true;
  vec.avg = vec.shiftBy = true;
  vec.zip[0] = 1 | 2 | 4 | 8;
  vec.zip[1] = 4 | 8;
  vec.mulhi = 2 | 4;
  vec.mulhs = 2;
  vec.accw = 8;
  vec.sad = vec.dotw = vec.widen = true;
  // the register file: its spill scratch pair is allocated where nothing spills
  vec.regs = 16;
  vec.splatLocal = true;
  vec.slp = vec.casts = vec.halves = true;
  vec.earlyUnroll = true;
  vec.caps[0] = VC_ADD | VC_LOGIC | VC_CMP | VC_USAT | VC_UMIN | VC_RED;
  vec.caps[1] = VC_INT | VC_MUL | VC_CMP | VC_USAT | VC_SMIN | VC_RED;
  vec.caps[2] = VC_INT | VC_MUL | VC_CMP | VC_RED;
  vec.caps[3] = VC_ADD | VC_LOGIC | VC_SHL | VC_SHRL | VC_CMP | VC_RED;
  for (u32 k = 1; k < 4; k++)
    vec.caps[k] |= VC_WIDEN;
  for (u32 k = 0; k < 3; k++)
    vec.caps[k] |= VC_LT | VC_NARROW;
  vec.caps[4] = vec.caps[5] = VC_FLOAT | VC_FSQRT | VC_FMIN | VC_LOGIC | VC_CMP | VC_LT | VC_RED;
  vec.packSat = true;
  // f32 elements in f64 lanes (cvtps2pd, cvtpd2ps)
  vec.caps[5] |= VC_HALF;
  vec.caps[4] |= VC_FTOI | VC_CVT;
  vec.caps[1] |= VC_EXTRACT;
  vec.lanes = 16;
  vec.splatLane = true;
  vec.caps[2] |= VC_DOTB;
  vec.caps[3] |= VC_EXTRACT;
  vec.own16 = O16_SHUFFLE | O16_SHIFT | O16_LANES | O16_MASK | O16_SELECT | O16_PITCH;
}

void X86::operands(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) {
  clobber = false;
  u32 dn = defs.n, un = uses.n;
  if (dn + m.nd + 48 > defs.cap)
    defs.reserve(dn + m.nd + 48);
  if (un + m.nu + 32 > uses.cap)
    uses.reserve(un + m.nu + 32);
  u32 *dp = defs.p, *up = uses.p;
  for (u32 j = 0; j < m.nd; j++)
    dp[dn++] = m.r[j];
  for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++)
    up[un++] = m.r[j];
  switch (m.op) {
  // aux: bits 0-5 for the integer argument registers, bits 8-15 for xmm0-xmm7
  case P_ENTRY:
    if (m32) {
      for (u32 k = 0; k < countof(retRegs32); k++)
        if (m.aux >> k & 1)
          dp[dn++] = retRegs32[k];
      for (u32 k = 0; k < 3; k++)
        if (m.aux >> (8 + k) & 1)
          dp[dn++] = XMM0 + k;
    } else {
      for (u32 k = 0; k < 16; k++)
        if (m.aux >> k & 1)
          dp[dn++] = k < 8 ? argRegOf(pe, k) : XMM0 + k - 8;
      if (m.aux & (1u << 18))
        dp[dn++] = R10;
      if (m.aux & (1u << 19))
        dp[dn++] = R11;
      if (m.aux & (1u << 21))
        dp[dn++] = RDI;
      if (m.aux & (1u << 22))
        dp[dn++] = RSI;
    }
    break;
  case P_TAIL:
  case P_CALL:
  case P_CALLR:
  case WINCALL:
    if (m32) {
      for (u32 k = 0; k < countof(retRegs32); k++)
        if (m.aux >> k & 1)
          up[un++] = retRegs32[k];
      for (u32 k = 0; k < 3; k++)
        if (m.aux >> (8 + k) & 1)
          up[un++] = XMM0 + k;
      // Windows: ebx holds esp over a call through a pointer or of an imported function
      if (pe && (m.op == P_CALLR || m.op == WINCALL))
        up[un++] = RBX;
      if (m.op == P_TAIL)
        break;
      for (u32 r : retRegs32)
        dp[dn++] = r;
      for (u32 k = 0; k < 3; k++)
        dp[dn++] = XMM0 + k;
      if (m.aux & RET_X87)
        dp[dn++] = FP0;
    } else {
      for (u32 k = 0; k < 16; k++)
        if (m.aux >> k & 1)
          up[un++] = k == 7 ? (u32)RAX : k < 8 ? argRegOf(pe, k)
                                               : XMM0 + k - 8;
      if (m.aux & (1u << 18))
        up[un++] = R10;
      if (m.aux & (1u << 19))
        up[un++] = R11;
      if (m.aux & (1u << 21))
        up[un++] = RDI;
      if (m.aux & (1u << 22))
        up[un++] = RSI;
      if (m.op == P_TAIL)
        break;
      // the result registers
      for (u32 k = 0; k < (pe ? countof(winRetRegs) : countof(retRegs)); k++)
        dp[dn++] = retRegOf(pe, k);
      for (u32 k = 0; k < (pe ? countof(winRegs) : 8); k++)
        dp[dn++] = XMM0 + k;
      for (u32 k = 0; k < 2; k++)
        if (m.aux & RET_X87 << k)
          dp[dn++] = FP0 + k;
      if (m.aux & CALL_JIT_CLOBBER) {
        for (u32 r : {RBX, RBP, R12, R13, R14, R15})
          dp[dn++] = r;
        if (pe) {
          dp[dn++] = RSI;
          dp[dn++] = RDI;
          for (u32 k = 6; k < 16; k++)
            dp[dn++] = XMM0 + k;
        }
      }
    }
    clobber = true;
    break;
  case SYSCALL:
  case INT80: {
    up[un++] = RAX;
    for (u32 k = 0; k < m.aux; k++)
      up[un++] = m.op == INT80 ? sysRegs32[k] : sysRegs[k];
    dp[dn++] = RAX;
    if (m.op == SYSCALL) {
      dp[dn++] = RCX;
      dp[dn++] = R11;
    }
    break;
  }
  case SHL:
  case SHR:
  case SAR:
  case ROL:
  case ROR:
  case SHLD:
  case SHRD: up[un++] = RCX; break;
  case BLENDVPS:
  case BLENDVPD:
  case PBLENDVB:
    if (!(m.aux & X_VEX))
      up[un++] = XMM0;
    break;
  // sha256rnds2: xmm0; pcmp[ei]str[im]: the lengths of e, i's index, m's mask
  case VMACHX: {
    const u32 op = m.imm & 0xff;
    if (op == 0xcb)
      up[un++] = XMM0;
    else {
      if (!(op & 2)) {
        up[un++] = RAX;
        up[un++] = RDX;
      }
      dp[dn++] = op & 1 ? RCX : XMM0;
    }
    break;
  }
  case CQO:
    up[un++] = RAX;
    dp[dn++] = RDX;
    break;
  case IDIV:
  case DIV:
    up[un++] = RAX;
    up[un++] = RDX;
    dp[dn++] = RAX;
    dp[dn++] = RDX;
    break;
  case MULW:
  case IMULW:
    up[un++] = RAX;
    dp[dn++] = RAX;
    dp[dn++] = RDX;
    break;
  case MULX:
    up[un++] = RDX;
    break;
  case REPMOVSB:
  case REPMOVSW:
    up[un++] = RDI;
    up[un++] = RSI;
    up[un++] = RCX;
    dp[dn++] = RDI;
    dp[dn++] = RSI;
    dp[dn++] = RCX;
    break;
  case REPSTOSB:
  case REPSTOSW:
    up[un++] = RDI;
    up[un++] = RAX;
    up[un++] = RCX;
    dp[dn++] = RDI;
    dp[dn++] = RCX;
    break;
  case ATOMIC_RMW:
    up[un++] = RDI;
    up[un++] = RCX;
    if (!(m.aux & 0x10)) {
      dp[dn++] = RAX;
      dp[dn++] = RDX;
    }
    break;
  case ATOMIC_CAS:
    up[un++] = RDI;
    up[un++] = RAX;
    up[un++] = RCX;
    dp[dn++] = RAX;
    break;
  case WINPROBE:
    if (!m.imm) {
      up[un++] = RAX;
      up[un++] = RSP;
      dp[dn++] = RAX;
      dp[dn++] = RSP;
    } else if (!m32) {
      dp[dn++] = RAX;
    }
    break;
  // fnstsw ax
  case XCMP:
    if (!m.aux)
      dp[dn++] = RAX;
    break;
  case PUSH:
  case POP:
    up[un++] = RSP;
    dp[dn++] = RSP;
    break;
  // integer result k at bit 2k, float result k at bit 2k + 1
  case P_RET:
    if (m32) {
      for (u32 k = 0; k < countof(retRegs32); k++)
        if (m.aux >> k & 1)
          up[un++] = retRegs32[k];
      for (u32 k = 0; k < 3; k++)
        if (m.aux >> (8 + k) & 1)
          up[un++] = XMM0 + k;
      if (m.aux & RET_X87)
        up[un++] = FP0;
    } else {
      for (u32 k = 0; k < 16; k++)
        if (m.aux >> k & 1)
          up[un++] = k & 1 ? XMM0 + k / 2 : retRegOf(pe, k / 2);
      for (u32 k = 0; k < 2; k++)
        if (m.aux & RET_X87 << k)
          up[un++] = FP0 + k;
    }
    break;
  default: break;
  }
  if (m32 || longDouble == RF_X87) {
    // MMX instructions take the x87 registers: no x87 value lives across them
    if ((m.flags & MF_TGT) || m.op == EMMS || m.op == FEMMS)
      for (u32 r = 0; r < NFP; r++)
        dp[dn++] = FP0 + r;
    // x87 instructions share the MMX registers: no MMX value lives across them
    if (ext & (EXT_MMX | EXT_3DNOW))
      switch (m.op) {
      case XLD:
      case XST:
      case XOP:
      case XOPM:
      case XUN:
      case XCMP:
      case XCONST:
      case P_XMV:
      case XLDCW:
      case XSTCW:
        for (u32 r = 0; r < NMM; r++)
          dp[dn++] = MM0 + r;
        break;
      default: break;
      }
  }
  defs.n = dn;
  uses.n = un;
}

// EFLAGS as the scheduler's implicit resource; AVX-512 masks, transfers,
// state changes (vzeroupper, emms, the x87 control word) are barriers
// lea, add or sub of a constant at the full width (x86-64's 32-bit forms
// zero-extend)
bool X86::addImm(const MInst& m, u32& r, i64& k) {
  bool lea = m.op == LEA && !m.index && !(m.flags & (MF_FRAME | MF_INARG | MF_DATA | MF_PCREL)) && !m.sym;
  if ((!lea && m.op != ADDI && m.op != SUBI && m.op != INC && m.op != DEC) || m.r[0] != m.r[1] || m.aux > 1 || (m.aux && !m32))
    return false;
  r = m.r[0];
  k = m.op == SUBI ? -m.imm : m.op == INC ? 1
                          : m.op == DEC   ? -1
                                          : m.imm;
  return true;
}

bool X86::dispFits(const MInst& m, i64 d) { return !(m.flags & (MF_FRAME | MF_INARG | MF_DATA | MF_PCREL)) && !m.sym && fits32(d); }

void X86::schedInfo(const MInst& m, SchedInfo& s) {
  const u32 FLAGS = RES0;
  bool w32 = m32 || m.aux;
  auto mem = [&](u8 cls, bool ld, bool st, i8 base, u8 bytes) {
    s.cls = cls;
    s.load = ld;
    s.store = st;
    s.base = m.flags & MF_DATA ? -1 : base;
    s.bytes = bytes;
    if (s.base >= 0)
      s.addr |= 1 << s.base;
    if (m.indexed())
      s.addr |= 1 << m.index;
  };
  static const u8 xkBytes[] = {4, 8, 2, 4, 8, 10, 0, 0};
  if (applySched(m, s, row(m.op).sched, true)) {
    if ((m.aux & (X_MASK | X_KMASK)) && s.cls == OC_VALU)
      s.cls = OC_NONE;
    if (m.op == P_TLS && pic && object)
      s.defs.push(FLAGS);
  } else {
    switch (m.op) {
    case CRC32:
      if (m.msize)
        mem(OC_MUL, true, false, 2, m.aux);
      else
        s.cls = OC_MUL;
      break;
    case IMUL:
    case IMUL3:
    case MULW:
    case IMULW:
      s.cls = w32 ? OC_MUL : OC_MUL64;
      s.defs.push(FLAGS);
      break;
    case MULX:
      s.cls = w32 ? OC_MUL : OC_MUL64;
      break;
    case IDIV:
    case DIV:
      s.cls = w32 ? OC_DIV : OC_DIV64;
      s.defs.push(FLAGS);
      break;
    // i386 sources without a byte form extend by and or shifts (enc32)
    case MOVZX8R:
    case MOVSX8R:
      s.cls = OC_ALU;
      if (m32 && m.r[1] >= 4)
        s.defs.push(FLAGS);
      break;
    case LEA:
      s.cls = OC_ALU;
      s.addr = 2 | (m.index ? 1 << m.index : 0);
      break;
    case LD8U:
    case LD8S:
    case LD16U:
    case LD16S:
    case LD32U:
    case LD32S:
    case LD64: {
      static const u8 by[] = {1, 1, 2, 2, 4, 4, 8};
      mem(OC_LOAD, true, false, 1, m.op == LD64 && m32 ? 4 : by[m.op - LD8U]);
      break;
    }
    case ST8:
    case ST16:
    case ST32:
    case ST64: mem(OC_STORE, false, true, 0, m.op == ST64 && m32 ? 4 : 1 << (m.op - ST8)); break;
    case STI8:
    case STI16:
    case STI32:
    case STI64: mem(OC_STORE, false, true, 0, m.op == STI64 && m32 ? 4 : 1 << (m.op - STI8)); break;
    case LDF:
      mem(OC_FLOAD, true, false, 1, m.aux & FP_F16 ? 2 : m.aux & 1 ? 8
                                                                   : 4);
      break;
    case PREFETCH: mem(OC_LOAD, false, false, 0, 0); break;
    case MOVBE_LD: mem(OC_LOAD, true, false, 1, m.msize); break;
    case MOVBE_ST: mem(OC_STORE, false, true, 0, m.msize); break;
    case STF:
      mem(OC_STORE, false, true, 0, m.aux & FP_F16 ? 2 : m.aux & 1 ? 8
                                                                   : 4);
      break;
    case VFMADD:
      if (m.aux & X_MEM)
        mem(OC_FMUL, true, false, 3, m.aux & (X_VEX | X_EVEX) ? 0 : ((m.aux >> X_LANE & 3) == 1 ? 2 : m.aux & X_W ? 8
                                                                                                                  : 4));
      else
        s.cls = OC_FMUL;
      break;
    case BLENDVPS:
    case BLENDVPD:
    case PBLENDVB:
      s.cls = OC_VALU;
      if (!(m.aux & X_VEX))
        s.uses.push(XMM0);
      break;
    case VCVTPH2PS:
    case VCVTPS2PH:
      if (!m.msize)
        s.cls = OC_FADD;
      else if (m.op == VCVTPH2PS)
        mem(OC_FLOAD, true, false, 1, 0);
      else
        mem(OC_STORE, false, true, 0, 0);
      break;
    case CVTPS2PD:
      if (!(m.aux & X_MASK))
        mem(OC_FLOAD, true, false, 1, 0);
      break;
    case CVTPD2PS: s.cls = OC_FADD; break;
    case VPINSRW: mem(OC_FLOAD, true, false, 2, 2); break;
    case MOVDQU_LD:
    case PMOVX:
    case VSPLATL:
      if (!(m.aux & X_MASK))
        mem(OC_FLOAD, true, false, 1, 0);
      break;
    case VINSERTI128:
      if (m.msize)
        mem(OC_FLOAD, true, false, 2, 16);
      else
        s.cls = OC_FADD;
      break;
    case PSHUFBM: mem(OC_FLOAD, true, false, 2, 0); break;
    case MOVDQU_ST:
    case VPMOVT:
      if (!(m.aux & X_MASK))
        mem(OC_STORE, false, true, 0, 0);
      break;
    case ADDM:
    case SUBM:
    case ANDM:
    case ORM:
    case XORM:
      mem(OC_ALU, true, false, 2, w32 ? 4 : 8);
      s.defs.push(FLAGS);
      break;
    case IMULM:
      mem(w32 ? OC_MUL : OC_MUL64, true, false, 2, w32 ? 4 : 8);
      s.defs.push(FLAGS);
      break;
    case ADCM:
    case SBBM:
      mem(OC_ALU, true, false, 2, w32 ? 4 : 8);
      s.uses.push(FLAGS);
      s.defs.push(FLAGS);
      break;
    case FADDM:
    case FSUBM:
    case FMINM:
    case FMAXM:
      mem(OC_FADD, true, false, 2, m.aux & FP_F16 ? 2 : m.aux & 1 ? 8
                                                                  : 4);
      break;
    case FMULM:
      mem(OC_FMUL, true, false, 2, m.aux & FP_F16 ? 2 : m.aux & 1 ? 8
                                                                  : 4);
      break;
    case FDIVM:
      mem(OC_FDIV, true, false, 2, m.aux & FP_F16 ? 2 : m.aux & 1 ? 8
                                                                  : 4);
      break;
    case CMOVCCM:
      mem(OC_ALU, true, false, 2, m.aux & 1 || m32 ? 4 : 8);
      s.uses.push(FLAGS);
      break;
    case CMPM:
      mem(OC_ALU, true, false, 1, w32 ? 4 : 8);
      s.defs.push(FLAGS);
      break;
    case UCOMIM:
      mem(OC_FADD, true, false, 1, m.aux & FP_F16 ? 2 : m.aux & 1 ? 8
                                                                  : 4);
      s.defs.push(FLAGS);
      break;
    case FSQRTM:
      mem(OC_FDIV, true, false, 1, m.aux & FP_F16 ? 2 : m.aux & 1 ? 8
                                                                  : 4);
      break;
    case VCVTUSI2FM:
    case CVTSI2FM: mem(OC_FADD, true, false, 1, m.aux & 2 || m32 ? 4 : 8); break;
    case CVTF2FM:
      mem(OC_FADD, true, false, 1, m.aux & FP_F16 ? ((m.aux & 3) == 1 ? 4 : (m.aux & 3) == 3 ? 8
                                                                                             : 2)
                                   : m.aux & 1    ? 8
                                                  : 4);
      break;
    case VCVTTF2USIM:
    case CVTTF2SIM:
      mem(OC_FADD, true, false, 1, m.aux & FP_F16 ? 2 : m.aux & 1 ? 8
                                                                  : 4);
      break;
    case CMPMR:
    case CMPMI:
    case TESTMI:
      mem(OC_ALU, true, false, 0, m.msize);
      s.defs.push(FLAGS);
      break;
    case ADDMR:
    case SUBMR:
    case ANDMR:
    case ORMR:
    case XORMR:
    case ADDMI:
    case SUBMI:
    case ANDMI:
    case ORMI:
    case XORMI:
      mem(OC_ALU, true, true, 0, m.msize);
      s.defs.push(FLAGS);
      break;
    case ADCMR:
    case SBBMR:
    case ADCMI:
    case SBBMI:
      mem(OC_ALU, true, true, 0, m.msize);
      s.uses.push(FLAGS);
      s.defs.push(FLAGS);
      break;
    // i386: x87 operations on virtual registers (the stackifier comes later)
    case XLD: mem(OC_FLOAD, true, false, 1, xkBytes[m.aux & 7]); break;
    case XST: mem(OC_FSTORE, false, true, 0, xkBytes[m.aux & 7]); break;
    case XOP:
      s.cls = (m.aux & 3) == XA_MUL ? OC_FMUL : (m.aux & 3) == XA_DIV ? OC_FDIV
                                                                      : OC_FADD;
      break;
    case XOPM:
      mem((m.aux & 3) == XA_MUL ? OC_FMUL : (m.aux & 3) == XA_DIV ? OC_FDIV
                                                                  : OC_FADD,
          true, false, 2, xkBytes[m.aux >> 4 & 7]);
      break;
    case XUN: s.cls = m.aux == XU_SQRT ? OC_FDIV : OC_FADD; break;
    case XCONST:
    case P_XMV: s.cls = OC_FLOAD; break;
    case PCBASE: s.cls = OC_LOAD; break;
    case XCMP:
      s.cls = OC_FADD;
      if (m.aux)
        s.defs.push(FLAGS);
      break;
    case AHOP:
      s.cls = OC_ALU;
      s.defs.push(FLAGS);
      break;
    default: break;
    }
  }
  // a vector operation reading a spill slot
  if (vecFold(m.op) && (m.aux & X_MEM))
    mem(s.cls, true, false, 2, 0);
}

// immediates, addresses, float constants from integer registers or the
// pool; x87 arithmetic of registers (a product's operand scaled by 2^-15360)
bool X86::invariant(const MInst& m) {
  return row(m.op).flags & OF_INV || (m.op == LEA && ((m.flags & MF_FRAME) || m.index)) || ((m.op == LDF || (m32 && m.op == XLD)) && (m.aux & XK_POOL)) ||
         (m.op == MOVDQU_LD && (m.flags & MF_DATA) && (m.aux & X_POOL));
}

SpillForm X86::spillForm(u32 reg, u8 cls) {
  switch (cls) {
  case RC_FP: return {LDF, STF, RSP, !m32 || (ext & EXT_SSE2)};
  case RC_X87: return {XLD, XST, RSP, XK_F80};
  // MMX moves clobber the x87 registers too
  case RC_VEC: return {MOVDQU_LD, MOVDQU_ST, RSP, vecAux(), 0, (u16)((m32 || longDouble == RF_X87) && (vecAux() & X_MMX) ? (u32)MF_TGT : 0u)};
  default: return {LD64, ST64, RSP};
  }
}

u32 X86::vecAux() const {
  if (ext & (EXT_MMX | EXT_3DNOW))
    return X_MMX;
  if (ext & EXT_AVX512)
    return X_EVEX | 3u << X_LANE;
  // VEX.256 where a spill slot is that wide (spillSize), else VEX.128: AVX
  // without AVX2 has 256 bits only for float vectors, and not on every CPU
  return ext & (EXT_AVX | EXT_AVX2) ? (vec.maxBytes() > 16 ? (u32)X_VEX : X_VEX | X_V128) : 0u;
}

static bool vecCommutOp(u16 op) {
  switch (op) {
  case PADDB:
  case PADDW:
  case PADDD:
  case PADDQ:
  case PADDUSB:
  case PADDUSW:
  case PAVGB:
  case PAVGW:
  case PMINUB:
  case PMAXUB:
  case PMINSW:
  case PMAXSW:
  case PAND:
  case POR:
  case PXOR:
  case PMULLW:
  case PMULHW:
  case PMULHUW:
  case PMULHRSW:
  case PCMPEQD:
  case ADDPS:
  case MULPS:
  case ADDPD:
  case MULPD:
  case ADDPH:
  case MULPH:
  case PMINSB:
  case PMINSD:
  case PMINUW:
  case PMINUD:
  case PMAXSB:
  case PMAXSD:
  case PMAXUW:
  case PMAXUD:
  case PMADDWD: return true;
  default: return false;
  }
}

// the memory operand forms of the ALU, compare and scalar SSE operations;
// read-modify-write where the def fills the whole slot (no 32-bit form on x86-64)
bool X86::foldSpill(const MFunc& f, MInst& m, u32 j, u32 slot) {
  // an operation kept for its flags (a carry chain) sets them from memory too
  bool chain = m.op == ADC || m.op == SBB || m.op == ADCI || m.op == SBBI;
  u32 vol = chain || (m.op >= ADD && m.op <= IMUL) || (m.op >= ADDI && m.op <= XORI) ? m.flags & MF_VOL : 0;
  if ((m.flags & ~vol) || m.index)
    return false;
  if (m.op == VFMADD) {
    if (m.nu != 3 || (m.aux & (X_MASK | X_MEM)))
      return false;
    if (j == 2) {
      if (m.aux & X_FMA213)
        return false;
      m.r[2] = m.r[3];
    } else if (j != 3)
      return false;
    m.r[3] = RSP;
    m.aux |= X_MEM;
    m.flags = MF_FRAME;
    m.sym = slot;
    m.imm = 0;
    return true;
  }
  // vector operations d = a op s: s from the slot (whole vectors; 16-byte
  // slots hold legacy SSE's aligned operands), not SSE without SSE2's ps forms
  if (vecFold(m.op)) {
    if (m.nu != 2 || !isVreg(m.r[j]) || f.vregClass(m.r[j]) != RC_VEC ||
        (m.aux & (X_MASK | X_KMASK | X_MEM)) || (m32 && !(ext & EXT_SSE2) && !(m.aux & X_MMX)))
      return false;
    if (j == 1) {
      if (!(m.aux & (X_VEX | X_EVEX)) || !vecCommutOp(m.op))
        return false;
      m.r[1] = m.r[2];
    } else if (j != 2)
      return false;
    m.r[2] = RSP;
    m.aux |= X_MEM;
    m.flags = MF_FRAME;
    m.sym = slot;
    m.imm = 0;
    return true;
  }
  bool full = m32 || !m.aux;
  u8 msize = full && !m32 ? 8 : 4;
  MInst x;
  x.flags = MF_FRAME | vol;
  x.sym = slot;
  switch (m.op) {
  case ADD:
  case SUB:
  case AND:
  case OR:
  case XOR:
  case IMUL:
  case ADC:
  case SBB:
    if (m.nu != 2 || m.r[0] != m.r[1] || m.aux > 1)
      return false;
    if (j == 2) {
      x.op = m.op == ADC ? (u16)ADCM : m.op == SBB ? (u16)SBBM
                                                   : (u16)(ADDM + (m.op - ADD));
      x.nd = 1;
      x.nu = 2;
      x.r[0] = x.r[1] = m.r[0];
      x.r[2] = RSP;
      x.aux = m.aux;
    } else if (m.op != IMUL && full) {
      static const u16 rmw[] = {ADDMR, SUBMR, ANDMR, ORMR, XORMR};
      x.op = m.op == ADC ? (u16)ADCMR : m.op == SBB ? (u16)SBBMR
                                                    : rmw[m.op - ADD];
      x.nu = 2;
      x.r[0] = RSP;
      x.r[1] = m.r[2];
      x.msize = msize;
    } else
      return false;
    break;
  case ADDI:
  case SUBI:
  case ANDI:
  case ORI:
  case XORI:
  case ADCI:
  case SBBI:
    if (m.nu != 1 || !full || m.aux > 1 || (m.aux == 1 && msize > 4) || !fits32(m.imm))
      return false;
    x.op = m.op == ADCI ? (u16)ADCMI : m.op == SBBI ? (u16)SBBMI
                                                    : (u16)(ADDMI + (m.op - ADDI));
    x.nu = 1;
    x.r[0] = RSP;
    x.aux = (u32)m.imm;
    x.msize = msize;
    break;
  case CMP:
    x.nu = 2;
    x.op = j == 1 ? CMPM : CMPMR;
    x.r[0] = j == 1 ? m.r[0] : RSP;
    x.r[1] = j == 1 ? RSP : m.r[1];
    x.aux = j == 1 ? m.aux : 0;
    x.msize = j == 1 ? 0 : m.aux ? 4
                                 : msize;
    break;
  // test a, a and cmp [m], 0 set the same flags
  case CMPI:
  case TEST:
  case TESTI:
    if (m.nu != 1 || !fits32(m.imm))
      return false;
    x.op = m.op == TESTI ? TESTMI : CMPMI;
    x.nu = 1;
    x.r[0] = RSP;
    x.aux = m.op == TEST ? 0 : (u32)m.imm;
    x.msize = m.aux ? 4 : msize;
    break;
  case FADD:
  case FSUB:
  case FMUL:
  case FDIV:
  case FMIN:
  case FMAX: {
    static const u16 fm[] = {FADDM, FSUBM, FMULM, FDIVM, 0, 0, 0, 0, FMINM, FMAXM};
    static_assert(countof(fm) == FMAX - FADD + 1);
    bool vex = ext & (EXT_AVX | EXT_AVX2 | EXT_AVX512);
    if (m.nu != 2 || m.aux > 1)
      return false;
    u32 reg = m.r[1];
    if (j == 1) {
      if (!vex || (m.op != FADD && m.op != FMUL))
        return false;
      reg = m.r[2];
    } else if (j != 2 || (!vex && m.r[0] != m.r[1]))
      return false;
    x.op = fm[m.op - FADD];
    x.nd = 1;
    x.nu = 2;
    x.r[0] = m.r[0];
    x.r[1] = reg;
    x.r[2] = RSP;
    x.aux = m.aux;
    break;
  }
  case CMOVCC:
    if (m.nu != 2 || j != 2 || m.r[0] != m.r[1] || m.aux > 1)
      return false;
    x.op = CMOVCCM;
    x.nd = 1;
    x.nu = 2;
    x.r[0] = x.r[1] = m.r[0];
    x.r[2] = RSP;
    x.aux = (u32)m.imm << 1 | m.aux;
    break;
  case UCOMI:
    if (j != 1 || m.aux > 1)
      return false;
    x.op = UCOMIM;
    x.nu = 2;
    x.r[0] = m.r[0];
    x.r[1] = RSP;
    x.aux = m.aux;
    break;
  default: return false;
  }
  x.line = m.line;
  x.file = m.file;
  x.site = m.site;
  m = x;
  return true;
}

bool X86::reloadCopy(u32 d, u32 s, MInst& m) {
  if (m.op == LD64) {
    if (ri.cls[d] != RC_INT || ri.cls[s] != RC_INT)
      return false;
    setI(m, P_MV, d, s, 0);
    return true;
  }
  if (m.op == LDF) {
    if (ri.cls[d] != RC_FP || ri.cls[s] != RC_FP)
      return false;
    setI(m, P_FMV, d, s, 0);
    return true;
  }
  if (m.op == MOVDQU_LD) {
    u32 aux = vecAux();
    bool mm = aux & X_MMX;
    auto ok = [&](u32 r) { return mm ? isMM(r) : (!isMM(r) && (ri.cls[r] == RC_FP || ri.cls[r] == RC_VEC)); };
    if (!ok(d) || !ok(s))
      return false;
    setI(m, MOVDQA, d, s, 0);
    m.aux = aux;
    if ((m32 || longDouble == RF_X87) && mm)
      m.flags = MF_TGT;
    return true;
  }
  return false;
}

bool X86::fullCopy(const MInst& m) {
  return !m.imm && m.op == MOVDQA && (m.aux & ~(u32)X_FLT) == vecAux();
}

// vector units beyond the SSE2 baseline: SSSE3 (pshufb splats), SSE4.1
// (pmulld, pcmpeqq, ptest), AVX (those in VEX.128 three-operand forms),
// AVX2 (256 bits, broadcasts), MMX (64 bits in mm registers) and 3DNow!
// (MMX with f32 pairs, no division)
bool X86::enableExt(ExtQuery q) {
  // BMI1 (andn, blsr, blsi, blsmsk, tzcnt), BMI2 (bzhi, shlx, shrx, sarx, rorx),
  // LZCNT (ABM), POPCNT, MOVBE and PCLMULQDQ beside the vector units, all in "all"
  static constexpr ExtEntry scExts[] = {
      {"bmi", EXT_BMI, 0},
      {"bmi1", EXT_BMI, 0},
      {"bmi2", EXT_BMI2, 0},
      {"lzcnt", EXT_LZCNT, 0},
      {"popcnt", EXT_POPCNT, 0},
      {"movbe", EXT_MOVBE, 0},
      {"erms", EXT_ERMS, 0},
      {"fsrm", EXT_FSRM | EXT_ERMS, 0},
      {"aes", EXT_AES, 0},
      {"sha", EXT_SHA, 0},
      {"pclmul", EXT_PCLMUL, 0},
  };
  bool sc = enableExtTable(q, scExts, countof(scExts));
  auto syncFeatures = [&] {
    if (ext & (EXT_POPCNT | EXT_SSE42))
      features |= FT_POPCNT;
    else
      features &= ~FT_POPCNT;
    if (!m32 && (ext & EXT_PCLMUL))
      features |= FT_CLMUL;
    else
      features &= ~FT_CLMUL;
    if (ext & EXT_LZCNT)
      features &= ~FT_CLZNZ;
    else
      features |= FT_CLZNZ;
    if (ext & EXT_ERMS)
      features |= FT_ERMS;
    else
      features &= ~FT_ERMS;
    if (ext & EXT_FSRM)
      features |= FT_FSRM;
    else
      features &= ~FT_FSRM;
    if (!m32) {
      bool mm = (ext & (EXT_MMX | EXT_3DNOW)) != 0;
      vec.clmul = !mm && ((ext & EXT_VPCLMULQDQ) || (vec.bytes == 16 && (ext & EXT_PCLMUL))) ? 8 : 0;
      vec.bitops = !mm && (ext & EXT_AVX512) && (ext & (EXT_AVX512VPOPCNTDQ | EXT_AVX512BITALG));
      vec.dot4 = !mm && ((ext & EXT_AVX512) ? (ext & EXT_AVX512VNNI) : (ext & EXT_AVXVNNI)) ? VecUnit::U8S8 : VecUnit::NONE;
      if (!mm && (ext & EXT_AVX512FP16)) {
        features |= FT_F16 | FT_F16CVT;
        halfFromDouble = true;
        vec.caps[6] = VC_FLOAT | VC_FSQRT | VC_FMA | VC_FMIN | VC_RED | VC_LOGIC | VC_CMP | VC_LT;
      } else {
        features &= ~FT_F16;
        vec.caps[6] = 0;
      }
    }
  };
  if (sc && q.name != "all") {
    syncFeatures();
    return true;
  }
  bool pf = q.match("prefetch");
  if (!pf && !(m32 ? enableExt32(q) : enableExt64(q)))
    return false;
  prefetch |= q.name == "all" || pf;
  hasEarlyDef = (ext & EXT_AVX512) != 0;
  syncFeatures();
  // the -O3 prefetching: SSE's prefetcht0 (x86-64's baseline), 3DNow!'s
  // prefetch and prefetchw
  features &= ~(FT_PREFETCH | FT_PREFETCH_OP);
  if (!m32 || (ext & (EXT_SSE | EXT_3DNOW)))
    features |= FT_PREFETCH_OP | (prefetch ? (u64)FT_PREFETCH : 0ull);
  // the vectors' spill scratch: mm6 and mm7 or the floats' xmm pair
  bool mm = ext & (EXT_MMX | EXT_3DNOW);
  for (u32 k = 0; k < countof(ri.scratch[RC_VEC]); k++)
    ri.scratch[RC_VEC][k] = mm ? MM0 + 6 + k : ri.scratch[RC_FP][k];
  return true;
}

bool X86::enableExt64(ExtQuery q) {
  struct Profile {
    const char* name;
    u32 extAdd;
    u8 bytes, regs;
    bool partial, slp, f16, permPart, isMmx;
    u64 featAdd;
  };
  static constexpr Profile profs[] = {
      {"ssse3", EXT_SSSE3, 0, 0, false, false, false, true, false, 0},
      {"sse4.1", EXT_SSSE3 | EXT_SSE41, 0, 0, false, false, false, true, false, FT_FROUND | FT_FSELECT},
      {"sse4.2", EXT_SSSE3 | EXT_SSE41 | EXT_SSE42, 0, 0, false, false, false, true, false, FT_FROUND | FT_FSELECT | FT_CRC32C},
      {"avx", EXT_SSSE3 | EXT_SSE41 | EXT_SSE42 | EXT_AVX | EXT_PCLMUL, 0, 0, false, false, false, true, false, FT_FROUND | FT_FSELECT | FT_CRC32C},
      {"avx2", EXT_AVX2 | EXT_AVX | EXT_SSE42 | EXT_SSE41 | EXT_SSSE3 | EXT_BMI | EXT_PCLMUL, 32, 16, false, false, true, true, false, FT_FMA | FT_FROUND | FT_CRC32C | FT_FSELECT},
      {"avx512", EXT_AVX512 | EXT_SSE42 | EXT_BMI | EXT_PCLMUL, 64, 32, true, true, true, false, false, FT_FMA | FT_FROUND | FT_CRC32C | FT_FSELECT | FT_UITOF | FT_UFTOI},
      {"all", EXT_AVX512 | EXT_SSE42 | EXT_BMI | EXT_PCLMUL, 64, 32, true, true, true, false, false, FT_FMA | FT_FROUND | FT_CRC32C | FT_FSELECT | FT_UITOF | FT_UFTOI},
      {"mmx", EXT_MMX, 8, 8, false, false, false, false, true, 0},
      {"3dnow", EXT_3DNOW, 8, 8, false, false, false, false, true, 0},
      {"3dnowext", EXT_3DNOW | EXT_3DNOWEXT, 8, 8, false, false, false, false, true, 0},
  };
  // FMA3 (with AVX, keeping 16-byte 4-lane vector width):
  if (q.match("fma")) {
    if (!(ext & (EXT_AVX | EXT_AVX2 | EXT_AVX512)) && !enableExt({"avx"}))
      return false;
    if (!(features & FT_FMA)) {
      features |= FT_FMA;
      vec.caps[4] |= VC_FMA;
      vec.caps[5] |= VC_FMA;
    }
    return true;
  }
  // FMA4 (with AVX): the fused multiply-adds of AMD's Family 15h, in place
  // of FMA3 where the unit has none
  if (q.match("fma4")) {
    if (!(ext & (EXT_AVX | EXT_AVX2 | EXT_AVX512)) && !enableExt({"avx"}))
      return false;
    if (!(features & FT_FMA)) {
      ext |= EXT_FMA4;
      features |= FT_FMA;
      vec.caps[4] |= VC_FMA;
      vec.caps[5] |= VC_FMA;
    }
    return true;
  }
  if (q.match("f16c")) {
    features |= FT_F16CVT;
    halfFromDouble = false;
    vec.caps[4] |= VC_HALF;
    return ext & (EXT_AVX | EXT_AVX2 | EXT_AVX512) ? true : enableExt({"avx"});
  }
  if (q.match("avx512vnni")) {
    ext |= EXT_AVX512VNNI;
    q.name = "avx512";
  }
  if (q.match("avx512vpopcntdq")) {
    ext |= EXT_AVX512VPOPCNTDQ;
    q.name = "avx512";
  }
  if (q.match("avx512bitalg")) {
    ext |= EXT_AVX512BITALG;
    q.name = "avx512";
  }
  if (q.match("avx512fp16")) {
    ext |= EXT_AVX512FP16;
    q.name = "avx512";
  }
  if (q.match("vpclmulqdq")) {
    ext |= EXT_VPCLMULQDQ | EXT_PCLMUL;
    if (ext & (EXT_AVX2 | EXT_AVX512))
      return true;
    q.name = "avx2";
  }
  if (q.match("avxvnni")) {
    ext |= EXT_AVXVNNI;
    if (ext & (EXT_AVX | EXT_AVX2 | EXT_AVX512))
      return true;
    q.name = "avx2";
  }
  const Profile* p = nullptr;
  for (const Profile& e : profs)
    if (q.match(e.name)) {
      p = &e;
      break;
    }
  if (!p)
    return false;
  // an extension the wider unit in use has changes nothing
  if (!p->isMmx && vec.bytes > (p->bytes ? p->bytes : 16u))
    return true;
  // MMX in place of another unit and the reverse: nothing of the former stays
  if (p->isMmx || (ext & (EXT_MMX | EXT_3DNOW)))
    sse2Unit();
  if (p->f16) {
    features |= FT_F16CVT;
    halfFromDouble = false;
    vec.caps[4] |= VC_HALF;
  }
  vec.avg = !p->isMmx;
  vec.bswap = !p->isMmx;
  vec.mulhi = p->isMmx ? 0 : 2 | 4;
  vec.mulhs = p->bytes == 64 || (p->extAdd & EXT_SSE41) ? 2 | 4 : 2;
  vec.mulhrs = p->bytes == 64 || (p->extAdd & EXT_SSSE3) ? VecUnit::WRAPS : VecUnit::NO_ROUND;
  vec.accw = p->isMmx ? 0 : 8;
  vec.sad = vec.dotw = !p->isMmx;
  if (p->isMmx) {
    ext = (ext & (EXT_SCALAR | EXT_PCLMUL)) | p->extAdd;
    features &= ~(FT_FROUND | FT_CRC32C | FT_FSELECT | FT_FMA | FT_F16 | FT_F16CVT | FT_UITOF | FT_UFTOI);
    halfFromDouble = true;
    if (longDouble == RF_X87)
      impOpBits = nullptr;
    vec.bytes = 8;
    vec.fpBytes = 0;
    vec.lanes = 0;
    vec.reverse = vec.widen = false;
    vec.regs = 8;
    vec.caps[0] = VC_ADD | VC_LOGIC | VC_USAT;
    vec.caps[1] = VC_INT | VC_MUL | VC_USAT;
    vec.caps[2] = VC_INT;
    vec.caps[3] = VC_ADD | VC_LOGIC | VC_SHL | VC_SHRL;
    vec.caps[4] = q.name == "mmx" ? 0 : (u32)VC_3DNOW;
    vec.caps[5] = 0;
    vec.cvtBits = q.name == "mmx" ? 0 : CVT_3DNOW;
    vec.perm = 0;
    vec.slp = vec.casts = vec.halves = false;
    vec.earlyUnroll = false;
    vec.fround[0] = vec.fround[1] = 0;
    vec.entry = 0;
    return true;
  }
  const u32 keepVec = EXT_AVX512VNNI | EXT_AVX512VPOPCNTDQ | EXT_AVX512BITALG | EXT_VPCLMULQDQ | EXT_AVXVNNI | EXT_AVX512FP16;
  vec.perm = 16;
  vec.permPart = p->permPart;
  vec.permMem = p->permPart;
  features |= p->featAdd;
  // SSE4.1 roundps/roundpd and AVX-512 vrndscaleps/vrndscalepd: all modes but halves away from zero
  vec.fround[0] = vec.fround[1] = (features & FT_FROUND) ? 0x17 : 0;
  if (!p->bytes) {
    ext = (ext & (EXT_SCALAR | EXT_PCLMUL | EXT_SSSE3 | EXT_SSE41 | EXT_SSE42 | EXT_AVX | EXT_FMA4 | keepVec)) | p->extAdd;
    for (u32 k = 0; k < 3; k++)
      vec.caps[k] |= VC_ABS;
    vec.caps[1] |= VC_DOTB;
    if (ext & EXT_SSE41) {
      vec.widen = false;  // pmovzx loads
      vec.caps[0] |= VC_SMIN;
      vec.caps[1] |= VC_UMIN;
      vec.caps[2] |= VC_SMIN | VC_UMIN;
    }
    vec.fpBytes = (ext & EXT_AVX) && !(ext & EXT_AVX2) ? 32 : 0;
    vec.splatLane = !(ext & EXT_AVX);  // vbroadcastss loads
    if (ext & EXT_AVX)
      for (u32 r = XMM0; r < XMM0 + 16; r++)
        ri.localRegs.clr(r);
    return true;
  }
  ext = (ext & (EXT_SCALAR | keepVec)) | p->extAdd;
  if (ext & (EXT_AVX | EXT_AVX2 | EXT_AVX512))
    for (u32 r = XMM0; r < XMM0 + 16; r++)
      ri.localRegs.clr(r);
  vec.bytes = p->bytes;
  vec.lanes = 32;
  vec.splatLane = false;
  vec.fpBytes = 0;
  vec.widen = false;
  vec.entry = 0;
  vec.regs = p->regs;
  vec.shiftVar[0] = p->bytes == 64 ? 2 | 4 | 8 : 4 | 8;
  vec.shiftVar[1] = p->bytes == 64 ? 2 | 4 | 8 : 4;
  vec.caps[4] = (vec.caps[4] & VC_HALF) | VC_FTOI | VC_CVT | VC_FLOAT | VC_FSQRT | VC_FMIN | VC_LOGIC | VC_CMP | VC_LT | VC_FMA | VC_RED;
  vec.caps[5] = VC_FLOAT | VC_FSQRT | VC_FMIN | VC_LOGIC | VC_CMP | VC_LT | VC_FMA | VC_RED | VC_HALF;
  if (p->bytes == 64) {
    // short scans by ymm: a k register's mask costs latency, zmm loads split lines
    vec.entry = 32;
    vec.partial = true;
    vec.packSat = false;
    vec.slp = true;
    vec.caps[0] = VC_ADD | VC_LOGIC | VC_CMP | VC_LT | VC_LTU | VC_USAT | VC_ABS | VC_SMIN | VC_UMIN | VC_RED | VC_NARROW;
    vec.caps[1] = VC_INT | VC_MUL | VC_CMP | VC_WIDEN | VC_LT | VC_LTU | VC_USAT | VC_ABS | VC_SMIN | VC_UMIN | VC_RED | VC_DOTB | VC_NARROW;
    vec.caps[2] = vec.caps[3] =
        VC_INT | VC_MUL | VC_ROT | VC_CMP | VC_WIDEN | VC_LT | VC_LTU | VC_ABS | VC_SMIN | VC_UMIN | VC_RED;
    vec.caps[2] |= VC_NARROW | VC_DOTB;
  } else {
    vec.caps[1] &= ~VC_EXTRACT;
    vec.caps[3] &= ~VC_EXTRACT;
    for (u32 k = 0; k < 3; k++)
      vec.caps[k] = (vec.caps[k] & ~VC_NARROW) | VC_ABS | VC_SMIN | VC_UMIN;
    vec.caps[1] |= VC_DOTB;
    vec.caps[2] |= VC_DOTB;
    vec.caps[3] |= VC_LT;
  }
  return true;
}

MInst X86::addIndex(u32 d, u32 base, u32 index, u32 shift) {
  MInst m = mLd(LEA, d, base, 0);
  m.nu = 2;
  m.r[2] = index;
  m.base = 1;
  m.index = 2;
  m.shift = (u8)shift;
  return m;
}

bool X86::isCopy(const MInst& m, u32& d, u32& s) {
  if (m.op != P_MV && m.op != P_FMV && m.op != MOVDQA && m.op != P_XMV)
    return false;
  d = m.r[0];
  s = m.r[1];
  return true;
}

void X86::initFlagsCache() {
  SchedInfo s;
  for (u32 op = 0; op < OP_COUNT; op++) {
    switch (op) {
    case P_CALL:
    case P_CALLR:
    case P_TAIL:
    case SYSCALL:
    case WINCALL:
    case INT80:
    case KORTESTQ:
    case WINPROBE:
    case MFENCE:
    case ATOMIC_RMW:
    case ATOMIC_CAS: flagsCache[op] = 2; continue;
    default: break;
    }
    MInst probe{};
    probe.op = (u16)op;
    s.uses.clear();
    s.defs.clear();
    schedInfo(probe, s);
    u8 a = 0;
    for (u32 r : s.uses)
      if (r == RES0)
        a |= 1;
    for (u32 r : s.defs)
      if (r == RES0)
        a |= 2;
    flagsCache[op] = a;
  }
}

// the flags as m reads (1) or writes/clobbers (2) them, 0 neither
RIVR_NOINLINE u8 X86::flagsRW(const MInst& m) {
  if ((m.flags & MF_DBG) || m.op == OP_TABLE)
    return 0;
  if (m.op == OP_ASM)
    return 2;
  if (m.op == P_TLS)
    return pic && object ? 2 : 0;
  if (m.op == MOVZX8R || m.op == MOVSX8R)
    return m32 && m.r[1] >= 4 ? 2 : 0;
  if (m.op == XCMP)
    return m.aux ? 2 : 0;
  // the i386 operations too (AHOP tests ah after fnstsw)
  if (m.op >= OP_COUNT)
    return 0;
  return flagsCache[m.op];
}

// test r, r goes where an earlier ALU instruction in the block set ZF and SF
// for r at the same width and no user needs the OF or CF arithmetic may set
bool X86::optCompare(MFunc& f, const Vec<u64>& in) {
  struct Fold : CmpFold {
    X86& T;
    Fold(X86& t, const Vec<u64>& in) : T(t) {
      liveIn = &in;
      setsAlways = true;
    }
    static bool hasCc(const MInst& u) { return u.op == JCC || u.op == CMOVCC || u.op == CMOVCCM || u.op == SETCC; }
    static u8 getCc(const MInst& u) { return u.op == CMOVCCM ? (u8)(u.aux >> 1) : (u8)u.imm; }
    int flagsRW(const MInst& u) override { return T.flagsRW(u); }
    bool swapUse(MInst& u, bool set) override {
      i32 cc = hasCc(u) ? swappedCc(getCc(u)) : -1;
      if (set) {
        if (u.op == CMOVCCM)
          u.aux = (u32)cc << 1 | (u.aux & 1);
        else
          u.imm = cc;
      }
      return cc >= 0;
    }
    u8 condUse(const MInst& u) override {
      if (!hasCc(u))
        return CU_OTHER;
      switch (getCc(u)) {
      case CE:
      case CNE:
      case CS:
      case CNS: return CU_EQNE;
      case CL:
      case CGE:
      case CLE:
      case CG: return CU_SIGNED;
      default: return CU_OTHER;
      }
    }
    bool isCmp(const MBlock& mb, u32 k, u32& a, u32& b) override {
      const MInst& m = mb.insts[k];
      if (m.op != CMP && m.op != CMPI && (m.op != TEST || m.nu != 1))
        return false;
      a = m.r[0];
      if (m.op == CMP)
        b = m.r[1];
      return true;
    }
    bool isBarrier(u16) override { return false; }
    int tryFold(MBlock& mb, const Vec<u8>&, u32 j, u32 k, bool defsFlags) override {
      const MInst &p = mb.insts[j], &m = mb.insts[k];
      if (m.op != TEST)
        return -1;
      bool m32 = T.m32, w32 = m32 || m.aux;
      bool logic = p.op == AND || p.op == OR || p.op == XOR || p.op == ANDI || p.op == ORI || p.op == XORI ||
                   p.op == ANDM || p.op == ORM || p.op == XORM || p.op == ANDN || p.op == BLSR || p.op == BLSI;
      bool shift = (p.op == SHLI || p.op == SHRI || p.op == SARI) && (p.imm & (w32 ? 31 : 63)) != 0;
      bool arith = p.op == ADD || p.op == SUB || p.op == ADDI || p.op == SUBI || p.op == ADDM || p.op == SUBM ||
                   p.op == NEG || p.op == INC || p.op == DEC || p.op == ADC || p.op == SBB || p.op == ADCI ||
                   p.op == SBBI || shift;
      if ((logic || arith) && p.nd == 1 && p.r[0] == r0 && p.aux <= 1 && (m32 || (p.aux != 0) == w32))
        return (logic ? allSignedOrEq : allEqNe) ? 1 : -1;
      if (defsFlags)
        return -1;
      if (p.op == P_MV && p.r[0] == r0 && (m32 || !p.aux || w32))
        r0 = p.r[1];
      return 0;
    }
  } cf(*this, in);
  return foldCmpZero(*this, f, RES0, cf);
}

// whether register r was last written in b before instruction k by an
// operation other than lea (an ALU operation or a load)
bool X86::fromAlu(const MFunc& f, const MBlock& b, u32 k, u32 r) {
  Vec<u32> uses, defs;
  bool clob;
  for (u32 j = k; j-- > 0;) {
    const MInst& p = b.insts[j];
    if (p.flags & MF_DBG)
      continue;
    uses.clear();
    defs.clear();
    instOperands(*this, f, p, uses, defs, clob);
    for (u32 x : defs)
      if (x == r)
        return p.op != LEA;
  }
  return false;
}

// the blocks the flags are live into: that read them before any write
void X86::flagsLive(const MFunc& f, Vec<u64>& in) {
  Vec<u64> read, write;
  read.assign(f.blocks.n, 0);
  write.assign(f.blocks.n, 0);
  for (u32 b = 0; b < f.blocks.n; b++)
    for (const MInst& m : f.blocks[b].insts)
      if (u8 a = flagsRW(m)) {
        read[b] = a & 1;
        write[b] = 1;
        break;
      }
  solveLiveness(f, 1, read, write, in);
}

// lea d, [d + imm] and [d + x] are add (sub; inc and dec where the model
// takes them) where the flags are dead: never longer, and an ALU operation
// whose inputs are no addresses (AGI: i486, Pentium); on the Atom only where
// an ALU operation or a load in the block feeds it
static bool writesZext32(const MInst& m, u16 zext32) {
  switch (m.op) {
  case LD8U:
  case LD16U:
  case LD32U:
  case MOVZX8R:
  case MOVZX16R:
  case MOV32R:
    return true;
  case MOVRI:
    return !(m.flags & (MF_DATA | MF_PCREL)) && !m.sym && ((u64)m.imm >> 32) == 0;
  case P_MV:
    return m.aux == 1 || (m.aux == 0 && m.nu >= 1 && m.r[1] < 16 && (zext32 & (1u << m.r[1])));
  case ADD:
  case OR:
  case ADDI:
  case SUB:
  case AND:
  case XOR:
  case IMUL:
  case SUBI:
  case ANDI:
  case ORI:
  case XORI:
  case IMUL3:
  case NEG:
  case NOT:
  case BSWAP:
  case INC:
  case DEC:
  case SHL:
  case SHR:
  case SAR:
  case ROL:
  case ROR:
  case SHLI:
  case SHRI:
  case SARI:
  case ROLI:
  case RORI:
  case SHRDI:
  case SHLD:
  case SHRD:
  case LEA:
  case ADDM:
  case SUBM:
  case ANDM:
  case ORM:
  case XORM:
  case IMULM:
  case ADCM:
  case SBBM:
  case ANDN:
  case BZHI:
  case BLSR:
  case BLSMSK:
  case BLSI:
  case SHLX:
  case SHRX:
  case SARX:
  case RORX:
  case POPCNT:
  case TZCNT:
  case LZCNT:
  case ADC:
  case SBB:
  case ADCI:
  case SBBI:
  case SBBR:
  case CMOVCC:
    return m.aux == 1;
  case CMOVCCM:
    return (m.aux & 1) != 0;
  case MOVBE_LD:
    return m.msize == 4;
  default:
    return false;
  }
}

void X86::afterAlloc(MFunc& f) {
  if (!f.level) {
    // Baseline: single backward block scan for MOVRI 0 -> XOR r32, r32 when flags are dead
    for (MBlock& mb : f.blocks) {
      u8 l = mb.succs.n ? 1 : 0;
      for (u32 k = mb.insts.n; k-- > 0;) {
        MInst& m = mb.insts[k];
        if (!l && !(m.flags & (MF_DBG | MF_DATA | MF_PCREL)) && !m.sym && m.op == MOVRI && m.imm == 0) {
          m.op = XOR;
          m.r[1] = m.r[2] = m.r[0];  // encoded, but not read: nu stays 0
          m.aux = 1;
          continue;
        }
        u8 a = flagsRW(m);
        if (a & 2)
          l = 0;
        if (a & 1)
          l = 1;
      }
    }
    return;
  }
  u32 nb = f.blocks.n;
  Vec<u64> in;
  Vec<u8> live;
  auto liveOut = [&](u32 b) {
    u8 l = 0;
    for (u32 s : f.blocks[b].succs)
      l |= in[s];
    return l;
  };
  flagsLive(f, in);
  if (optCompare(f, in))
    flagsLive(f, in);
  bool leaChanged = false;
  for (u32 b = 0; b < nb; b++) {
    MBlock& mb = f.blocks[b];
    live.resize(mb.insts.n);
    u8 l = liveOut(b);
    for (u32 k = mb.insts.n; k-- > 0;) {
      live[k] = l;
      u8 a = flagsRW(mb.insts[k]);
      if (a & 2)
        l = 0;
      if (a & 1)
        l = 1;
    }
    for (u32 k = 0; k < mb.insts.n; k++) {
      MInst& m = mb.insts[k];
      if (m.op != LEA || live[k] || (m.flags & (MF_FRAME | MF_INARG | MF_PCREL | MF_DATA)) || m.sym)
        continue;
      u32 d = m.r[0], base = m.r[1], x = m.index ? m.r[m.index] : 0;
      bool imm = !m.index && base == d && m.imm, reg = m.index && !m.shift && !m.imm && (base == d || x == d);
      if ((!imm && !reg) || (leaAgu && !fromAlu(f, mb, k, base) && !(m.index && fromAlu(f, mb, k, x))))
        continue;
      i64 c = m.imm;
      m.nu = 1;
      m.r[1] = d;
      m.imm = 0;
      m.base = m.index = m.shift = 0;
      if (reg) {
        m.op = ADD;
        m.nu = 2;
        m.r[2] = base == d ? x : base;
      } else if (incDec && (c == 1 || c == -1)) {
        m.op = c == 1 ? INC : DEC;
      } else if ((c < 0 && c != INT32_MIN && c != -128) || c == 128) {
        // 8-bit immediates from -128 to 127: sub of -128, add of -128
        m.op = SUBI;
        m.imm = -c;
      } else {
        m.op = ADDI;
        m.imm = c;
      }
      leaChanged = true;
    }
    // Fold two-address copy + add/sub-imm/inc/dec/shl-1 into one 3-address lea
    // when flags are dead after the second instruction.
    u32 out = 0;
    for (u32 k = 0; k < mb.insts.n; k++) {
      MInst& m = mb.insts[k];
      if (k + 1 < mb.insts.n && m.op == P_MV && !m.flags && m.nd == 1 && m.nu == 1 && m.r[0] != m.r[1] &&
          m.r[0] < 16 && m.r[1] < 16 && m.aux <= 1) {
        u32 j = k + 1;
        while (j + 1 < mb.insts.n && (mb.insts[j].flags & MF_DBG))
          j++;
        MInst& nx = mb.insts[j];
        u32 d = m.r[0], s = m.r[1];
        if (!live[j] && !nx.flags && !nx.sym && nx.nd == 1 && nx.r[0] == d && nx.r[1] == d &&
            nx.aux <= 1 && (!m.aux || nx.aux == 1)) {
          MInst lea = {};
          lea.op = LEA;
          lea.nd = 1;
          lea.r[0] = d;
          lea.aux = nx.aux;
          lea.line = nx.line;
          lea.file = nx.file;
          lea.site = nx.site;
          bool ok = false;
          if (nx.op == ADDI && fits32(nx.imm)) {
            lea.nu = 1;
            lea.r[1] = s;
            lea.imm = nx.imm;
            ok = true;
          } else if (nx.op == SUBI && nx.imm != INT32_MIN && fits32(-nx.imm)) {
            lea.nu = 1;
            lea.r[1] = s;
            lea.imm = -nx.imm;
            ok = true;
          } else if (nx.op == INC || nx.op == DEC) {
            lea.nu = 1;
            lea.r[1] = s;
            lea.imm = nx.op == INC ? 1 : -1;
            ok = true;
          } else if (nx.op == ADD && nx.nu == 2 && nx.r[2] != d && nx.r[2] < 16 && !(s == RSP && nx.r[2] == RSP)) {
            u32 b0 = s, x0 = nx.r[2];
            if (x0 == RSP)
              std::swap(b0, x0);
            lea.nu = 2;
            lea.r[1] = b0;
            lea.r[2] = x0;
            lea.base = 1;
            lea.index = 2;
            ok = true;
          } else if (nx.op == SHLI && nx.imm == 1 && s != RSP) {
            lea.nu = 2;
            lea.r[1] = s;
            lea.r[2] = s;
            lea.base = 1;
            lea.index = 2;
            ok = true;
          }
          if (ok) {
            // debug values in the copy's register are in its source
            for (k++; k < j; k++) {
              MInst v = mb.insts[k];
              for (u32 p = 0; p < dbgPieces(v); p++)
                if (dbgKind(v, p) == DK_REG && v.r[p] == d)
                  v.r[p] = s;
              mb.insts[out++] = v;
            }
            mb.insts[out++] = lea;
            leaChanged = true;
            continue;
          }
        }
      }
      if (out != k)
        mb.insts[out] = m;
      out++;
    }
    mb.insts.resize(out);
  }
  if (leaChanged) {
    flagsLive(f, in);
    if (optCompare(f, in))
      flagsLive(f, in);
  }
  // xor r32, r32 (2-3 bytes, zero-extends and breaks false dependencies) instead
  // of mov $0, r32 (5-6 bytes) when flags are dead
  for (u32 b = 0; b < nb; b++) {
    MBlock& mb = f.blocks[b];
    u8 l = liveOut(b);
    for (u32 k = mb.insts.n; k-- > 0;) {
      MInst& m = mb.insts[k];
      if (!l && !(m.flags & (MF_DBG | MF_DATA | MF_PCREL)) && !m.sym && m.op == MOVRI && m.imm == 0) {
        m.op = XOR;
        m.r[1] = m.r[2] = m.r[0];  // encoded, but not read: nu stays 0
        m.aux = 1;
        l = 0;
        continue;
      }
      u8 a = flagsRW(m);
      if (a & 2)
        l = 0;
      if (a & 1)
        l = 1;
    }
    // Drop redundant MOV32R r, r / P_MV(aux=1) r, r when r is already 32-bit zero-extended
    if (!m32) {
      static thread_local Vec<u32> zUses, zDefs;
      u16 zext32 = 0;
      u32 out = 0;
      for (u32 k = 0; k < mb.insts.n; k++) {
        MInst& m = mb.insts[k];
        if (m.flags & MF_DBG) {
          if (out != k)
            mb.insts[out] = m;
          out++;
          continue;
        }
        if (!m.flags && (m.op == MOV32R || (m.op == P_MV && m.aux == 1)) &&
            m.nd == 1 && m.nu == 1 && m.r[0] == m.r[1] && m.r[0] < 16 &&
            (zext32 & (1u << m.r[0])))
          continue;
        u16 prev = zext32;
        if (m.op == OP_ASM) {
          zext32 = 0;
        } else {
          InstOpsView ov = instOperandsView(*this, f, m, zUses, zDefs);
          if (ov.clobber)
            zext32 &= ~(u16)ri.callerSaved.w[0];
          for (u32 j = 0; j < ov.dn; j++)
            if (ov.dp[j] < 16)
              zext32 &= ~(u16)(1u << ov.dp[j]);
          if (m.nd == 1 && m.r[0] < 16 && !ov.clobber && writesZext32(m, prev))
            zext32 |= (u16)(1u << m.r[0]);
        }
        if (out != k)
          mb.insts[out] = m;
        out++;
      }
      mb.insts.resize(out);
    }
  }
}

// a shrink-wrapped frame's changes of rsp where a later block reads the flags
void X86::keepFlags(MFunc& f) {
  if (!f.frameAt.n)
    return;
  Vec<u64> in;
  flagsLive(f, in);
  for (MBlock& B : f.blocks) {
    u8 l = 0;
    for (u32 s : B.succs)
      l |= in[s];
    for (u32 k = B.insts.n; k-- > 0;) {
      MInst& m = B.insts[k];
      if (l && (m.op == ADDI || m.op == SUBI) && m.r[0] == RSP) {
        MInst a = mLd(LEA, RSP, RSP, m.op == ADDI ? m.imm : -m.imm);
        a.line = m.line;
        a.file = m.file;
        a.site = m.site;
        a.cfi = m.cfi;
        a.creg = m.creg;
        a.coff = m.coff;
        m = a;
      }
      u8 a = flagsRW(m);
      l = a & 1 ? 1 : a & 2 ? 0
                            : l;
    }
  }
}

// at entry rsp is 8 mod 16 because of the return address (esp 12 mod 16)
void X86::finalize(MFunc& f) {
  u32 W = m32 ? 4 : 8;
  if (ext & (EXT_MMX | EXT_3DNOW))
    placeEmms(f);
  // sink vzeroupper to immediately before its call so call-split vector saves
  // store the full ymm/zmm value before the upper lanes are cleared
  if (ext & (EXT_AVX | EXT_AVX2 | EXT_AVX512)) {
    bool hasVz = false;
    for (MBlock& b : f.blocks)
      for (u32 i = 0; i < b.insts.n; i++) {
        if ((b.insts[i].flags & MF_DBG) || b.insts[i].op != VZEROUPPER)
          continue;
        hasVz = true;
        u32 j = i + 1;
        while (j < b.insts.n && ((b.insts[j].flags & MF_DBG) ||
                                 (b.insts[j].op != P_CALL && b.insts[j].op != P_CALLR && b.insts[j].op != WINCALL &&
                                  b.insts[j].op != P_TAIL && b.insts[j].op != P_RET && b.insts[j].op != OP_ASM)))
          j++;
        if (j < b.insts.n && (b.insts[j].op == P_CALL || b.insts[j].op == P_CALLR || b.insts[j].op == WINCALL) && j > i + 1) {
          MInst vz = b.insts[i];
          for (u32 k = i; k + 1 < j; k++)
            b.insts[k] = b.insts[k + 1];
          b.insts[j - 1] = vz;
          i = j;
        }
      }
    // forward dataflow: upper bits of ymm0..15/zmm0..15 are dirty only after a
    // wide VEX/EVEX def of XMM0..XMM15; erase vzeroupper reached clean
    if (hasVz) {
      auto wideDef = [](const MInst& m) {
        if (m.op != LDF && m.op != XLD && (m.aux & (X_VEX | X_EVEX)) && !(m.aux & X_V128))
          for (u32 j = 0; j < m.nd; j++)
            if (m.r[j] >= XMM0 && m.r[j] <= XMM15)
              return true;
        return false;
      };
      auto step = [&](const MInst& m, u8& d) {
        if (m.flags & MF_DBG)
          return;
        if (m.op == VZEROUPPER || m.op == P_CALL || m.op == P_CALLR || m.op == WINCALL) {
          d = f.wideVec && m.op != VZEROUPPER;
          return;
        }
        if (m.op == OP_ASM || wideDef(m))
          d = 1;
      };
      u32 nb = f.blocks.n;
      Vec<u8> dirtyIn, dirtyOut;
      dirtyIn.resize(nb);
      dirtyOut.resize(nb);
      auto runDataflow = [&]() {
        dirtyIn.fill(0);
        dirtyOut.fill(0);
        dirtyIn[0] = f.wideVec;
        for (bool changed = true; changed;) {
          changed = false;
          for (u32 b = 0; b < nb; b++) {
            u8 d = dirtyIn[b];
            for (const MInst& m : f.blocks[b].insts)
              step(m, d);
            if (d != dirtyOut[b]) {
              dirtyOut[b] = d;
              for (u32 s : f.blocks[b].succs)
                if (d && !dirtyIn[s]) {
                  dirtyIn[s] = 1;
                  changed = true;
                }
            }
          }
        }
      };
      runDataflow();
      // hoist vzeroupper out of clean call loops onto dirty incoming preheaders
      const Vec<Vec<u32>>& loops = naturalLoops(f);
      if (loops.n && !f.wideVec) {
        const Preds& preds = blockPreds(f);
        Vec<u8> inLoop;
        Vec<u16> seenMask;
        inLoop.resize(nb);
        seenMask.resize(nb);
        Vec<u32> pre, work;
        bool hoisted = false;
        for (const Vec<u32>& L : loops) {
          u32 h = L[0];
          if (!dirtyIn[h])
            continue;
          inLoop.fill(0);
          bool hasWide = false, loopHasVz = false;
          for (u32 b : L) {
            inLoop[b] = 1;
            for (const MInst& m : f.blocks[b].insts) {
              if (m.flags & MF_DBG)
                continue;
              if (m.op == OP_ASM || wideDef(m))
                hasWide = true;
              if (m.op == VZEROUPPER)
                loopHasVz = true;
            }
          }
          if (hasWide || !loopHasVz)
            continue;
          pre.clear();
          bool ok = true;
          for (u32 p : preds[h]) {
            if (inLoop[p] || !dirtyOut[p])
              continue;
            if (f.blocks[p].succs.n != 1) {
              ok = false;
              break;
            }
            pre.push(p);
          }
          if (!ok || !pre.n)
            continue;
          // ensure no pre-header upper bits of XMM0..15 are read before being cleared or overwritten
          seenMask.fill(0);
          work.clear();
          seenMask[h] = 0xffffu;
          work.push(h);
          while (work.n && ok) {
            u32 u = work.back();
            work.pop();
            u16 mask = seenMask[u];
            for (const MInst& m : f.blocks[u].insts) {
              if (m.flags & MF_DBG)
                continue;
              if (m.op == OP_ASM) {
                ok = false;
                break;
              }
              if (m.op != VPBROADCAST && (m.aux & (X_VEX | X_EVEX)) && !(m.aux & X_V128))
                for (u32 j = m.nd; j < m.nd + m.nu; j++)
                  if (m.r[j] >= XMM0 && m.r[j] <= XMM15 && (mask >> (m.r[j] - XMM0) & 1)) {
                    ok = false;
                    break;
                  }
              if (!ok)
                break;
              if (m.op == VZEROUPPER || m.op == P_CALL || m.op == P_CALLR || m.op == WINCALL) {
                mask = 0;
                break;
              }
              if (wideDef(m))
                for (u32 j = 0; j < m.nd; j++)
                  if (m.r[j] >= XMM0 && m.r[j] <= XMM15)
                    mask &= (u16) ~(1u << (m.r[j] - XMM0));
            }
            if (ok && mask)
              for (u32 s : f.blocks[u].succs) {
                u16 nm = (u16)(seenMask[s] | mask);
                if (nm != seenMask[s]) {
                  seenMask[s] = nm;
                  work.push(s);
                }
              }
          }
          if (!ok)
            continue;
          for (u32 p : pre) {
            MBlock& pb = f.blocks[p];
            u32 ins = pb.insts.n;
            while (ins > 0 && ((pb.insts[ins - 1].flags & MF_DBG) || pb.insts[ins - 1].op == P_J ||
                               pb.insts[ins - 1].op == JCC))
              ins--;
            MInst vz{};
            vz.op = VZEROUPPER;
            pb.insts.push(vz);
            for (u32 k = pb.insts.n - 1; k > ins; k--)
              pb.insts[k] = pb.insts[k - 1];
            pb.insts[ins] = vz;
            dirtyOut[p] = 0;
            hoisted = true;
          }
        }
        if (hoisted)
          runDataflow();
      }
      for (u32 b = 0; b < nb; b++) {
        u8 d = dirtyIn[b];
        MBlock& blk = f.blocks[b];
        u32 w = 0;
        for (u32 i = 0; i < blk.insts.n; i++) {
          const MInst& m = blk.insts[i];
          if (!(m.flags & MF_DBG) && m.op == VZEROUPPER && !d)
            continue;
          step(m, d);
          if (w != i)
            blk.insts[w] = blk.insts[i];
          w++;
        }
        blk.insts.resize(w);
      }
    }
  }
  stackify(f);
  if (m32 || pe) {
    // the scratch registers and system call arguments are callee saved too
    Vec<u32> uses, defs;
    bool clob;
    for (MBlock& b : f.blocks)
      for (MInst& m : b.insts) {
        if (m.flags & MF_DBG)
          continue;
        uses.clear();
        defs.clear();
        instOperands(*this, f, m, uses, defs, clob);
        for (u32 r : uses)
          if (r < 8 || !m32)
            f.usedRegs.set(r);
        for (u32 r : defs)
          if (r < 8 || !m32)
            f.usedRegs.set(r);
      }
  } else if (!f.jitCC) {
    bool hasJitCall = false;
    for (const MBlock& b : f.blocks)
      for (const MInst& m : b.insts)
        if (!(m.flags & MF_DBG) && (m.op == P_CALL || m.op == P_CALLR) && (m.aux & CALL_JIT_CLOBBER)) {
          hasJitCall = true;
          break;
        }
    if (hasJitCall)
      for (u32 r : {RBX, RBP, R12, R13, R14, R15})
        f.usedRegs.set(r);
  }
  // break partial XMM register write false dependencies with xorps/vxorps
  bool vexAll = ext & (EXT_AVX | EXT_AVX2 | EXT_AVX512);
  for (MBlock& b : f.blocks) {
    bool any = false;
    auto needsZero = [&](const MInst& m) {
      if (m.flags & MF_DBG)
        return false;
      if (m.op == CVTSI2F || m.op == CVTSI2FM || m.op == VCVTUSI2F || m.op == VCVTUSI2FM || m.op == CVTF2FM || m.op == FSQRTM)
        return m.r[0] >= XMM0 && m.r[0] <= XMM15;
      if (!vexAll && (m.op == CVTF2F || m.op == FSQRT || m.op == ROUNDS))
        return m.r[0] != m.r[1] && m.r[0] >= XMM0 && m.r[0] <= XMM15;
      return false;
    };
    for (const MInst& m : b.insts)
      any |= needsZero(m);
    if (!any)
      continue;
    Vec<MInst> out;
    out.reserve(b.insts.n + 4);
    for (const MInst& m : b.insts) {
      if (needsZero(m)) {
        MInst& z = pushP(out, FZERO);
        z.nd = 1;
        z.r[0] = m.r[0];
        z.line = m.line;
        z.file = m.file;
        z.site = m.site;
      }
      out.push(m);
    }
    b.insts = std::move(out);
  }
  i64 off = alignUp(placeSlots(f, alignUp(f.outArgs, W), SLOTS_BY_USE), W);
  u32 maxSlotAlign = W;
  for (MSlot& s : f.slots)
    maxSlotAlign = std::max(maxSlotAlign, s.align);
  bool realign = !f.hasAlloca && maxSlotAlign > stackAlign && Target::realign;
  if (f.hasAlloca || realign) {
    u32 mask = realign ? MF_INARG : (MF_FRAME | MF_INARG);
    f.usedRegs.set(RBP);
    for (MBlock& b : f.blocks)
      for (MInst& m : b.insts)
        if ((m.flags & mask) && !(m.flags & MF_DBG)) {
          if (m.op == ST64 || m.op == ST32 || m.op == ST16 || m.op == ST8) {
            if (m.nu && m.r[0] == RSP)
              m.r[0] = RBP;
          } else {
            for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++)
              if (m.r[j] == RSP)
                m.r[j] = RBP;
          }
        }
  }
  // Microsoft x64: the callee's xmm registers, 16 bytes each
  Vec<Pair<u32, i64>> savedX;
  if (!f.jitCC)
    for (u32 r = XMM0; !m32 && r < XMM0 + 16; r++)
      if (ri.calleeSaved.has(r) && f.usedRegs.has(r)) {
        off = alignUp(off, 16);
        savedX.push(makePair(r, off));
        off += 16;
      }
  // pushed, on top of the frame (apart ones in their slots below them)
  Vec<Pair<u32, i64>> saved;
  if (!f.jitCC)
    for (u32 r = 0; r < 16; r++)
      if (ri.calleeSaved.has(r) && f.usedRegs.has(r)) {
        saved.push(makePair(r, off));
        off += W;
      }
  // SysV x86-64 128-byte red zone for small leaf functions (not Windows or kernel)
  if (!m32 && !pe && !krnl && !realign && !f.hasCalls && !f.hasAlloca && !f.hasEh && !f.asmPush && !saved.n && !savedX.n && off > 0) {
    i64 rzOff = maxSlotAlign > W ? (i64)alignUp(off, 16) + 8 : (i64)alignUp(off, W);
    if (rzOff <= 128) {
      for (MSlot& s : f.slots)
        s.offset -= rzOff;
      off = 0;
    }
  }
  i64 F = m32 ? ((f.hasCalls || f.hasAlloca || maxSlotAlign > W) ? (i64)alignUp(off + W, 16) - W : off)
              : ((off || f.hasCalls) ? (i64)alignUp(off + W, 16) - W : 0);
  checkFrameSize(f, F, INT32_MAX - 0x1000);
  f.frameSize = F;
  Vec<u8> need;
  if (F) {
    RegSet regs;
    regs.set(RSP);
    for (auto& s : saved)
      regs.set(s.first);
    for (auto& s : savedX)
      regs.set(s.first);
    frameNeed(f, *this, regs, need);
  }

  i64 xmmBytes = realign ? (i64)savedX.n * 16 : 0;
  patchFrame(f, realign ? (i64)saved.n * W + xmmBytes : F, MF_HERE | MF_DBG | MF_DATA | MF_PCREL);
  if (!F)
    return;
  // the CFA is rsp + W at entry, above the return address
  Vec<MInst> pro, epi;
  // Windows grows a stack through its guard page: a frame that could pass
  // it first writes to each of its pages downwards (as the system's __chkstk)
  auto probe = [&](i64 n) {
    if (!pe || n + 2 * W <= (i64)pageSize)
      return;
    if (n > 4 * (i64)pageSize && n <= INT32_MAX - 0x1000) {
      MInst& p = pushP(pro, WINPROBE);
      p.imm = n;
      return;
    }
    for (i64 d = (i64)pageSize; d < n + (i64)pageSize; d += (i64)pageSize)
      pushSt(pro, m32 ? ST32 : ST64, RSP, RSP, -(d < n ? d : n));
  };
  // registers needed in a part of the function are stored into their slots
  // there (planFrame), the others pushed
  SavePlan plan;
  RegSet cand;
  if (realign)
    need[0] = 1;  // ANDI RSP clobbers live EFLAGS; keep realignment at entry
  else {
    if (pe && F > 4 * (i64)pageSize)
      need[0] = 1;  // WINPROBE clobbers live EFLAGS (and RAX on Win64); keep at entry
    for (auto& s : saved)
      cand.set(s.first);
  }
  planFrame(f, *this, need, cand, plan);
  Vec<RegSave> apart;
  u32 np = 0;
  i64 base = saved.n ? saved[0].second : 0;
  for (auto& s : saved) {
    bool own = false;
    for (u32 r : plan.apart)
      own |= r == s.first;
    if (!own) {
      saved[np++] = s;
      continue;
    }
    i64 o = base + (i64)apart.n * W;
    RegSave& a = apart.add();
    a.reg = s.first;
    markCfiSave(pushSt(a.save, m32 ? ST32 : ST64, RSP, s.first, o), dwarfReg(s.first), o - F - W);
    markCfiRestore(pushLd(a.restore, m32 ? LD32U : LD64, s.first, RSP, o), dwarfReg(s.first));
  }
  saved.resize(np);
  i64 local = F - (i64)saved.n * W;
  i64 cfa = W;
  for (auto& s : saved) {
    MInst& p = pushP(pro, PUSH);
    p.nu = 1;
    p.r[0] = s.first;
    cfa += W;
    p.cfi = CFI_DEF | CFI_SAVE;
    p.creg = dwarfReg(s.first);
    p.coff = cfa;
  }
  u32 xaux = vexAll ? X_VEX | X_V128 : 0u;
  if (realign) {
    i64 alLocal = alignUp(local, maxSlotAlign);
    if (xmmBytes)
      markCfiDef(push2i(pro, SUBI, RSP, xmmBytes), cfa + xmmBytes);
    markCfiCfaReg(pushI(pro, P_MV, RBP, RSP), dwarfReg(RBP), cfa + xmmBytes);
    for (u32 k = 0; k < savedX.n; k++) {
      i64 xo = (i64)k * 16;
      MInst& m = pushSt(pro, MOVDQU_ST, RBP, savedX[k].first, xo);
      m.aux = xaux;
      markCfiSave(m, dwarfReg(savedX[k].first), xo - (cfa + xmmBytes));
    }
    push2i(pro, ANDI, RSP, -(i64)maxSlotAlign);
    probe(alLocal);
    if (alLocal)
      push2i(pro, SUBI, RSP, alLocal);
    markCfiCfaReg(pushI(epi, P_MV, RSP, RBP), dwarfReg(RSP), cfa + xmmBytes);
    for (u32 k = 0; k < savedX.n; k++) {
      MInst& m = pushLd(epi, MOVDQU_LD, savedX[k].first, RSP, (i64)k * 16);
      m.aux = xaux;
      markCfiRestore(m, dwarfReg(savedX[k].first));
    }
    if (xmmBytes)
      markCfiDef(push2i(epi, ADDI, RSP, xmmBytes), cfa);
  } else {
    probe(local);
    if (local)
      markCfiDef(push2i(pro, SUBI, RSP, local), F + W);
    for (auto& s : savedX) {
      MInst& m = pushSt(pro, MOVDQU_ST, RSP, s.first, s.second);
      m.aux = xaux;
      markCfiSave(m, dwarfReg(s.first), s.second - F - W);
    }
    if (f.hasAlloca) {
      markCfiCfaReg(pushI(pro, P_MV, RBP, RSP), dwarfReg(RBP), F + W);
      markCfiCfaReg(pushI(epi, P_MV, RSP, RBP), dwarfReg(RSP), F + W);
    }
    for (auto& s : savedX) {
      MInst& m = pushLd(epi, MOVDQU_LD, s.first, RSP, s.second);
      m.aux = xaux;
      markCfiRestore(m, dwarfReg(s.first));
    }
    if (local)
      markCfiDef(push2i(epi, ADDI, RSP, local), W + (i64)saved.n * W);
  }
  for (u32 k = saved.n; k-- > 0;) {
    MInst& p = pushP(epi, POP);
    p.nd = 1;
    p.r[0] = saved[k].first;
    p.cfi = CFI_RESTORE | CFI_DEF;
    p.creg = dwarfReg(saved[k].first);
    p.coff = W + (i64)k * W;
  }
  insertFrame(f, *this, pro, epi, P_RET, P_TAIL, plan, apart, P_J);
  keepFlags(f);
}

// DWARF numbers rax rdx rcx rbx rsi rdi rbp rsp r8..r15, then rip 16, xmm0.. 17..
u32 X86::dwarfReg(u32 r) {
  static const u8 gp[] = {0, 2, 1, 3, 7, 6, 4, 5, 8, 9, 10, 11, 12, 13, 14, 15};
  // i386: eax ecx edx ebx esp ebp esi edi, st0.. 11.., xmm0.. 21.., mm0.. 29..
  if (m32)
    return r >= FP0 ? 11 + r - FP0 : r >= MM0 ? 29 + r - MM0
                                 : r >= XMM0  ? 21 + r - XMM0
                                              : r;
  return r >= ZMM16 ? 67 + r - ZMM16 : r >= XMM0 ? 17 + r - XMM0
                                                 : gp[r];
}

namespace {
struct X64Emitter : Emitter {
  // with AVX, scalar SSE in VEX form: legacy SSE after 256 or 512-bit code
  // merges the dirty upper halves (3.4x the time of a daxpy loop on Zen 5)
  bool vexAll;
  // i386: no REX, absolute addresses (position independent: from the PC
  // base); ps: SSE without SSE2's packed doubles
  bool m32, ps, macos, krnl;
  // FMA4 in place of FMA3 (AMD's Family 15h before the Piledriver)
  bool fma4 = false, pic = false, gottpoff = false, pe = false, x32 = false, fixedLow = false;
  const MInst* cur = nullptr;
  X64Emitter(MFunc& fn, Obj& ob, bool v, bool i386 = false, bool p = false, bool m = false, bool k = false)
      : Emitter(fn, ob), vexAll(v), m32(i386), ps(p), macos(m), krnl(k) {}

  bool isJump(const MInst& m) override { return m.op == P_J; }
  bool isCondBr(const MInst& m) override { return m.op == JCC; }
  void invert(MInst& m) override { m.imm ^= 1; }
  u8 relax(const MInst& m, i64 d) override { return (m.flags & MF_PATCH) ? 1 : (fits8(d - 2) ? 0 : 1); }
  // keep the 4-byte displacement of a patchable E9/E8 jump 4-byte aligned so
  // concurrent live patching never crosses an 8-byte or cache-line boundary
  u32 patchAlignPad(u32 addr) override { return (3u - (addr & 3u)) & 3u; }
  bool fixedSize(const MInst& m) override {
    return !(m.flags & (MF_PATCH | MF_HERE)) && m.op != P_J && m.op != JCC && m.op != PCBASE;
  }
  u32 funcAlign() override { return 16; }
  u32 codeAlign() override { return 1; }
  // a short loop in one 64-byte line: LINPACK's daxpy loop took twice
  // the time where its 36 bytes crossed one (Zen 5); cap at 12 ops per
  // 64-byte op-cache window so denser loops split across two windows
  u32 loopAlign() override { return 16; }
  u32 loopPad() override { return 15; }
  // branch targets 16-byte aligned (Intel Optimization Reference Manual)
  u32 jumpAlign() override { return 16; }
  u32 jumpPad() override { return 10; }
  u32 loopLine() override { return 64; }
  u32 loopLineOps() override { return m32 ? 0 : 12; }
  // the SDM's recommended multi-byte nops
  void nops(u32 bytes) override {
    // 0F 1F needs the P6 family (SDM, NOP): on i386 lea of %esi with a zero
    // displacement (2: mov %esi,%esi), one instruction of up to 7 bytes
    if (m32) {
      static const u8 lea[NOP32_MAX][NOP32_MAX] = {{0x90}, {0x89, 0xF6}, {0x8D, 0x76, 0x00}, {0x8D, 0x74, 0x26, 0x00}, {0x90, 0x8D, 0x74, 0x26, 0x00}, {0x8D, 0xB6, 0x00, 0x00, 0x00, 0x00}, {0x8D, 0xB4, 0x26, 0x00, 0x00, 0x00, 0x00}};
      while (bytes) {
        u32 n = bytes < NOP32_MAX ? bytes : NOP32_MAX;
        for (u32 k = 0; k < n; k++)
          b8(lea[n - 1][k]);
        bytes -= n;
      }
      return;
    }
    static const u8 seq[NOP_MAX][NOP_MAX] = {
        {0x90}, {0x66, 0x90}, {0x0F, 0x1F, 0x00}, {0x0F, 0x1F, 0x40, 0x00}, {0x0F, 0x1F, 0x44, 0x00, 0x00}, {0x66, 0x0F, 0x1F, 0x44, 0x00, 0x00}, {0x0F, 0x1F, 0x80, 0x00, 0x00, 0x00, 0x00}, {0x0F, 0x1F, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00}, {0x66, 0x0F, 0x1F, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00}};
    while (bytes) {
      u32 n = bytes < NOP_MAX ? bytes : NOP_MAX;
      for (u32 k = 0; k < n; k++)
        b8(seq[n - 1][k]);
      bytes -= n;
    }
  }
  u8 padByte() override { return 0xCC; }
  void tableAbs(u32 off) override {
    reloc(m32 ? REL_ABS32 : REL_ABS64, RS_FUNC, f.index, off);
    m32 ? b32(0) : b64(0);
  }

  // byte operands of regs 4-7 need a REX prefix to mean spl/bpl/sil/dil
  // byteRegs: bit 0 = reg is a byte register, bit 1 = base/rm is a byte register
  RIVR_NOINLINE void rex(bool w, u32 reg, u32 base, u32 byteRegs = 0, u32 index = 0) {
    if (m32)
      return;
    u8 r = 0x40 | (w ? 8 : 0) | ((reg >> 3) & 1) << 2 | ((index >> 3) & 1) << 1 | ((base >> 3) & 1);
    if (r != 0x40 || ((byteRegs & 1) && reg >= 4 && reg < 8) || ((byteRegs & 2) && base >= 4 && base < 8))
      b8(r);
  }
  void modrr(u32 reg, u32 rm) { b8(0xC0 | (reg & 7) << 3 | (rm & 7)); }
  // a vector instruction: legacy (prefix, REX, 0F [38]) or 3-byte VEX.256
  // with vvvv; map 1 is 0F, 2 is 0F38; MMX takes no prefix
  // register numbers in EVEX: zmm16 and up, xmm, general
  static u32 zi(u32 r) { return r >= ZMM16 ? 16 + r - ZMM16 : r >= XMM0 ? r - XMM0
                                                                        : r; }
  RIVR_NOINLINE void vxAm(u32 aux, u16 pmo, u32 reg, u32 vvvv, u32 rmr, bool mem, i64 disp = 0) {
    static const u8 ppTab[] = {0, 0x66, 0xF3, 0xF2};
    u32 ppc = (pmo >> 8) & 3, map = (pmo >> 10) & 7;
    u8 opc = (u8)pmo;
    if (mem && data)
      rmr = dataReg != NONE ? dataReg : 0;
    struct RestoreX {
      u32& r;
      u32 v;
      ~RestoreX() { r = v; }
    } _rx{xreg, xreg};
    if (mem && !data && !pcrel && xreg != NONE && !xshift && !disp && (rmr & 7) == 5 && (xreg & 7) != 5)
      std::swap(rmr, xreg);
    // with AVX, legacy SSE forms as VEX.128 (vvvv: the two-address destination)
    if (vexAll && !(aux & (X_VEX | X_EVEX | X_MMX)))
      aux |= X_VEX | X_V128;
    u32 x = xreg != NONE ? xreg : 0;
    // Short VEX.128 forms for low registers and simple indirect operands.
    if (map <= 3 && (aux & X_EVEX) && (aux & X_V128) && !(aux & (X_MASK | X_KMASK)) &&
        reg < ZMM16 && vvvv < ZMM16 && rmr < ZMM16 && (!mem || (!disp && xreg == NONE))) {
      u16 op = cur->op;
      if ((op >= ADDPS && op <= MAXPD) ||
          ((op == MOVDQU_LD || op == MOVDQU_ST) && (aux & X_FLT)))
        aux = (aux & ~(X_EVEX | X_W)) | X_VEX;
      else if (op == VFMADD)
        aux = (aux & ~X_EVEX) | X_VEX;
    }
    if (aux & X_EVEX) {
      u32 r = zi(reg), v = zi(vvvv), b = mem ? rmr : zi(rmr), xx = mem ? x : b >> 1;
      bool masked = aux & X_MASK, kmasked = aux & X_KMASK;
      u16 op = cur->op;
      bool zero = masked && op != MOVDQU_ST && op != VPMOVT && op != VCVTPS2PH;
      u32 aaa = kmasked ? 2u + ((aux >> X_KREG) & 3u) : masked ? 1u
                                                               : 0u;
      b8(0x62);
      b8((~r >> 3 & 1) << 7 | (~xx >> 3 & 1) << 6 | (~b >> 3 & 1) << 5 | (~r >> 4 & 1) << 4 | map);
      b8((aux & X_W ? 1u : 0u) << 7 | (~v & 15) << 3 | 1u << 2 | ppc);
      u32 ll = aux & X_V128 ? 0u : aux & X_V256 ? 1u
                                                : 2u;
      b8((zero ? 1u : 0u) << 7 | ll << 5 | (~v >> 4 & 1) << 3 | aaa);
      b8(opc);
      if (mem) {
        dispN = evexN == 64 && ll < 2 ? (16u << ll) : evexN;
        modmem(r, rmr, disp);
        dispN = 1;
      } else
        modrr(r, b);
      return;
    }
    if (aux & X_VEX) {
      // the 2-byte form: map 0F, no W, X or B
      if (map == 1 && !(aux & X_W) && !(x & 8) && !(rmr & 8)) {
        b8(0xC5);
        b8((~reg >> 3 & 1) << 7 | (~vvvv & 15) << 3 | (aux & X_V128 ? 0u : 1u) << 2 | ppc);
        b8(opc);
        if (mem)
          modmem(reg, rmr, disp);
        else
          modrr(reg, rmr);
        return;
      }
      b8(0xC4);
      b8((~reg >> 3 & 1) << 7 | (~x >> 3 & 1) << 6 | (~rmr >> 3 & 1) << 5 | map);
      b8((aux & X_W ? 1u : 0u) << 7 | (~vvvv & 15) << 3 | (aux & X_V128 ? 0u : 1u) << 2 | ppc);
    } else {
      u32 pp = ppTab[ppc];
      if (pp && !(aux & X_MMX))
        b8(pp);
      rex(aux & X_W, reg, rmr, 0, x);
      b8(0x0F);
      if (map == 2)
        b8(0x38);
      else if (map == 3)
        b8(0x3A);
    }
    b8(opc);
    if (mem)
      modmem(reg, rmr, disp);
    else
      modrr(reg, rmr);
  }
  // an instruction of XMach512, its mask moved to k7 or from there
  RIVR_NOINLINE void mach512(const MInst& m) {
    const u64 x = (u64)m.imm;
    const u32 K7 = 7;
    auto kmov = [&](u8 op, u32 reg, u32 rm) { vxAr(X_VEX | X_V128 | X_W, vxB(0xF2, 1, op), reg, 0, rm); };
    const u32* u = m.r + m.nd + (x & (XM_TIED | XM_MERGE) ? 1 : 0);
    const u32 n = (u32)(m.r + m.nd + m.nu - u) - (x & XM_MASK ? 1u : 0u);  // of the operands without them
    if (x & XM_MASK)
      kmov(0x92, K7, u[n]);
    if (x & XM_KUSE)
      kmov(0x92, K7, u[0]);
    const bool mem = x & XM_MEM, vsib = x & XM_VSIB;
    const u32 d = x & XM_KDEF ? K7 : m.nd ? zi(m.r[0])
                                          : 0;
    // the fields: reg, vvvv and r/m, that of a memory operand its base
    u32 r = d, v = 0, b = x & XM_KUSE ? K7 : zi(u[0]), at = 1;
    if (x & XM_STORE)
      r = zi(u[vsib ? 2 : 1]);
    else if (x & XM_GROUP)
      r = (u32)(x >> 25) & 7, v = d;
    else if (x & XM_RM)
      r = b, b = d;
    else if (!mem && n > 1)
      v = b, b = zi(u[at++]);
    const u32 xi = vsib ? zi(u[1]) : mem ? 0
                                         : b >> 1;
    if (vsib)
      v = xi & 16;
    const u32 ll = x & XM_B && !(x & XM_SAE) ? x >> 46 & 3 : x & XM_512 ? 2
                                                         : x & XM_256   ? 1
                                                                        : 0;
    b8(0x62);
    b8((~r >> 3 & 1) << 7 | (~xi >> 3 & 1) << 6 | (~b >> 3 & 1) << 5 | (~r >> 4 & 1) << 4 | (x >> 10 & 3));
    b8((x & XM_W ? 1u : 0u) << 7 | (~v & 15) << 3 | 1u << 2 | (x >> 8 & 3));
    b8((x & XM_ZERO ? 1u : 0u) << 7 | ll << 5 | (x & XM_B ? 1u : 0u) << 4 | (~v >> 4 & 1) << 3 | (x & XM_MASK ? K7 : 0u));
    b8((u32)x);
    if (!mem) {
      modrr(r, b);
    } else {
      // (a displacement of 0 only where the base needs one)
      const u32 mod = (b & 7) == 5 ? 1 : 0;
      b8(mod << 6 | (r & 7) << 3 | (vsib ? 4 : b & 7));
      if (vsib) {
        const u32 sc = (u32)(x >> 16) & 15;
        b8((sc ? log2u(sc) : 0u) << 6 | (xi & 7) << 3 | (b & 7));
      } else if ((b & 7) == 4)
        b8(0x24);
      if (mod)
        b8(0);
    }
    if ((x & XM_IMM) && !vsib)
      b8((u32)(x >> 16));
    if (x & XM_KDEF)
      kmov(0x93, m.r[0], K7);
  }
  RIVR_NOINLINE void vxAr(u32 aux, u16 pmo, u32 reg, u32 vvvv, u32 rmr) {
    vxAm(aux, pmo, reg, vvvv, rmr, false);
  }
  RIVR_NOINLINE void vxr(u16 pmo, u32 reg, u32 vvvv, u32 rmr) {
    vxAm(cur->aux, pmo, reg, vvvv, rmr, false);
  }
  RIVR_NOINLINE void vxm(u16 pmo, u32 reg, u32 vvvv, u32 rmr, bool mem, i64 disp = 0) {
    vxAm(cur->aux, pmo, reg, vvvv, rmr, mem, disp);
  }

  // the index of the memory operand being encoded, NONE without
  static const u32 NONE = ~0u;
  u32 xreg = NONE, xshift = 0;
  // EVEX scales an 8-bit displacement by the vector size (disp8 * N), or
  // by evexN for narrower memory operands
  u32 dispN = 1, evexN = 64;
  // MF_DATA: the global dataSym plus disp, RIP relative, absolute on i386 and
  // with an index (an unscaled one, dataReg, encoded as the base);
  // tail immediate bytes follow the displacement
  bool data = false;
  u32 dataSym = 0, dataReg = NONE, tail = 0;
  // i386 position-independent code: MF_PCREL operands and addresses are
  // [base + S - anchor], the anchor the return address of the function's
  // PC base call; offsets from the function start, the instruction's here
  // and its start in buf
  bool pcrel = false;
  u8 pcKind = RS_DATA;
  i64 anchor = 0, instHere = 0, instBuf = 0;
  u32 thunk = 0;
  RIVR_NOINLINE void modmem(u32 reg, u32 base, i64 disp) {
    if (pcrel) {
      if (xreg != NONE) {
        if ((xreg & 15) == 4)
          fatal("internal: rsp as index");
        b8(2 << 6 | (reg & 7) << 3 | 4);
        b8(xshift << 6 | (xreg & 7) << 3 | (base & 7));
      } else {
        b8(2 << 6 | (reg & 7) << 3 | (base & 7));
        if ((base & 7) == 4)
          b8(0x24);
      }
      reloc(REL_PC32, pcKind, dataSym, disp + instHere + ((i64)buf->n - instBuf) - anchor);
      b32(0);
      return;
    }
    if (data) {
      if (xreg != NONE) {
        b8((reg & 7) << 3 | 4);
        b8(xshift << 6 | (xreg & 7) << 3 | 5);
      } else if (dataReg != NONE) {
        b8(2 << 6 | (reg & 7) << 3 | (dataReg & 7));
        if ((dataReg & 7) == 4)
          b8(0x24);
      } else {
        b8((reg & 7) << 3 | 5);
      }
      if (m32 || xreg != NONE || dataReg != NONE)
        reloc(REL_ABS32, RS_DATA, dataSym, disp);
      else
        reloc((u16)(REL_PC32 + tail), RS_DATA, dataSym, disp - 4 - (i64)tail);
      b32(0);
      return;
    }
    u32 mod = (disp == 0 && (base & 7) != 5) ? 0 : disp % dispN == 0 && fits8(disp / dispN) ? 1
                                                                                            : 2;
    if (mod == 1)
      disp /= dispN;
    if (xreg != NONE) {
      // SIB: base + index << scale, rsp cannot be an index
      if ((xreg & 15) == 4)
        fatal("internal: rsp as index");
      b8(mod << 6 | (reg & 7) << 3 | 4);
      b8(xshift << 6 | (xreg & 7) << 3 | (base & 7));
    } else {
      b8(mod << 6 | (reg & 7) << 3 | (base & 7));
      if ((base & 7) == 4)
        b8(0x24);
    }
    if (mod == 1)
      b8((u32)disp);
    else if (mod == 2) {
      if (!fits32(disp))
        fatal("displacement out of range in '%s'", S(f.name));
      b32((u32)disp);
    }
  }
  RIVR_NOINLINE void emitOp(u32 op) {
    if (op >> 16)
      b8(op >> 16);
    if (op >> 8)
      b8(op >> 8);
    b8(op);
  }
  // [prefix] [rex] opcode bytes modrm
  RIVR_NOINLINE void rr(u32 pre, bool w, u32 op, u32 reg, u32 rm, bool byteRegs = false) {
    if (pre)
      b8(pre);
    rex(w, reg, rm, byteRegs ? 3u : 0u);
    emitOp(op);
    modrr(reg, rm);
  }
  RIVR_NOINLINE void rm(u32 pre, bool w, u32 op, u32 reg, u32 base, i64 disp, bool byteRegs = false) {
    if (pre)
      b8(pre);
    if (data)
      base = dataReg != NONE ? dataReg : 0;
    u32 savedX = xreg;
    if (!data && !pcrel && xreg != NONE && !xshift && !disp && (base & 7) == 5 && (xreg & 7) != 5)
      std::swap(base, xreg);
    rex(w, reg, base, byteRegs ? 1u : 0u, xreg != NONE ? xreg : 0);
    emitOp(op);
    modmem(reg, base, disp);
    xreg = savedX;
  }
  static u32 sse(const MInst& m) { return m.aux & 1 ? 0xF2 : 0xF3; }
  // a scalar SSE instruction 0F opc: legacy, or VEX.128 with vvvv (0 none)
  RIVR_NOINLINE void sxm(u32 pp, u8 opc, u32 reg, u32 vvvv, u32 rmr, bool w, bool mem, i64 disp = 0) {
    if (vexAll)
      vxAm(X_VEX | X_V128 | (w ? (u32)X_W : 0u), vxB((u8)pp, 1, opc), reg, vvvv, rmr, mem, disp);
    else if (mem)
      rm(pp, w, 0x0F00u | opc, reg, rmr, disp);
    else
      rr(pp, w, 0x0F00u | opc, reg, rmr);
  }
  RIVR_NOINLINE void sxr(u16 ppo, u32 reg, u32 vvvv, u32 rmr, bool w = false) {
    sxm(ppo >> 8, (u8)ppo, reg, vvvv, rmr, w, false);
  }
  // a VEX.LZ instruction on general registers: pp 0, 66, F3, F2 as 0-3, map 2
  // (0F38) or 3 (0F3A), W1 for 64 bits (none in 32-bit mode), vvvv 0 for none
  RIVR_NOINLINE void vexg(u32 pp, u32 map, bool w, u8 opc, u32 reg, u32 vvvv, u32 rm) {
    b8(0xC4);
    b8((~reg >> 3 & 1) << 7 | 1u << 6 | (~rm >> 3 & 1) << 5 | map);
    b8((w && !m32 ? 1u : 0u) << 7 | (~vvvv & 15) << 3 | pp);
    b8(opc);
    modrr(reg, rm);
  }
  RIVR_NOINLINE void aluImm(u32 ext, u32 r, i64 imm, bool w = true) {
    rex(w, 0, r);
    if (fits8(imm)) {
      b8(0x83);
      modrr(ext, r);
      b8((u32)imm);
    } else {
      b8(0x81);
      modrr(ext, r);
      b32((u32)imm);
    }
  }
  RIVR_NOINLINE void movImm(u32 r, i64 v) {
    if (v >= 0 && v <= 0xffffffffll) {
      rex(false, 0, r);
      b8(0xB8 + (r & 7));
      b32((u32)v);
    } else if (fits32(v)) {
      rex(true, 0, r);
      b8(0xC7);
      modrr(0, r);
      b32((u32)v);
    } else {
      rex(true, 0, r);
      b8(0xB8 + (r & 7));
      b64((u64)v);
    }
  }

  // i386: esp as before the call m. imm: the argument bytes its callee popped,
  // reserved again; -1 and Windows imports: esp from ebx, its copy
  RIVR_NOINLINE void callEnd(const MInst& m) {
    if (m.op == WINCALL || m.imm < 0) {
      b8(0x89);
      b8(0xDC);  // mov esp, ebx
    } else if (m.imm) {
      b8(fits8(m.imm) ? 0x83 : 0x81);
      b8(0xEC);  // sub esp, imm
      if (fits8(m.imm))
        b8((u32)m.imm);
      else
        b32((u32)m.imm);
    }
  }
  // i386 encodings that differ from x86-64's (absolute addresses, byte
  // registers only in eax-ebx, x87); false for the shared ones
  RIVR_NOINLINE bool enc32(const MInst& m, u32 r0, u32 r1, u32 mb, u32 mv, u8 reach, i64 here) {
    switch (m.op) {
    // a byte operand in ebp, esi or edi goes through al, exchanged with eax
    case ST8:
    case CMPMR:
    case ADDMR:
    case SUBMR:
    case ANDMR:
    case ORMR:
    case XORMR: {
      if ((m.op != ST8 && m.msize != 1) || mv < 4)
        return false;
      MInst e = m;
      for (u32 j = 0; j < (u32)m.nd + m.nu; j++)
        e.r[j] = m.r[j] == RAX ? mv : m.r[j] == mv ? (u32)RAX
                                                   : m.r[j];
      b8(0x90 + mv);
      encode(e, reach, here + 1);
      b8(0x90 + mv);
      return true;
    }
    case SETCC:
      if (r0 < 4)
        return false;
      b8(0x90 + r0);
      b8(0x0F);
      b8(0x90 + (u32)m.imm);
      b8(0xC0);
      b8(0x90 + r0);
      return true;
    case ADDI:
      if (m.aux != 2 || r0 < 4)
        return false;
      b8(0x90 + r0);
      b8(0x80);
      modrr(0, RAX);
      b8((u32)m.imm);
      b8(0x90 + r0);
      return true;
    case ADD:
    case OR: {
      if (m.aux != 2 || (r0 < 4 && m.r[2] < 4))
        return false;
      u32 r2 = m.r[2];
      u32 t0 = r0 < 4 ? r0 : (r2 == RAX ? (u32)RDX : (u32)RAX);
      u32 t2 = r2 == r0 ? t0 : r2 < 4 ? r2
                                      : (t0 == RAX ? (u32)RDX : (u32)RAX);
      if (r0 >= 4)
        rr(0, false, 0x87, t0, r0);
      if (r2 >= 4 && r2 != r0)
        rr(0, false, 0x87, t2, r2);
      rr(0, false, m.op == OR ? 0x0A : 0x02, t0, t2);
      if (r2 >= 4 && r2 != r0)
        rr(0, false, 0x87, t2, r2);
      if (r0 >= 4)
        rr(0, false, 0x87, t0, r0);
      return true;
    }
    case MOVZX8R:
      if (r1 < 4)
        return false;
      if (r0 != r1)
        rr(0, false, 0x8B, r0, r1);
      b8(0x81);
      modrr(4, r0);
      b32(0xFF);
      return true;
    case MOVSX8R:
      if (r1 < 4)
        return false;
      if (r0 != r1)
        rr(0, false, 0x8B, r0, r1);
      rr(0, false, 0xC1, 4, r0);
      b8(24);
      rr(0, false, 0xC1, 7, r0);
      b8(24);
      return true;
    case LD32S: rm(0, false, 0x8B, r0, r1, m.imm); return true;
    case MOVSXDR: rr(0, false, 0x8B, r0, r1); return true;
    case CQO: b8(0x99); return true;
    case MOVRI:
      b8(0xB8 + r0);
      b32((u32)m.imm);
      return true;
    // position independent: lea r, [PC base + S - anchor]
    case LEAB:
    case P_LA:
    case P_LAF:
      if (m.nu) {
        if (m.op == LEAB) {
          b8(0x8D);
          b8(0x80 | r0 << 3 | r1);
          b32((u32)(dest(m) - anchor));
          return true;
        }
        pcrel = true;
        pcKind = m.op == P_LAF ? RS_FUNC : RS_DATA;
        rm(0, false, 0x8D, r0, r1, 0);
        return true;
      }
      b8(0xB8 + r0);
      if (m.op == LEAB)
        reloc(REL_ABS32, RS_FUNC, f.index, boff[m.sym]);
      else
        reloc(REL_ABS32, m.op == P_LAF ? RS_FUNC : RS_DATA, m.sym, 0);
      b32(0);
      return true;
    case PCBASE:
      b8(0xE8);
      reloc(REL_CALL32, RS_FUNC, thunk, -4);
      b32(0);
      anchor = here + 5;
      return true;
    case P_RET:
      if (!m.imm)
        return false;
      b8(0xC2);
      b16((u32)m.imm);
      return true;
    case INT80:
      b8(0xCD);
      b8(0x80);
      return true;
    case WINCALL:  // call [its address word]
      b8(0xFF);
      b8(0x15);
      X86::importArgs(o, m.sym, (i32)m.imm);
      reloc(REL_ABS32, RS_IMPORT, m.sym, 0);
      b32(0);
      callEnd(m);
      return true;
    case WINPROBE: {
      if (!m.imm) {
        static const u8 dyn[] = {0x3D, 0x00, 0x10, 0x00, 0x00, 0x76, 0x10, 0x81, 0xEC, 0x00, 0x10, 0x00, 0x00, 0x85,
                                 0x04, 0x24, 0x2D, 0x00, 0x10, 0x00, 0x00, 0xEB, 0xE9, 0x29, 0xC4, 0x85, 0x04, 0x24};
        appendBytes(*buf, dyn, sizeof(dyn));
        return true;
      }
      u32 n = (u32)m.imm;
      b8(0x50);  // push eax (i386 passes arg0 in eax; also probes [esp - 4])
      b8(0xB8);
      b32((u32)-4096);  // mov eax, -4096
      b8(0x89);
      b8(0x24);
      b8(0x04);  // mov [esp + eax], esp
      b8(0x2D);
      b32(4096);  // sub eax, 4096
      b8(0x3D);
      b32((u32) - (i32)(n - 4));  // cmp eax, -(n - 4)
      b8(0x7F);
      b8((u8)(i8)-15);  // jg -15
      b8(0x89);
      b8(0xA4);
      b8(0x24);
      b32((u32) - (i32)(n - 4));  // mov [esp - (n - 4)], esp
      b8(0x58);                   // pop eax
      return true;
    }
    // SSE without SSE2: the ps forms of moves, bit operations and the splat
    case MOVDQU_LD:
    case MOVDQU_ST:
    case MOVDQA:
    case VZERO:
    case PXOR:
    case PAND:
    case POR:
    case PANDN:
    case PSHUFD:
    case VONES:
      if (!ps || (m.aux & X_MMX))
        return false;
      switch (m.op) {
      case MOVDQU_LD: rm(0, false, ((u32)(0x0F) << 8 | (u8)((u8)(m.aux & X_ALIGN ? 0x28 : 0x10))), r0, r1, m.imm); break;
      case MOVDQU_ST: rm(0, false, ((u32)(0x0F) << 8 | (u8)((u8)(m.aux & X_ALIGN ? 0x29 : 0x11))), r1, r0, m.imm); break;
      case MOVDQA: rr(0, false, 0x0F28, r0, r1); break;
      case VZERO: rr(0, false, 0x0F57, r0, r0); break;
      case VONES:
        rr(0, false, 0x0F57, r0, r0);
        rr(0, false, 0x0FC2, r0, r0);  // cmpeqps
        b8(0);
        break;
      case PSHUFD:
        if (r0 != r1)
          rr(0, false, 0x0F28, r0, r1);
        rr(0, false, 0x0FC6, r0, r0);
        b8((u32)m.imm);
        break;
      default:
        rr(0, false, ((u32)(0x0F) << 8 | (u8)((u8)(m.op == PXOR ? 0x57 : m.op == PAND ? 0x54
                                                                     : m.op == POR    ? 0x56
                                                                                      : 0x55))),
           r0, m.r[2]);
        break;
      }
      return true;
    // test ah, imm8 / and ah, imm8 / cmp ah, imm8
    case AHOP:
      b8(m.aux ? 0x80 : 0xF6);
      b8(m.aux == 0 ? 0xC4 : m.aux == 1 ? 0xE4
                                        : 0xFC);
      b8((u32)m.imm);
      return true;
    default: return false;
    }
  }

  void encode(const MInst& m, u8 reach, i64 here) override {
    u32 r0 = m.r[0], r1 = m.r[1], r2 = m.r[2];
    data = m.flags & MF_DATA;
    xreg = m.indexed() ? m.r[m.index] : NONE;
    xshift = m.shift;
    dataReg = NONE;
    if (data && !xshift)
      std::swap(xreg, dataReg);
    pcrel = m.flags & MF_PCREL;
    pcKind = RS_DATA;
    instHere = here;
    instBuf = buf->n;
    dataSym = m.sym;
    tail = 0;
    // a store to a global keeps its value in r[0]
    if (data && ((m.op >= ST8 && m.op <= ST64) || m.op == STF || m.op == MOVQ_ST || m.op == MOVBE_ST)) {
      r1 = r0;
      r0 = 0;
    }
    if (((m.op >= ADD && m.op <= XORI) || (m.op >= NEG && m.op <= SHRD) ||
         (((m.op >= FADD && m.op <= FMAX && m.op != FZERO) || m.op == CMPS) && !vexAll) ||
         (((m.op >= PADDB && m.op <= PSRLDQ) || (m.op >= PMINSB && m.op <= PMAXUD) ||
           (m.op >= BLENDVPS && m.op <= PBLENDVB) || (m.op >= PINSRD && m.op <= MOVSD_INS) || m.op == PCLMULQDQ) &&
          !(m.aux & (X_VEX | X_EVEX))) ||
         m.op == CMOVCC || m.op == CMOVCCM || (m.op == SETCC && m.nu) || m.op == VPTERNLOG ||
         m.op == VPDPBUSD || m.op == VPERMT2W || (m.op >= ADDM && m.op <= IMULM) || ((m.op >= FADDM && m.op <= FMAXM) && !vexAll) ||
         (m.op >= BTS && m.op <= BTCI)) &&
        r0 != r1)
      fatal("internal: two-address operands differ");
    // memory operands: the base after the registers, none for RIP relative
    // globals; as the stores: base and value
    u32 mb = data ? 0 : m.r[m.op <= CMOVCCM ? 2 : m.op <= CVTTF2SIM ? 1
                                                                    : 0],
        mv = m.r[data ? 0 : 1];
    if (m32 && enc32(m, r0, r1, mb, mv, reach, here))
      return;
    if (m.flags & MF_ADDR)
      b8(0x67);  // 32-bit effective address (SDM volume 1, 3.7.5)
    cur = &m;
    if (m.op < OP_COUNT) {
      if (u8 ef = ops[m.op].fmt) {
        u32 op = ops[m.op].base, fl = ef & 15;
        bool w = (fl & 2) ? !m.aux : (fl & 1) != 0;
        switch (ef >> 4) {
        case 1:
          rr(0, !m.aux, op, (fl & 1) ? r2 : r0, (fl & 4) ? r0 : (fl & 1) ? r0
                                                                         : r2);
          if (fl & 2)
            b8((u32)m.imm);
          break;
        case 2: rr(0, (fl & 8) ? true : !m.aux, op, fl & 7, r0); break;
        case 3:
          rr(0, !m.aux, op, fl & 7, r0);
          b8((u32)m.imm);
          break;
        case 4: rr((fl & 8) ? 0xF3 : 0, w, op, r0, r1, (fl & 4) != 0); break;
        case 5: rm(0, w, op, r0, (fl & 4) ? mb : r1, m.imm); break;
        case 6: rm((fl & 8) ? 0x66 : 0, (fl & 1) != 0, op, r1, r0, m.imm, (fl & 4) != 0); break;
        case 7:
          if ((fl & 8) && !fits32(m.imm))
            fatal("internal: immediate out of range");
          aluImm(fl & 7, r0, m.imm, !m.aux);
          break;
        case 8: {
          bool mem = fl == 1 || fl == 4 || fl == 6 || fl == 8 || fl == 10 || fl == 11 || fl == 12;
          bool sw = fl == 7 || fl == 8 ? !(m.aux & 2) : (fl == 9 || fl == 10);
          u32 reg = fl == 11 || fl == 12 ? r1 : r0;
          u32 v = fl == 4 || fl == 7 || fl == 8 || fl == 13 ? r0 : (fl <= 3 || fl == 15) ? r1
                                                                                         : 0;
          u32 rmr = fl == 11 || fl == 12 || fl == 13 ? r0 : mem                          ? mb
                                                        : fl == 0 || fl == 2 || fl == 15 ? r2
                                                                                         : r1;
          if ((m.aux & FP_F16) && fl != 2 && fl != 12 && fl != 13 && fl != 14) {
            if (m.op == CVTF2F || m.op == CVTF2FM) {
              static const u16 hcvt[] = {vxB(0, 6, 0x13), vxB(0, 5, 0x1D), vxB(0xF3, 5, 0x5A), vxB(0xF2, 5, 0x5A)};
              static const u8 hcvtN[] = {2, 4, 2, 8};
              u32 k = m.aux & 3;
              evexN = hcvtN[k];
              vxAm(X_EVEX | X_V128 | (k == 3 ? (u32)X_W : 0u), hcvt[k], r0, mem ? r0 : r1, mem ? mb : r1, mem, mem ? m.imm : 0);
              evexN = 64;
              break;
            }
            evexN = fl == 8 ? (sw ? 8 : 4) : 2;
            u8 p = (fl == 5 || fl == 6) ? 0 : 0xF3;
            vxAm(X_EVEX | X_V128 | (sw ? (u32)X_W : 0u), vxB(p, 5, (u8)op), reg, v, rmr, mem, mem ? m.imm : 0);
            evexN = 64;
            break;
          }
          u32 pfx = fl == 2 ? (ps ? 0u : 0x66u) : fl == 5 || fl == 6 ? (m.aux & 1 ? 0x66u : 0u)
                                              : fl == 12             ? 0x66u
                                              : fl == 13 || fl == 14 ? 0u
                                                                     : sse(m);
          sxm(pfx, (u8)op, reg, v, rmr, sw, mem, mem ? m.imm : 0);
          if (fl == 15)
            b8((u32)m.imm);
          break;
        }
        case 9: {
          bool un = fl & 1, mem = (fl & 8) || ((fl & 2) && (m.aux & X_MEM));
          vxm((u16)op, r0, un ? 0 : r1, un ? r1 : r2, mem, m.imm);
          if (fl & 4)
            b8((u8)m.imm);
          break;
        }
        case 10:
          vxm(vxB(0, 1, 0x0F), r0, 0, (fl & 1) ? r1 : r2, (fl & 2) && (m.aux & X_MEM), m.imm);
          b8((u8)op);
          break;
        case 11:
          if (m.nu == 2) {
            vxr(vxB(0x66, 1, (u8)(0xC0 | fl << 3 | (op & 15))), r0, r1, r2);
            break;
          }
          vxr(vxB(0x66, 1, (u8)op), fl & 7, r0, m.aux & (X_VEX | X_EVEX) ? r1 : r0);
          b8((u32)m.imm);
          break;
        case 12:
          if (op >> 8)
            b8(op >> 8);
          b8(op & 0xff);
          break;
        case 13:
          vexg(op >> 8 & 3, op >> 10, !m.aux, (u8)op, (fl & 8) ? (fl & 7) : r0,
               (fl & 8) ? r0 : fl == 0 ? r1
                           : fl == 1   ? r2
                                       : 0,
               fl == 0 ? r2 : r1);
          if (fl == 2)
            b8((u32)m.imm);
          break;
        case 14: vxAr(m.aux & ~(u32)X_W, (u16)op, r1, 0, r0); break;
        }
        return;
      }
    }
    switch (m.op) {
    case XSTK:
      if (m.aux > 0xff) {
        b8(m.aux >> 8);
        b8((m.aux & 0xff) + (u32)m.imm);
      } else
        b8(m.aux);
      break;
    case XMEM: rm(0, false, (u8)m.aux, m.aux >> 8, mb, m.imm); break;
    case XLDCW:
    case XSTCW: rm(0, false, 0xD9, m.op == XLDCW ? 5 : 7, mb, m.imm); break;
    case FNSTSW:
      b8(0xDF);
      b8(0xE0);
      break;
    case CMOVCCM: rm(0, !(m.aux & 1), ((u32)(0x0F) << 8 | (u8)((u8)(0x40 + (m.aux >> 1)))), r0, mb, m.imm); break;
    // 8-bit forms one below, 16-bit ones after 66
    case CMPMR:
    case ADDMR:
    case SUBMR:
    case ANDMR:
    case ORMR:
    case XORMR:
    case ADCMR:
    case SBBMR: {
      u8 o = m.op == CMPMR ? 0x39 : m.op == ADCMR ? 0x11
                                : m.op == SBBMR   ? 0x19
                                                  : (u8)rmwRow(rmwForms, countof(rmwForms), m.op).enc;
      rm(m.msize == 2 ? 0x66 : 0, m.msize == 8, (u8)(m.msize == 1 ? o - 1 : o), mv, mb, m.imm, m.msize == 1);
      break;
    }
    case TESTMI: {
      u32 sz = m.msize, v = m.aux;
      tail = sz == 1 ? 1 : sz == 2 ? 2
                                   : 4;
      rm(sz == 2 ? 0x66 : 0, sz == 8, (u8)(sz == 1 ? 0xF6 : 0xF7), 0, mb, m.imm);
      if (tail == 1)
        b8(v);
      else if (tail == 2)
        b16(v);
      else
        b32(v);
      break;
    }
    // the immediate sign extended from 8 bits where it fits
    case CMPMI:
    case ADDMI:
    case SUBMI:
    case ANDMI:
    case ORMI:
    case XORMI:
    case ADCMI:
    case SBBMI: {
      u32 e = m.op == CMPMI ? 7 : m.op == ADCMI ? 2
                              : m.op == SBBMI   ? 3
                                                : rmwRow(rmwForms, countof(rmwForms), m.op).encImm,
          sz = m.msize;
      i64 v = sz == 1 ? (i8)m.aux : sz == 2 ? (i16)m.aux
                                            : (i32)m.aux;
      tail = sz == 1 || fits8(v) ? 1 : sz == 2 ? 2
                                               : 4;
      rm(sz == 2 ? 0x66 : 0, sz == 8, (u8)(sz == 1 ? 0x80 : tail == 1 ? 0x83
                                                                      : 0x81),
         e, mb, m.imm);
      if (tail == 1)
        b8((u32)v);
      else if (tail == 2)
        b16((u32)v);
      else
        b32((u32)v);
      break;
    }
    case ADD: rr(m.aux == 3 ? 0x66 : 0, !m.aux, (u8)(m.aux == 2 ? 0x02 : 0x03), r0, r2, m.aux == 2); break;
    case OR: rr(m.aux == 3 ? 0x66 : 0, !m.aux, (u8)(m.aux == 2 ? 0x0A : 0x0B), r0, r2, m.aux == 2); break;
    case ADDI:
      if (m.aux == 2) {
        rr(0, false, 0x80, 0, r0, true);
        b8((u32)m.imm);
        break;
      }
      if (m.aux == 3) {
        if (fits8(m.imm)) {
          rr(0x66, false, 0x83, 0, r0);
          b8((u32)m.imm);
        } else {
          rr(0x66, false, 0x81, 0, r0);
          b16((u32)m.imm);
        }
        break;
      }
      if (!fits32(m.imm))
        fatal("internal: immediate out of range");
      aluImm(0, r0, m.imm, !m.aux);
      break;
    case INC:
    case DEC:
      if (m32)
        b8((u8)((m.op == INC ? 0x40 : 0x48) + r0));
      else
        rr(0, !m.aux, 0xFF, m.op == DEC, r0);
      break;
    // 0F A3 /r
    case BT: rr(0, !m.aux, 0x0FA3, r1, r0); break;
    case IMUL3:
      rex(!m.aux, r0, r1);
      if (fits8(m.imm)) {
        b8(0x6B);
        modrr(r0, r1);
        b8((u32)m.imm);
      } else {
        b8(0x69);
        modrr(r0, r1);
        b32((u32)m.imm);
      }
      break;
    case BSWAP:
      rex(!m.aux, 0, r0);
      b8(0x0F);
      b8(0xC8 + (r0 & 7));
      break;
    case TEST: rr(0, !m.aux, 0x85, m.nu > 1 ? r1 : r0, r0); break;
    // test r, imm: a byte immediate on byte registers, imm32 zero extended
    case TESTI:
      if (m.imm >= 0 && m.imm < 256 && (!m32 || r0 < 4)) {
        rr(0, false, 0xF6, 0, r0, true);
        b8((u32)m.imm);
      } else {
        rr(0, !m.aux && m.imm < 0, 0xF7, 0, r0);
        b32((u32)m.imm);
      }
      break;
    case SETCC: rr(0, false, ((u32)(0x0F) << 8 | (u8)((u8)(0x90 + m.imm))), 0, r0, true); break;
    case CQO:
      if (!m.aux)
        b8(0x48);
      b8(0x99);
      break;
    case MOVRI: movImm(r0, m.imm); break;
    case STI8:
    case STI16:
    case STI32:
    case STI64: {
      static const u8 sz[] = {1, 2, 4, 4};
      u32 k = m.op - STI8;
      tail = sz[k];
      rm(k == 1 ? 0x66 : 0, k == 3, k == 0 ? 0xC6 : 0xC7, 0, r0, m.imm);
      if (k == 0)
        b8(m.aux);
      else if (k == 1)
        b16(m.aux);
      else
        b32(m.aux);
      break;
    }
    case PREFETCH: rm(0, false, ((u32)(0x0F) << 8 | (u8)((u8)(m.aux & 8 ? 0x0D : 0x18))), m.aux & 7, r0, m.imm); break;
    case MOVBE_LD: rm(m.msize == 2 ? 0x66 : 0, m.msize == 8, 0x0F38F0, r0, r1, m.imm); break;
    case MOVBE_ST: rm(m.msize == 2 ? 0x66 : 0, m.msize == 8, 0x0F38F1, r1, r0, m.imm); break;
    case REPMOVSW:
      b8(0xF3);
      if (!m32)
        b8(0x48);
      b8(0xA5);
      break;
    case REPSTOSW:
      b8(0xF3);
      if (!m32)
        b8(0x48);
      b8(0xAB);
      break;
    case MFENCE:
      b8(0xF0);
      b8(0x83);
      b8(0x0C);
      b8(0x24);
      b8(0x00);
      break;
    case ATOMIC_CAS: {
      u32 sz = m.aux;
      if (m32 && sz == 8)
        fatal("internal: 64-bit atomic on i386");
      b8(0xF0);
      if (sz == 2)
        b8(0x66);
      if (sz == 8)
        b8(0x48);
      b8(0x0F);
      b8(sz == 1 ? 0xB0 : 0xB1);
      b8(0x0F);  // cmpxchg [rdi], rcx
      if (sz == 1) {
        b8(0x0F);
        b8(0xB6);
        b8(0xC0);
      } else if (sz == 2) {
        b8(0x0F);
        b8(0xB7);
        b8(0xC0);
      }
      break;
    }
    case ATOMIC_RMW: {
      u32 sz = m.aux & 0xf;
      if (m32 && sz == 8)
        fatal("internal: 64-bit atomic on i386");
      if (m.aux & 0x10) {
        u8 op = m.imm == AO_ADD ? 0x00 : m.imm == AO_OR ? 0x08
                                     : m.imm == AO_AND  ? 0x20
                                                        : 0x30;
        b8(0xF0);
        if (sz == 2)
          b8(0x66);
        if (sz == 8)
          b8(0x48);
        b8(sz == 1 ? op : (u8)(op + 1));
        b8(0x0F);  // [rdi], r/ecx (or cl)
        break;
      }
      if (m.imm == AO_ADD || m.imm == AO_XCHG) {
        if (sz == 8)
          b8(0x48);
        b8(0x89);
        b8(0xC8);  // mov r/eax, r/ecx
        if (m.imm == AO_ADD)
          b8(0xF0);
        if (sz == 2)
          b8(0x66);
        if (sz == 8)
          b8(0x48);
        if (m.imm == AO_ADD) {
          b8(0x0F);
          b8(sz == 1 ? 0xC0 : 0xC1);
        } else {
          b8(sz == 1 ? 0x86 : 0x87);
        }
        b8(0x07);  // [rdi], r/eax
      } else {
        if (sz == 2)
          b8(0x66);
        if (sz == 8)
          b8(0x48);
        b8(sz == 1 ? 0x8A : 0x8B);
        b8(0x07);  // mov r/eax, [rdi]
        if (sz == 8)
          b8(0x48);
        b8(0x89);
        b8(0xC2);  // mov r/edx, r/eax
        u8 op = m.imm == AO_OR ? 0x09 : m.imm == AO_AND ? 0x21
                                                        : 0x31;  // or / and / xor
        if (sz == 8)
          b8(0x48);
        b8(op);
        b8(0xCA);  // op r/edx, r/ecx
        b8(0xF0);
        if (sz == 2)
          b8(0x66);
        if (sz == 8)
          b8(0x48);
        b8(0x0F);
        b8(sz == 1 ? 0xB0 : 0xB1);
        b8(0x17);  // lock cmpxchg [rdi], r/edx
        i8 rel = -(i8)(10 + (sz == 2) + 3 * (sz == 8));
        b8(0x75);
        b8((u8)rel);
      }
      if (sz == 1) {
        b8(0x0F);
        b8(0xB6);
        b8(0xC0);
      } else if (sz == 2) {
        b8(0x0F);
        b8(0xB7);
        b8(0xC0);
      }
      break;
    }
    case LEAB:
      rex(true, r0, 0);
      b8(0x8D);
      b8((r0 & 7) << 3 | 5);
      b32((u32)(dest(m) - (here + 7)));
      break;
    case JMPR:
      rex(false, 0, r0);
      b8(0xFF);
      modrr(4, r0);
      break;
    case JMPT:
      rex(false, 0, 0, 0, r0);
      b8(0xFF);
      b8(0x24);
      b8((m32 ? 0x80 : 0xC0) | (r0 & 7) << 3 | 5);
      reloc(REL_ABS32, RS_FUNC, f.index, boff[m.sym]);
      b32(0);
      break;
    case JCC: {
      i64 d = dest(m) - here;
      if (reach == 0) {
        b8(0x70 + (u32)m.imm);
        b8((u32)(d - 2));
      } else {
        b8(0x0F);
        b8(0x80 + (u32)m.imm);
        b32((u32)(d - 6));
      }
      break;
    }
    case P_J: {
      i64 d = dest(m) - here;
      if (reach == 0) {
        b8(0xEB);
        b8((u32)(d - 2));
      } else {
        b8(0xE9);
        b32((u32)(d - 5));
      }
      break;
    }
    // 66 0F 3A 0B (sd) / 0A (ss) ib, VEX.LIG with the source in vvvv; AVX512-FP16 vrndscalesh
    case ROUNDS:
      if (m.aux & FP_F16)
        vxAr(X_EVEX | X_V128, vxB(0, 3, 0x0A), r0, r1, r1);
      else
        vxAr(vexAll ? (u32)(X_VEX | X_V128) : 0u, vxB(0x66, 3, m.aux & 1 ? 0x0B : 0x0A), r0, r1, r1);
      b8((u32)m.imm);
      break;
    // VEX.LIG.66.0F38 B9 (vfmsub231 BB, vfnmadd231 BD, vfnmsub231 BF; 213: A9..AF),
    // W1 for doubles; packed B8..BE / A8..AE in a vector unit's VEX.256 or EVEX.512; MAP6 for f16
    case VFMADD: {
      // FMA4 (AMD64 Architecture Programmer's Manual, volume 6: VEX.66.0F3A
      // 68..6B vfmadd ps, pd, ss, sd, 6C.. vfmsub, 78.. vfnmadd, 7C.. vfnmsub,
      // the fourth register in the immediate): d = r2 * (r3 or memory) + d
      // with W0, d = r2 * d + (r3 or memory) with W1
      if (fma4) {
        static const u8 f4[] = {0x68, 0x78, 0x6C, 0x7C};
        bool packed = m.aux & X_VEX, mem = m.aux & X_MEM, f213 = m.aux & X_FMA213;
        u32 aux = (packed ? m.aux & ~(u32)X_W : X_VEX | X_V128) | (m.aux & X_MEM) | (f213 ? (u32)X_W : 0u);
        tail = 1;
        vxAm(aux, vxB(0x66, 3, (u8)(f4[m.aux >> X_FMA & 3] + (packed ? 0 : 2) + (m.aux & X_W ? 1 : 0))), r0, r2, m.r[3], mem, m.imm);
        b8((zi(r0) & 15) << 4);
        break;
      }
      static const u8 form[] = {0, 4, 2, 6};
      bool packed = m.aux & (X_VEX | X_EVEX), mem = m.aux & X_MEM, f16 = (m.aux >> X_LANE & 3) == 1;
      u32 aux = packed ? (f16 ? (m.aux & ~(u32)X_W) : m.aux)
                       : ((f16 ? (u32)X_EVEX : (u32)X_VEX) | X_V128 | (m.aux & (X_W | X_MEM)));
      u8 base = m.aux & X_FMA213 ? (packed ? 0xA8 : 0xA9) : (packed ? 0xB8 : 0xB9);
      if (f16 && !packed && mem)
        evexN = 2;
      vxAm(aux, vxB(0x66, f16 ? 6 : 2, (u8)(base + form[m.aux >> X_FMA & 3])), r0, r2, m.r[3], mem, m.imm);
      evexN = 64;
      break;
    }
    case MOVQ_FX:
      if (m.aux & FP_F16)
        vxAr(X_EVEX | X_V128, vxB(0x66, 5, 0x6E), r0, 0, r1);
      else if (m.aux & X_EVEX)
        vxr(vxB(0x66, 1, 0x6E), r0, 0, r1);
      else
        sxr(0x666E, r0, 0, r1, true);
      break;
    case MOVQ_XF:
      if (m.aux & FP_F16)
        vxAr(X_EVEX | X_V128, vxB(0x66, 5, 0x7E), r1, 0, r0);
      else if (m.aux & X_EVEX)
        vxr(vxB(0x66, 1, 0x7E), r1, 0, r0);
      else
        sxr(0x667E, r1, 0, r0, !m.imm);
      break;  // imm 1: movd
    case LDF:
      if (m.aux & FP_F16) {
        evexN = 2;
        vxAm(X_EVEX | X_V128, vxB(0xF3, 5, 0x10), r0, 0, r1, true, m.imm);
        evexN = 64;
      } else if (m.aux & X_FLT)
        vxAm(0, vxB(m.aux & 1 ? 0xF3 : 0x66, 1, m.aux & 1 ? 0x7E : 0x6E), r0, 0, r1, true, m.imm);
      else
        sxm(sse(m), 0x10, r0, 0, r1, false, true, m.imm);
      break;
    case PAND:
    case PANDN:
    case POR:
    case PXOR: {
      bool fp = (m.aux & X_FLT) && (m.aux & X_VEX);
      u8 op = m.op == PAND ? (fp ? 0x54 : 0xDB) : m.op == PANDN ? (fp ? 0x55 : 0xDF)
                                              : m.op == POR     ? (fp ? 0x56 : 0xEB)
                                                                : (fp ? 0x57 : 0xEF);
      vxm(vxB(fp ? 0 : 0x66, 1, op), r0, r1, r2, m.aux & X_MEM, m.imm);
      break;
    }
    // EVEX vmovdqu8/16 (F2), 32/64 (F3), W for 16 and 64; float vectors in FP domain
    case MOVDQU_LD:
    case MOVDQU_ST: {
      u32 lg = m.aux >> X_LANE & 3;
      u32 aux = m.aux & X_EVEX ? (m.aux & ~X_W) | (lg & 1) : m.aux;
      bool ld = m.op == MOVDQU_LD;
      if ((m.aux & X_FLT) && !(m.aux & X_MMX) && lg >= 2) {
        u8 pp = lg == 3 ? 0x66 : 0;
        u8 op = (u8)((m.aux & X_ALIGN ? 0x28 : 0x10) + !ld);
        vxAm(aux, vxB(pp, 1, op), ld ? r0 : r1, 0, ld ? r1 : r0, true, m.imm);
        break;
      }
      u8 pp = m.aux & X_MMX ? 0 : m.aux & X_ALIGN         ? 0x66
                              : m.aux & X_EVEX && lg <= 1 ? 0xF2
                                                          : 0xF3;
      vxAm(aux, vxB(pp, 1, ld ? 0x6F : 0x7F), ld ? r0 : r1, 0, ld ? r1 : r0, true, m.imm);
      break;
    }
    case VZERO:
      vxr((m.aux & X_FLT) && (m.aux & X_VEX) ? vxB(0, 1, 0x57) : vxB(0x66, 1, 0xEF), r0, r0, r0);
      break;
    // EVEX compares write masks: all ones by vpternlogd 0xff instead
    case VONES:
      if (m.aux & X_EVEX) {
        vxr(vxB(0x66, 3, 0x25), r0, r0, r0);
        b8(0xFF);
      } else if ((m.aux & X_FLT) && (m.aux & X_VEX)) {
        vxr(vxB(0, 1, 0xC2), r0, r0, r0);
        b8(0x0F);
      } else
        vxr(vxB(0x66, 1, 0x76), r0, r0, r0);
      break;
    case VPBROADCAST: {
      u8 op = m.imm == 1 ? 0x78 : m.imm == 2 ? 0x79
                              : m.imm == 4   ? 0x58
                              : m.imm == 8   ? 0x59
                              : m.imm == 16  ? 0x18
                                             : 0x19;
      vxr(vxB(0x66, 2, op), r0, 0, r1);
      break;
    }
    case VZEROUPPER:
      b8(0xC5);
      b8(0xF8);
      b8(0x77);
      break;
    case VMACHE:
    case VMACHM: mach512(m); break;
    case VMACH:
    case VMACHG:
    case VMACHX: {
      const u32 x = (u32)m.imm, digit = x >> 25 & 7;
      const u16 pmo = x & 0xfff;
      if (!m.nd)
        vxr(pmo, r0, 0, r1);
      else if (x & XM_GROUP)
        vxr(pmo, digit, r0, r1);
      else if (x & XM_UNARY)
        vxr(pmo, x & XM_RM ? r1 : r0, 0, x & XM_RM ? r0 : r1);
      else
        vxr(pmo, r0, r1, r2);
      if (x & XM_IMM)
        b8(x >> 16);
      break;
    }
    case VPROLI:
      vxr(vxB(0x66, 1, 0x72), 1, r0, r1);
      b8((u32)m.imm);
      break;
    case PMOVMSKB:
      if (m.aux & X_FLT)
        vxr(vxB((m.aux >> X_LANE & 3) == 3 ? 0x66 : 0, 1, 0x50), r0, 0, r1);
      else
        vxr(vxB(0x66, 1, 0xD7), r0, 0, r1);
      break;
    // W0 forms; EVEX scales disp8 by the memory operand, a half, quarter
    // or eighth of the 64 bytes (pmovzx/pmovsx 3x/2x, vpmov F3 3x)
    case VSPLATL:
      evexN = m.msize == 0x18 ? 4 : 8;
      vxAm(m.aux, m.msize == 0x12 ? vxB(0xF2, 1, 0x12) : vxB(0x66, 2, m.msize), r0, 0, r1, true, m.imm);
      evexN = 64;
      break;
    case PMOVX:
    case VPMOVT: {
      static const u8 n[] = {32, 16, 8, 32, 16, 32};
      u32 aux = m.aux & ~(u32)X_W;
      evexN = n[m.msize & 7];
      if (m.op == PMOVX)
        vxAm(aux, vxB(0x66, 2, m.msize), r0, 0, r1, true, m.imm);
      else
        vxAm(aux, vxB(0xF3, 2, m.msize), r1, 0, r0, true, m.imm);
      evexN = 64;
      break;
    }
    case VPERMQ:
      vxAr(m.aux | X_W, vxB(0x66, 3, 0x00), r0, 0, r1);
      b8((u32)m.imm);
      break;
    case PMOVXR:
      vxAr(m.aux & ~(u32)X_W, vxB(0x66, 2, m.msize), r0, 0, r1);
      break;
    case VPERM2I128:
      vxr(vxB(0x66, 3, (m.aux & X_FLT) ? 0x06 : 0x46), r0, r1, r2);
      b8((u32)m.imm);
      break;
    case VEXTRACTI128:
      vxAr(m.aux & ~(u32)X_W, vxB(0x66, 3, (m.aux & X_FLT) ? 0x19 : 0x39), r1, 0, r0);
      b8(m.imm ? (u32)m.imm : 1u);
      break;
    case VEXTRACTI64X4:
      vxAr(m.aux | X_W, vxB(0x66, 3, 0x3B), r1, 0, r0);
      b8((u32)m.imm);
      break;
    // SDM vol. 2: VEX.256.66.0F38.W0 5A, VEX.256.66.0F3A.W0 38 and 39 /r ib;
    // EVEX.512 the same opcodes (Tuple4: disp8 by 16)
    case VBCASTI128:
    case VINSERTI128:
    case VEXTRACTM: {
      u32 blk = m.aux >> X_BLK & 3;
      evexN = 16;
      if (m.op == VBCASTI128)
        vxm(vxB(0x66, 2, 0x5A), r0, 0, r1, true, m.imm);
      else {
        tail = 1;
        if (m.op == VINSERTI128)
          vxm(vxB(0x66, 3, (m.aux & X_FLT) ? 0x18 : 0x38), r0, r1, r2, m.msize != 0, m.imm);
        else
          vxm(vxB(0x66, 3, (m.aux & X_FLT) ? 0x19 : 0x39), r1, 0, r0, true, m.imm);
      }
      evexN = 64;
      if (m.op != VBCASTI128)
        b8(blk);
      break;
    }
    // F16C (SDM vol. 2: VEX.66.0F38.W0 13 /r, VEX.66.0F3A.W0 1D /r ib), the
    // halves in a memory operand of half the vector; imm8 4: MXCSR.RC
    case VCVTPH2PS:
    case VCVTPS2PH: {
      bool ld = m.op == VCVTPH2PS;
      evexN = 32;
      if (ld)
        vxm(vxB(0x66, 2, 0x13), r0, 0, r1, m.msize, m.imm);
      else
        vxm(vxB(0x66, 3, 0x1D), r1, 0, r0, m.msize != 0, m.imm);
      evexN = 64;
      if (!ld)
        b8(4);
      break;
    }
    // SDM vol. 2: cvtps2pd (0F 5A /r, VEX.256 from 128 bits of memory),
    // cvtpd2ps (66 0F 5A /r, VEX.256 into an xmm register)
    case CVTPS2PD:
      evexN = (m.aux & X_V128) ? 8 : (m.aux & X_V256) ? 16
                                                      : 32;
      vxm(vxB(0, 1, 0x5A), r0, 0, r1, true, m.imm);
      evexN = 64;
      break;
    case CVTPD2PS: vxr(vxB(0x66, 1, 0x5A), r0, 0, r1); break;
    case VPINSRW:
      tail = 1;
      vxm(vxB(0x66, 1, 0xC4), r0, r1, r2, true, m.imm);
      b8(0);
      break;
    case VPEXTRW:
      tail = 1;
      vxm(vxB(0x66, 3, 0x15), r1, 0, r0, true, m.imm);
      b8(0);
      break;
    case KCMPF: {
      u32 kr = 2u + ((m.aux >> X_KREG) & 3u);
      bool f16 = (m.aux >> X_LANE & 3) == 1;
      vxAr(X_EVEX | (f16 ? 0u : (m.aux & X_W)), f16 ? vxB(0, 3, 0xC2) : vxB(m.aux & X_W ? 0x66 : 0, 1, 0xC2), kr, r0, r1);
      b8((u8)m.imm);
      break;
    }
    // k2..k5 (2 + (aux >> X_KREG & 3)) in the reg or r/m field
    case KCMPEQ:
    case KCMPGT:
    case KCMPLT:
    case KCMPUGT:
    case KCMPULT:
    case VPMOVM2:
    case VPMOVB2M:
    case VPTESTMB: {
      bool mem = m.aux & X_MEM;
      u32 lg = mem ? (m.aux >> X_LANE & 3) : (u32)m.imm;
      u32 kr = 2u + ((m.aux >> X_KREG) & 3u);
      u32 aux = X_EVEX;
      if (m.op == KCMPLT || m.op == KCMPULT || m.op == KCMPUGT) {
        if (lg & 1)
          aux |= X_W;
        if (mem)
          tail = 1;
        u8 op = m.op == KCMPLT ? (lg <= 1 ? 0x3F : 0x1F) : (lg <= 1 ? 0x3E : 0x1E);
        vxAm(aux, vxB(0x66, 3, op), kr, r0, r1, mem, m.imm);
        b8(m.op == KCMPUGT ? 6 : 1);
      } else if (m.op == KCMPEQ || m.op == KCMPGT) {
        bool gt = m.op == KCMPGT;
        if (lg == 3)
          aux |= X_W;
        vxAm(aux, vxB(0x66, lg == 3 ? 2 : 1, lg == 3 ? (gt ? 0x37 : 0x29) : (u8)((gt ? 0x64 : 0x74) + lg)), kr, r0, r1, mem,
             m.imm);
      } else if (m.op == VPMOVM2) {
        if (lg & 1)
          aux |= X_W;
        vxAr(aux, vxB(0xF3, 2, lg <= 1 ? 0x28 : 0x38), r0, 0, kr);
      } else if (m.op == VPMOVB2M) {
        vxAr(aux, vxB(0xF3, 2, 0x29), 2, 0, r0);
      } else {
        vxAr(aux, vxB(0x66, 2, 0x26), 2, r0, r0);
      }
      break;
    }
    // kortestq, d, w, b for lanes of 1, 2, 4, 8 bytes: W1 for q and d, 66 for d and b
    case KORTESTQ:
      b8(0xC4);
      b8(0xE1);
      b8((m.imm <= 1 ? 0x80u : 0u) | 0x78 | (m.imm & 1));
      b8(0x98);
      b8(0xD2);
      break;
    case KMOVQG:
      vxAr(X_VEX | X_V128 | X_W, vxB(0xF2, 1, 0x93), r0, 0, 2);
      break;
    case VCVTUSI2F:
    case VCVTUSI2FM: {
      bool f16 = (m.aux & FP_F16) != 0, sw = !(m.aux & 2);
      evexN = sw ? 8 : 4;
      vxAm(X_EVEX | X_V128 | (sw ? (u32)X_W : 0u), vxB(f16 ? 0xF3 : (u8)sse(m), f16 ? 5 : 1, 0x7B), r0, r0,
           m.op == VCVTUSI2FM ? mb : r1, m.op == VCVTUSI2FM, m.imm);
      evexN = 64;
      break;
    }
    case VCVTTF2USI:
    case VCVTTF2USIM: {
      bool f16 = (m.aux & FP_F16) != 0;
      evexN = f16 ? 2 : m.aux & 1 ? 8
                                  : 4;
      vxAm(X_EVEX | X_V128 | (m32 ? 0u : (u32)X_W), vxB(f16 ? 0xF3 : (u8)sse(m), f16 ? 5 : 1, 0x78), r0, 0,
           m.op == VCVTTF2USIM ? mb : r1, m.op == VCVTTF2USIM, m.imm);
      evexN = 64;
      break;
    }
    case MULX:
      vexg(3, 2, !m.aux, 0xF6, r0, m.nd > 1 ? r1 : r0, m.nd > 1 ? r2 : r1);
      break;
    case VPDPBUSD: vxr(vxB(0x66, 2, 0x50), r0, r2, m.r[3]); break;
    case VPERMT2W: vxr(vxB(0x66, 2, 0x7D), r0, r2, m.r[3]); break;
    case VPTERNLOG:
      vxr(vxB(0x66, 3, 0x25), r0, r2, m.r[3]);
      b8((u32)m.imm);
      break;
    case BLENDVPS:
    case BLENDVPD:
    case PBLENDVB: {
      u8 k = (u8)(m.op - BLENDVPS);
      if (m.aux & X_VEX) {
        vxr(vxB(0x66, 3, (u8)(0x4A + k)), r0, r1, r2);
        b8((zi(m.r[3]) & 15) << 4);
      } else {
        static const u8 sop[] = {0x14, 0x15, 0x10};
        vxr(vxB(0x66, 2, sop[k]), r0, 0, r2);
      }
      break;
    }
    case VPBROADCASTG: {
      u32 lg = m.aux >> X_LANE & 3;
      vxr(vxB(0x66, 2, lg == 0 ? 0x7A : lg == 1 ? 0x7B
                                                : 0x7C),
          r0, 0, r1);
      break;
    }
    case CMOVCC: rr(0, !m.aux, ((u32)(0x0F) << 8 | (u8)((u8)(0x40 + m.imm))), r0, r2); break;
    // SSE4.2 CRC32 (Intel SDM vol. 2A): F2 [REX] 0F 38 F0/F1 /r
    case CRC32:
      if (m.aux == 1) {
        if (m.msize)
          rm(0xF2, false, 0x0F38F0, r0, r2, m.imm);
        else
          rr(0xF2, false, 0x0F38F0, r0, r2, true);
      } else {
        if (m.aux == 2)
          b8(0x66);
        if (m.msize)
          rm(0xF2, m.aux == 8, 0x0F38F1, r0, r2, m.imm);
        else
          rr(0xF2, m.aux == 8, 0x0F38F1, r0, r2);
      }
      break;
    // VEX.L0.F2.0F.W1 92: kmovq k1, r64
    case KMOVK1:
      b8(0xC4);
      b8(1u << 7 | 1u << 6 | (~r0 >> 3 & 1) << 5 | 1);
      b8(1u << 7 | 15u << 3 | 3);
      b8(0x92);
      modrr(1, r0);
      break;
    case WINCALL:  // call [rip + its address word]
      b8(0xFF);
      b8(0x15);
      reloc(REL_PC32, RS_IMPORT, m.sym, -4);
      b32(0);
      break;
    case WINPROBE: {
      if (!m.imm) {
        static const u8 dyn[] = {0x48, 0x3D, 0x00, 0x10, 0x00, 0x00, 0x76, 0x12, 0x48, 0x81, 0xEC, 0x00, 0x10, 0x00, 0x00, 0x85,
                                 0x04, 0x24, 0x48, 0x2D, 0x00, 0x10, 0x00, 0x00, 0xEB, 0xE6, 0x48, 0x29, 0xC4, 0x85, 0x04, 0x24};
        appendBytes(*buf, dyn, sizeof(dyn));
        break;
      }
      u32 n = (u32)m.imm;
      static const u8 p1[] = {0x48, 0xC7, 0xC0};
      static const u8 p2[] = {0x48, 0x89, 0x24, 0x04, 0x48, 0x2D};
      static const u8 p3[] = {0x48, 0x3D};
      static const u8 p4[] = {0x7F, (u8)(i8)-18, 0x48, 0x89, 0xA4, 0x24};
      appendBytes(*buf, p1, sizeof(p1));
      b32((u32)-4096);  // mov rax, -4096
      appendBytes(*buf, p2, sizeof(p2));
      b32(4096);  // mov [rsp + rax], rsp; sub rax, 4096
      appendBytes(*buf, p3, sizeof(p3));
      b32((u32) - (i32)n);  // cmp rax, -n
      appendBytes(*buf, p4, sizeof(p4));
      b32((u32) - (i32)n);  // jg -18; mov [rsp - n], rsp
      break;
    }
    case SYSCALL:
      if (macos) {
        // Darwin x86-64 BSD syscalls: class 0x2000000 | nr in eax, CF=1 -> -errno
        static const u8 macSys[] = {0x0D, 0x00, 0x00, 0x00, 0x02, 0x0F, 0x05, 0x73, 0x03, 0x48, 0xF7, 0xD8};
        appendBytes(*buf, macSys, sizeof(macSys));
      } else {
        b8(krnl ? 0xCD : 0x0F);
        b8(krnl ? 0x80 : 0x05);
      }
      break;
    case P_LA:
    case P_LAF:
      // at a fixed address of 31 bits: mov r32, imm32
      if (fixedLow && !m.imm) {
        rex(false, 0, r0);
        b8(0xB8 + (r0 & 7));
        reloc(REL_ABS32, m.op == P_LAF ? RS_FUNC : RS_DATA, m.sym, 0);
        b32(0);
        break;
      }
      rex(!x32 || m.imm, r0, 0);
      b8(m.imm ? 0x8B : 0x8D);
      b8(0x05 | (r0 & 7) << 3);  // rip relative
      reloc(m.imm ? REL_GOTPCREL : REL_PC32, m.op == P_LAF ? RS_FUNC : RS_DATA, m.sym, -4);
      b32(0);
      break;
    case P_TLS:
      if (pe) {  // the offset in the module's block: mov r0, sym@secrel
        rex(false, 0, r0);
        b8(0xB8 | (r0 & 7));
        reloc(REL_SECREL, RS_DATA, m.sym, 0);
        b32(0);
        break;
      }
      if (m32) {
        b8(0x65);  // mov r0, gs:0
        b8(0x8B);
        b8(0x05 | r0 << 3);
        b32(0);
        b8(0x8D);  // lea r0, [r0 + sym@ntpoff]
        b8(0x80 | r0 << 3 | r0);
        reloc(REL_TPOFF32, RS_DATA, m.sym, 0);
        b32(0);
        break;
      }
      b8(0x64);  // mov %fs:0, %reg
      rex(!x32, r0, 0);
      b8(0x8B);
      b8(0x04 | (r0 & 7) << 3);
      b8(0x25);
      b32(0);
      if (gottpoff) {
        if (x32 && r0 < 8)
          b8(0x40);        // the sequence of the psABI: a linker may rewrite it
        rex(!x32, r0, 0);  // add sym@GOTTPOFF(%rip), %reg
        b8(0x03);
        b8(0x05 | (r0 & 7) << 3);
        reloc(REL_GOTTPOFF, RS_DATA, m.sym, -4);
        b32(0);
      } else {
        rex(!x32, r0, r0);  // lea sym@TPOFF(%reg), %reg
        b8(0x8D);
        b8(0x80 | (r0 & 7) << 3 | (r0 & 7));
        if ((r0 & 7) == 4)
          b8(0x24);
        reloc(REL_TPOFF32, RS_DATA, m.sym, 0);
        b32(0);
      }
      break;
    case P_CALLR:
      if (m.msize)
        rm(0, false, 0xFF, 2, r0, m.imm);
      else {
        rex(false, 0, r0);
        b8(0xFF);
        modrr(2, r0);
      }
      if (m32)
        callEnd(m);
      break;
    case P_CALL:
    case P_TAIL:
      if (m.nu) {
        rex(false, 0, r0);
        b8(0xFF);
        modrr(4, r0);
        break;
      }
      b8(m.op == P_CALL ? 0xE8 : 0xE9);
      reloc(REL_CALL32, RS_FUNC, m.sym, -4);
      b32(0);
      if (m32 && m.op == P_CALL)
        callEnd(m);
      break;
    case P_ENTRY: break;
    case PUSH:
    case POP:
      if (!m32 && (r0 & 8))
        b8(0x41);
      b8((u32)((m.op == PUSH ? 0x50 : 0x58) + (r0 & 7)));
      break;
    }
  }
};
}  // namespace

void X86::emit(MFunc& f, Obj& o) {
  X64Emitter e(f, o, ext & (EXT_AVX | EXT_AVX2 | EXT_AVX512), m32, m32 && !(ext & EXT_SSE2), macho, krnl);
  e.fma4 = ext & EXT_FMA4;
  e.pic = pic;
  e.fixedLow = fixedLow;
  e.gottpoff = object;
  e.pe = pe;
  e.x32 = ptr32;
  // the thunk of the PC base (the anchor of the code that precedes it in
  // the layout is the previous sizing round's, unchanged in the last one)
  bool base = false;
  for (MBlock& b : f.blocks)
    for (MInst& m : b.insts) {
      if ((m.flags & MF_DBG) || m.op != PCBASE)
        continue;
      if (base)
        fatal("internal: '%s' sets its PC base twice", S(f.name));
      base = true;
      e.thunk = pcThunk(o, m.r[0]);
    }
  e.run();
}

// what an object's name of a stdcall function needs
void X86::importArgs(Obj& o, u32 k, i32 bytes) {
  while (o.importArgs.n <= k)
    o.importArgs.push(-1);
  i32& a = o.importArgs[k];
  a = a == -1 || a == bytes ? bytes : -2;
}

u32 X86::peExit(Obj& o) {
  Sym exit = strtab.intern("kernel32.dll!ExitProcess");
  u32 k = 0;
  while (k < o.imports.n && o.imports[k] != exit)
    k++;
  if (k == o.imports.n)
    o.imports.push(exit);
  return k;
}

void X86::emitStart(Obj& o, u32 mainIdx, u8 mainTy, bool args) {
  if (m32) {
    emitStart32(o, mainIdx, mainTy, args);
    return;
  }
  bool mainRet = mainTy != IT_VOID;
  StartCode c{o};
  if (pe) {
    // the loader calls the entry like a function (rsp % 16 == 8); argc and
    // argv from the runtime (Target::argsFn), the result to ExitProcess
    c.put({0x48, 0x83, 0xEC, 0x28});  // sub rsp, 40
    o.startCfi.push(CfiEvent{o.text.n, CFI_DEF, 0, 48});
    if (args) {
      c.call(startFn(o));
      c.put({0x8B, 0x08});              // mov ecx, [rax]
      c.put({0x48, 0x8D, 0x50, 0x08});  // lea rdx, [rax+8]
    }
    c.call(mainIdx);
    c.result(mainRet, 1);  // mov ecx, eax or xor ecx, ecx
    c.put({0xFF, 0x15});
    c.word(Reloc{0, REL_PC32, RS_IMPORT, peExit(o), -4});
    c.put({0xCC});
  } else if (macho) {
    // dyld enters LC_MAIN like a C function (rdi = argc, rsi = argv, rsp % 16 == 8)
    c.put({0x55});  // push rbp
    c.call(mainIdx);
    c.result(mainRet, 7);                   // mov edi, eax or xor edi, edi
    c.put({0xB8, 0x01, 0x00, 0x00, 0x02});  // mov eax, SYS_exit (BSD class 2 | 1)
    c.put({0x0F, 0x05});
  } else {
    // argc at rsp (below 2^31, the 32-bit load extends it), argv above it
    if (krnl)
      c.put({0x48, 0x83, 0xC4, 0x08});  // add rsp, 8: krnl enters at init_sp - 8, as a C function
    if (args) {
      c.put({0x8B, 0x3C, 0x24});                             // mov edi, [rsp]
      c.put({0x48, 0x8D, 0x74, 0x24, (u8)(ptrBits() / 8)});  // lea rsi, [rsp+8]
    }
    c.call(mainIdx);
    if (krnl) {
      c.result(mainRet, 3);  // mov ebx, eax or xor ebx, ebx
      // a zeroed abi::IoRing (1344 bytes, aligned to 64) on the stack with a kExit SQE
      c.put({0x48, 0x83, 0xE4, 0xC0});                    // and rsp, -64
      c.put({0x48, 0x81, 0xEC, 0x40, 0x05, 0x00, 0x00});  // sub rsp, 1344
      c.put({0x48, 0x89, 0xE7, 0x31, 0xC0});              // mov rdi, rsp; xor eax, eax
      c.put({0xB9, 0xA8, 0x00, 0x00, 0x00});              // mov ecx, 168
      c.put({0xFC, 0xF3, 0x48, 0xAB});                    // cld; rep stosq
      c.exitRing();
      c.put({0x89, 0x5C, 0x24, 0x5C});        // mov [rsp+92], ebx (op_flags)
      c.put({0x48, 0x89, 0xE7, 0x31, 0xF6});  // mov rdi, rsp; xor esi, esi
      c.enterRing();
    } else {
      c.result(mainRet, 7);                                               // mov edi, eax or xor edi, edi
      c.put({0xB8, 60, 0x00, 0x00, (u8)(ptr32 ? 0x40 : 0), 0x0F, 0x05});  // mov eax, exit; syscall
    }
  }
}

void X86::applyReloc(Obj& o, const Reloc& r, u64 P, u64 S) {
  // i386 addresses are modulo 2^32: an address with a large constant added
  // (folded pointer arithmetic) wraps as the program's own sums do
  if (r.kind == REL_ABS64) {
    setN(&o.text[r.off], S, 8, bigEndian);
    return;
  }
  if (r.kind == REL_ABS32) {
    if (!fits32((i64)S) && !m32)
      fatal("relocation out of range");
    setN(&o.text[r.off], S, 4, bigEndian);
    return;
  }
  if (r.kind == REL_TPOFF32) {
    if (!fits32((i64)S) && !m32 && !ptr32)
      fatal("TLS relocation out of range");
    setN(&o.text[r.off], (u32)S, 4, bigEndian);
    return;
  }
  if (r.kind == REL_GOTTPOFF || r.kind == REL_GOTPCREL)
    fatal("internal: GOT relocation in direct link");
  i64 d = (i64)(S - P);
  if (!fits32(d) && !m32 && !ptr32)  // 32-bit addresses wrap
    fatal("relocation out of range");
  u32 v = (u32)d;
  setN(&o.text[r.off], v, 4, bigEndian);
}

// IMAGE_REL_I386_DIR32 and REL32, IMAGE_REL_AMD64_ADDR32 and REL32..REL32_5:
// relative to the end of the field (plus trailing immediate bytes)
u16 X86::coffReloc(const Reloc& r, i64& addend) {
  if (r.kind == REL_ABS32)
    return m32 ? 6 : 2;
  if (!m32 && r.kind >= REL_PC32 && r.kind <= REL_PC32_5) {
    u32 tail = r.kind - REL_PC32;
    addend += 4 + tail;
    return (u16)(4 + tail);
  }
  if (r.kind == REL_SECREL)
    return 11;
  addend += 4;
  return m32 ? 20 : 4;
}

const char* X86::opName(u16 op) { return nthStr(names, op); }

const char* X86::regName(u32 r, char* buf) {
  if (m32 && r < 8)
    return nthStr(regNames32, r);
  if (r < 16)
    return nthStr(regNames, r);
  if (isX87(r)) {
    snprintf(buf, REG_NAME_SIZE, "fp%u", r - FP0);
    return buf;
  }
  if (r >= XMM0 && r < XMM0 + 16) {
    snprintf(buf, REG_NAME_SIZE, "xmm%u", r - XMM0);
    return buf;
  }
  if (r >= MM0 && r < MM0 + 8) {
    snprintf(buf, REG_NAME_SIZE, "mm%u", r - MM0);
    return buf;
  }
  if (r >= ZMM16 && r < ZMM16 + 16) {
    snprintf(buf, REG_NAME_SIZE, "zmm%u", 16 + r - ZMM16);
    return buf;
  }
  snprintf(buf, REG_NAME_SIZE, "v%u", r - VREG0);
  return buf;
}

u8 X86::symKind(u16 op) {
  return stdSymKind(op, op == P_J || op == JCC || op == LEAB || op == JMPT, P_CALL, P_TAIL, P_LAF, P_LA, op == P_TLS);
}

}  // namespace x86

Target* targetX86_64() { return new x86::X86(false, false); }
Target* targetX32() { return new x86::X86(false, false, false, false, true); }
Target* targetX86_64MacOS() { return new x86::X86(false, true); }
Target* targetX86_64Krnl() { return new x86::X86(false, false, true); }
Target* targetX86_64Windows() { return new x86::X86(false, false, false, true); }

// AMD64 psABI: PLT32 for calls, PC32 for local addresses, GOTPCREL for interposable addresses.
// i386: R_386_32 for absolute addresses, R_386_PC32 for calls
void x86::X86::elfRelocs(const Reloc& r, Vec<ElfReloc>& out) {
  if (m32) {
    out.push(ElfReloc{r.off, r.kind == REL_ABS32 ? 1u : r.kind == REL_TPOFF32 ? 17u
                                                                              : 2u,
                      0, false});
    return;
  }
  u32 type = r.kind == REL_CALL32 ? 4u : r.kind == REL_TPOFF32 ? 23u
                                     : r.kind == REL_GOTTPOFF  ? 22u
                                     : r.kind == REL_GOTPCREL  ? 9u
                                     : r.kind == REL_ABS32     ? 11u
                                     : r.kind == REL_ABS64     ? 1u
                                                               : 2u;
  out.push(ElfReloc{r.off, type, 0, false, false, r.kind == REL_GOTPCREL});
}
