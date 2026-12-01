// rivr - PA-RISC frame layout, delay slots, branch relaxation and binary encoding
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Encodings after the PA-RISC 1.1 Architecture and Instruction Set
// Reference Manual (HP, 3rd edition 1994); bit fields as in GNU binutils'
// opcode/hppa.h and QEMU's target/hppa/insns.decode.
#include "hppa.h"
#include "codegen/emit.h"
#include "codegen/frame.h"

namespace hppa {

static const char* names[OP_COUNT] = {
  "add", "sub", "and", "or", "xor", "andcm", "sh1add", "sh2add", "sh3add", "ldo", "ldi", "subi",
  "shli", "shrli", "shrai", "extru", "extrs", "depi0", "depi1", "rotri",
  "shlv", "shrlv", "shrav", "rotrv", "rotlv", "bswap16", "bswap32", "setc", "setci", "sel", "cmpb", "cmpib", "addib",
  "ldb", "ldh", "ldw", "stb", "sth", "stw", "fldw", "fldd", "fstw", "fstd",
  "fadd", "fsub", "fmpy", "fdiv", "fabs", "fsqrt", "fcnv", "xmpyu", "divs", "divu", "rems", "remu", "fset", "fbr",
  "copy", "fcpy", "la", "laf", "lab", "b", "bv", "bl", "blr", "ret", "entry", "syscall",
};

static bool fits14(i64 v) { return v >= -8192 && v <= 8191; }
static bool fits5(i64 v) { return v >= -16 && v <= 15; }
static bool fits12(i64 d) { return d >= -8192 && d <= 8188; }   // conditional branches, in bytes
static bool fits17(i64 d) { return d >= -262144 && d <= 262140; }

// immediates are "low sign extended": the sign in the field's lowest bit
static u32 im14(i64 d) { return ((u32)d & 0x1fff) << 1 | (d < 0 ? 1u : 0u); }
static u32 im11(i64 d) { return ((u32)d & 0x3ff) << 1 | (d < 0 ? 1u : 0u); }
static u32 im5(i64 d) { return ((u32)d & 0xf) << 1 | (d < 0 ? 1u : 0u); }
// the left 21 and right 11 bits of a word (field selectors L' and R')
static u32 lsel(i64 v) { return (u32)v >> 11; }
static u32 rsel(i64 v) { return (u32)v & 0x7ff; }
// the 21-bit immediate of ldil and addil
static u32 a21(u32 v) {
  return (v >> 20 & 1) | (v >> 9 & 0x7ff) << 1 | (v >> 7 & 3) << 14 | (v >> 2 & 0x1f) << 16 | (v & 3) << 12;
}
// word displacements of branches: 17 bits (bl, ble) and 12 bits (cmpb)
static u32 w17(i64 disp) {
  u32 w = (u32)(disp >> 2);
  return (w >> 16 & 1) | (w >> 11 & 0x1f) << 16 | (w >> 10 & 1) << 2 | (w & 0x3ff) << 3;
}
static u32 w12(i64 disp) {
  u32 w = (u32)(disp >> 2);
  return (w >> 11 & 1) | (w >> 10 & 1) << 2 | (w & 0x3ff) << 3;
}

// arithmetic and logical: t = r1 op r2, with a condition cf
enum Ext6 : u32 { X_ANDCM = 0x00, X_AND = 0x08, X_OR = 0x09, X_XOR = 0x0a, X_SUB = 0x10, X_DS = 0x11, X_ADD = 0x18, X_SH1ADD = 0x19, X_ADDC = 0x1c, X_CMPCLR = 0x22 };
static u32 arith(u32 ext, u32 r1, u32 r2, u32 t, u32 cf = 0) { return 0x08000000u | r2 << 21 | r1 << 16 | cf << 12 | ext << 6 | t; }
static u32 cf(u32 c) { return (1 + c / 2) << 1 | (c & 1); }
static Cond negate(u32 c) { return (Cond)(c ^ 1); }
static Cond commute(u32 c) {
  static const Cond t[] = {C_EQ, C_NE, C_GT, C_LE, C_GE, C_LT, C_GTU, C_LEU, C_GEU, C_LTU};
  return t[c];
}
static const u32 NOP = 0x08000240;  // or r0, r0, r0
static u32 copy(u32 s, u32 d) { return arith(X_OR, s, 0, d); }
static u32 ldo(u32 b, u32 t, i64 d) { return 0x34000000u | b << 21 | t << 16 | im14(d); }
static u32 ldil(u32 t, i64 v) { return 0x20000000u | t << 21 | a21(lsel(v)); }
static u32 addil(u32 r, i64 v) { return 0x28000000u | r << 21 | a21(lsel(v)); }
static u32 memop(u32 op, u32 b, u32 r, i64 d) { return op << 26 | b << 21 | r << 16 | im14(d); }
static u32 extr(bool se, u32 r, u32 t, u32 pos, u32 len) { return 0xd0001800u | r << 21 | t << 16 | (u32)se << 10 | pos << 5 | ((32 - len) & 31); }
static u32 vextr(bool se, u32 r, u32 t, u32 len) { return 0xd0001000u | r << 21 | t << 16 | (u32)se << 10 | ((32 - len) & 31); }
static u32 dep(bool keep, u32 r, u32 t, u32 pos, u32 len) { return 0xd4000800u | t << 21 | r << 16 | (u32)keep << 10 | (31 - pos) << 5 | ((32 - len) & 31); }
static u32 vdep(bool keep, u32 r, u32 t, u32 len) { return 0xd4000000u | t << 21 | r << 16 | (u32)keep << 10 | ((32 - len) & 31); }
static u32 depi(bool keep, i64 i, u32 t, u32 pos, u32 len) { return 0xd4001800u | t << 21 | im5(i) << 16 | (u32)keep << 10 | (31 - pos) << 5 | ((32 - len) & 31); }
// (r1:r2) >> sa, the low word
static u32 shd(u32 r1, u32 r2, u32 sa, u32 t) { return 0xd0000800u | r2 << 21 | r1 << 16 | (31 - sa) << 5 | t; }
static u32 vshd(u32 r1, u32 r2, u32 t) { return 0xd0000000u | r2 << 21 | r1 << 16 | t; }
static u32 mtsar(u32 r) { return 0x01600000u | r << 16 | 0xc2u << 5; }
static u32 subi(i64 i, u32 r, u32 t) { return 0x94000000u | r << 21 | t << 16 | im11(i); }
static u32 cmpiclr(u32 c, i64 i, u32 r, u32 t) { return 0x90000000u | r << 21 | t << 16 | cf(c) << 12 | im11(i); }
static u32 bl(u32 t, i64 disp, bool n) { return 0xe8000000u | t << 21 | w17(disp) | (u32)n << 1; }
static u32 bv(u32 x, u32 b, bool n) { return 0xe8000000u | b << 21 | x << 16 | 6u << 13 | (u32)n << 1; }
static u32 ble(u32 b, u32 sr, i64 off) { return 0xe4000000u | b << 21 | w17(off) | ((sr & 3) << 1 | sr >> 2) << 13; }
// compare and branch: a cond b, a cond imm (the condition on imm - a, commuted)
static u32 cmpb(u32 c, u32 a, u32 b, i64 disp, bool n) {
  return (c & 1 ? 0x88000000u : 0x80000000u) | b << 21 | a << 16 | (1 + c / 2) << 13 | w12(disp) | (u32)n << 1;
}
static u32 cmpib(u32 c, u32 a, i64 imm, i64 disp, bool n) {
  c = commute(c);
  return (c & 1 ? 0x8c000000u : 0x84000000u) | a << 21 | im5(imm) << 16 | (1 + c / 2) << 13 | w12(disp) | (u32)n << 1;
}
// t = r, branching on r's shift/extract condition c (6: >=)
static u32 movb(u32 c, u32 r, u32 t, i64 disp, bool n) { return 0xc8000000u | t << 21 | r << 16 | c << 13 | w12(disp) | (u32)n << 1; }
// branch on bit p (big-endian numbering) of r: ge for a clear bit
static u32 bb(bool ge, u32 r, u32 p, i64 disp, bool n) { return 0xc4004000u | p << 21 | r << 16 | (u32)ge << 15 | w12(disp) | (u32)n << 1; }
// floating point, op 0x0c (singles in the left halves) and 0x0e
static u32 fr(u32 r) { return (r - F0) & 31; }
static u32 fop3(u32 sub, u32 dbl, u32 a, u32 b, u32 t) { return 0x30000600u | fr(a) << 21 | fr(b) << 16 | sub << 13 | dbl << 11 | fr(t); }
static u32 fop0(u32 sub, u32 dbl, u32 a, u32 t) { return 0x30000000u | fr(a) << 21 | sub << 13 | dbl << 11 | fr(t); }
static u32 fcnv(u32 sub, u32 sf, u32 df, u32 a, u32 t) { return 0x30000200u | fr(a) << 21 | sub << 15 | df << 13 | sf << 11 | fr(t); }
static u32 fcmp(u32 dbl, u32 a, u32 b, u32 c) { return 0x30000400u | fr(a) << 21 | fr(b) << 16 | dbl << 11 | c; }
static const u32 FTEST = 0x30002420;  // nullifies the next instruction if the compare held
// short displacement float loads and stores (5 bits)
static u32 fmems(bool word, bool store, u32 b, i64 d, u32 r) {
  return (word ? 0x24001000u : 0x2c001000u) | (u32)store << 9 | b << 21 | im5(d) << 16 | fr(r);
}
// indexed ones, the index scaled by the size (,s) when shift
static u32 fmemx(bool word, bool store, u32 b, u32 x, u32 shift, u32 r) {
  return (word ? 0x24000000u : 0x2c000000u) | (u32)store << 9 | b << 21 | x << 16 | (shift ? 1u : 0u) << 13 | fr(r);
}

HPPA::HPPA() {
  name = "hppa";
  elfMachine = 15;    // EM_PARISC
  elfFlags = 0x0210;  // EFA_PARISC_1_1
  bigEndian = true;
  is64 = false;
  stackUp = true;
  dwarfSP = SP;
  dwarfRA = RP;
  cc = CC_PA32;
  abiExt = ABI_EXT_TYPE;
  // multiplication goes through the float unit (xmpyu): constant products
  // of few digits are shifts and adds; division by the generic helpers
  mulDigits = 4;
  features = FT_MUL | FT_ROT32 | FT_BSWAP | FT_FSQRT | FT_FDIV | FT_SELECT | FT_CLOOP | FT_INDEXED;
  elfAbs32 = 1;    // R_PARISC_DIR32
  elfAbsWord = 1;
  pageSize = 4096;
  baseAddr = 0x10000;
  // caller saved first; r1 (addil, long displacements), rp, r19 and r31
  // (spill scratch), dp and sp are not allocated
  static const u32 order[] = {RET0, RET1, 26, 25, 24, 23, R22, R21, R20,
                              3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18};
  for (u32 r : order) { ri.order[RC_INT].push(r); ri.allocatable.set(r); }
  for (u32 r : {1, 2, 19, 20, 21, 22, 23, 24, 25, 26, 28, 29, 31}) ri.callerSaved.set(r);
  for (u32 r = 3; r <= 18; r++) ri.calleeSaved.set(r);
  ri.scratch[RC_INT][0] = R19;
  ri.scratch[RC_INT][1] = R31;
  // fr4-fr11 and fr22-fr31 caller saved, fr12-fr21 callee saved; fr30 and
  // fr31 are spill scratch, fr0-fr3 hold the status
  for (u32 r = 0; r < 32; r++) {
    ri.cls[F0 + r] = RC_FP;
    if (r < 4) continue;
    if (r >= 12 && r <= 21) ri.calleeSaved.set(F0 + r);
    else ri.callerSaved.set(F0 + r);
  }
  static const u32 forder[] = {8, 9, 10, 11, 22, 23, 24, 25, 26, 27, 28, 29, 4, 5, 6, 7,
                               12, 13, 14, 15, 16, 17, 18, 19, 20, 21};
  for (u32 r : forder) { ri.order[RC_FP].push(F0 + r); ri.allocatable.set(F0 + r); }
  ri.scratch[RC_FP][0] = FR30;
  ri.scratch[RC_FP][1] = FR31;
}

static const u32 intRegs[8] = {26, 25, 24, 23, RET0, RET1, R22, R21};
static u32 maskReg(u32 k) { return k < 8 ? intRegs[k] : FR4 + k - 8; }

void HPPA::operands(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) {
  clobber = false;
  for (u32 j = 0; j < m.nd; j++) defs.push(m.r[j]);
  for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++) uses.push(m.r[j]);
  switch (m.op) {
  case P_ENTRY:
    for (u32 k = 0; k < 16; k++)
      if (m.aux >> k & 1) defs.push(maskReg(k));
    break;
  case P_CALL: case P_CALLR:
    if (m.op == P_CALLR) uses.push(R22);
    for (u32 k = 0; k < 16; k++)
      if (m.aux >> k & 1) uses.push(maskReg(k));
    for (u32 k = 0; k < 16; k++) defs.push(maskReg(k));
    clobber = true;
    break;
  case P_SC:
    uses.push(R20);
    for (u32 k = 0; k < m.aux; k++) uses.push(26 - k);
    defs.push(RET0);
    clobber = true;
    break;
  case P_RET:
    for (u32 k = 0; k < 16; k++)
      if (m.aux >> k & 1) uses.push(maskReg(k));
    break;
  case DIVS: case DIVU: case REMS: case REMU:
    uses.push(R26);
    uses.push(25);
    defs.push(RET0);
    defs.push(RET1);
    break;
  default: break;
  }
}

// division by its operation in the helpers, which the generic expansion
// calls; square roots for --no-feature
const char* HPPA::helpers() {
  return "fn u32 __udivsi3(u32 a, u32 b) { a / b }\n"
         "fn u32 __umodsi3(u32 a, u32 b) { a % b }\n"
         "fn i32 __divsi3(i32 a, i32 b) { a / b }\n"
         "fn i32 __modsi3(i32 a, i32 b) { a % b }\n"
         "fn f64 __rv_sqrt(f64 a) { sqrt(a) }\n"
         "fn f32 __rv_sqrtf(f32 a) { sqrt(a) }\n";
}

MInst HPPA::spillLoad(u32 reg, u32 slot) {
  MInst m = mI(ri.cls[reg] == RC_FP ? FLDD : LDW, reg, SP, 0);
  m.flags = MF_FRAME;
  m.sym = slot;
  return m;
}

MInst HPPA::spillStore(u32 reg, u32 slot) {
  MInst m = mS(ri.cls[reg] == RC_FP ? FSTD : STW, SP, reg, 0);
  m.flags = MF_FRAME;
  m.sym = slot;
  return m;
}

bool HPPA::isCopy(const MInst& m, u32& d, u32& s) {
  if (m.op != P_MV && m.op != P_FMV) return false;
  d = m.r[0];
  s = m.r[1];
  return true;
}

MInst HPPA::addIndex(u32 d, u32 base, u32 index, u32 shift) {
  return shift ? mR((u16)(SH1ADD + shift - 1), d, index, base) : mR(ADD, d, base, index);
}

// The stack grows upward. A function's frame lies between its entry sp
// (the CFA) and sp: saved registers at the bottom, then the slots, the
// outgoing stack arguments and at the top the 16 bytes of the four
// argument words' home and the 32-byte frame marker its callees store
// rp into (-20(sp)); frames are multiples of 64 bytes.
void HPPA::finalize(MFunc& f) {
  i64 x = 0;
  Vec<std::pair<u32, i64>> saved;
  for (u32 r = F0; r < F0 + 32; r++)
    if (ri.calleeSaved.has(r) && f.usedRegs.has(r)) { saved.push(std::make_pair(r, x)); x += 8; }
  for (u32 r = 0; r < 32; r++)
    if (ri.calleeSaved.has(r) && f.usedRegs.has(r)) { saved.push(std::make_pair(r, x)); x += 4; }
  for (MSlot& s : f.slots) {
    x = alignUp(x, s.align);
    s.offset = x;
    x += s.size;
  }
  // the frame marker holds rp for callees and the scratch doubleword
  bool scratch = false;
  for (MBlock& b : f.blocks)
    for (MInst& m : b.insts)
      scratch |= !(m.flags & (MF_FRAME | MF_INARG | MF_DBG)) && m.nd + m.nu >= 2 && m.imm >= SCRATCH && m.imm < SCRATCH + 8 &&
                 (m.r[0] == SP || m.r[1] == SP);
  if (f.hasCalls || (scratch && x)) x = alignUp(x, 8) + 48 + alignUp(f.outArgs, 8);
  i64 F = alignUp(x, 64);
  if (F > INT32_MAX - 0x10000) fatal("stack frame of '%s' too large", S(f.name));
  f.frameSize = F;
  for (MSlot& s : f.slots) s.offset -= F;
  for (auto& s : saved) s.second -= F;
  Vec<u8> need;
  if (F) {
    RegSet regs;
    regs.set(SP);
    for (auto& s : saved) regs.set(s.first);
    frameNeed(f, *this, regs, need);
  }
  for (MBlock& b : f.blocks)
    for (MInst& m : b.insts) {
      if (m.flags & MF_FRAME) m.imm += f.slots[m.sym].offset;
      else if (m.flags & MF_INARG) m.imm -= F;
      m.flags &= MF_DBG | MF_DATA;
    }
  if (!F) return;
  Vec<MInst> pro;
  // rp goes into the caller's frame marker, CFA - 20
  if (f.hasCalls) pro.push(cfiSave(mS(STW, SP, RP, -20), dwarfReg(RP), -20));
  pro.push(cfiDef(mI(LDO, SP, SP, F), -F));
  for (auto& s : saved)
    pro.push(cfiSave(mS(ri.cls[s.first] == RC_FP ? FSTD : STW, SP, s.first, s.second), dwarfReg(s.first), s.second + F));
  insertFrame(f, pro, P_RET, need, [&](Vec<MInst>& epi) {
    for (auto& s : saved) epi.push(cfiRestore(mI(ri.cls[s.first] == RC_FP ? FLDD : LDW, s.first, SP, s.second), dwarfReg(s.first)));
    if (f.hasCalls) epi.push(cfiRestore(mI(LDW, RP, SP, -F - 20), dwarfReg(RP)));
    epi.push(cfiDef(mI(LDO, SP, SP, -F), 0));
  });
}

// one instruction word that neither reads nor writes rp or r31 (the links
// of calls), for a delay slot
static bool oneWord(const MInst& m) {
  if (m.flags & (MF_DBG | MF_DATA)) return false;
  for (u32 j = 0; j < (u32)m.nd + m.nu; j++)
    if (m.r[j] == RP || m.r[j] == R31 || m.r[j] == R1) return false;
  switch (m.op) {
  case ADD: case SUB: case AND: case OR: case XOR: case ANDCM: case SH1ADD: case SH2ADD: case SH3ADD:
  case SUBI: case SHLI: case SHRLI: case SHRAI: case EXTRU: case EXTRS: case ROTRI:
  case FADD: case FSUB: case FMPY: case FDIV: case FABS: case FSQRT: case FCNV: case XMPYU:
  case P_MV: case P_FMV:
    return true;
  case LDO: case LI: case LDB: case LDH: case LDW: case STB: case STH: case STW:
    return fits14(m.imm);
  case FLDW: case FLDD: case FSTW: case FSTD: return fits5(m.imm);
  case DEPI0: case DEPI1: return m.r[0] == m.r[1];
  default: return false;
  }
}

// Delay slots of calls, system calls and returns: the instruction before
// moves into the slot (it runs before the target's first instruction).
// For a return it may be the epilogue's last (sp), whose call frame
// event then precedes the restored body state. imm 1 marks a filled slot.
static void fillSlots(MFunc& f) {
  for (MBlock& b : f.blocks) {
    u32 from = 0;  // a filled slot is no candidate for the next one
    for (u32 k = 0; k < b.insts.n; k++) {
      MInst& m = b.insts[k];
      if ((m.op != P_CALL && m.op != P_SC && m.op != P_RET) || m.cfi & ~CFI_RESTATE) continue;
      i32 j = (i32)k - 1;
      while (j >= 0 && (b.insts[(u32)j].flags & MF_DBG)) j--;
      if (j < (i32)from) continue;
      MInst p = b.insts[(u32)j];
      if (!oneWord(p)) continue;
      if (p.cfi && (m.op != P_RET || (p.cfi & ~(CFI_DEF | CFI_REMEMBER)))) continue;
      if (m.op == P_RET) { p.cfi |= m.cfi; m.cfi = 0; }
      m.imm = 1;
      b.insts.erase((u32)j);
      b.insts.insert(k, p);
      from = k + 1;
    }
  }
}

// GCC's and GDB's numbering: r0..r31, fr4 at 72 in steps of 2 (the 32-bit
// register halves)
u32 HPPA::dwarfReg(u32 r) { return r >= F0 ? 64 + 2 * (r - F0) : r; }

namespace {
struct HppaEmitter : Emitter {
  HppaEmitter(MFunc& fn, Obj& ob) : Emitter(fn, ob, true) {}

  bool isJump(const MInst& m) override { return m.op == P_J; }
  bool isCondBr(const MInst& m) override { return m.op == CMPB || m.op == CMPIB || m.op == ADDIB || m.op == FBR; }
  void invert(MInst& m) override { if (m.op == FBR) m.aux = 30 - m.aux; else m.aux ^= m.op == ADDIB ? 8 : 1; }
  // the first instruction at block b's address, null for a table entry
  const MInst* first(u32 b) {
    for (; b < f.blocks.n; b++)
      for (const MInst& m : f.blocks[b].insts)
        if (!(m.flags & MF_DBG)) return m.op == OP_TABLE ? nullptr : &m;
    return nullptr;
  }

  // compare and branch: a forward branch nullifies its delay slot when
  // taken (,n), so the next instruction runs only when it falls through;
  // a backward one runs the target's first instruction in its slot (or a
  // nop); out of range, the inverted condition skips an unconditional branch
  u8 relax(const MInst& m, i64 d) override {
    if (m.op == P_J || m.op == FBR) {
      if (!fits17(d - (m.op == FBR ? 16 : 8))) fatal("branch out of range in '%s'", S(f.name));
      return 0;
    }
    if (d >= 8 && fits12(d - 8)) return 0;
    return fits12(d - 8) ? 1 : 2;
  }

  // r1 = b + d
  void addr(u32 b, i64 d) {
    if (fits14(d)) { b32(ldo(b, R1, d)); return; }
    b32(addil(b, d));
    b32(ldo(R1, R1, rsel(d)));
  }
  // the access being encoded is to a global (MF_DATA): sym plus d
  const MInst* data = nullptr;
  // loads and stores of 14-bit displacements, else from r1 = b + L'd; a
  // global's at R' of r1 = L'
  void imem(u32 op, u32 b, u32 r, i64 d) {
    if (data) {
      reloc(REL_ABS_LR, RS_DATA, data->sym, d);
      b32(ldil(R1, 0));
      b32(memop(op, R1, r, 0));
      return;
    }
    if (fits14(d)) { b32(memop(op, b, r, d)); return; }
    b32(addil(b, d));
    b32(memop(op, R1, r, rsel(d)));
  }
  void fmem(bool word, bool store, u32 b, i64 d, u32 r) {
    if (data) {
      reloc(REL_ABS_LR, RS_DATA, data->sym, d);
      b32(ldil(R1, 0));
      b32(ldo(R1, R1, 0));
    } else if (fits5(d)) {
      b32(fmems(word, store, b, d, r));
      return;
    } else {
      addr(b, d);
    }
    b32(fmems(word, store, R1, 0, r));
  }
  void li(u32 d, i64 v) {
    if (fits14(v)) { b32(ldo(R0, d, v)); return; }
    b32(ldil(d, v));
    if (rsel(v)) b32(ldo(d, d, rsel(v)));
  }

  // Non-restoring division by 32 divide steps (ds), each followed by the
  // shift of the next dividend bit through the carry (addc), as HP's
  // millicode $$divU, $$remU, $$divI and $$remI (libgcc's milli64.S): n in
  // r26, d in r25, the result in r28, r29 the partial remainder
  void divide(u16 op) {
    const u32 N = R26, D = 25, Q = RET0, T = RET1;
    auto steps = [&](u32 r, u32 s, bool last) {
      for (u32 k = 1; k < 32; k++) {
        b32(arith(X_DS, r, D, r));
        if (k < 31 || last) b32(arith(X_ADDC, s, s, s));
      }
    };
    if (op == DIVU || op == REMU) {
      // divisors from 2^31 on: the quotient is n >= d
      u32 len = op == DIVU ? 69 : 70;
      b32(cmpb(C_LT, D, R0, 4 * (i64)len - 8, true));
      u32 r = op == DIVU ? T : Q, s = op == DIVU ? Q : T;
      b32(arith(X_SUB, R0, D, r));
      b32(arith(X_DS, R0, r, R0));  // V set: the divisor is positive
      b32(arith(X_ADD, N, N, s));
      b32(arith(X_DS, R0, D, r));
      b32(arith(X_ADDC, s, s, s));
      steps(r, s, op == DIVU);
      if (op == REMU) {
        b32(cmpiclr(C_LE, 0, Q, R0));
        b32(arith(X_ADD, Q, D, Q));
      }
      b32(bl(R0, 4, true));
      if (op == DIVU) { b32(arith(X_SUB, N, D, R0)); b32(arith(X_ADDC, R0, R0, Q)); }
      else { b32(arith(X_SUB, N, D, Q, cf(C_GEU))); b32(copy(N, Q)); }
      return;
    }
    // signed: |n| by d of either sign, the V bit the complement of d's sign
    b32(arith(X_ADD, N, R0, Q, cf(C_GE)));
    b32(subi(0, Q, Q));
    b32(arith(X_SUB, R0, D, T));
    b32(arith(X_DS, R0, T, R0));
    b32(arith(X_ADD, Q, Q, Q));
    b32(arith(X_DS, R0, D, T));
    b32(arith(X_ADDC, Q, Q, Q));
    steps(T, Q, true);
    if (op == DIVS) {
      b32(arith(X_XOR, N, D, R0, cf(C_GE)));
      b32(arith(X_SUB, R0, Q, Q));
      return;
    }
    // a negative partial remainder gets |d| added, then the dividend's sign
    b32(movb(6, T, Q, 8, true));
    b32(arith(X_ADD, D, R0, R0, cf(C_LT)));
    b32(arith(X_ADD, T, D, Q, 1));
    b32(arith(X_SUB, T, D, Q));
    b32(arith(X_ADD, N, R0, R0, cf(C_GE)));
    b32(arith(X_SUB, R0, Q, Q));
  }

  void encode(const MInst& m, u8 st, i64 here) override {
    u32 d = m.r[0], a = m.r[1], b = m.r[2];
    data = m.flags & MF_DATA ? &m : nullptr;
    u32 pos = (u32)m.imm & 31, len = (u32)m.imm >> 8 & 63;
    switch (m.op) {
    case ADD: b32(arith(X_ADD, a, b, d)); break;
    case SUB: b32(arith(X_SUB, a, b, d)); break;
    case AND: b32(arith(X_AND, a, b, d)); break;
    case OR: b32(arith(X_OR, a, b, d)); break;
    case XOR: b32(arith(X_XOR, a, b, d)); break;
    case ANDCM: b32(arith(X_ANDCM, a, b, d)); break;
    case SH1ADD: case SH2ADD: case SH3ADD: b32(arith(X_SH1ADD + (m.op - SH1ADD), a, b, d)); break;
    case LDO:
      if (fits14(m.imm)) { b32(ldo(a, d, m.imm)); break; }
      b32(addil(a, m.imm));
      b32(ldo(R1, d, rsel(m.imm)));
      break;
    case LI: li(d, m.imm); break;
    case SUBI: b32(subi(m.imm, a, d)); break;
    case SHLI: b32(dep(false, a, d, 31 - (u32)m.imm, 32 - (u32)m.imm)); break;
    case SHRLI: case SHRAI: b32(extr(m.op == SHRAI, a, d, 31 - (u32)m.imm, 32 - (u32)m.imm)); break;
    case EXTRU: case EXTRS: b32(extr(m.op == EXTRS, a, d, pos, len)); break;
    case DEPI0: case DEPI1:
      if (d != a) b32(copy(a, d));
      b32(depi(true, m.op == DEPI1 ? -1 : 0, d, pos, len));
      break;
    case ROTRI: b32(shd(a, a, (u32)m.imm, d)); break;
    // the shift amount register counts big-endian bit positions
    case SHLV: b32(subi(31, b, R1)); b32(mtsar(R1)); b32(vdep(false, a, d, 32)); break;
    case SHRLV: b32(mtsar(b)); b32(vshd(R0, a, d)); break;
    case SHRAV: b32(subi(31, b, R1)); b32(mtsar(R1)); b32(vextr(true, a, d, 32)); break;
    case ROTRV: b32(mtsar(b)); b32(vshd(a, a, d)); break;
    case ROTLV: b32(arith(X_SUB, R0, b, R1)); b32(mtsar(R1)); b32(vshd(a, a, d)); break;
    // ABCD: CDAB, CBAB, then DCBA from ABCD:CBAB >> 8
    case BSWAP32: b32(shd(a, a, 16, R1)); b32(dep(true, R1, R1, 15, 8)); b32(shd(a, R1, 8, d)); break;
    case BSWAP16: b32(extr(false, a, R1, 23, 8)); b32(dep(true, a, R1, 23, 8)); b32(copy(R1, d)); break;
    // d = 0, the next instruction (d = 1) nullified unless the condition holds
    case SETC: b32(arith(X_CMPCLR, a, b, d, cf(negate(m.aux)))); b32(ldo(R0, d, 1)); break;
    case SETCI: b32(cmpiclr(commute(negate(m.aux)), m.imm, a, d)); b32(ldo(R0, d, 1)); break;
    // y, then x unless cmpiclr nullifies its copy; r1 when d is the compared one
    case SEL: {
      u32 x = a, y = b, c = m.r[3];
      auto skipIf = [&](u32 k) { b32(cmpiclr(commute(k), m.imm, c, R0)); };
      if (x == y) { if (d != x) b32(copy(x, d)); break; }
      if (d == x) { skipIf(m.aux); b32(copy(y, d)); break; }
      if (d == y) { skipIf(negate(m.aux)); b32(copy(x, d)); break; }
      u32 t = d == c ? R1 : d;
      b32(copy(y, t));
      skipIf(negate(m.aux));
      b32(copy(x, t));
      if (t != d) b32(copy(t, d));
      break;
    }
    case CMPB: case CMPIB: case ADDIB: {
      i64 dd = dest(m) - here;
      auto br = [&](u32 c, i64 disp, bool n) {
        if (m.op == ADDIB) b32((c & 8 ? 0xac000000u : 0xa4000000u) | d << 21 | im5(m.imm) << 16 | (c & 7) << 13 | w12(disp) | (u32)n << 1);
        else b32(m.op == CMPB ? cmpb(c, d, a, disp, n) : cmpib(c, d, m.imm, disp, n));
      };
      u32 inv = m.op == ADDIB ? m.aux ^ 8 : (u32)negate(m.aux);
      if (st == 0) { br(m.aux, dd - 8, true); break; }
      // backward: the target's first instruction in the slot, run only
      // when taken (,n), the branch to the one after it
      const MInst* h = st == 1 && dd < 0 ? first(m.sym) : nullptr;
      if (h && oneWord(*h) && !h->cfi) { br(m.aux, dd - 4, true); encode(*h, 0, here + 4); break; }
      if (st == 1) { br(m.aux, dd - 8, false); b32(NOP); break; }
      br(inv, 0, true);
      b32(bl(R0, dd - 12, true));
      break;
    }
    // post-modify (,ma): the short displacement forms with m set; indexed
    // ones scaled by the size with ,s
    case LDB: case LDH: case LDW:
      if (m.index) b32(0x0c000000u | a << 21 | m.r[m.index] << 16 | (m.shift ? 1u : 0u) << 13 | (u32)(m.op - LDB) << 6 | d);
      else if (m.aux) b32(0x0c001020u | m.r[2] << 21 | im5(m.imm) << 16 | (u32)(m.op - LDB) << 6 | d);
      else imem(0x10 + (m.op - LDB), a, d, m.imm);
      break;
    case STB: case STH: case STW:
      if (m.aux) b32(0x0c001220u | a << 21 | b << 16 | (u32)(m.op - STB) << 6 | im5(m.imm));
      else imem(0x18 + (m.op - STB), d, a, m.imm);
      break;
    case FLDW: case FLDD:
      if (m.index) b32(fmemx(m.op == FLDW, false, a, m.r[m.index], m.shift, d));
      else if (m.aux) b32(fmems(m.op == FLDW, false, m.r[2], m.imm, d) | 1u << 5);
      else fmem(m.op == FLDW, false, a, m.imm, d);
      break;
    case FSTW: case FSTD:
      if (m.index) b32(fmemx(m.op == FSTW, true, d, m.r[m.index], m.shift, a));
      else if (m.aux) b32(fmems(m.op == FSTW, true, a, m.imm, b) | 1u << 5);
      else fmem(m.op == FSTW, true, d, m.imm, a);
      break;
    case FADD: case FSUB: case FMPY: case FDIV: b32(fop3(m.op - FADD, (u32)m.imm, a, b, d)); break;
    case FABS: b32(fop0(3, (u32)m.imm, a, d)); break;
    case FSQRT: b32(fop0(4, (u32)m.imm, a, d)); break;
    case P_FMV: b32(fop0(2, 1, a, d)); break;
    case FCNV: b32(fcnv((u32)m.imm & 15, (u32)m.imm >> 4 & 3, (u32)m.imm >> 6 & 3, a, d)); break;
    case XMPYU: b32(0x38004700u | fr(a) << 21 | fr(a) << 16 | 1u << 12 | fr(d)); break;
    case DIVS: case DIVU: case REMS: case REMU: divide(m.op); break;
    case FSET: b32(fcmp((u32)m.imm, a, b, m.aux)); b32(ldo(R0, d, 1)); b32(FTEST); b32(ldo(R0, d, 0)); break;
    // the branch runs when the inverted compare fails
    case FBR: b32(fcmp((u32)m.imm, d, a, 30 - m.aux)); b32(FTEST); b32(bl(R0, dest(m) - (here + 16), true)); break;
    case P_MV: b32(copy(a, d)); break;
    case P_LA: case P_LAF:
      reloc(REL_ABS_LR, m.op == P_LAF ? RS_FUNC : RS_DATA, m.sym);
      b32(ldil(d, 0));
      b32(ldo(d, d, 0));
      break;
    // bl .+8 links the address of the instruction after its delay slot,
    // the privilege level in the low two bits
    case P_LAB: {
      i64 off = dest(m) - (here + 8);
      b32(bl(d, 0, false));
      b32(depi(true, 0, d, 31, 2));
      b32(addil(d, off));
      b32(ldo(R1, d, rsel(off)));
      break;
    }
    case P_J: b32(bl(R0, dest(m) - (here + 8), true)); break;
    case P_JR: b32(bv(R0, d, true)); break;
    case P_CALL:
      reloc(REL_PCREL17, RS_FUNC, m.sym);
      b32(bl(RP, 0, false));
      if (!m.imm) b32(NOP);
      break;
    // a plabel (bit 30 set) holds the entry and r19 (as $$dyncall)
    case P_CALLR:
      b32(bb(true, R22, 30, 8, true));
      b32(depi(true, 0, R22, 31, 2));
      b32(memop(0x12, R22, R19, 4));
      b32(memop(0x12, R22, R22, 0));
      b32(ble(R22, 4, 0));
      b32(copy(R31, RP));
      break;
    case P_RET: b32(bv(R0, RP, !m.imm)); break;
    case P_SC: b32(ble(R0, 2, 0x100)); if (!m.imm) b32(NOP); break;
    case P_ENTRY: break;
    }
  }
};
} // namespace

// An increment by a 5-bit constant and the compare and branch on its
// result become addib: when compared with 0 (= and <>), and the counted
// loops' r - 1 <> -1 as the carry of r + -1 (uv: r was not 0). Other
// orders differ from add conditions where the sum overflows.
static void fuseAddBranch(MFunc& f) {
  for (MBlock& b : f.blocks)
    for (u32 k = 1; k < b.insts.n; k++) {
      MInst& m = b.insts[k];
      if ((m.op != CMPB || m.r[1] != R0) && (m.op != CMPIB || m.imm != -1)) continue;
      if (m.aux != C_EQ && m.aux != C_NE) continue;
      i32 j = (i32)k - 1;
      while (j >= 0 && (b.insts[(u32)j].flags & MF_DBG)) j--;
      if (j < 0) continue;
      MInst& p = b.insts[(u32)j];
      if (p.op != LDO || p.flags || p.cfi || p.r[0] != m.r[0] || p.r[1] != m.r[0] || !fits5(p.imm)) continue;
      if (m.op == CMPIB && p.imm != -1) continue;
      u32 eq = m.aux == C_EQ;
      m.aux = m.op == CMPB ? 1 | (eq ? 0 : 8) : 4 | (eq ? 0 : 8);
      m.op = ADDIB;
      m.imm = p.imm;
      b.insts.erase((u32)j);
      k--;
    }
}

void HPPA::emit(MFunc& f, Obj& o) {
  fuseAddBranch(f);
  fillSlots(f);
  HppaEmitter e(f, o);
  e.run();
}

// a 64-byte frame for main, then exit with its result
void HPPA::emitStart(Obj& o, u32 mainIdx, u8 mainTy) {
  o.startOff = o.text.n;
  putN(o.text, ldo(SP, SP, 64), 4, true);
  o.relocs.push(Reloc{o.text.n, REL_PCREL17, RS_FUNC, mainIdx, 0});
  putN(o.text, bl(RP, 0, false), 4, true);
  putN(o.text, NOP, 4, true);
  if (mainTy == IT_I64) putN(o.text, copy(RET1, 26), 4, true);
  else if (mainTy != IT_VOID) putN(o.text, copy(RET0, 26), 4, true);
  else putN(o.text, ldo(R0, 26, 0), 4, true);
  putN(o.text, ldo(R0, R20, 1), 4, true);  // exit
  putN(o.text, ble(R0, 2, 0x100), 4, true);
  putN(o.text, NOP, 4, true);
  o.startSize = o.text.n - o.startOff;
}

void HPPA::applyReloc(Obj& o, const Reloc& r, u64 P, u64 S) {
  u32 a = (u32)getN(&o.text[r.off], 4, true);
  if (r.kind == REL_PCREL17) {
    i64 d = (i64)(S - (P + 8));
    if (!fits17(d)) fatal("call relocation out of range");
    setN(&o.text[r.off], a | w17(d), 4, true);
    return;
  }
  u32 b = (u32)getN(&o.text[r.off + 4], 4, true);
  setN(&o.text[r.off], a | a21(lsel((i64)S)), 4, true);
  setN(&o.text[r.off + 4], b | im14(rsel((i64)S)), 4, true);
}

// R_PARISC_PCREL17F (the linker subtracts the 8), R_PARISC_DIR21L and DIR14R
void HPPA::elfRelocs(const Reloc& r, Vec<ElfReloc>& out) {
  if (r.kind == REL_PCREL17) { out.push(ElfReloc{r.off, 12, 0, false}); return; }
  out.push(ElfReloc{r.off, 2, 0, false});
  out.push(ElfReloc{r.off + 4, 6, 0, false});
}

const char* HPPA::opName(u16 op) { return names[op]; }

const char* HPPA::regName(u32 r, char* buf) {
  if (r >= F0 && r < F0 + 32) snprintf(buf, 16, "fr%u", r - F0);
  else if (r < 32) snprintf(buf, 16, "r%u", r);
  else snprintf(buf, 16, "v%u", r - VREG0);
  return buf;
}

u8 HPPA::symKind(u16 op) {
  if (op == P_J || op == CMPB || op == CMPIB || op == ADDIB || op == FBR || op == P_LAB) return SYM_BLOCK;
  if (op == P_CALL || op == P_LAF) return SYM_FUNC;
  if (op == P_LA) return SYM_DATA;
  return SYM_NONE;
}

} // namespace hppa

Target* targetHPPA() { return new hppa::HPPA(); }
