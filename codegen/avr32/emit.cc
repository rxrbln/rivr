// rivr - Atmel AVR32 frame layout, branch relaxation and encoding
// (after the Atmel AVR32 Architecture Document, doc32000)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "avr32.h"
#include "codegen/emit.h"
#include "codegen/frame.h"

namespace avr32 {

static constexpr char names[] =
#define OP(op, name, ...) name "\0"
#include "codegen/avr32/ops.def"
    ;

AVR32::AVR32() {
  stackAlign = 4;
  name = "avr32";
  dwarfSP = SP;
  dwarfRA = LR;
  cfaEntry = 0;
  raOnStack = false;
  bigEndian = true;
  is64 = false;
  elfMachine = 0x18ad;  // EM_AVR32 (Linux arch/avr32)
  pageSize = 4096;
  baseAddr = 0x10000;
  elfAbs32 = elfAbsWord = ELF_32;
  cc = CC_AVR32;
  maxAlign = 4;
  softFloat = true;
  // an opcode left undefined (Linux's BUG): breakpoint is a no-op without a debug system
  trap = 0x5df0;
  trapBytes = 2;
  features = FT_UITOF | FT_UFTOI | FT_MUL | FT_DIV | FT_BSWAP | FT_SELECT | FT_CLZ | FT_ABS | FT_BITREV | FT_ATOMIC |
             FT_INDEXED | FT_CARRY | FT_CARRY_SIGN | FT_MULHS | FT_MINMAX | FT_FIELD;
  addr.index(0x0f);
  addr.post = addr.pre = 0x77;
  addr.intRegs = 11;

  // Caller-saved argument registers: R12..R8 (allocatable)
  addRange(RC_INT, R8, R12, false, true, 1);
  // Callee-saved allocatable: R0..R5; R6..R7 reserved as spill/div/encoder scratch
  addRange(RC_INT, R0, R5, false, true, -1);
  addRange(RC_INT, R6, R7, false, false, -1);
  ri.callerSaved.set(LR);
  ri.ra = LR;
  setScratch(RC_INT, R6, R7, 2);
}

u32 AVR32::constCost(i64 v) const {
  i32 x = (i32)v;
  return fits21(x) ? 1 : 2;
}

u32 AVR32::immCost(::Op op, i64 v) const {
  i32 x = (i32)v;
  if (op == ::Op::Sub && fits16(x))
    return 0;
  if (op == ::Op::Add && fits16(-(i64)x))
    return 0;
  if (op == ::Op::Mul && fits8(x))
    return 0;
  u32 half;
  if ((op == ::Op::And || op == ::Op::Or || op == ::Op::Xor) && maskForm(op, (u32)x, half) != OP_COUNT)
    return 0;
  return constCost(v);
}

void AVR32::operands(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) {
  static constexpr u8 regs[] = {R12, R11, R10, R9, R8};
  static constexpr CallOps co = {P_ENTRY, CALL, ICALL, TAIL, RET, countof(regs), regs, 0x1fu, countof(regs), regs};
  if (stdOperands(m, co, uses, defs, clobber))
    return;
  if (m.op == DIVS || m.op == DIVU || m.op == MULSD || m.op == MULUD)
    defs.push(R7);
  if (m.op == ATOMIC_CAS || (m.op == ATOMIC_RMW && m.imm != AO_FENCE)) {
    uses.push(R12);
    uses.push(R11);
    if (m.op == ATOMIC_CAS)
      uses.push(R10);
    defs.push(R8);
    defs.push(R9);
  }
  if (m.op == SCALL) {
    uses.push(R8);
    for (u32 k = 0; k < m.aux && k < countof(sysRegs); k++)
      uses.push(sysRegs[k]);
    defs.push(R12);
  }
}

bool AVR32::addImm(const MInst& m, u32& r, i64& k) {
  if (m.op != ADDI || m.r[0] != m.r[1])
    return false;
  r = m.r[0];
  k = m.imm;
  return true;
}

bool AVR32::dispFits(const MInst& m, i64 d) {
  return m.op >= LDW && m.op <= STB && !m.index && !(m.aux & AUX_UPD) && fits16(d);
}

SpillForm AVR32::spillForm(u32, u8) { return {LDW, STW, SP}; }

bool AVR32::reloadCopy(u32 d, u32 s, MInst& m) {
  setI(m, MOV, d, s, 0);
  return true;
}

MInst AVR32::addIndex(u32 d, u32 base, u32 index, u32 shift) {
  MInst m;
  setR(m, ADD, d, base, index);
  m.imm = shift;
  return m;
}

bool AVR32::isCopy(const MInst& m, u32& d, u32& s) {
  if (m.op != MOV)
    return false;
  d = m.r[0];
  s = m.r[1];
  return true;
}

// what may go between a compare and its use: orh and orl write the flags
bool AVR32::remat(const MInst& m) { return m.op == LI && fits21((i32)m.imm); }

bool AVR32::invariant(const MInst& m) { return m.op == LI || m.op == LA || m.op == LAF; }

u32 AVR32::rematCost(const MInst& m) { return m.op == LI ? constCost(m.imm) : 2; }

// stm --sp, REGS stores the lowest register at the highest address
void AVR32::finalize(MFunc& f) {
  markCalleeSavedDefs(f);
  i64 L = alignUp(placeSlots(f, f.outArgs, SLOTS_BY_USE), 4);
  Vec<u32> saved;
  for (u32 r = R0; r <= R7; r++)
    if (f.usedRegs.has(r))
      saved.push(r);
  // lr is also the emitter's temporary where stores are far from sp
  bool far = !fits21(L);
  i64 inargs = L + 4 * (i64)(saved.n + 1);
  for (const MBlock& b : f.blocks)
    for (const MInst& m : b.insts)
      if (m.op >= STW && m.op <= STB && m.flags & (MF_FRAME | MF_INARG))
        far |= !fits16(m.imm + (m.flags & MF_FRAME ? f.slots[m.sym].offset : inargs));
  if (f.hasCalls || far || f.usedRegs.has(LR))
    saved.push(LR);
  i64 P = 4 * (i64)saved.n, F = P + L;
  checkFrameSize(f, F);
  f.frameSize = f.cfaFromSP = F;
  Vec<u8> need;
  if (F)
    computeFrameNeedRegs(f, SP, saved, nullptr, need);
  patchFrame(f, F, MF_HERE | MF_DBG | MF_VOL);
  if (!F)
    return;
  Vec<MInst> pro, epi;
  u32 regs = 0;
  for (u32 r : saved)
    regs |= 1u << r;
  auto step = [&](Vec<MInst>& out, u16 op, i64 imm, i64 cfa) {
    MInst& m = pushP(out, op);
    m.imm = imm;
    markCfiDef(m, cfa);
  };
  if (regs)
    step(pro, STM, regs, P);
  for (u32 k = 0; k < saved.n; k++)
    pushCfi(pro, P_CFI, saved[k], -4 * ((i64)k + 1), true);
  if (L) {
    step(pro, ADDSP, -L, F);
    step(epi, ADDSP, L, P);
  }
  if (regs)
    step(epi, LDM, regs, 0);
  for (u32 r : saved)
    pushCfi(epi, P_CFI, r, 0, false);
  insertFrame(f, *this, pro, epi, RET, TAIL, need, BR);
  popReturns(f, RET, LDM, P_CFI, LR, PC);
}

namespace {

struct Avr32Emit : Emitter {
  AVR32& T;
  Avr32Emit(AVR32& t, MFunc& fn, Obj& ob) : Emitter(fn, ob, true), T(t) {}

  u32 codeAlign() override { return 2; }
  u32 funcAlign() override { return 4; }
  bool isJump(const MInst& m) override { return m.op == BR; }
  bool isCondBr(const MInst& m) override { return m.op == BRCC; }
  void invert(MInst& m) override { m.imm = invCond((u8)m.imm); }

  u8 relax(const MInst& m, i64 dist) override {
    if (m.op == BR)
      return (dist >= -1024 && dist <= 1022) ? 0 : 1;
    if (m.op == BRCC)
      return (m.imm < 8 && dist >= -256 && dist <= 254) ? 0 : 1;
    return 0;
  }

  void nops(u32 bytes) override {
    for (; bytes; bytes -= 2)
      b16(0xD703);
  }

  // the formats with a signed immediate or a displacement in half-words of 21 bits
  void imm21(u32 op, u32 r, u32 v) { b32(op | (v >> 17 & 15) << 25 | (v >> 16 & 1) << 20 | r << 16 | (v & 0xffff)); }

  // a register list: the 16-bit pushm or popm for r0-r3, r4-r7, r8-r9 in groups and any above
  void emitMulti(u32 regs, u16 shortOp, u32 longOp) {
    static constexpr u16 groups[] = {0x000f, 0x00f0, 0x0300, 0x0400, 0x0800, 0x1000, 0x4000, 0x8000};
    u32 list = 0, covered = 0;
    for (u32 k = 0; k < countof(groups); k++)
      if ((regs & groups[k]) == groups[k]) {
        list |= 1u << k;
        covered |= groups[k];
      }
    if (covered == regs)
      b16(shortOp | list << 4);
    else
      b32(longOp | regs);
  }

  // a 16-bit form with a bit number or shift amount
  void bit5(u32 op, u32 d, u32 k) { b16(op | k >> 1 << 9 | (k & 1) << 4 | d); }

  void emitMov(u32 d, u32 s) {
    if (d != s)
      b16((s << 9) | 0x0090 | d);
  }

  void emitLi(u32 d, i32 v) {
    if (fits8(v)) {
      b16(0x3000 | (((u32)v & 0xff) << 4) | d);
      return;
    }
    if (fits21(v)) {
      imm21(0xE0600000u, d, (u32)v);
      return;
    }
    // one bit set or clear, else the upper half by orh; none writes the carry flag, a shift would
    u32 u = (u32)v;
    if (isPow2(u) || isPow2(~u)) {
      emitLi(d, isPow2(u) ? 0 : -1);
      bit5(isPow2(u) ? 0xA1A0 : 0xA1C0, d, (u32)__builtin_ctz(isPow2(u) ? u : ~u));
      return;
    }
    emitLi(d, (i32)(u & 0xffff));
    b32(0xEA100000u | (d << 16) | (u >> 16));
  }

  // d = s + v; without a register for v beyond 21 bits d is not s
  void emitAddi(u32 d, u32 s, i64 v) {
    if (d == s && fits8(d == SP ? -v >> 2 : -v) && (d != SP || !(v & 3))) {
      b16(0x2000 | ((u32)(d == SP ? -v >> 2 : -v) & 0xff) << 4 | d);
    } else if (fits16(-v)) {
      b32(0xE0C00000u | s << 25 | d << 16 | ((u32)-v & 0xffff));
    } else if (d == s && fits21(-v)) {
      imm21(0xE0200000u, d, (u32)-v);
    } else {
      u32 t = d == s ? (u32)LR : d;
      emitLi(t, (i32)v);
      b32(0xE0000000u | s << 25 | t << 16 | d);
    }
  }

  // Loads and stores: k the size's log2, half the opcode of the 16-bit form
  // with a displacement of up to max units (0: none). Those beyond 16 bits index
  // the base by it, in the loaded register or lr; one beyond 23 writes the flags
  void emitMem(u32 op, u32 indexed, u32 r, u32 base, i64 disp, u32 t, u32 half, u32 max, u32 k) {
    if (base == SP && k == 2 && disp >= 0 && disp < 512 && !(disp & 3)) {
      b16((half == 0x6000 ? 0x4000 : 0x5000) | (u32)disp >> 2 << 4 | r);  // lddsp, stdsp
      return;
    }
    if (half && disp >= 0 && disp <= (i64)max << k && !(disp & ((1 << k) - 1))) {
      b16(half | base << 9 | (u32)disp >> k << 4 | r);
      return;
    }
    if (fits16(disp)) {
      b32(op | base << 25 | r << 16 | ((u32)disp & 0xffff));
      return;
    }
    u32 sh = fits21(disp) || disp & 3 ? 0 : 2;
    emitLi(t, (i32)(disp >> sh));
    b32(0xE0000000u | base << 25 | t << 16 | indexed | sh << 4 | r);
  }

  // the update form of memory op m, n the base's place: Rp++ of size 1 << k at half, else --Rp
  bool emitUpdate(const MInst& m, u32 n, u32 half, u32 pre) {
    if (m.aux & AUX_UPD)
      b16((m.imm > 0 ? half : pre) | m.r[n] << 9 | m.r[n ? 0 : 2]);
    return m.aux & AUX_UPD;
  }

  bool emitIndexed(const MInst& m, u32 indexed) {
    if (m.index)
      b32(0xE0000000u | m.r[m.base] << 25 | m.r[m.index] << 16 | indexed | m.shift << 4 | m.r[m.base ? 0 : 1]);
    return m.index;
  }

  // d = a op (b << imm), without a shift 16 bits where d is a operand of a commutative one
  void emitAlu(const MInst& m, u32 half, u32 full, bool swaps = true) {
    u32 d = m.r[0], a = m.r[1], b = m.r[2];
    if (d == b && !m.imm && swaps)
      std::swap(a, b);
    if (m.imm)
      b32(full | (u32)m.imm << 4 | a << 25 | b << 16 | d);
    else if (d == a)
      b16(half | b << 9 | d);
    else
      b32(full | a << 25 | b << 16 | d);
  }

  void emitShift(const MInst& m, u32 half, u32 full) {
    u32 k = (u32)m.imm & 31;
    if (m.r[0] == m.r[1])
      bit5(half, m.r[0], k);
    else
      b32(full | m.r[1] << 25 | m.r[0] << 16 | k);
  }

  // mov d, lo16(sym); orh d, hi16(sym)
  void emitSymAddr(u32 d, u8 rsym, u32 sym, i64 add) {
    reloc(RK_LO16, rsym, sym, add);
    b32(0xE0600000u | d << 16);
    reloc(RK_HI16, rsym, sym, add);
    b32(0xEA100000u | d << 16);
  }

  // Loops from ssrf, which sets the lock flag an exception return clears, to
  // stcond, which stores while it is set. The CPUs are uniprocessors: no fences
  void emitAtomic(const MInst& m) {
    bool cas = m.op == ATOMIC_CAS;
    if (!cas && m.imm == AO_FENCE)
      return;
    u32 op = m.imm == AO_ADD ? 0xE0000000u : m.imm == AO_OR ? 0xE1E01000u
                                         : m.imm == AO_AND  ? 0xE1E00000u
                                         : m.imm == AO_XOR  ? 0xE1E02000u
                                                            : 0;
    if (!cas && !op) {
      b32(0xE0000B40u | R12 << 25 | R11 << 16 | R8);  // xchg r8, r12, r11
      return;
    }
    b16(0xD203 | 5 << 4);         // ssrf 5
    b16(0x6000 | R12 << 9 | R8);  // ld.w r8, r12[0]
    if (cas) {
      b16(R11 << 9 | 0x0030 | R8);  // cp.w r8, r11
      b16(0xC000 | 4 << 4 | NE);    // brne past the loop
    } else
      b32(op | R8 << 25 | R11 << 16 | R9);                  // add, or, and, eor r9, r8, r11
    b32(0xE1700000u | R12 << 25 | (cas ? R10 : R9) << 16);  // stcond r12[0], r10 or r9
    b16(0xC000 | (-6 & 0xff) << 4 | NE);                    // brne the ssrf
  }

  void encode(const MInst& m, u8 reach, i64 here) override {
    if ((m.flags & MF_DBG) || m.op == OP_DBG || m.op == P_ENTRY || m.op == P_CFI)
      return;
    switch (m.op) {
    case MOV: emitMov(m.r[0], m.r[1]); break;
    case LI: emitLi(m.r[0], (i32)m.imm); break;
    case LA: emitSymAddr(m.r[0], RS_DATA, m.sym, m.imm); break;
    case LAF: emitSymAddr(m.r[0], RS_FUNC, m.sym, 0); break;
    case LAB: {
      // PC-relative: load (boff[sym] - (here + 8)) into d, then add d, pc.
      i32 diff = m.sym < boff.n ? (i32)(boff[m.sym] - (here + 8)) : 0;
      u32 u = (u32)diff;
      b32(0xE0600000u | (m.r[0] << 16) | (u & 0xffff));
      b32(0xEA100000u | (m.r[0] << 16) | (u >> 16));
      b16((PC << 9) | m.r[0]);
      break;
    }
    case ADD: emitAlu(m, 0x0000, 0xE0000000u); break;
    case SUB: emitAlu(m, 0x0010, 0xE0000100u, false); break;
    case ADDI: emitAddi(m.r[0], m.r[1], m.imm); break;
    case RSUBI:
      b32(0xE0001100u | (m.r[1] << 25) | (m.r[0] << 16) | ((u32)m.imm & 0xff));
      break;
    case AND: emitAlu(m, 0x0060, 0xE1E00000u); break;
    case OR: emitAlu(m, 0x0040, 0xE1E01000u); break;
    case EOR: emitAlu(m, 0x0050, 0xE1E02000u); break;
    // one half's mask, the other half kept or (COH) cleared
    case ANDL:
    case ANDLC: b32((m.op == ANDL ? 0xE0100000u : 0xE2100000u) | (m.r[0] << 16) | ((u32)m.imm & 0xffff)); break;
    case ANDH:
    case ANDHC: b32((m.op == ANDH ? 0xE4100000u : 0xE6100000u) | (m.r[0] << 16) | ((u32)m.imm & 0xffff)); break;
    case SBR:
    case CBR: bit5(m.op == SBR ? 0xA1A0 : 0xA1C0, m.r[0], (u32)m.imm); break;
    case ORL: b32(0xE8100000u | (m.r[0] << 16) | ((u32)m.imm & 0xffff)); break;
    case ORH: b32(0xEA100000u | (m.r[0] << 16) | ((u32)m.imm & 0xffff)); break;
    case EORL: b32(0xEC100000u | (m.r[0] << 16) | ((u32)m.imm & 0xffff)); break;
    case EORH: b32(0xEE100000u | (m.r[0] << 16) | ((u32)m.imm & 0xffff)); break;
    case LSL: b32(0xE0000940u | (m.r[1] << 25) | (m.r[2] << 16) | m.r[0]); break;
    case LSR: b32(0xE0000A40u | (m.r[1] << 25) | (m.r[2] << 16) | m.r[0]); break;
    case ASR: b32(0xE0000840u | (m.r[1] << 25) | (m.r[2] << 16) | m.r[0]); break;
    case LSLI: emitShift(m, 0xA160, 0xE0001500u); break;
    case LSRI: emitShift(m, 0xA180, 0xE0001600u); break;
    case ASRI: emitShift(m, 0xA140, 0xE0001400u); break;
    case MUL: emitAlu(m, 0xA130, 0xE0000240u); break;
    case MULI: b32(0xE0001000u | m.r[1] << 25 | m.r[0] << 16 | ((u32)m.imm & 0xff)); break;
    case ADC: b32(0xE0000040u | m.r[1] << 25 | m.r[2] << 16 | m.r[0]); break;
    case SBC: b32(0xE0000140u | m.r[1] << 25 | m.r[2] << 16 | m.r[0]); break;
    case MAX: b32(0xE0000C40u | m.r[1] << 25 | m.r[2] << 16 | m.r[0]); break;
    case MIN: b32(0xE0000D40u | m.r[1] << 25 | m.r[2] << 16 | m.r[0]); break;
    case BFEXTS: b32(0xE1D0B000u | m.r[0] << 25 | m.r[1] << 16 | (u32)m.imm); break;
    case BFEXTU: b32(0xE1D0C000u | m.r[0] << 25 | m.r[1] << 16 | (u32)m.imm); break;
    case BFINS: b32(0xE1D0D000u | m.r[0] << 25 | m.r[2] << 16 | (u32)m.imm); break;
    case MULSD: b32(0xE0000440u | (m.r[1] << 25) | (m.r[2] << 16) | m.r[0]); break;
    case MULUD: b32(0xE0000640u | (m.r[1] << 25) | (m.r[2] << 16) | m.r[0]); break;
    case DIVS: b32(0xE0000C00u | (m.r[1] << 25) | (m.r[2] << 16) | m.r[0]); break;
    case DIVU: b32(0xE0000D00u | (m.r[1] << 25) | (m.r[2] << 16) | m.r[0]); break;
    case NEG: b16(0x5C30 | m.r[0]); break;
    case COM: b16(0x5CD0 | m.r[0]); break;
    case ABS: b16(0x5C40 | m.r[0]); break;
    case CLZ: b32(0xE0001200u | (m.r[1] << 25) | (m.r[0] << 16)); break;
    case SWAPB: b16(0x5CB0 | m.r[0]); break;
    case BREV: b16(0x5C90 | m.r[0]); break;
    case CASTSB: b16(0x5C60 | m.r[0]); break;
    case CASTSH: b16(0x5C80 | m.r[0]); break;
    case CASTUB: b16(0x5C50 | m.r[0]); break;
    case CASTUH: b16(0x5C70 | m.r[0]); break;
    case LDW:
      if (!emitUpdate(m, 1, 0x0100, 0x0140) && !emitIndexed(m, 0x0300))
        emitMem(0xE0F00000u, 0x0300, m.r[0], m.r[1], m.imm, m.r[0], 0x6000, 31, 2);
      break;
    case LDSH:
      if (!emitUpdate(m, 1, 0x0110, 0x0150) && !emitIndexed(m, 0x0400))
        emitMem(0xE1000000u, 0x0400, m.r[0], m.r[1], m.imm, m.r[0], 0x8000, 7, 1);
      break;
    case LDUH:
      if (!emitUpdate(m, 1, 0x0120, 0x0160) && !emitIndexed(m, 0x0500))
        emitMem(0xE1100000u, 0x0500, m.r[0], m.r[1], m.imm, m.r[0], 0x8080, 7, 1);
      break;
    case LDSB:
      if (!emitIndexed(m, 0x0600))
        emitMem(0xE1200000u, 0x0600, m.r[0], m.r[1], m.imm, m.r[0], 0, 0, 0);
      break;
    case LDUB:
      if (!emitUpdate(m, 1, 0x0130, 0x0170) && !emitIndexed(m, 0x0700))
        emitMem(0xE1300000u, 0x0700, m.r[0], m.r[1], m.imm, m.r[0], 0x0180, 7, 0);
      break;
    case STW:
      if (!emitUpdate(m, 0, 0x00A0, 0x00D0) && !emitIndexed(m, 0x0900))
        emitMem(0xE1400000u, 0x0900, m.r[1], m.r[0], m.imm, LR, 0x8100, 15, 2);
      break;
    case STH:
      if (!emitUpdate(m, 0, 0x00B0, 0x00E0) && !emitIndexed(m, 0x0A00))
        emitMem(0xE1500000u, 0x0A00, m.r[1], m.r[0], m.imm, LR, 0xA000, 7, 1);
      break;
    case STB:
      if (!emitUpdate(m, 0, 0x00C0, 0x00F0) && !emitIndexed(m, 0x0B00))
        emitMem(0xE1600000u, 0x0B00, m.r[1], m.r[0], m.imm, LR, 0xA080, 7, 0);
      break;
    case CPW: b16((m.r[1] << 9) | 0x0030 | m.r[0]); break;
    case CPC: b32(0xE0001300u | m.r[1] << 25 | m.r[0] << 16); break;
    case CPWI:
      if (fits6(m.imm))
        b16(0x5800 | (((u32)m.imm & 0x3f) << 4) | m.r[0]);
      else
        imm21(0xE0400000u, m.r[0], (u32)m.imm);
      break;
    case SRCC: b16(0x5F00 | (((u32)m.imm & 15) << 4) | m.r[0]); break;
    case MOVCC:
      b32(0xE0001700u | (m.r[2] << 25) | (m.r[0] << 16) | (((u32)m.imm & 15) << 4));
      break;
    case BR: {
      i64 d = dest(m) - here;
      if (reach == 0) {
        u32 d10 = (u32)(d >> 1);
        b16(0xC008 | ((d10 & 0xff) << 4) | ((d10 >> 8) & 3));
      } else {
        imm21(0xE0800000u, AL, (u32)(d >> 1));
      }
      break;
    }
    case BRCC: {
      i64 d = dest(m) - here;
      u32 cc = (u32)m.imm & 15;
      if (reach == 0 && cc < 8) {
        u32 d8 = (u32)(d >> 1);
        b16(0xC000 | ((d8 & 0xff) << 4) | cc);
      } else {
        imm21(0xE0800000u, cc, (u32)(d >> 1));
      }
      break;
    }
    case CALL:
      reloc(RK_PCREL22, RS_FUNC, m.sym, 0);
      b32(0xE0A00000u);  // rcall 0
      break;
    case TAIL:
      reloc(RK_PCREL22, RS_FUNC, m.sym, 0);
      b32(0xE08F0000u);  // bral 0
      break;
    case ICALL: b16(0x5D10 | m.r[0]); break;
    case TAILIND:
    case JMPT: b16((m.r[0] << 9) | 0x0090 | PC); break;  // mov pc, r
    case RET:
      if (!m.imm)                      // else the pop returned
        b16((LR << 9) | 0x0090 | PC);  // mov pc, lr
      break;
    case SCALL: b16(0xD733); break;
    case NOP: b16(0xD703); break;
    case ATOMIC_RMW:
    case ATOMIC_CAS: emitAtomic(m); break;
    case STM: emitMulti((u32)m.imm, 0xD001, 0xEBC00000u | SP << 16); break;  // stm --sp
    case LDM: emitMulti((u32)m.imm, 0xD002, 0xE3C00000u | SP << 16); break;  // ldm sp++
    case ADDSP: emitAddi(SP, SP, m.imm); break;
    default: fatal("internal: avr32 encode op %d", m.op);
    }
  }
};

}  // namespace

void AVR32::emit(MFunc& f, Obj& o) {
  Avr32Emit e(*this, f, o);
  e.run();
}

void AVR32::emitStart(Obj& o, u32 mainIdx, u8 mainTy, bool args) {
  while (o.text.n & 3)
    putN(o.text, 0xD703, 2, true);
  o.startOff = o.text.n;
  auto e16 = [&](u16 w) { putN(o.text, w, 2, true); };
  auto e32 = [&](u32 w) { putN(o.text, w, 4, true); };
  if (args) {
    // r12 = *(sp) (argc); r11 = sp + 4 (argv)
    e32(0xE0F00000u | (SP << 25) | (R12 << 16));
    e32(0xE0C00000u | (SP << 25) | (R11 << 16) | ((u32)(-4) & 0xffff));
  }
  // rcall main
  o.relocs.push(Reloc{o.text.n, RK_PCREL22, RS_FUNC, mainIdx, 0});
  e32(0xE0A00000u);
  if (mainTy == IT_VOID)
    e16((u16)(0x3000 | R12));  // mov r12, 0
  else if (mainTy == IT_I64)
    e16((u16)((R10 << 9) | 0x0090 | R12));  // mov r12, r10 (the low word of r11:r10)
  // r8 = 1 (NR_EXIT); scall
  e16((u16)(0x3000 | (1 << 4) | R8));
  e16(0xD733);
}

void AVR32::applyReloc(Obj& o, const Reloc& r, u64 P, u64 S) {
  u8* p = o.text.p + r.off;
  u64 v = S;
  switch (r.kind) {
  case RK_PCREL22: {
    i64 dist = (i64)(v - P);
    if (dist < -(1 << 21) || dist >= (1 << 21) || (dist & 1))
      fatal("avr32: PCREL22 relocation out of range (%lld)", (long long)dist);
    u32 d21 = (u32)(dist >> 1);
    u32 w = (u32)getN(p, 4, true);
    w &= 0xE1EF0000u;
    w |= (((d21 >> 17) & 0xf) << 25) | (((d21 >> 16) & 1) << 20) | (d21 & 0xffff);
    setN(p, w, 4, true);
    break;
  }
  case RK_HI16:
    setN(p + 2, (v >> 16) & 0xffff, 2, true);
    break;
  case RK_LO16:
    setN(p + 2, v & 0xffff, 2, true);
    break;
  case RK_ABS32:
    setN(p, v, 4, true);
    break;
  default:
    fatal("internal: avr32 reloc %u", r.kind);
  }
}

void AVR32::elfRelocs(const Reloc& r, Vec<ElfReloc>& out) {
  switch (r.kind) {
  case RK_PCREL22: out.push(ElfReloc{r.off, ELF_22H_PCREL, 0, false}); break;
  case RK_HI16: out.push(ElfReloc{r.off, ELF_HI16, 0, false}); break;
  case RK_LO16: out.push(ElfReloc{r.off, ELF_LO16, 0, false}); break;
  case RK_ABS32: out.push(ElfReloc{r.off, ELF_32, 0, false}); break;
  default: fatal("internal: avr32 elf reloc %u", r.kind);
  }
}

const char* AVR32::opName(u16 op) { return op < OP_COUNT ? nthStr(names, op) : "?"; }

const char* AVR32::regName(u32 r, char* buf) {
  if (r <= R12) {
    snprintf(buf, REG_NAME_SIZE, "r%u", r);
    return buf;
  }
  if (r == SP)
    return "sp";
  if (r == LR)
    return "lr";
  if (r == PC)
    return "pc";
  snprintf(buf, REG_NAME_SIZE, "v%u", r - VREG0);
  return buf;
}

u8 AVR32::symKind(u16 op) {
  return stdSymKind(op, op == BR || op == BRCC || op == LAB, CALL, TAIL, LAF, LA);
}

u32 AVR32::dwarfReg(u32 r) { return r; }

}  // namespace avr32

Target* targetAVR32() { return new avr32::AVR32(); }
