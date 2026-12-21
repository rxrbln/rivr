// rivr - eBPF frame layout, branch relaxation and RFC 9669 encoding
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "bpf.h"
#include "codegen/emit.h"
#include "codegen/frame.h"

namespace bpf {

static constexpr char names[] =
    "add64\0"
    "add64i\0"
    "sub64\0"
    "sub64i\0"
    "mul64\0"
    "mul64i\0"
    "div64\0"
    "div64i\0"
    "sdiv64\0"
    "sdiv64i\0"
    "mod64\0"
    "mod64i\0"
    "smod64\0"
    "smod64i\0"
    "or64\0"
    "or64i\0"
    "and64\0"
    "and64i\0"
    "xor64\0"
    "xor64i\0"
    "lsh64\0"
    "lsh64i\0"
    "rsh64\0"
    "rsh64i\0"
    "arsh64\0"
    "arsh64i\0"
    "neg64\0"
    "mov32\0"
    "mov32i\0"
    "add32\0"
    "add32i\0"
    "sub32\0"
    "sub32i\0"
    "mul32\0"
    "mul32i\0"
    "div32\0"
    "div32i\0"
    "sdiv32\0"
    "sdiv32i\0"
    "mod32\0"
    "mod32i\0"
    "smod32\0"
    "smod32i\0"
    "or32\0"
    "or32i\0"
    "and32\0"
    "and32i\0"
    "xor32\0"
    "xor32i\0"
    "lsh32\0"
    "lsh32i\0"
    "rsh32\0"
    "rsh32i\0"
    "arsh32\0"
    "arsh32i\0"
    "neg32\0"
    "movsx\0"
    "bswap\0"
    "mov64i\0"
    "lddw\0"
    "la\0"
    "laf\0"
    "laslot\0"
    "ldxb\0"
    "ldxh\0"
    "ldxw\0"
    "ldxdw\0"
    "ldxsb\0"
    "ldxsh\0"
    "ldxsw\0"
    "stxb\0"
    "stxh\0"
    "stxw\0"
    "stxdw\0"
    "stb\0"
    "sth\0"
    "stw\0"
    "stdw\0"
    "jcc\0"
    "jcci\0"
    "setcc\0"
    "setcci\0"
    "select\0"
    "selectcc\0"
    "selectcci\0"
    "call_helper\0"
    "atomic32\0"
    "atomic64\0"
    "atomic_cmpxchg32\0"
    "atomic_cmpxchg64\0"
    "mov\0"
    "ja\0"
    "call\0"
    "callx\0"
    "tail\0"
    "exit\0"
    "entry\0"
    "fence\0";
static_assert(countStrs(names) == OP_COUNT, "names out of sync");

BPF::BPF(bool be) {
  stackAlign = 8;
  name = be ? "bpfeb" : "bpfel";
  bigEndian = be;
  is64 = true;
  elfMachine = 247;  // EM_BPF
  pageSize = 4096;
  baseAddr = 0x10000;
  elfAbsWord = 2;  // R_BPF_64_ABS64 (data words; R_BPF_64_64 is only for lddw)
  elfAbs32 = 3;    // R_BPF_64_ABS32
  dwarfSP = R10;
  dwarfRA = 11;
  cfaEntry = 131072;
  raOnStack = true;
  cc = CC_BPF;
  abiExt = ABI_EXT_NONE;
  softFloat = true;
  features = FT_UITOF | FT_UFTOI | FT_ATOMIC | FT_MUL | FT_DIV | FT_REM | FT_DIV32 | FT_CMP32 | FT_BSWAP | FT_MISALIGNED;
  addr.dispLo = -32768;
  addr.dispHi = 32767;
  // r0..r5 caller-saved, r6..r9 callee-saved (VM saves/restores across calls),
  // r8 and r9 serve as spill scratch when spilling (sFree = 3: allocatable otherwise).
  static constexpr u8 order[] = {R0, R1, R2, R3, R4, R5, R6, R7, R8, R9};
  initRegs(RC_INT, order, countof(order), 0, R8, R9, 3);
  setRange(ri.callerSaved, R0, R5);
  setRange(ri.calleeSaved, R6, R9);
  static_assert(OP_COUNT <= 512, "bpfImpOps covers opcodes 0..511");
  static constexpr ImpOpBits bpfImpOps = {
      P_ENTRY, P_CALL, P_CALLR, P_TAIL, P_RET,
      CALL_HELPER, ATOMIC_CMPXCHG32, ATOMIC_CMPXCHG64};
  impOpBits = bpfImpOps.w;
}

bool BPF::enableExt(ExtQuery q) {
  static const ExtEntry exts[] = {
      {"v4", EXT_V4, 0},
      {"kernel", EXT_KERNEL, 0},
  };
  return enableExtTable(q, exts, countof(exts));
}

void BPF::operands(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) {
  static constexpr u8 regs[] = {R0, R1, R2, R3, R4, R5};
  static constexpr CallOps co = {P_ENTRY, P_CALL, P_CALLR, P_TAIL, P_RET, countof(regs), regs, 0x1fu};
  if (stdOperands(m, co, uses, defs, clobber))
    return;
  if (m.op == CALL_HELPER) {
    for (u32 k = 0; k < countof(regs); k++)
      if (m.aux & (1u << k))
        uses.push(regs[k]);
    defs.push(R0);
    clobber = true;
  } else if (m.op == ATOMIC_CMPXCHG32 || m.op == ATOMIC_CMPXCHG64) {
    uses.push(R0);
    defs.push(R0);
  }
}

MInst BPF::spillLoad(u32 reg, u32 slot, u8) {
  MInst m = mFrameLd(LDXDW, reg, R10, slot);
  m.base = 1;
  return m;
}
MInst BPF::spillStore(u32 reg, u32 slot, u8) { return mFrameSt(STXDW, R10, reg, slot); }
bool BPF::isCopy(const MInst& m, u32& d, u32& s) { return isCopyOp(m, d, s, P_MV); }

// eBPF frames live at negative offsets below the VM's read-only frame pointer r10,
// and the VM automatically saves/restores r6..r9 across local calls: no prologue/epilogue.
void BPF::finalize(MFunc& f) {
  i64 off = 0, maxAl = 8;
  for (MSlot& s : f.slots) {
    if (!s.size)
      continue;
    i64 al = s.align ? s.align : 1;
    if (al > maxAl)
      maxAl = al;
    off = alignUp(off, al);
    s.offset = off;
    off += s.size;
  }
  f.frameSize = alignUp(off, maxAl);
  if ((ext & EXT_KERNEL) && f.frameSize > 512)
    fatal("bpf(+kernel): stack frame of '%s' exceeds 512-byte verifier limit (%lld)", S(f.name), (long long)f.frameSize);
  // Reserve 8 bytes at [r10 - 8] as a temporary save slot if any frame access
  // (including negative peeled displacements) exceeds signed 16-bit range.
  auto needsLarge = [&]() -> bool {
    if (f.frameSize > 32768)
      return true;
    for (const MBlock& b : f.blocks)
      for (const MInst& m : b.insts)
        if (!(m.flags & MF_DBG) && (m.flags & MF_FRAME) && m.op != LASLOT)
          if (!fits16(f.slots[m.sym].offset - f.frameSize + m.imm))
            return true;
    return false;
  };
  bool large = needsLarge();
  if (large) {
    f.frameSize = alignUp(f.frameSize + 8, maxAl);
    if (!fits32(-f.frameSize))
      fatal("bpf: stack frame of '%s' exceeds 2 GiB (%lld)", S(f.name), (long long)f.frameSize);
  }
  for (MSlot& s : f.slots)
    if (s.size)
      s.offset -= f.frameSize;
  if (large) {
    for (MBlock& b : f.blocks) {
      Vec<MInst> out;
      out.reserve(b.insts.n);
      for (MInst& m : b.insts) {
        if (!(m.flags & MF_DBG) && (m.flags & MF_FRAME) && m.op != LASLOT) {
          i64 full = f.slots[m.sym].offset + m.imm;
          if (!fits16(full)) {
            if (!fits32(full))
              fatal("bpf: frame offset out of 32-bit range");
            bool isLd = m.op >= LDXB && m.op <= LDXSW;
            if (isLd) {
              // Materialize address directly in destination register r[0].
              u32 d = m.r[0];
              out.push(mI(P_MV, d, R10, 0));
              MInst a = mI(ADD64I, d, d, full);
              a.nu = 1;
              out.push(a);
              MInst ld = m;
              ld.r[1] = d;
              ld.imm = 0;
              ld.flags &= (MF_HERE | MF_DBG | MF_DATA);
              out.push(ld);
              continue;
            }
            // Store or atomic: save a free scratch reg at [r10 - 8], materialize address, op, restore.
            u32 tmp = R9;
            for (u32 cand : {R9, R8, R7}) {
              bool clash = false;
              for (u32 k = 0; k < (u32)m.nd + m.nu; k++)
                clash |= (k != m.base && m.r[k] == cand);
              if (!clash) {
                tmp = cand;
                break;
              }
            }
            out.push(mS(STXDW, R10, tmp, -8));
            out.push(mI(P_MV, tmp, R10, 0));
            MInst a = mI(ADD64I, tmp, tmp, full);
            a.nu = 1;
            out.push(a);
            MInst st = m;
            st.r[m.base] = tmp;
            st.imm = 0;
            st.flags &= (MF_HERE | MF_DBG | MF_DATA);
            out.push(st);
            out.push(mI(LDXDW, tmp, R10, -8));
            continue;
          }
        }
        out.push(m);
      }
      b.insts = std::move(out);
    }
  }
  patchFrame(f, f.frameSize, MF_HERE | MF_DBG | MF_DATA);
}

namespace {

// RFC 9669 eBPF opcode encoding
enum : u8 {
  BPF_LD = 0x00,
  BPF_LDX = 0x01,
  BPF_ST = 0x02,
  BPF_STX = 0x03,
  BPF_ALU = 0x04,
  BPF_JMP = 0x05,
  BPF_JMP32 = 0x06,
  BPF_ALU64 = 0x07,
  BPF_K = 0x00,
  BPF_X = 0x08,
  BPF_MEM = 0x60,
  BPF_MEMSX = 0x80,
  BPF_B = 0x10,
  BPF_H = 0x08,
  BPF_W = 0x00,
  BPF_DW = 0x18,
};

struct BpfEmitter : Emitter {
  bool be, v4;
  BpfEmitter(MFunc& fn, Obj& o, bool big, bool isV4)
      : Emitter(fn, o, big), be(big), v4(isV4) {}

  void insn(u8 opc, u32 dst, u32 src, i16 off, i32 imm) {
    buf->push(opc);
    buf->push((u8)(be ? ((dst & 15) << 4) | (src & 15) : ((src & 15) << 4) | (dst & 15)));
    b16((u16)off);
    b32((u32)imm);
  }
  void lddw(u32 dst, u64 imm) {
    insn(0x18, dst, 0, 0, (i32)(u32)imm);
    insn(0x00, 0, 0, 0, (i32)(u32)(imm >> 32));
  }

  bool isJump(const MInst& m) override { return m.op == P_J; }
  bool isCondBr(const MInst& m) override { return m.op == JCC || m.op == JCCI; }
  void invert(MInst& m) override { m.aux = invCond((u8)m.aux); }

  u8 relax(const MInst& m, i64 d) override {
    i64 sz = ((m.op == JCC || m.op == JCCI) && (m.aux & ~CW32) == CNSET) ? 16 : 8;
    i64 rel = (d - sz) / 8;
    if (fits16(rel))
      return 0;
    if (v4)
      return 1;
    fatal("bpf: branch offset out of 16-bit range (try --cpu +v4)");
  }

  void encode(const MInst& m, u8 reach, i64 here) override {
    if (m.op == OP_DBG || (m.flags & MF_DBG))
      return;
    auto alu = [&](u8 cls, u8 op, bool regSrc, i16 off = 0) {
      if (regSrc)
        insn((u8)(cls | op | BPF_X), m.r[0], m.r[2], off, 0);
      else
        insn((u8)(cls | op | BPF_K), m.r[0], 0, off, (i32)m.imm);
    };
    switch (m.op) {
    case P_ENTRY:
    case P_FENCE: break;
    case P_MV:
      if (m.r[0] != m.r[1])
        insn(BPF_ALU64 | 0xb0 | BPF_X, m.r[0], m.r[1], 0, 0);
      break;
    case MOV64I: insn(BPF_ALU64 | 0xb0 | BPF_K, m.r[0], 0, 0, (i32)m.imm); break;
    case LDDW: lddw(m.r[0], (u64)m.imm); break;
    case LA:
    case LAF:
      reloc(REL_ABS64, m.op == LAF ? RS_FUNC : RS_DATA, m.sym, m.imm);
      lddw(m.r[0], 0);
      break;
    case LASLOT:
      insn(BPF_ALU64 | 0xb0 | BPF_X, m.r[0], m.r[1], 0, 0);
      if (m.imm)
        insn(BPF_ALU64 | 0x00 | BPF_K, m.r[0], 0, 0, (i32)m.imm);
      break;

    // 64-bit ALU
    case ADD64: alu(BPF_ALU64, 0x00, true); break;
    case ADD64I: alu(BPF_ALU64, 0x00, false); break;
    case SUB64: alu(BPF_ALU64, 0x10, true); break;
    case SUB64I: alu(BPF_ALU64, 0x10, false); break;
    case MUL64: alu(BPF_ALU64, 0x20, true); break;
    case MUL64I: alu(BPF_ALU64, 0x20, false); break;
    case DIV64: alu(BPF_ALU64, 0x30, true); break;
    case DIV64I: alu(BPF_ALU64, 0x30, false); break;
    case SDIV64: alu(BPF_ALU64, 0x30, true, 1); break;
    case SDIV64I: alu(BPF_ALU64, 0x30, false, 1); break;
    case MOD64: alu(BPF_ALU64, 0x90, true); break;
    case MOD64I: alu(BPF_ALU64, 0x90, false); break;
    case SMOD64: alu(BPF_ALU64, 0x90, true, 1); break;
    case SMOD64I: alu(BPF_ALU64, 0x90, false, 1); break;
    case OR64: alu(BPF_ALU64, 0x40, true); break;
    case OR64I: alu(BPF_ALU64, 0x40, false); break;
    case AND64: alu(BPF_ALU64, 0x50, true); break;
    case AND64I: alu(BPF_ALU64, 0x50, false); break;
    case XOR64: alu(BPF_ALU64, 0xa0, true); break;
    case XOR64I: alu(BPF_ALU64, 0xa0, false); break;
    case LSH64: alu(BPF_ALU64, 0x60, true); break;
    case LSH64I: alu(BPF_ALU64, 0x60, false); break;
    case RSH64: alu(BPF_ALU64, 0x70, true); break;
    case RSH64I: alu(BPF_ALU64, 0x70, false); break;
    case ARSH64: alu(BPF_ALU64, 0xc0, true); break;
    case ARSH64I: alu(BPF_ALU64, 0xc0, false); break;
    case NEG64: insn(BPF_ALU64 | 0x80, m.r[0], 0, 0, 0); break;

    // 32-bit ALU (zero-extends result to 64 bits)
    case MOV32: insn(BPF_ALU | 0xb0 | BPF_X, m.r[0], m.r[1], 0, 0); break;
    case MOV32I: insn(BPF_ALU | 0xb0 | BPF_K, m.r[0], 0, 0, (i32)m.imm); break;
    case ADD32: alu(BPF_ALU, 0x00, true); break;
    case ADD32I: alu(BPF_ALU, 0x00, false); break;
    case SUB32: alu(BPF_ALU, 0x10, true); break;
    case SUB32I: alu(BPF_ALU, 0x10, false); break;
    case MUL32: alu(BPF_ALU, 0x20, true); break;
    case MUL32I: alu(BPF_ALU, 0x20, false); break;
    case DIV32: alu(BPF_ALU, 0x30, true); break;
    case DIV32I: alu(BPF_ALU, 0x30, false); break;
    case SDIV32: alu(BPF_ALU, 0x30, true, 1); break;
    case SDIV32I: alu(BPF_ALU, 0x30, false, 1); break;
    case MOD32: alu(BPF_ALU, 0x90, true); break;
    case MOD32I: alu(BPF_ALU, 0x90, false); break;
    case SMOD32: alu(BPF_ALU, 0x90, true, 1); break;
    case SMOD32I: alu(BPF_ALU, 0x90, false, 1); break;
    case OR32: alu(BPF_ALU, 0x40, true); break;
    case OR32I: alu(BPF_ALU, 0x40, false); break;
    case AND32: alu(BPF_ALU, 0x50, true); break;
    case AND32I: alu(BPF_ALU, 0x50, false); break;
    case XOR32: alu(BPF_ALU, 0xa0, true); break;
    case XOR32I: alu(BPF_ALU, 0xa0, false); break;
    case LSH32: alu(BPF_ALU, 0x60, true); break;
    case LSH32I: alu(BPF_ALU, 0x60, false); break;
    case RSH32: alu(BPF_ALU, 0x70, true); break;
    case RSH32I: alu(BPF_ALU, 0x70, false); break;
    case ARSH32: alu(BPF_ALU, 0xc0, true); break;
    case ARSH32I: alu(BPF_ALU, 0xc0, false); break;
    case NEG32: insn(BPF_ALU | 0x80, m.r[0], 0, 0, 0); break;

    case MOVSX: insn(BPF_ALU64 | 0xb0 | BPF_X, m.r[0], m.r[1], (i16)m.imm, 0); break;
    case BSWAP:
      // Unconditional byte swap: BPF_TO_BE on LE, BPF_TO_LE on BE (or v4 BSWAP 0xd7)
      insn((u8)(v4 ? (BPF_ALU64 | 0xd0) : (BPF_ALU | 0xd0 | (be ? 0x00 : 0x08))), m.r[0], 0, 0, (i32)m.imm);
      break;

    // Loads
    case LDXB: insn(BPF_LDX | BPF_MEM | BPF_B, m.r[0], m.r[1], (i16)m.imm, 0); break;
    case LDXH: insn(BPF_LDX | BPF_MEM | BPF_H, m.r[0], m.r[1], (i16)m.imm, 0); break;
    case LDXW: insn(BPF_LDX | BPF_MEM | BPF_W, m.r[0], m.r[1], (i16)m.imm, 0); break;
    case LDXDW: insn(BPF_LDX | BPF_MEM | BPF_DW, m.r[0], m.r[1], (i16)m.imm, 0); break;
    case LDXSB: insn(BPF_LDX | BPF_MEMSX | BPF_B, m.r[0], m.r[1], (i16)m.imm, 0); break;
    case LDXSH: insn(BPF_LDX | BPF_MEMSX | BPF_H, m.r[0], m.r[1], (i16)m.imm, 0); break;
    case LDXSW: insn(BPF_LDX | BPF_MEMSX | BPF_W, m.r[0], m.r[1], (i16)m.imm, 0); break;

    // Stores
    case STXB: insn(BPF_STX | BPF_MEM | BPF_B, m.r[0], m.r[1], (i16)m.imm, 0); break;
    case STXH: insn(BPF_STX | BPF_MEM | BPF_H, m.r[0], m.r[1], (i16)m.imm, 0); break;
    case STXW: insn(BPF_STX | BPF_MEM | BPF_W, m.r[0], m.r[1], (i16)m.imm, 0); break;
    case STXDW: insn(BPF_STX | BPF_MEM | BPF_DW, m.r[0], m.r[1], (i16)m.imm, 0); break;
    case STB: insn(BPF_ST | BPF_MEM | BPF_B, m.r[0], 0, (i16)m.imm, m.coff); break;
    case STH: insn(BPF_ST | BPF_MEM | BPF_H, m.r[0], 0, (i16)m.imm, m.coff); break;
    case STW: insn(BPF_ST | BPF_MEM | BPF_W, m.r[0], 0, (i16)m.imm, m.coff); break;
    case STDW: insn(BPF_ST | BPF_MEM | BPF_DW, m.r[0], 0, (i16)m.imm, m.coff); break;

    // Branches & materialized compares
    case P_J: {
      i64 rel = (boff[m.sym] - (here + 8)) / 8;
      if (reach == 0)
        insn(BPF_JMP | 0x00, 0, 0, (i16)rel, 0);
      else
        insn(BPF_JMP32 | 0x00, 0, 0, 0, (i32)rel);
      break;
    }
    case JCC:
    case JCCI: {
      bool regSrc = m.op == JCC;
      u8 jcls = (m.aux & CW32) ? BPF_JMP32 : BPF_JMP;
      u8 cond = (u8)(m.aux & ~CW32);
      if (cond == CNSET) {
        i64 rel = (boff[m.sym] - (here + 16)) / 8;
        insn((u8)(jcls | CSET | (regSrc ? BPF_X : BPF_K)), m.r[0], regSrc ? m.r[1] : 0, 1,
             regSrc ? 0 : (i32)m.imm);
        if (reach == 0)
          insn(BPF_JMP | 0x00, 0, 0, (i16)rel, 0);
        else
          insn(BPF_JMP32 | 0x00, 0, 0, 0, (i32)rel);
        break;
      }
      if (reach == 0) {
        i64 rel = (boff[m.sym] - (here + 8)) / 8;
        insn((u8)(jcls | cond | (regSrc ? BPF_X : BPF_K)), m.r[0], regSrc ? m.r[1] : 0, (i16)rel,
             regSrc ? 0 : (i32)m.imm);
      } else if (cond == CSET) {
        i64 rel = (boff[m.sym] - (here + 24)) / 8;
        insn((u8)(jcls | CSET | (regSrc ? BPF_X : BPF_K)), m.r[0], regSrc ? m.r[1] : 0, 1,
             regSrc ? 0 : (i32)m.imm);
        insn(BPF_JMP | 0x00, 0, 0, 1, 0);
        insn(BPF_JMP32 | 0x00, 0, 0, 0, (i32)rel);
      } else {
        i64 rel = (boff[m.sym] - (here + 16)) / 8;
        insn((u8)(jcls | (invCond((u8)m.aux) & ~CW32) | (regSrc ? BPF_X : BPF_K)), m.r[0], regSrc ? m.r[1] : 0, 1,
             regSrc ? 0 : (i32)m.imm);
        insn(BPF_JMP32 | 0x00, 0, 0, 0, (i32)rel);
      }
      break;
    }
    case SETCC:
    case SETCCI: {
      bool regSrc = m.op == SETCC;
      u8 jcls = (m.aux & CW32) ? BPF_JMP32 : BPF_JMP;
      u8 cond = (u8)(m.aux & ~CW32);
      i32 vT = 1, vF = 0;
      if (cond == CNSET) {
        cond = CSET;
        vT = 0;
        vF = 1;
      }
      bool alias = m.r[0] == m.r[1] || (regSrc && m.r[0] == m.r[2]);
      if (!alias) {
        // 3 insns, 1 branch when dst does not alias inputs.
        insn(BPF_ALU64 | 0xb0 | BPF_K, m.r[0], 0, 0, vT);
        insn((u8)(jcls | cond | (regSrc ? BPF_X : BPF_K)), m.r[1], regSrc ? m.r[2] : 0, 1,
             regSrc ? 0 : (i32)m.imm);
        insn(BPF_ALU64 | 0xb0 | BPF_K, m.r[0], 0, 0, vF);
      } else {
        insn((u8)(jcls | cond | (regSrc ? BPF_X : BPF_K)), m.r[1], regSrc ? m.r[2] : 0, 2,
             regSrc ? 0 : (i32)m.imm);
        insn(BPF_ALU64 | 0xb0 | BPF_K, m.r[0], 0, 0, vF);
        insn(BPF_JMP | 0x00, 0, 0, 1, 0);
        insn(BPF_ALU64 | 0xb0 | BPF_K, m.r[0], 0, 0, vT);
      }
      break;
    }
    case SELECT: {
      u32 d = m.r[0], c = m.r[1], tv = m.r[2], fv = m.r[3];
      if (d == tv) {
        insn(BPF_JMP | CNE | BPF_K, c, 0, 1, 0);
        insn(BPF_ALU64 | 0xb0 | BPF_X, d, fv, 0, 0);
      } else if (d == fv) {
        insn(BPF_JMP | CEQ | BPF_K, c, 0, 1, 0);
        insn(BPF_ALU64 | 0xb0 | BPF_X, d, tv, 0, 0);
      } else if (d != c && d != fv) {
        insn(BPF_ALU64 | 0xb0 | BPF_X, d, tv, 0, 0);
        insn(BPF_JMP | CNE | BPF_K, c, 0, 1, 0);
        insn(BPF_ALU64 | 0xb0 | BPF_X, d, fv, 0, 0);
      } else if (d != c && d != tv) {
        insn(BPF_ALU64 | 0xb0 | BPF_X, d, fv, 0, 0);
        insn(BPF_JMP | CEQ | BPF_K, c, 0, 1, 0);
        insn(BPF_ALU64 | 0xb0 | BPF_X, d, tv, 0, 0);
      } else {
        insn(BPF_JMP | CEQ | BPF_K, c, 0, 2, 0);
        insn(BPF_ALU64 | 0xb0 | BPF_X, d, tv, 0, 0);
        insn(BPF_JMP | 0x00, 0, 0, 1, 0);
        insn(BPF_ALU64 | 0xb0 | BPF_X, d, fv, 0, 0);
      }
      break;
    }
    case SELECTCC:
    case SELECTCCI: {
      bool regSrc = m.op == SELECTCC;
      u32 d = m.r[0], a = m.r[1], b = regSrc ? m.r[2] : 0;
      u32 tv = regSrc ? m.r[3] : m.r[2], fv = regSrc ? m.r[4] : m.r[3];
      i32 imm = regSrc ? 0 : (i32)m.imm;
      u8 jcls = (m.aux & CW32) ? BPF_JMP32 : BPF_JMP;
      u8 cond = (u8)(m.aux & ~CW32);
      if (cond == CNSET) {
        cond = CSET;
        std::swap(tv, fv);
      }
      bool aliasCmp = d == a || (regSrc && d == b);
      if (d == tv) {
        insn((u8)(jcls | cond | (regSrc ? BPF_X : BPF_K)), a, b, 1, imm);
        insn(BPF_ALU64 | 0xb0 | BPF_X, d, fv, 0, 0);
      } else if (d == fv && cond != CSET) {
        insn((u8)(jcls | (invCond(cond) & ~CW32) | (regSrc ? BPF_X : BPF_K)), a, b, 1, imm);
        insn(BPF_ALU64 | 0xb0 | BPF_X, d, tv, 0, 0);
      } else if (!aliasCmp && d != fv) {
        insn(BPF_ALU64 | 0xb0 | BPF_X, d, tv, 0, 0);
        insn((u8)(jcls | cond | (regSrc ? BPF_X : BPF_K)), a, b, 1, imm);
        insn(BPF_ALU64 | 0xb0 | BPF_X, d, fv, 0, 0);
      } else if (!aliasCmp && d != tv && cond != CSET) {
        insn(BPF_ALU64 | 0xb0 | BPF_X, d, fv, 0, 0);
        insn((u8)(jcls | (invCond(cond) & ~CW32) | (regSrc ? BPF_X : BPF_K)), a, b, 1, imm);
        insn(BPF_ALU64 | 0xb0 | BPF_X, d, tv, 0, 0);
      } else {
        insn((u8)(jcls | cond | (regSrc ? BPF_X : BPF_K)), a, b, 2, imm);
        insn(BPF_ALU64 | 0xb0 | BPF_X, d, fv, 0, 0);
        insn(BPF_JMP | 0x00, 0, 0, 1, 0);
        insn(BPF_ALU64 | 0xb0 | BPF_X, d, tv, 0, 0);
      }
      break;
    }

    // Calls & returns
    case P_CALL:
      reloc(REL_CALL, RS_FUNC, m.sym, 0);
      insn(BPF_JMP | 0x80, 0, 1, 0, 0);
      break;
    case P_TAIL:
      if (v4) {
        reloc(REL_CALL, RS_FUNC, m.sym, 0);
        insn(BPF_JMP32 | 0x00, 0, 0, 0, 0);
      } else {
        reloc(REL_JA, RS_FUNC, m.sym, 0);
        insn(BPF_JMP | 0x00, 0, 0, 0, 0);
      }
      break;
    case P_CALLR:
      // Indirect call (callx rN: opcode 0x8d, dst = reg)
      insn(BPF_JMP | 0x80 | BPF_X, m.r[0], 0, 0, 0);
      break;
    case CALL_HELPER:
      insn(BPF_JMP | 0x80, 0, 0, 0, (i32)m.imm);
      break;
    case ATOMIC32:
    case ATOMIC64: {
      u32 base = m.nd ? m.r[2] : m.r[0];
      u32 val = m.nd ? m.r[0] : m.r[1];
      insn((u8)(BPF_STX | 0xc0 | (m.op == ATOMIC32 ? BPF_W : BPF_DW)), base, val, (i16)m.imm, m.coff);
      break;
    }
    case ATOMIC_CMPXCHG32:
    case ATOMIC_CMPXCHG64:
      insn((u8)(BPF_STX | 0xc0 | (m.op == ATOMIC_CMPXCHG32 ? BPF_W : BPF_DW)), m.r[0], m.r[1], (i16)m.imm, 0xf1);
      break;
    case P_RET:
      insn(BPF_JMP | 0x90, 0, 0, 0, 0);
      break;
    default: fatal("internal: bpf encode op %u", m.op);
    }
  }
};

}  // namespace

void BPF::emit(MFunc& f, Obj& o) {
  BpfEmitter e(f, o, bigEndian, (ext & EXT_V4) != 0);
  e.run();
}

void BPF::emitStart(Obj& o, u32 mainIdx, u8, bool) {
  auto putInsn = [&](u8 opc, u32 dst, u32 src, i16 off, i32 imm) {
    o.text.push(opc);
    o.text.push((u8)(bigEndian ? ((dst & 15) << 4) | (src & 15) : ((src & 15) << 4) | (dst & 15)));
    putN(o.text, (u16)off, 2, bigEndian);
    putN(o.text, (u32)imm, 4, bigEndian);
  };
  o.startOff = o.text.n;
  o.relocs.push(Reloc{o.text.n, REL_CALL, RS_FUNC, mainIdx, 0});
  putInsn(BPF_JMP | 0x80, 0, 1, 0, 0);  // call main
  putInsn(BPF_JMP | 0x90, 0, 0, 0, 0);  // exit
  o.startSize = o.text.n - o.startOff;
}

void BPF::applyReloc(Obj& o, const Reloc& r, u64 P, u64 S) {
  switch (r.kind) {
  case REL_ABS64:
    setN(&o.text[r.off + 4], (u32)S, 4, bigEndian);
    setN(&o.text[r.off + 12], (u32)(S >> 32), 4, bigEndian);
    break;
  case REL_CALL: {
    i64 d = (i64)(S - (P + 8)) / 8;
    if (!fits32(d))
      fatal("bpf: call offset out of 32-bit range");
    setN(&o.text[r.off + 4], (u32)d, 4, bigEndian);
    break;
  }
  case REL_JA: {
    i64 d = (i64)(S - (P + 8)) / 8;
    if (!fits16(d))
      fatal("bpf: tail call offset out of 16-bit range (try --cpu +v4)");
    setN(&o.text[r.off + 2], (u16)d, 2, bigEndian);
    break;
  }
  default: fatal("internal: bpf reloc %u", r.kind);
  }
}

void BPF::elfRelocs(const Reloc& r, Vec<ElfReloc>& out) {
  switch (r.kind) {
  case REL_ABS64: out.push(ElfReloc{r.off, 1 /* R_BPF_64_64 */, 0, false}); break;
  case REL_CALL: out.push(ElfReloc{r.off, 10 /* R_BPF_64_32 */, 0, false}); break;
  case REL_JA: fatal("bpf: baseline tail call in relocatable object requires --cpu +v4");
  default: fatal("internal: bpf elf reloc %u", r.kind);
  }
}

const char* BPF::opName(u16 op) { return nthStr(names, op); }

const char* BPF::regName(u32 r, char* buf) {
  if (r < NPHYS_BPF) {
    snprintf(buf, REG_NAME_SIZE, "r%u", r);
    return buf;
  }
  snprintf(buf, REG_NAME_SIZE, "v%u", r - VREG0);
  return buf;
}

u8 BPF::symKind(u16 op) { return stdSymKind(op, op == P_J || op == JCC || op == JCCI, P_CALL, P_TAIL, LAF, LA); }

}  // namespace bpf

Target* targetBPF() { return new bpf::BPF(false); }
Target* targetBPFEB() { return new bpf::BPF(true); }
