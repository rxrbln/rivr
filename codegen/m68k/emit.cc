// rivr - Motorola 68k frame layout, branch relaxation and binary encoding
// (68020 with a 68881/68882 or 68000, after the M68000 Family Programmer's
// Reference Manual)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "m68k.h"
#include "codegen/emit.h"
#include "codegen/frame.h"
#include "codegen/lockatomic.h"

namespace m68k {

static constexpr char names[] =
#define OP(op, name, ...) name "\0"
#include "codegen/m68k/ops.def"
    ;

// fmt: 1=b16(op|d), 2=b16(op|d)+b32(imm), 3=b16(op|reg(s)<<9|d),
// 4=b16(op|d<<9|s), 5=b16(op|d<<9|eaR(s)), 6=fgen(op,d,s), 7=fgen(op,d,a), 8=b16(op)
static constexpr OpRow<u16> ops[OP_COUNT + 1] = {
#define OP(op, name, ...) {0, __VA_ARGS__},
#include "codegen/m68k/ops.def"
};

M68K::M68K(bool amiga) {
  stackAlign = 4;
  trap = 0x4afc;  // illegal
  trapBytes = 2;
  name = "m68k";
  if (!amiga)  // set_thread_area, get_thread_area
    tls = {"syscall(334, tp);", 192, 0, 0x7000, 34, "tp = syscall(333) as usize;"};
  dwarfSP = SP;
  dwarfRA = RA_DWARF;
  cfaEntry = 4;
  raOnStack = true;
  bigEndian = true;
  is64 = false;
  elfMachine = 4;  // EM_68K
  // add and subtract with the X bit, products by those of 16 bits (enableExt:
  // the 68020's); the 68881 has fsqrt, no fused multiply-add
  // without a vector unit: lanes in integer words
  wordLanes = 6;
  features = FT_ATOMIC_CALLS | FT_MUL | FT_ROT32 | FT_BSWAP | FT_INDEXED | FT_CARRY | FT_CARRY_SIGN;
  mulDigits = 4;
  picObjects = false;
  // (d8, an, xn.l) and (d16, an)
  addr.index(1);
  addr.indexDisp = true;
  addr.memOps = true;
  // (an)+ and -(an) by the access size
  addr.post = addr.pre = 0xff;
  elfAbs32 = elfAbsWord = 1;  // R_68K_32
  elfTlsWord = 31;            // R_68K_TLS_LDO32
  elfTlsBias = 0x8000;
  pageSize = 0x2000;  // binutils' maximum page size of m68k
  cc = CC_M68K;
  // GCC leaves narrow results unextended, and as g++ arguments of scoped enums
  abiExt = ABI_EXT_NONE;
  // --cpu -fpu leaves out the 68881 or 68882 (68EC020, 68LC040), -020 both;
  // +040, +060: code without the instructions those CPUs trap on
  baseExts = "020,fpu";
  softFloat = true;
  baseAddr = 0x10000000;
  if (amiga) {
    name = "m68k-amigaos";
    osVersion = 0x0204, minOsVersion = 0x0103;
    hunk = true;
    syscallFn = "__rv_syscall";
    argsFn = "__rv_args";
    pageSize = 16;
    baseAddr = 0;
  }
  maxAlign = 2;
  // d6, d7, a5, a6, fp6 and fp7 are the spill scratch registers (callee saved)
  addRange(RC_INT, D0, D0 + 1, false, true, 1);
  addRange(RC_INT, D0 + 2, D0 + 5, false, true, -1);
  addRange(RC_INT, D6, D7, false, false, -1);
  addRange(RC_ADDR, A0, A0 + 1, false, true, 1);
  addRange(RC_ADDR, A0 + 2, A0 + 4, false, true, -1);
  addRange(RC_ADDR, A5, A6, false, false, -1);
  ri.cls[A0 + 7] = RC_ADDR;
  addRange(RC_FP, FP0, FP0 + 1, false, true, 1);
  addRange(RC_FP, FP0 + 2, FP0 + 5, false, true, -1);
  addRange(RC_FP, FP6, FP7, false, false, -1);
  setScratch(RC_INT, D6, D7, 3);
  setScratch(RC_ADDR, A5, A6, 3);
  setScratch(RC_FP, FP6, FP7, 3);
  static constexpr ImpOpBits imp = ops;
  impOpBits = imp.w;
}

void M68K::operands(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) {
  static constexpr u8 regs[] = {D0, D1, A0, FP0, FP1, A1};
  static constexpr CallOps co = {P_ENTRY, P_CALL, P_CALLR, P_TAIL, P_RET, countof(regs), regs, 0x3fu};
  if (stdOperands(m, co, uses, defs, clobber))
    return;
  // the kernel preserves the registers but d0; clobbering is the safe choice
  if (m.op == TRAP) {
    uses.push(D0);
    for (u32 k = 0; k < m.aux; k++)
      uses.push(sysRegs[k]);
    defs.push(D0);
    clobber = true;
  }
  if (m.op == ATOMIC_CAS || (m.op == ATOMIC_RMW && m.imm != AO_FENCE)) {
    uses.push(A0);
    if (m.op == ATOMIC_CAS)
      uses.push(D0);
    uses.push(D1);
    defs.push(D0);
    if (m.op == ATOMIC_RMW)
      defs.push(D1 + 1);
  }
}

SpillForm M68K::spillForm(u32, u8 cls) {
  if (cls != RC_FP)
    return {LD32, ST32, SP};
  return extended ? SpillForm{FLDX, FSTX, SP} : SpillForm{FLDD, FSTD, SP};
}

// the <ea> source forms of the ALU, compare and 68881 operations; read-modify-
// write (Dn,<ea> and the immediate forms) for data registers, whose flags they set alike
bool M68K::foldSpill(const MFunc& f, MInst& m, u32 j, u32 slot) {
  if (m.flags || m.index)
    return false;
  auto data = [&](u32 r) { return ri.classOf(f, r) == RC_INT; };
  MInst x;
  x.flags = MF_FRAME;
  x.sym = slot;
  x.msize = 4;
  switch (m.op) {
  case ADD:
  case SUB:
  case AND:
  case OR:
  case EOR:
  case MULS:
  case DIVS:
  case DIVU:
    if (m.nu != 2 || m.r[0] != m.r[1])
      return false;
    if (j == 2 && m.op != EOR && (data(m.r[0]) || m.op == ADD || m.op == SUB)) {
      static const u16 mem[] = {ADDM, SUBM, ANDM, ORM, 0, MULSM, DIVSM, DIVUM};
      x.op = mem[m.op - ADD];
      x.nd = 1;
      x.nu = 2;
      x.r[0] = x.r[1] = m.r[0];
      x.r[2] = SP;
      x.base = 2;
    } else if (j == 1 && m.op <= EOR && data(m.r[0]) && data(m.r[2])) {
      static const u16 rmw[] = {ADDMR, SUBMR, ANDMR, ORMR, EORMR};
      x.op = rmw[m.op - ADD];
      x.nu = 2;
      x.r[0] = SP;
      x.r[1] = m.r[2];
    } else
      return false;
    break;
  case ADDI:
  case SUBI:
  case ANDI:
  case ORI:
  case EORI:
    if (m.nu != 1 || !data(m.r[0]))
      return false;
    x.op = (u16)(ADDMI + (m.op - ADDI));
    x.nu = 1;
    x.r[0] = SP;
    x.aux = (u32)m.imm;
    break;
  // cmp <ea>, Rn; cmpi and tst on the slot
  case CMP:
    if (j != 1)
      return false;
    x.op = CMPM;
    x.nu = 2;
    x.r[0] = m.r[0];
    x.r[1] = SP;
    x.base = 1;
    break;
  case CMPI:
  case TST:
    x.op = m.op == CMPI ? CMPIM : TSTM;
    x.nu = 1;
    x.r[0] = SP;
    x.aux = (u32)m.imm;
    break;
  case FADD:
  case FSUB:
  case FMUL:
  case FDIV:
    if (j != 2 || m.nu != 2 || m.r[0] != m.r[1])
      return false;
    x.op = (u16)(FADDM + (m.op - FADD));
    x.nd = 1;
    x.nu = 2;
    x.r[0] = x.r[1] = m.r[0];
    x.r[2] = SP;
    x.base = 2;
    x.msize = (u8)spillSize(RC_FP);
    x.aux = m.aux;
    break;
  case FCMP:
    if (j != 1)
      return false;
    x.op = FCMPM;
    x.nu = 2;
    x.r[0] = m.r[0];
    x.r[1] = SP;
    x.base = 1;
    x.msize = (u8)spillSize(RC_FP);
    break;
  default: return false;
  }
  x.line = m.line;
  x.file = m.file;
  x.site = m.site;
  m = x;
  return true;
}

bool M68K::isCopy(const MInst& m, u32& d, u32& s) {
  if (m.op != P_MV && m.op != P_FMV)
    return false;
  d = m.r[0];
  s = m.r[1];
  return true;
}

// Frame from sp: the outgoing arguments, the slots, the saved data and
// address registers (movem), the saved float registers (fmovem, 12 bytes
// each); the return address above, the CFA 4 bytes higher
void M68K::finalize(MFunc& f) {
  markCalleeSavedDefs(f);
  i64 off = alignUp(placeSlots(f, alignUp(f.outArgs, 4)), 4);
  u32 imask = 0, fmask = 0;
  i64 ioff = off;
  Vec<u32> isaved, fsaved;
  for (u32 r = D0; r < FP0; r++)
    if (ri.calleeSaved.has(r) && f.usedRegs.has(r)) {
      imask |= 1u << r;
      isaved.push(r);
      off += 4;
    }
  i64 foff = off;
  for (u32 r = 0; r < NFILE; r++)
    if (ri.calleeSaved.has(FP0 + r) && f.usedRegs.has(FP0 + r)) {
      fmask |= 1u << r;
      fsaved.push(FP0 + r);
      off += 12;
    }
  i64 F = off;
  checkFrameSize(f, F);
  f.frameSize = F;
  Vec<u8> need;
  if (F)
    computeFrameNeedRegs(f, SP, isaved, &fsaved, need);
  patchFrame(f, F, MF_HERE | MF_DBG | MF_DATA | MF_VOL);
  if (!F)
    return;
  // a save of several registers is one instruction with an event per register
  auto cfi = [&](Vec<MInst>& out, u32 r, i64 at, bool save) {
    pushCfi(out, P_CFI, dwarfReg(r), at - F - 4, save);
  };
  auto emitMulti = [&](Vec<MInst>& out, u16 op, u32 mask, i64 at, const Vec<u32>& regs, i64 stride, bool save) {
    MInst& m = pushP(out, op);
    m.aux = mask;
    m.imm = at;
    for (u32 k = 0; k < regs.n; k++)
      cfi(out, regs[k], save ? at + stride * k : 0, save);
  };
  Vec<MInst> pro, epi;
  markCfiDef(push2i(pro, ADDI, SP, -F), F + 4);
  if (isaved.n == 1)
    markCfiSave(pushSt(pro, ST32, SP, isaved[0], ioff), dwarfReg(isaved[0]), ioff - F - 4);
  else if (isaved.n)
    emitMulti(pro, MOVEM_ST, imask, ioff, isaved, 4, true);
  if (fsaved.n) {
    emitMulti(pro, FMOVEM_ST, fmask, foff, fsaved, 12, true);
    emitMulti(epi, FMOVEM_LD, fmask, foff, fsaved, 12, false);
  }
  if (isaved.n == 1)
    markCfiRestore(pushLd(epi, LD32, isaved[0], SP, ioff), dwarfReg(isaved[0]));
  else if (isaved.n)
    emitMulti(epi, MOVEM_LD, imask, ioff, isaved, 4, false);
  markCfiDef(push2i(epi, ADDI, SP, F), 4);
  insertFrame(f, *this, pro, epi, P_RET, P_TAIL, need);
}

// d0-d7 0-7, a0-a7 8-15, fp0-fp7 16-23 (gcc's DWARF frame numbers and gdb's)
u32 M68K::dwarfReg(u32 r) { return r; }

namespace {

// a memory operand: base address register (none for absolute data),
// index register << scale, displacement; absolute data is global sym
struct Mem {
  i32 base = -1, index = -1;
  u32 upd = 0;  // (an)+ 2, -(an) 1
  u32 scale = 0;
  i64 disp = 0;
  bool data = false;
  u32 sym = 0;
};

struct M68kEmitter : Emitter {
  bool pic;        // globals PC-relative: (bd, PC), (bd, PC, Xn)
  bool m020;       // else the 68000's addresses and branches
  bool m060;       // no fscc
  u32 pushed = 0;  // reachable's register
  M68kEmitter(MFunc& fn, Obj& ob, bool p, u32 x) : Emitter(fn, ob, true), pic(p), m020(x & EXT_020), m060(x & EXT_060) {}

  bool isJump(const MInst& m) override { return m.op == P_J; }
  bool isCondBr(const MInst& m) override { return m.op == BCC || m.op == FBCC; }
  void invert(MInst& m) override { m.imm ^= m.op == FBCC ? 0xf : 1; }
  // Bcc.b (but not displacement 0 or -1, which select the longer forms), .w, .l; FBcc .w, .l
  u8 relax(const MInst& m, i64 dist) override {
    i64 d = dist - 2;
    if (m.op == FBCC)
      return fits16(d) ? 0 : 1;
    if (fits8(d) && d != 0 && d != -1)
      return 0;
    return fits16(d) ? 1 : 2;
  }
  u32 funcAlign() override { return 2; }
  u32 codeAlign() override { return 2; }
  void nops(u32 bytes) override {
    for (u32 k = 0; k < bytes; k += 2)
      b16(0x4E71);
  }

  static u32 reg(u32 r) { return r & 7; }
  // register direct effective addresses
  static u32 eaR(u32 r) { return (isA(r) ? 1u << 3 : 0u) | reg(r); }

  Mem mem(const MInst& m, u32 at) {
    Mem x;
    x.disp = m.imm;
    if (m.flags & MF_DATA) {
      x.data = true;
      x.sym = m.sym;
    } else
      x.base = (i32)m.r[at];
    if (m.indexed()) {
      x.index = (i32)m.r[m.index];
      x.scale = m.shift;
    }
    reachable(x, m);
    return x;
  }
  // an address the 68000 lacks modes for (displacements above 16 bits, 8 with
  // an index) in a register m does not use, pushed and popped around m
  RIVR_NOINLINE void reachable(Mem& x, const MInst& m) {
    if (m020 || (x.index < 0 ? x.data || fits16(x.disp) : !x.data && fits8(x.disp)))
      return;
    u32 t = A0;
    for (u32 k = 0; k < (u32)m.nd + m.nu; k++)
      if (m.r[k] == t) {
        t++;
        k = ~0u;
      }
    b16(0x2F08 | reg(t));  // move.l t, -(sp)
    if (x.data) {
      b16(0x41F9 | reg(t) << 9);  // lea abs.l, t
      reloc(REL_ABS32, RS_DATA, x.sym, x.disp);
      b32(0);
    } else {
      b16(0x2040 | reg(t) << 9 | eaR((u32)x.base));  // movea.l base, t; adda.l #disp, t
      b16(0xD1FC | reg(t) << 9);
      b32((u32)x.disp + (x.base == (i32)SP ? 4 : 0));
    }
    x.data = false;
    x.base = (i32)t;
    x.disp = 0;
    pushed = t;
  }
  // a branch, call or address beyond 16 bits: block b of the function
  RIVR_NOINLINE void abs(u32 op, i64 to) {
    b16(op);
    reloc(REL_ABS32, RS_FUNC, f.index, to);
    b32(0);
  }
  // d's low byte sign extended
  void extb(u32 d) {
    if (!m020)
      b16(0x4880 | d);  // ext.w
    b16(m020 ? 0x49C0 | d : 0x48C0 | d);
  }
  // the mode and register field
  RIVR_NOINLINE u32 ea(const Mem& x) {
    if (x.upd)
      return (x.upd == 2 ? 3u : 4u) << 3 | reg((u32)x.base);
    if (x.data && pic)
      return 7u << 3 | 3;
    if (x.data && x.index < 0)
      return 7u << 3 | 1;
    if (x.index >= 0)
      return 6u << 3 | (x.data ? 0 : reg((u32)x.base));
    if (!x.disp)
      return 2u << 3 | reg((u32)x.base);
    if (fits16(x.disp))
      return 5u << 3 | reg((u32)x.base);
    return 6u << 3 | reg((u32)x.base);
  }
  // the extension words: displacement, brief or full extension word
  RIVR_NOINLINE void ext(const Mem& x) {
    if (x.upd)
      return;
    // PC-relative: from the extension word, 2 bytes before the displacement
    if (x.data && x.index < 0 && pic) {
      b16(0x0170);
      reloc(REL_PC32, RS_DATA, x.sym, x.disp + 2);
      b32(0);
      return;
    }
    if (x.data && x.index < 0) {
      reloc(REL_ABS32, RS_DATA, x.sym, x.disp);
      b32(0);
      return;
    }
    if (x.index < 0) {
      if (!x.disp)
        return;
      if (fits16(x.disp)) {
        b16((u32)x.disp);
        return;
      }
      b16(0x0170);  // full format, index suppressed, 32-bit base displacement
      b32((u32)x.disp);
      return;
    }
    u32 ix = (isA((u32)x.index) ? 0x8000u : 0u) | reg((u32)x.index) << 12 | 0x0800 | x.scale << 9;
    if (!x.data && fits8(x.disp)) {
      b16(ix | ((u32)x.disp & 0xff));
      return;
    }
    if (!x.data && fits16(x.disp)) {
      b16(ix | 0x120);
      b16((u32)x.disp);
      return;
    }
    b16(ix | 0x130 | (x.data && !pic ? 0x80 : 0));
    if (x.data) {
      reloc(pic ? REL_PC32 : REL_ABS32, RS_DATA, x.sym, x.disp + (pic ? 2 : 0));
      b32(0);
    } else
      b32((u32)x.disp);
  }
  // the destination field of move: register and mode swapped
  static u32 dst(u32 f) { return (f & 7) << 9 | (f >> 3) << 6; }
  static bool uses(const Mem& x, u32 r) { return x.base == (i32)r || x.index == (i32)r; }

  // shifts and rotates of a data register by constants up to 31: 1 to 8 a
  // step, 16 at once by swap
  RIVR_NOINLINE void shiftImm(u16 op, u32 d, u32 c) {
    static const u32 base[] = {0xE188, 0xE088, 0xE080, 0xE198, 0xE098};  // lsl lsr asr rol ror .l #
    if (op == ROLI || op == RORI) {
      // the shorter direction
      bool left = op == ROLI;
      u32 l = left ? c : 32 - c, r = 32 - l;
      auto cost = [](u32 n) { return (n >= 16) + ((n & 15) + 7) / 8; };
      if (cost(r) < cost(l)) {
        left = false;
        c = r;
      } else {
        left = true;
        c = l;
      }
      if (c >= 16) {
        b16(0x4840 | d);
        c -= 16;
      }
      for (; c;) {
        u32 k = c > 8 ? 8 : c;
        b16(base[left ? 3 : 4] | (k & 7) << 9 | d);
        c -= k;
      }
      return;
    }
    if (c == 31 && op != LSLI) {
      // add d, d: the sign in X; subx d, d: 0 - X
      b16(0xD080 | d << 9 | d);
      b16(0x9180 | d << 9 | d);
      if (op == LSRI)
        b16(0x4480 | d);
      return;
    }
    if (c >= 16) {
      if (op == LSLI) {
        b16(0x4840 | d);
        b16(0x4240 | d);
      }  // swap, clr.w
      else if (op == LSRI) {
        b16(0x4240 | d);
        b16(0x4840 | d);
      }  // clr.w, swap
      else {
        b16(0x4840 | d);
        b16(0x48C0 | d);
      }  // swap, ext.l
      c -= 16;
    }
    for (; c;) {
      u32 k = c > 8 ? 8 : c;
      b16(base[op - LSLI] | (k & 7) << 9 | d);
      c -= k;
    }
  }
  // d += imm: addq, subq, lea (d16, An) or addi / adda
  RIVR_NOINLINE void addImm(u32 d, i64 v) {
    u32 imm = (u32)v;
    i64 s = (i32)imm;
    if (!s)
      return;
    if (s >= 1 && s <= 8) {
      b16(0x5080 | (u32)(s & 7) << 9 | eaR(d));
      return;
    }
    if (s >= -8 && s <= -1) {
      b16(0x5180 | (u32)(-s & 7) << 9 | eaR(d));
      return;
    }
    if (isA(d) && fits16(s)) {
      b16(0x41E8 | reg(d) << 9 | reg(d));
      b16((u32)s);
      return;
    }
    if (isA(d)) {
      b16(0xD1FC | reg(d) << 9);
      b32(imm);
      return;
    }
    b16(0x0680 | d);
    b32(imm);
  }
  RIVR_NOINLINE void movei(u32 d, i64 v) {
    u32 imm = (u32)v;
    i64 s = (i32)imm;
    if (isA(d)) {
      if (!s)
        b16(0x91C8 | reg(d) << 9 | reg(d));  // suba.l An, An
      else if (fits16(s)) {
        b16(0x307C | reg(d) << 9);
        b16(imm);
      }  // movea.w #, sign extended
      else {
        b16(0x207C | reg(d) << 9);
        b32(imm);
      }
      return;
    }
    if (fits8(s)) {
      b16(0x7000 | d << 9 | (imm & 0xff));
      return;
    }
    b16(0x203C | d << 9);
    b32(imm);
  }
  // fmove.x and the general operations between float registers
  RIVR_NOINLINE void fgen(u32 op, u32 d, u32 s) {
    b16(0xF200);
    b16(reg(s) << 10 | reg(d) << 7 | op);
  }

  // -mieee: the double d = a op b (q, rounded to 53 bits in the extended
  // exponent range) stored at slot imm rounds again where subnormal: wrong
  // only where t = |q| 2^1074 is k + 1/2 and |q| is not the exact result.
  // Then with B the integer significand of b (b = B 2^e), for a quotient
  // P = |a| 2^-e and R = |q|, for a product P = |q| 2^-e and R = |a|,
  // P / R - B = B (|exact| / |q| - 1) (or its inverse) lies in (-1, 1) and
  // has the side of the exact result: P / R in extended precision decides
  // where it is 1/4 or more from B, else the remainder of frem, exact as its
  // quotient is B. The result is k or k + 1 times 2^-1074
  RIVR_NOINLINE void ffix(const MInst& m) {
    u32 d = m.r[0], b = m.r[2], t[5], nt = 0;
    for (u32 r = FP0; r < FP0 + NFILE && nt < countof(t); r++)
      if (r != d && r != b)
        t[nt++] = r;
    Mem s, sa;
    s.base = sa.base = SP;
    s.disp = m.imm;
    sa.disp = m.imm + 8 + 4 + countof(t) * 12;  // a, past the saved registers
    auto fmem = [&](u32 op, u32 n, const Mem& x, u32 spec) { b16(0xF200 | ea(x)); b16(0x4000 | spec << 10 | reg(n) << 7 | op); ext(x); };
    auto fimm = [&](u32 op, u32 n, u32 spec, u32 v) { b16(0xF23C); b16(0x4000 | spec << 10 | reg(n) << 7 | op); b32(v); };
    auto fwd = [&](u32 opc) { b16(opc); u32 p = buf->n; b16(0); return p; };
    auto land = [&](u32 p) { u32 x = buf->n - p; (*buf)[p] = (u8)(x >> 8); (*buf)[p + 1] = (u8)x; };
    auto restore = [&]() {
      for (u32 k = countof(t); k-- > 0;) {
        b16(0xF21F);
        b16(0xD000 | 0x80 >> reg(t[k]));
      }  // fmovem.x (sp)+, not rounded
      b16(0x201F);  // move.l (sp)+, d0
    };
    b16(0xF200 | ea(s));
    b16(0x6000 | 5u << 10 | reg(d) << 7);
    ext(s);  // fmove.d d, slot
    // the slow path also for the exponent field 1: the double of the tie
    // (2^53 - 1) 2^-1075 is 2^-1022 (t is integral for normal q)
    b16(0xE8C0 | ea(s));
    b16(1u << 6 | 10);
    ext(s);                    // bftst slot{1:10}: exponent above 1
    u32 normal = fwd(0x6600);  // bne.w
    fgen(0x3A, FP0, d);        // ftst d
    u32 zero = fwd(0xF281);    // fbeq.w
    b16(0x2F00);               // move.l d0, -(sp)
    for (u32 k = 0; k < countof(t); k++) {
      b16(0xF227);
      b16(0x6800 | reg(t[k]) << 7);
    }  // fmove.x -(sp)
    fgen(0x18, t[0], d);              // fabs: t = |q| 2^1074
    fimm(0x26, t[0], 0, 1074);        // fscale.l
    fgen(0x03, t[1], t[0]);           // fintrz: k
    fgen(0x28, t[0], t[1]);           // fsub
    fimm(0x38, t[0], 1, 0x3F000000);  // fcmp.s #0.5
    u32 keep = fwd(0xF28E);           // fbne.w
    fgen(0x1E, t[0], b);              // fgetexp b
    b16(0xF200);
    b16(0x6000 | reg(t[0]) << 7);  // fmove.l to d0: e
    b16(0x4480);
    b16(0x0680);
    b32(52);                  // neg.l d0, addi.l #52
    fgen(0x1F, t[0], b);      // fgetman b
    fgen(0x18, t[0], t[0]);   // fabs
    fimm(0x26, t[0], 0, 52);  // fscale.l: B
    if (m.aux) {
      fgen(0x18, t[3], d);
      fmem(0x18, t[2], sa, 5);
    }  // P = |q|, R = |a|
    else {
      fmem(0x18, t[3], sa, 5);
      fgen(0x18, t[2], d);
    }  // P = |a|, R = |q|
    b16(0xF200);
    b16(0x4000 | reg(t[3]) << 7 | 0x26);  // fscale.l d0: P 2^(52 - e)
    b16(0xF23C);
    b16(0x9000);
    b32(0);                  // fmove.l #0, fpcr: extended
    fgen(0x00, t[4], t[3]);  // fmove
    fgen(0x20, t[4], t[2]);  // fdiv: P / R
    fgen(0x28, t[4], t[0]);  // fsub B
    b16(0xF23C);
    b16(0x9000);
    b32(0x80);                        // fmove.l #$80, fpcr: double
    fimm(0x38, t[4], 1, 0x3E800000);  // fcmp.s #0.25
    u32 up1 = fwd(0xF282);            // fbogt.w
    fimm(0x38, t[4], 1, 0xBE800000);  // fcmp.s #-0.25
    u32 down1 = fwd(0xF284);          // fbolt.w
    fgen(0x25, t[3], t[2]);           // frem: P - B R
    fgen(0x3A, FP0, t[3]);            // ftst
    u32 up2 = fwd(0xF282);            // fbogt.w
    u32 exact = fwd(0xF281);          // fbeq.w: q exact, a tie
    // P / R below B: the exact quotient is the smaller magnitude, the exact
    // product the larger; above B the other way
    land(down1);
    if (m.aux)
      fimm(0x22, t[1], 1, 0x3F800000);  // fadd.s #1.0
    u32 build = fwd(0x6000);            // bra.w
    land(up1);
    land(up2);
    if (!m.aux)
      fimm(0x22, t[1], 1, 0x3F800000);
    land(build);
    fimm(0x26, t[1], 0, (u32)-1074);  // fscale.l
    fgen(0x3A, FP0, d);               // ftst q: its sign
    u32 pos = fwd(0xF283);            // fboge.w
    fgen(0x1A, t[1], t[1]);           // fneg
    land(pos);
    fgen(0x00, d, t[1]);  // fmove
    restore();
    u32 end = fwd(0x6000);  // bra.w
    land(keep);
    land(exact);
    restore();
    land(normal);
    land(zero);
    b16(0xF200 | ea(s));
    b16(0x4000 | 5u << 10 | reg(d) << 7);
    ext(s);  // fmove.d slot, d
    land(end);
  }

  void fpcr(u32 v) {
    b16(0xF23C);
    b16(0x9000);
    b32(v);
  }

  void encode(const MInst& m, u8 reach, i64 here) override {
    encodeOp(m, reach, here);
    if (pushed)
      b16(0x205F | reg(pushed) << 9);  // movea.l (sp)+, An
    pushed = 0;
  }
  void encodeOp(const MInst& m, u8 reach, i64 here) {
    if (m.aux & AUX_F64 && ((m.op >= FADD && m.op <= FDIV) || m.op == FSQRT || m.op == FFIX || (m.op >= FADDM && m.op <= FDIVM))) {
      MInst x = m;
      x.aux &= ~AUX_F64;
      fpcr(0x80);
      encodeOp(x, reach, here);
      fpcr(0);
      return;
    }
    u32 d = m.r[0], a = m.r[1], s = m.r[2];
    if (u8 ef = ops[m.op].fmt) {
      u32 op = ops[m.op].base;
      // fsadd, fdadd, ...: of the operation $xx $4x and $4x + 4, fssqrt $41
      if ((ef == 6 || ef == 7 || ef == 11) && m.aux & (AUX_FS | AUX_FD))
        op = (m.op == FSQRT ? 1 : op) | (m.aux & AUX_FD ? 0x44 : 0x40);
      switch (ef) {
      case 1: b16(op | d); break;
      case 2:
        b16(op | d);
        b32((u32)m.imm);
        break;
      case 3: b16(op | reg(s) << 9 | d); break;
      case 4: b16(op | d << 9 | s); break;
      case 5: b16(op | d << 9 | eaR(s)); break;
      case 6: fgen(op, d, s); break;
      case 7: fgen(op, d, a); break;
      case 8: b16(op); break;
      case 9: b16((isA(d) ? op + 0x140u : op) | reg(d) << 9 | eaR(m.op == CMP ? a : s)); break;
      case 10: {
        Mem x = mem(m, m.op == CMPM ? 1 : 2);
        b16((isA(d) ? op + 0x140u : op) | reg(d) << 9 | ea(x));
        ext(x);
        break;
      }
      case 11: {
        Mem x = mem(m, m.op == FCMPM ? 1 : 2);
        b16(0xF200 | ea(x));
        b16(0x4000 | (m.msize == 4 ? 1u : m.msize == 12 ? 2u
                                                        : 5u)
                         << 10 |
            reg(d) << 7 | op);
        ext(x);
        break;
      }
      case 12:
        b16((0x4C00 | (op & 0x40)) | eaR(op & 1 ? m.r[3] : s));
        b16((op & 1 ? a : d) << 12 | (op & 0x0C00) | (op & 2 ? 0u : d));
        break;
      case 13:
        b16(0x0280 | d);
        b32(op);
        break;
      case 14:
        b16(op | (m.op == BFINS ? d : a));
        b16((m.op == BFINS ? s : d) << 12 | ((u32)m.imm & 31) << 6 | ((u32)m.imm >> 8 & 31));
        break;
      case 15:
        if (!m020 && isA(d)) {  // cmpa.w #0
          b16(0xB0FC | reg(d) << 9);
          b16(0);
        } else
          b16(op | eaR(d));
        break;
      case 16: {
        bool st = (op & 0x2000) != 0;
        Mem x = mem(m, st ? 0 : 1);
        x.upd = m.aux >> 29 & 3;
        u32 r = st ? (x.upd ? m.r[2] : m.r[m.flags & MF_DATA ? 0 : 1]) : d;
        b16(0xF200 | ea(x));
        b16(op | reg(r) << 7);
        ext(x);
        break;
      }
      }
      return;
    }
    switch (m.op) {
    case MULSI:
      b16(0x4C3C);
      b16(d << 12 | 0x0800);
      b32((u32)m.imm);
      break;
    case ADDI: addImm(d, m.imm); break;
    case SUBI: addImm(d, -m.imm); break;
    // addq, subq and addi, subi set X as the carry of the operation itself
    case ADDIX:
    case SUBIX: {
      u32 k = (u32)m.imm;
      bool sub = m.op == SUBIX;
      if (k >= 1 && k <= 8) {
        b16((sub ? 0x5180u : 0x5080u) | (k & 7) << 9 | d);
        break;
      }
      b16((sub ? 0x0480u : 0x0680u) | d);
      b32(k);
      break;
    }
    case EXTB: extb(d); break;
    case BSWAP16:
      b16(0xE158 | d);
      b16(0x0280 | d);
      b32(0xffff);
      break;  // rol.w #8
    case BSWAP32:
      b16(0xE158 | d);
      b16(0x4840 | d);
      b16(0xE158 | d);
      break;  // rol.w #8, swap, rol.w #8
    case LSLI:
    case LSRI:
    case ASRI:
    case ROLI:
    case RORI: shiftImm(m.op, d, (u32)m.imm & 31); break;
    case BTST:
    case BCHG:
    case BCLR:
    case BSET: {
      u32 op = (u32)(m.op - BTST) << 6 | d;
      if (m.nu > 1) {
        b16(0x0100 | m.r[m.nd + 1] << 9 | op);
      } else {
        b16(0x0800 | op);
        b16((u32)m.imm);
      }
      break;
    }
    case CMPI: {
      i64 v = (i32)(u32)m.imm;
      if (isA(d) && fits16(v)) {
        b16(0xB0FC | reg(d) << 9);
        b16((u32)v);
      }  // cmpa.w: the source sign extended
      else if (isA(d)) {
        b16(0xB1FC | reg(d) << 9);
        b32((u32)v);
      } else {
        b16(0x0C80 | d);
        b32((u32)v);
      }
      break;
    }
    case SCC:
      b16(0x50C0 | (u32)m.imm << 8 | d);
      extb(d);
      if (!m.aux)
        b16(0x4480 | d);
      break;  // scc, extb.l, neg.l
    case BCC:
    case P_J: {
      u32 cc = m.op == P_J ? (u32)CT : (u32)m.imm;
      i64 dd = dest(m) - (here + 2);
      if (reach == 0)
        b16(0x6000 | cc << 8 | ((u32)dd & 0xff));
      else if (reach == 1) {
        b16(0x6000 | cc << 8);
        b16((u32)dd);
      } else if (!m020) {
        if (cc != CT)
          b16(0x6006 | (cc ^ 1) << 8);
        abs(0x4EF9, dest(m));  // jmp
      } else {
        b16(0x60FF | cc << 8);
        b32((u32)dd);
      }
      break;
    }
    case FBCC: {
      i64 dd = dest(m) - (here + 2);
      if (reach == 0) {
        b16(0xF280 | (u32)m.imm);
        b16((u32)dd);
      } else {
        b16(0xF2C0 | (u32)m.imm);
        b32((u32)dd);
      }
      break;
    }
    case MOVEI: movei(d, m.imm); break;
    case LEA: {
      // the 68000's far ones without an index in d itself
      if (!m020 && !m.index && !(m.flags & MF_DATA) && !fits16(m.imm)) {
        if (d != a)
          b16(0x2040 | reg(d) << 9 | eaR(a));
        addImm(d, m.imm);
        break;
      }
      Mem x = mem(m, 1);
      // a constant step of the register itself
      if (!x.data && x.index < 0 && x.base == (i32)d && fits16(x.disp)) {
        addImm(d, x.disp);
        break;
      }
      b16(0x41C0 | reg(d) << 9 | ea(x));
      ext(x);
      break;
    }
    case LD8U:
    case LD16U: {
      Mem x = mem(m, 1);
      x.upd = m.aux >> 29 & 3;
      u32 sz = m.op == LD8U ? 0x1000 : 0x3000;
      // moveq #0 first, unless the address reads the register
      bool pre = !uses(x, d);
      if (pre)
        b16(0x7000 | d << 9);
      b16(sz | d << 9 | ea(x));
      ext(x);
      if (!pre) {
        b16(0x0280 | d);
        b32(m.op == LD8U ? 0xff : 0xffff);
      }
      break;
    }
    case LD8S:
    case LD16S:
    case LD32: {
      Mem x = mem(m, 1);
      x.upd = m.aux >> 29 & 3;
      u32 sz = m.op == LD8S ? 0x1000 : m.op == LD16S ? 0x3000
                                                     : 0x2000;
      if (isA(d)) {
        if (m.op == LD8S)
          fatal("internal: byte load to address register in '%s'", S(f.name));
        b16(sz | reg(d) << 9 | 1u << 6 | ea(x));
        ext(x);
        break;
      }  // movea
      b16(sz | d << 9 | ea(x));
      ext(x);
      if (m.op == LD8S)
        extb(d);
      else if (m.op == LD16S)
        b16(0x48C0 | d);
      break;
    }
    case ST8:
    case ST16:
    case ST32: {
      Mem x = mem(m, 0);
      u32 v = m.r[m.flags & MF_DATA ? 0 : 1];
      x.upd = m.aux >> 29 & 3;
      if (x.upd)
        v = m.r[2];
      u32 sz = m.op == ST8 ? 0x1000 : m.op == ST16 ? 0x3000
                                                   : 0x2000;
      b16(sz | dst(ea(x)) | eaR(v));
      ext(x);
      break;
    }
    case STI8:
    case STI16:
    case STI32: {
      Mem x = mem(m, 0);
      u32 k = m.op - STI8, v = m.aux;
      // the 68000's clr reads first
      if (!v && (m020 || !(m.flags & MF_VOL))) {
        b16(0x4200 | k << 6 | ea(x));
        ext(x);
        break;
      }  // clr
      static const u32 sz[] = {0x1000, 0x3000, 0x2000};
      b16(sz[k] | dst(ea(x)) | 0x3C);
      if (k == 2)
        b32(v);
      else
        b16(k ? v & 0xffff : v & 0xff);
      ext(x);
      break;
    }
    case FMOVEI:
      b16(0xF23C);
      b16(0x4000 | (m.aux ? 1u : 5u) << 10 | reg(d) << 7);
      if (m.aux)
        b32((u32)m.imm);
      else
        b64((u64)m.imm);
      break;
    case FLDX:
    case FSTX: {
      bool st = m.op == FSTX;
      Mem x = mem(m, st ? 0 : 1);
      b16(0xF200 | ea(x));
      b16((st ? 0xF000 : 0xD000) | 0x80 >> reg(st ? m.r[m.flags & MF_DATA ? 0 : 1] : d));
      ext(x);
      break;
    }
    case FSVCR:
    case FLDCR: {
      Mem x = mem(m, 0);
      b16(0xF200 | ea(x));
      b16(m.op == FSVCR ? 0xB000 : 0x9000);
      ext(x);
      break;
    }
    case FSETX: fpcr(0); break;
    case P_FMV:
      if (d != a)
        fgen(0x00, d, a);
      break;
    case FRND: {
      Mem x = mem(m, 2);
      u32 spec = m.aux == 4 ? 1 : 5;
      b16(0xF200 | ea(x));
      b16(0x6000 | spec << 10 | reg(d) << 7);
      ext(x);
      b16(0xF200 | ea(x));
      b16(0x4000 | spec << 10 | reg(d) << 7);
      ext(x);
      break;
    }
    case FFIX: ffix(m); break;
    // fscc.b, extb.l, neg.l
    case FSCC:
      if (m060) {  // moveq #1, fbcc.w over moveq #0
        b16(0x7001 | d << 9);
        b16(0xF280 | (u32)m.imm);
        b16(4);
        b16(0x7000 | d << 9);
        break;
      }
      b16(0xF240 | d);
      b16((u32)m.imm);
      b16(0x49C0 | d);
      b16(0x4480 | d);
      break;
    case FFROMI:
      b16(0xF200 | a);
      b16(0x4000 | reg(d) << 7 | (m.aux & AUX_FS ? 0x40 : 0));
      break;  // fmove.l, fsmove.l Ds, fpd
    case FTOIZ:
    case FTOIU: {
      u32 x = m.r[2];
      b16(0xF200 | a);
      b16(0xB000);  // fmove.l fpcr, Dt
      if (m.op == FTOIU) {
        fpcr(0x20);  // toward minus infinity
        b16(0xF23C);
        b16(0x4400 | reg(x) << 7 | 0x28);
        b32(0x4F000000);  // fsub.s #2^31
      } else
        fpcr(0x10);  // toward zero
      b16(0xF200 | d);
      b16(0x6000 | reg(x) << 7);
      b16(0xF200 | a);
      b16(0x9000);
      break;
    }
    case FTOI:
      b16(0xF200 | d);
      b16(0x6000 | reg(a) << 7);
      break;  // fmove.l fps, Dd
    // cas.l (the 68020 manual, 4-71), the operations in a loop of it; nop
    // waits for pending bus cycles (the 68040 manual, 9.2.5)
    case ATOMIC_RMW:
    case ATOMIC_CAS:
      if (m.op == ATOMIC_RMW && m.imm == AO_FENCE) {
        b16(0x4E71);  // nop
        break;
      }
      {
        // cas.b, cas.w and cas.l compare and store their size only
        u16 cas = m.aux == 1 ? 0x0AD0 : m.aux == 2 ? 0x0CD0
                                                   : 0x0ED0;
        if (m.op == ATOMIC_CAS) {
          b16(cas);  // cas d0, d1, (a0)
          b16(0x0040);
          if (m.aux < 4) {
            b16(0x0280);  // andi.l #0xff/#0xffff, d0
            b32(m.aux == 1 ? 0xff : 0xffff);
          }
          break;
        }
        if (m.aux < 4)
          b16(0x4280);  // clr.l d0
        b16(m.aux == 1 ? 0x1010 : m.aux == 2 ? 0x3010
                                             : 0x2010);  // move (a0), d0
        b16(0x2400);                                     // move.l d0, d2
        b16(m.imm == AO_ADD ? 0xD481 : m.imm == AO_OR ? 0x8481
                                   : m.imm == AO_AND  ? 0xC481
                                   : m.imm == AO_XOR  ? 0xB382
                                                      : 0x2401);  // add/or/and/eor.l d1, d2; move.l d1, d2
        b16(cas);                                                 // cas d0, d2, (a0)
        b16(0x0080);
      }
      b16(0x66F6);  // bne.s the move to d2
      break;
    // lea (bd32, pc), An: the extension word is the PC
    case LEAB:
      if (!m020) {
        abs(0x41F9 | reg(d) << 9, dest(m));
        break;
      }
      b16(0x41FB | reg(d) << 9);
      b16(0x0170);
      b32((u32)(dest(m) - (here + 2)));
      break;
    case JMPX:
      b16(0x4EF0 | reg(d));
      b16((isA(a) ? 0x8000u : 0u) | reg(a) << 12 | 0x0800);
      break;
    case MOVEM_ST:
    case MOVEM_LD: {
      Mem x;
      x.base = SP;
      x.disp = m.imm;
      reachable(x, m);
      b16((m.op == MOVEM_ST ? 0x48C0u : 0x4CC0u) | ea(x));
      b16(m.aux);
      ext(x);
      break;
    }
    // static register lists, control mode: fp0 in bit 7
    case FMOVEM_ST:
    case FMOVEM_LD: {
      Mem x;
      x.base = SP;
      x.disp = m.imm;
      u32 list = 0;
      for (u32 k = 0; k < NFILE; k++)
        if (m.aux >> k & 1)
          list |= 0x80u >> k;
      b16(0xF200 | ea(x));
      b16((m.op == FMOVEM_ST ? 0xF000u : 0xD000u) | list);
      ext(x);
      break;
    }
    // memory operands: the register forms with <ea> as the source
    case MULSM: {
      Mem x = mem(m, 2);
      b16(0x4C00 | ea(x));
      b16(d << 12 | 0x0800);
      ext(x);
      break;
    }
    case DIVSM:
    case DIVUM: {
      Mem x = mem(m, 2);
      b16(0x4C40 | ea(x));
      b16(d << 12 | (m.op == DIVSM ? 0x0800 : 0) | d);
      ext(x);
      break;
    }
    // as the stores: size field sz (byte, word, long), the immediate before
    // the address's extension words; addq and subq for 1 to 8
    case TSTM: {
      Mem x = mem(m, 0);
      b16(0x4A00 | (m.msize == 1 ? 0u : m.msize == 2 ? 1u
                                                     : 2u)
                       << 6 |
          ea(x));
      ext(x);
      break;
    }
    case CMPIM:
    case ADDMI:
    case SUBMI:
    case ANDMI:
    case ORMI:
    case EORMI: {
      u32 op = m.op == CMPIM ? 0x0C00 : rmwRow(rmwForms, countof(rmwForms), m.op).encImm;
      Mem x = mem(m, 0);
      u32 sz = m.msize == 1 ? 0 : m.msize == 2 ? 1
                                               : 2;
      i64 v = sz == 0 ? (i8)m.aux : sz == 1 ? (i16)m.aux
                                            : (i32)m.aux;
      if ((m.op == ADDMI || m.op == SUBMI) && v && v >= -8 && v <= 8) {
        bool sub = (m.op == SUBMI) != (v < 0);
        b16((sub ? 0x5100u : 0x5000u) | (u32)((v < 0 ? -v : v) & 7) << 9 | sz << 6 | ea(x));
      } else {
        b16(op | sz << 6 | ea(x));
        if (sz == 2)
          b32((u32)v);
        else
          b16((u32)v & (sz ? 0xffff : 0xff));
      }
      ext(x);
      break;
    }
    case ADDMR:
    case SUBMR:
    case ANDMR:
    case ORMR:
    case EORMR: {
      u32 op = rmwRow(rmwForms, countof(rmwForms), m.op).enc;
      Mem x = mem(m, 0);
      u32 v = m.r[m.flags & MF_DATA ? 0 : 1], sz = m.msize == 1 ? 0 : m.msize == 2 ? 1
                                                                                   : 2;
      b16(op | reg(v) << 9 | (4 + sz) << 6 | ea(x));
      ext(x);
      break;
    }
    case P_MV:
      if (d == a)
        break;
      b16((isA(d) ? 0x2040u : 0x2000u) | reg(d) << 9 | eaR(a));
      break;
    case P_TLS:  // the offset, move.l #
      b16((isA(d) ? 0x207C : 0x203C) | reg(d) << 9);
      reloc(REL_TLS32, RS_DATA, m.sym);
      b32(0);
      break;
    // pic: lea (bd, PC), into a data register through pea and a pop
    case P_LA:
    case P_LAF:
      if (pic) {
        b16(isA(d) ? 0x41FB | reg(d) << 9 : 0x487B);
        b16(0x0170);
        reloc(REL_PC32, m.op == P_LAF ? RS_FUNC : RS_DATA, m.sym, 2);
        b32(0);
        if (!isA(d))
          b16(0x201F | d << 9);
        break;
      }
      b16(isA(d) ? 0x41F9 | reg(d) << 9 : 0x203C | d << 9);  // lea abs.l / move.l #
      reloc(REL_ABS32, m.op == P_LAF ? RS_FUNC : RS_DATA, m.sym);
      b32(0);
      break;
    case P_CALL:
      b16(m020 ? 0x61FF : 0x4EB9);  // bsr.l, jsr
      reloc(m020 ? REL_PC32 : REL_ABS32, RS_FUNC, m.sym);
      b32(0);
      break;
    case P_TAIL:
      b16(m020 ? 0x60FF : 0x4EF9);  // bra.l, jmp
      reloc(m020 ? REL_PC32 : REL_ABS32, RS_FUNC, m.sym);
      b32(0);
      break;
    case P_CALLR: b16(0x4E90 | reg(d)); break;  // jsr (An)
    case P_ENTRY:
    case P_CFI: break;
    default: fatal("internal: cannot encode m68k '%s'", nthStr(names, m.op));
    }
  }
};

}  // namespace

bool M68K::enableExt(ExtQuery q) {
  // 68020: 32-bit products and quotients, 64-bit products, bit fields, cas,
  // misaligned accesses, scaled indexes, 32-bit displacements and branches;
  // cas of a misaligned word traps on a 68060
  static const ExtEntry exts[] = {
      {"020", EXT_020, FT_ATOMIC | FT_ATOMIC_NARROW | FT_DIV | FT_REM | FT_MISALIGNED | FT_CLZ | FT_FIELD},
      {"fpu", EXT_FPU, FT_FSQRT | FT_FDIV},
      {"040", EXT_040, 0},
      {"060", EXT_040 | EXT_060, 0},
  };
  // the FPU comes with a later "020"
  if (q.name == "fpu" && !(ext & EXT_020))
    return fpuAfter = true;
  bool hit = enableExtTable(q, exts, countof(exts));
  if (ext & EXT_020) {
    if (fpuAfter) {
      fpuAfter = false;
      enableExt({"fpu"});
    }
    features &= ~(u64)FT_ATOMIC_CALLS;
    // muls.l: 20 clocks of the 68040, 43 of the 68020, 2 of the 68060
    mulDigits = ext & EXT_060 ? 0 : 3;
    addr.index(15);
    elfRelative = 22;  // R_68K_RELATIVE, with pic
    picObjects = true;
  }
  if (ext & EXT_FPU) {
    softFloat = false;
    longDouble = RF_M68K;
  }
  return hit;
}

// 68000: quotients of 32 bits by divu.w, which the divisions of these helpers
// are (each quotient below 2^16). A divisor above 16 bits and the dividend
// shifted to it, the divisor rounded up, give a quotient at most 3 too small.
// Atomics are for one processor, under a lock of bset, one instruction
RuntimeHelpers M68K::helpers() {
  if (ext & EXT_020)
    return {};
  return {RH_DIV, R"RIVR(
fn u32 __udivsi3(u32 a, u32 b) {
    if b < 0x10000 {
        u32 d = b & 0xffff, h = a >> 16, q = 0;
        if h != 0 {
            q = h / d;
            h -= (q & 0xffff) * d;
        }
        return q << 16 | (h << 16 | a & 0xffff) / d;
    }
    u32 n = a, d = b;
    if d > 0xffffff {
        n >>= 8;
        d >>= 8;
    }
    while d >= 0xffff {
        n >>= 1;
        d >>= 1;
    }
    u32 q = n / (d + 1), r = a - (q & 0xffff) * b;
    while r >= b {
        r -= b;
        q += 1;
    }
    q
}
fn u32 __umodsi3(u32 a, u32 b) {
    if b < 0x10000 {
        u32 d = b & 0xffff, h = a >> 16;
        if (h != 0)
            h = h % d;
        return (h << 16 | a & 0xffff) % d;
    }
    a - (__udivsi3(a, b) & 0xffff) * b
}
fn i32 __divsi3(i32 a, i32 b) {
    u32 q = __udivsi3(if (a < 0) 0 - a as u32 else a as u32, if (b < 0) 0 - b as u32 else b as u32);
    if ((a ^ b) < 0) (0 - q) as i32 else q as i32
}
fn i32 __modsi3(i32 a, i32 b) {
    u32 r = __umodsi3(if (a < 0) 0 - a as u32 else a as u32, if (b < 0) 0 - b as u32 else b as u32);
    if (a < 0) (0 - r) as i32 else r as i32
}
fn u32 __rv_trylock(*u8 p) {
    u32 r = 0;
    asm volatile(0x08d0 as u16, 7 as u16, 0x56c0 as u16 : "d0"(r) : "a0"(p) : "cc", "memory");
    r & 0xff
}
)RIVR" LOCK_ATOMIC_HELPERS};
}

void M68K::emit(MFunc& f, Obj& o) {
  bool m020 = ext & EXT_020;
  M68kEmitter e(f, o, pic && m020, ext);
  e.run();
}

void M68K::startCall(Obj& o, u32 fn) {
  bool rel = ext & EXT_020;
  putN(o.text, rel ? 0x61FF : 0x4EB9, 2, true);
  o.relocs.push(Reloc{o.text.n, (u16)(rel ? REL_PC32 : REL_ABS32), RS_FUNC, fn, 0});
  putN(o.text, 0, 4, true);
}

// the FPCR at double precision, rounding to nearest; argc (the word at
// sp) and argv pushed for main; exit with its result (the low word of an
// i64 in d1)
void M68K::emitStart(Obj& o, u32 mainIdx, u8 mainTy, bool args) {
  if (hunk) {
    startAmiga(o, mainIdx, mainTy, args);
    return;
  }
  auto w = [&](u32 v) { putN(o.text, v, 2, true); };
  if (!softFloat) {
    w(0xF23C);
    w(0x9000);
    w(0);
    w(0x80);  // fmove.l #$80, fpcr
  }
  if (args) {
    w(0x486F);
    w(4);  // pea 4(sp): argv
    w(0x2F2F);
    w(4);  // move.l 4(sp), -(sp): argc
  }
  startCall(o, mainIdx);
  if (mainTy == IT_I64)
    w(0x2001);  // move.l d1, d0
  if (mainTy == IT_VOID)
    w(0x7000);  // moveq #0, d0
  w(0x2200);    // move.l d0, d1
  w(0x7001);    // moveq #1, d0: exit
  w(0x4E40);
}

// AmigaOS: a0 and d0 the command line and its length, d2-d7 and a2-a6 the
// caller's. The runtime (argsFn) sets up the stack that argc, argv and the
// environment are on, and called with main's result it ends the program
void M68K::startAmiga(Obj& o, u32 mainIdx, u8 mainTy, bool args) {
  auto w = [&](std::initializer_list<u32> l) {
    for (u32 v : l)
      putN(o.text, v, 2, true);
  };
  auto sym = [&](u16 kind, u8 skind, u32 s) {
    o.relocs.push(Reloc{o.text.n, kind, skind, s, 0});
    w({0, 0});
  };
  o.startOff = o.text.n;
  // a 68000 ends with the code 20 (ExecBase's AttnFlags at 296): movea.l 4.w,
  // a1; btst #1, 297(a1); bne.s 1f; moveq #20, d0; rts; 1:
  if (ext & EXT_020)
    w({0x2278, 4, 0x0829, 1, 297, 0x6604, 0x7014, 0x4E75});
  w({0x48E7, 0x3F3E, 0x43F9});  // movem.l d2-d7/a2-a6, -(sp); lea bss, a1
  sym(REL_ABS32, RS_LAYOUT, LS_BSS);
  w({0x45F9});  // lea end, a2
  sym(REL_ABS32, RS_LAYOUT, LS_END);
  w({0x6002, 0x4299, 0xB3CA, 0x65FA});  // bra.s 2f; 1: clr.l (a1)+; 2: cmpa.l a2, a1; bcs.s 1b
  u32 fn = startFn(o, !args);
  if (fn == ~0u) {
    // without the library
    if (!softFloat)
      w({0xF23C, 0x9000, 0, 0x80});  // fmove.l #$80, fpcr
    startCall(o, mainIdx);
    if (!softFloat)
      w({0xF23C, 0x9000, 0, 0});  // fmove.l #0, fpcr
    if (mainTy == IT_I64)
      w({0x2001});  // move.l d1, d0
    if (mainTy == IT_VOID)
      w({0x7000});                // moveq #0, d0
    w({0x4CDF, 0x7CFC, 0x4E75});  // movem.l (sp)+, d2-d7/a2-a6; rts
    o.startSize = o.text.n - o.startOff;
    return;
  }
  // the FPU the program needs, as in ExecBase's AttnFlags (AFF_68881 of a
  // 68040 only with the library that emulates what it lacks)
  w({0x224F, 0x4878, softFloat ? 0u : ext & EXT_040 ? 0x40u
                                                    : 0x10u});  // movea.l sp, a1; pea needs.w
  w({0x2F09, 0x2F00, 0x2F08});                                  // move.l a1, -(sp); move.l d0, -(sp); move.l a0, -(sp)
  startCall(o, fn);
  w({0x2E48});  // movea.l a0, sp
  if (!softFloat)
    w({0xF23C, 0x9000, 0, 0x80});  // fmove.l #$80, fpcr
  if (args)
    w({0x486F, 4, 0x2F2F, 4});  // pea 4(sp); move.l 4(sp), -(sp)
  startCall(o, mainIdx);
  if (mainTy == IT_I64)
    w({0x2001});  // move.l d1, d0
  if (mainTy == IT_VOID)
    w({0x7000});                        // moveq #0, d0
  w({0x42A7, 0x42A7, 0x2F00, 0x42A7});  // clr.l -(sp); clr.l -(sp); move.l d0, -(sp); clr.l -(sp)
  startCall(o, fn);
  o.startSize = o.text.n - o.startOff;
}

void M68K::applyReloc(Obj& o, const Reloc& r, u64 P, u64 S) {
  u64 v = r.kind == REL_PC32 ? S - P : S;
  setN(&o.text[r.off], (u32)v, 4, true);
}

// R_68K_32, R_68K_PC32 (relative to the displacement, the bsr's PC), R_68K_TLS_LE32
void M68K::elfRelocs(const Reloc& r, Vec<ElfReloc>& out) {
  out.push(ElfReloc{r.off, r.kind == REL_PC32 ? 4u : r.kind == REL_TLS32 ? 37u
                                                                         : 1u,
                    0, false});
}

const char* M68K::opName(u16 op) { return nthStr(names, op); }

const char* M68K::regName(u32 r, char* buf) {
  if (r < 8)
    snprintf(buf, REG_NAME_SIZE, "d%u", r);
  else if (r == SP)
    snprintf(buf, REG_NAME_SIZE, "sp");
  else if (r < 16)
    snprintf(buf, REG_NAME_SIZE, "a%u", r - 8);
  else if (r < 24)
    snprintf(buf, REG_NAME_SIZE, "fp%u", r - 16);
  else
    snprintf(buf, REG_NAME_SIZE, "v%u", r - VREG0);
  return buf;
}

u8 M68K::symKind(u16 op) {
  return stdSymKind(op, op == P_J || op == BCC || op == FBCC || op == LEAB, P_CALL, P_TAIL, P_LAF, P_LA, op == P_TLS);
}

}  // namespace m68k

Target* targetM68K() { return new m68k::M68K(); }
Target* targetM68KAmigaOS() { return new m68k::M68K(true); }
