// rivr - RISC-V 64 frame layout, branch relaxation and binary encoding
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rv64.h"

namespace rv {

const OpInfo info[OP_COUNT] = {
  {"add", F_R, 0x33, 0, 0}, {"sub", F_R, 0x33, 0, 0x20}, {"sll", F_R, 0x33, 1, 0},
  {"slt", F_R, 0x33, 2, 0}, {"sltu", F_R, 0x33, 3, 0}, {"xor", F_R, 0x33, 4, 0},
  {"srl", F_R, 0x33, 5, 0}, {"sra", F_R, 0x33, 5, 0x20}, {"or", F_R, 0x33, 6, 0},
  {"and", F_R, 0x33, 7, 0},
  {"mul", F_R, 0x33, 0, 1}, {"mulh", F_R, 0x33, 1, 1}, {"div", F_R, 0x33, 4, 1},
  {"divu", F_R, 0x33, 5, 1}, {"rem", F_R, 0x33, 6, 1}, {"remu", F_R, 0x33, 7, 1},
  {"addi", F_I, 0x13, 0, 0}, {"slti", F_I, 0x13, 2, 0}, {"sltiu", F_I, 0x13, 3, 0},
  {"xori", F_I, 0x13, 4, 0}, {"ori", F_I, 0x13, 6, 0}, {"andi", F_I, 0x13, 7, 0},
  {"addiw", F_I, 0x1b, 0, 0},
  {"slli", F_SH, 0x13, 1, 0}, {"srli", F_SH, 0x13, 5, 0}, {"srai", F_SH, 0x13, 5, 0x10},
  {"lb", F_LD, 0x03, 0, 0}, {"lh", F_LD, 0x03, 1, 0}, {"lw", F_LD, 0x03, 2, 0},
  {"ld", F_LD, 0x03, 3, 0}, {"lbu", F_LD, 0x03, 4, 0}, {"lhu", F_LD, 0x03, 5, 0},
  {"lwu", F_LD, 0x03, 6, 0},
  {"sb", F_S, 0x23, 0, 0}, {"sh", F_S, 0x23, 1, 0}, {"sw", F_S, 0x23, 2, 0}, {"sd", F_S, 0x23, 3, 0},
  {"beq", F_B, 0x63, 0, 0}, {"bne", F_B, 0x63, 1, 0}, {"blt", F_B, 0x63, 4, 0},
  {"bge", F_B, 0x63, 5, 0}, {"bltu", F_B, 0x63, 6, 0}, {"bgeu", F_B, 0x63, 7, 0},
  {"lui", F_U, 0x37, 0, 0}, {"auipc", F_U, 0x17, 0, 0}, {"jal", F_JAL, 0x6f, 0, 0},
  {"jalr", F_JALR, 0x67, 0, 0}, {"ecall", F_SYS, 0x73, 0, 0},
  {"mv", F_P, 0, 0, 0}, {"la", F_P, 0, 0, 0}, {"j", F_P, 0, 0, 0}, {"call", F_P, 0, 0, 0},
  {"ret", F_P, 0, 0, 0}, {"entry", F_P, 0, 0, 0},
};

static const char* abiNames[32] = {
  "zero", "ra", "sp", "gp", "tp", "t0", "t1", "t2", "s0", "s1", "a0", "a1", "a2", "a3", "a4", "a5",
  "a6", "a7", "s2", "s3", "s4", "s5", "s6", "s7", "s8", "s9", "s10", "s11", "t3", "t4", "t5", "t6",
};

const char* regName(u32 r, char* buf) {
  if (r < 32) return abiNames[r];
  snprintf(buf, 16, "v%u", r - VREG0);
  return buf;
}

RV64::RV64() {
  name = "rv64";
  elfMachine = 243; // EM_RISCV
  elfFlags = 0;
  pageSize = 4096;
  baseAddr = 0x10000;
  static const u32 order[] = {28, 29, 30, 31, 17, 16, 15, 14, 13, 12, 11, 10,
                              9, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 8};
  for (u32 r : order) { ri.order.push(r); ri.allocatable |= 1ull << r; }
  for (u32 r : {5, 6, 7, 10, 11, 12, 13, 14, 15, 16, 17, 28, 29, 30, 31}) ri.callerSaved |= 1ull << r;
  for (u32 r : {8, 9, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27}) ri.calleeSaved |= 1ull << r;
  ri.scratch[0] = T0;
  ri.scratch[1] = T1;
}

void RV64::operands(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) {
  clobber = false;
  for (u32 j = 0; j < m.nd; j++) defs.push(m.r[j]);
  for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++) uses.push(m.r[j]);
  switch (m.op) {
  case P_ENTRY:
    for (u32 k = 0; k < m.aux; k++) defs.push(A0 + k);
    break;
  case P_CALL:
    for (u32 k = 0; k < m.aux; k++) uses.push(A0 + k);
    defs.push(A0);
    clobber = true;
    break;
  case ECALL:
    for (u32 k = 0; k < m.aux; k++) uses.push(A0 + k);
    uses.push(A7);
    defs.push(A0);
    break;
  case P_RET:
    if (m.aux) uses.push(A0);
    break;
  default: break;
  }
}

MInst RV64::spillLoad(u32 reg, u32 slot) {
  MInst m = mI(LD, reg, SP, 0);
  m.flags = MF_FRAME;
  m.sym = slot;
  return m;
}

MInst RV64::spillStore(u32 reg, u32 slot) {
  MInst m = mS(SD, SP, reg, 0);
  m.flags = MF_FRAME;
  m.sym = slot;
  return m;
}

bool RV64::isCopy(const MInst& m, u32& d, u32& s) {
  if (m.op != P_MV) return false;
  d = m.r[0];
  s = m.r[1];
  return true;
}

void RV64::finalize(MFunc& f) {
  i64 off = alignUp(f.outArgs, 8);
  for (MSlot& s : f.slots) {
    off = alignUp(off, s.align);
    s.offset = off;
    off += s.size;
  }
  off = alignUp(off, 8);
  Vec<std::pair<u32, i64>> saved;
  for (u32 r = 0; r < 32; r++)
    if ((ri.calleeSaved >> r & 1) && (f.usedRegs >> r & 1)) { saved.push(std::make_pair(r, off)); off += 8; }
  i64 raOff = -1;
  if (f.hasCalls) { raOff = off; off += 8; }
  i64 F = alignUp(off, 16);
  if (F > INT32_MAX - 0x1000) fatal("stack frame of '%s' too large", S(f.name));
  f.frameSize = F;

  for (MBlock& b : f.blocks)
    for (MInst& m : b.insts) {
      if (m.flags & MF_FRAME) m.imm += f.slots[m.sym].offset;
      else if (m.flags & MF_INARG) m.imm += F;
      m.flags = 0;
    }
  if (!F) return;
  Vec<MInst> pro;
  pro.push(mI(ADDI, SP, SP, -F));
  if (raOff >= 0) pro.push(mS(SD, SP, RA, raOff));
  for (auto& s : saved) pro.push(mS(SD, SP, s.first, s.second));
  MBlock& e = f.blocks[0];
  for (u32 k = 0; k < pro.n; k++) e.insts.insert(1 + k, pro[k]);
  for (MBlock& b : f.blocks)
    for (u32 k = 0; k < b.insts.n; k++) {
      if (b.insts[k].op != P_RET) continue;
      Vec<MInst> epi;
      for (auto& s : saved) epi.push(mI(LD, s.first, SP, s.second));
      if (raOff >= 0) epi.push(mI(LD, RA, SP, raOff));
      epi.push(mI(ADDI, SP, SP, F));
      for (u32 j = 0; j < epi.n; j++) b.insts.insert(k + j, epi[j]);
      k += epi.n;
    }
}

// --- encoding ---

static u32 encR(const OpInfo& o, u32 rd, u32 rs1, u32 rs2) {
  return (u32)o.f7 << 25 | rs2 << 20 | rs1 << 15 | (u32)o.f3 << 12 | rd << 7 | o.opc;
}
static u32 encI(u32 opc, u32 f3, u32 rd, u32 rs1, i64 imm) {
  return ((u32)imm & 0xfff) << 20 | rs1 << 15 | f3 << 12 | rd << 7 | opc;
}
static u32 encS(u32 f3, u32 rs1, u32 rs2, i64 imm) {
  u32 i = (u32)imm;
  return ((i >> 5) & 0x7f) << 25 | rs2 << 20 | rs1 << 15 | f3 << 12 | (i & 0x1f) << 7 | 0x23;
}
static u32 encB(u32 f3, u32 rs1, u32 rs2, i64 imm) {
  u32 i = (u32)imm;
  return ((i >> 12) & 1) << 31 | ((i >> 5) & 0x3f) << 25 | rs2 << 20 | rs1 << 15 | f3 << 12 |
         ((i >> 1) & 0xf) << 8 | ((i >> 11) & 1) << 7 | 0x63;
}
static u32 encU(u32 opc, u32 rd, i64 imm20) { return ((u32)imm20 & 0xfffff) << 12 | rd << 7 | opc; }
static u32 encJ(u32 rd, i64 imm) {
  u32 i = (u32)imm;
  return ((i >> 20) & 1) << 31 | ((i >> 1) & 0x3ff) << 21 | ((i >> 11) & 1) << 20 | ((i >> 12) & 0xff) << 12 |
         rd << 7 | 0x6f;
}
static void hiLo(i64 v, i64& hi, i64& lo) { hi = (v + 0x800) >> 12; lo = v - (hi << 12); }
static bool fitsJ(i64 d) { return d >= -(1 << 20) && d < (1 << 20); }
static bool fitsB(i64 d) { return d >= -4096 && d < 4096; }

namespace {
struct Emitter {
  RV64& T;
  MFunc& f;
  Obj& o;
  Vec<MInst*> list;   // flattened instructions
  Vec<u32> blockOf, size, off, boff;
  Vec<u8> state;      // relaxation state of branches and jumps

  Emitter(RV64& t, MFunc& fn, Obj& ob) : T(t), f(fn), o(ob) {}

  u32 baseSize(const MInst& m) {
    const OpInfo& in = info[m.op];
    switch (in.fmt) {
    case F_LD: case F_S: case F_I: return fits12(m.imm) ? 4 : 12;
    case F_P:
      switch (m.op) {
      case P_ENTRY: return 0;
      case P_LA: case P_CALL: return 8;
      default: return 4;
      }
    default: return 4;
    }
  }

  void layout() {
    u32 pos = 0, k = 0;
    for (u32 b = 0; b < f.blocks.n; b++) {
      boff[b] = pos;
      for (u32 j = 0; j < f.blocks[b].insts.n; j++, k++) {
        MInst& m = *list[k];
        u32 s = baseSize(m);
        if (info[m.op].fmt == F_B) s = 4 + 4 * state[k];
        else if (m.op == P_J) s = 4 + 4 * state[k];
        off[k] = pos;
        size[k] = s;
        pos += s;
      }
    }
    boff[f.blocks.n] = pos;
  }

  void relax() {
    for (bool changed = true; changed;) {
      changed = false;
      layout();
      for (u32 k = 0; k < list.n; k++) {
        MInst& m = *list[k];
        bool isB = info[m.op].fmt == F_B;
        if (!isB && m.op != P_J) continue;
        i64 d = (i64)boff[m.sym] - (i64)off[k];
        u8 need;
        if (isB) need = fitsB(d) ? 0 : fitsJ(d - 4) ? 1 : 2;
        else need = fitsJ(d) ? 0 : 1;
        if (need > state[k]) { state[k] = need; changed = true; }
      }
    }
  }

  void w(u32 v) { put32(o.text, v); }

  void bigImm(const MInst& m) {
    i64 hi, lo;
    hiLo(m.imm, hi, lo);
    const OpInfo& in = info[m.op];
    w(encU(0x37, T2, hi));
    if (in.fmt == F_I) {
      if (m.op != ADDI) fatal("internal: large immediate for '%s'", in.name);
      w(encI(0x13, 0, T2, T2, lo));
      w(encR(info[ADD], m.r[0], m.r[1], T2));
    } else if (in.fmt == F_LD) {
      w(encR(info[ADD], T2, T2, m.r[1]));
      w(encI(in.opc, in.f3, m.r[0], T2, lo));
    } else {
      w(encR(info[ADD], T2, T2, m.r[0]));
      w(encS(in.f3, T2, m.r[1], lo));
    }
  }

  void encode(u32 k) {
    MInst& m = *list[k];
    const OpInfo& in = info[m.op];
    i64 here = off[k];
    switch (in.fmt) {
    case F_R: w(encR(in, m.r[0], m.r[1], m.r[2])); break;
    case F_I: case F_LD:
      if (!fits12(m.imm)) { bigImm(m); break; }
      w(encI(in.opc, in.f3, m.r[0], m.r[1], m.imm));
      break;
    case F_SH: w(encI(in.opc, in.f3, m.r[0], m.r[1], ((i64)in.f7 << 6) | (m.imm & 63))); break;
    case F_S:
      if (!fits12(m.imm)) { bigImm(m); break; }
      w(encS(in.f3, m.r[0], m.r[1], m.imm));
      break;
    case F_B: {
      i64 d = (i64)boff[m.sym] - here;
      if (state[k] == 0) { w(encB(in.f3, m.r[0], m.r[1], d)); break; }
      // inverted condition skips the long jump
      if (state[k] == 1) {
        w(encB(in.f3 ^ 1, m.r[0], m.r[1], 8));
        w(encJ(ZERO, d - 4));
      } else {
        i64 hi, lo;
        hiLo(d - 4, hi, lo);
        w(encB(in.f3 ^ 1, m.r[0], m.r[1], 12));
        w(encU(0x17, T2, hi));
        w(encI(0x67, 0, ZERO, T2, lo));
      }
      break;
    }
    case F_U: w(encU(in.opc, m.r[0], m.imm)); break;
    case F_JAL: w(encJ(m.r[0], m.imm)); break;
    case F_JALR: w(encI(0x67, 0, m.r[0], m.r[1], m.imm)); break;
    case F_SYS: w(0x00000073); break;
    case F_P:
      switch (m.op) {
      case P_MV: w(encI(0x13, 0, m.r[0], m.r[1], 0)); break;
      case P_ENTRY: break;
      case P_RET: w(encI(0x67, 0, ZERO, RA, 0)); break;
      case P_J: {
        i64 d = (i64)boff[m.sym] - here;
        if (state[k] == 0) { w(encJ(ZERO, d)); break; }
        i64 hi, lo;
        hiLo(d, hi, lo);
        w(encU(0x17, T2, hi));
        w(encI(0x67, 0, ZERO, T2, lo));
        break;
      }
      case P_CALL:
        o.relocs.push(Reloc{o.text.n, REL_PCREL_PAIR, RS_FUNC, m.sym, 0});
        w(encU(0x17, RA, 0));
        w(encI(0x67, 0, RA, RA, 0));
        break;
      case P_LA:
        o.relocs.push(Reloc{o.text.n, REL_PCREL_PAIR, RS_DATA, m.sym, 0});
        w(encU(0x17, m.r[0], 0));
        w(encI(0x13, 0, m.r[0], m.r[0], 0));
        break;
      }
      break;
    }
  }

  // drop jumps to the following block, invert branches over them
  void fallthrough() {
    for (u32 b = 0; b < f.blocks.n; b++) {
      Vec<MInst>& in = f.blocks[b].insts;
      if (!in.n || in.back().op != P_J) continue;
      if (in.back().sym == b + 1) { in.pop(); continue; }
      if (in.n >= 2 && info[in[in.n - 2].op].fmt == F_B && in[in.n - 2].sym == b + 1) {
        MInst& br = in[in.n - 2];
        static const u16 inv[] = {BNE, BEQ, BGE, BLT, BGEU, BLTU};
        br.op = inv[br.op - BEQ];
        br.sym = in.back().sym;
        in.pop();
      }
    }
  }

  void run() {
    fallthrough();
    boff.resize(f.blocks.n + 1);
    for (MBlock& b : f.blocks)
      for (MInst& m : b.insts) list.push(&m);
    size.resize(list.n);
    off.resize(list.n);
    state.resize(list.n);
    relax();
    while (o.text.n & 3) o.text.push((u8)0);
    u32 start = o.text.n;
    for (u32 k = 0; k < list.n; k++) {
      u32 before = o.text.n;
      encode(k);
      if (o.text.n - before != size[k]) fatal("internal: size mismatch for '%s'", info[list[k]->op].name);
    }
    o.funcs[f.index].name = f.name;
    o.funcs[f.index].off = start;
    o.funcs[f.index].size = o.text.n - start;
  }
};
} // namespace

void RV64::emit(MFunc& f, Obj& o) {
  Emitter e(*this, f, o);
  e.run();
}

void RV64::emitStart(Obj& o, u32 mainIdx, bool mainRet) {
  o.startOff = o.text.n;
  o.relocs.push(Reloc{o.text.n, REL_PCREL_PAIR, RS_FUNC, mainIdx, 0});
  put32(o.text, encU(0x17, RA, 0));
  put32(o.text, encI(0x67, 0, RA, RA, 0));
  if (!mainRet) put32(o.text, encI(0x13, 0, A0, ZERO, 0));
  put32(o.text, encI(0x13, 0, A7, ZERO, 93)); // exit
  put32(o.text, 0x00000073);
  o.startSize = o.text.n - o.startOff;
}

void RV64::applyReloc(Obj& o, const Reloc& r, u64 P, u64 S) {
  i64 d = (i64)(S - P);
  if (d < INT32_MIN || d > INT32_MAX - 0x800) fatal("relocation out of range");
  i64 hi, lo;
  hiLo(d, hi, lo);
  u32 a, b;
  memcpy(&a, &o.text[r.off], 4);
  memcpy(&b, &o.text[r.off + 4], 4);
  a = (a & 0xfff) | ((u32)hi & 0xfffff) << 12;
  b = (b & 0xfffff) | ((u32)lo & 0xfff) << 20;
  memcpy(&o.text[r.off], &a, 4);
  memcpy(&o.text[r.off + 4], &b, 4);
}

void RV64::print(IRModule& M, MFunc& f, FILE* out) {
  char b0[16], b1[16], b2[16];
  fprintf(out, "%s:\t# frame %lld\n", S(f.name), (long long)f.frameSize);
  for (u32 b = 0; b < f.blocks.n; b++) {
    fprintf(out, ".Lb%u:\n", b);
    for (MInst& m : f.blocks[b].insts) {
      const OpInfo& in = info[m.op];
      const char* r0 = regName(m.r[0], b0), *r1 = regName(m.r[1], b1), *r2 = regName(m.r[2], b2);
      const char* fl = m.flags & MF_FRAME ? "[slot]" : m.flags & MF_INARG ? "[inarg]" : "";
      fprintf(out, "\t%s\t", in.name);
      switch (in.fmt) {
      case F_R: fprintf(out, "%s, %s, %s", r0, r1, r2); break;
      case F_I: case F_SH: fprintf(out, "%s, %s, %lld%s", r0, r1, (long long)m.imm, fl); break;
      case F_LD: fprintf(out, "%s, %lld%s(%s)", r0, (long long)m.imm, fl, r1); break;
      case F_S: fprintf(out, "%s, %lld%s(%s)", r1, (long long)m.imm, fl, r0); break;
      case F_B: fprintf(out, "%s, %s, .Lb%u", r0, r1, m.sym); break;
      case F_U: fprintf(out, "%s, 0x%llx", r0, (unsigned long long)m.imm); break;
      case F_P:
        switch (m.op) {
        case P_MV: fprintf(out, "%s, %s", r0, r1); break;
        case P_LA: fprintf(out, "%s, %s", r0, S(M.globals[m.sym].name)); break;
        case P_J: fprintf(out, ".Lb%u", m.sym); break;
        case P_CALL: fprintf(out, "%s", S(M.funcs[m.sym]->name)); break;
        default: break;
        }
        break;
      default: break;
      }
      fputc('\n', out);
    }
  }
  fputc('\n', out);
}

} // namespace rv

Target* targetRV64() { return new rv::RV64(); }
