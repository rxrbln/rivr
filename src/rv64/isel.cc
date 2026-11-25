// rivr - RISC-V 64 instruction selection
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rv64.h"

namespace rv {

void li(Vec<MInst>& out, u32 rd, i64 v) {
  if (fits12(v)) { out.push(mI(ADDI, rd, ZERO, v)); return; }
  if (v >= INT32_MIN && v <= INT32_MAX) {
    i64 hi = (v + 0x800) >> 12, lo = v - (hi << 12);
    out.push(mU(LUI, rd, hi & 0xfffff));
    if (lo) out.push(mI(ADDIW, rd, rd, lo));
    return;
  }
  // upper bits recursively, then shift and add the low 12 bits
  i64 lo = (i64)((u64)v << 52) >> 52;
  i64 hi = (i64)((u64)v - (u64)lo) >> 12;
  u32 sh = 12;
  while (!(hi & 1)) { hi >>= 1; sh++; }
  li(out, rd, hi);
  out.push(mI(SLLI, rd, rd, sh));
  if (lo) out.push(mI(ADDI, rd, rd, lo));
}

struct Sel {
  IRModule& M;
  IRFunc& f;
  MFunc& mf;
  Vec<u32> vr, ptmp;
  Vec<u8> folded;
  MBlock* cb = nullptr;

  Sel(IRModule& m, IRFunc& fn, MFunc& out) : M(m), f(fn), mf(out) {}

  u32 newV() { return mf.nvregs++; }
  void put(const MInst& m) { cb->insts.push(m); }
  u32 v(Inst* i) { if (!vr[i->id]) vr[i->id] = newV(); return vr[i->id]; }
  u32 tmp(Inst* phi) { if (!ptmp[phi->id]) ptmp[phi->id] = newV(); return ptmp[phi->id]; }
  static bool isC(Inst* i) { return i->op == ::Op::Const; }
  static bool cImm(Inst* i) { return isC(i) && fits12(i->imm); }

  // constants and addresses are rematerialized at each use
  u32 reg(Inst* i) {
    switch (i->op) {
    case ::Op::Const: {
      if (!i->imm) return ZERO;
      u32 t = newV();
      li(cb->insts, t, i->imm);
      return t;
    }
    case ::Op::Slot: {
      u32 t = newV();
      MInst m = mI(ADDI, t, SP, 0);
      m.flags = MF_FRAME;
      m.sym = (u32)i->imm;
      put(m);
      return t;
    }
    case ::Op::Global: {
      u32 t = newV();
      MInst m;
      m.op = P_LA; m.nd = 1; m.r[0] = t; m.sym = (u32)i->imm;
      put(m);
      return t;
    }
    default: return v(i);
    }
  }

  void copyTo(u32 dst, Inst* a) {
    if (isC(a)) li(cb->insts, dst, a->imm);
    else put(mMV(dst, reg(a)));
  }

  void rri(u16 opr, u16 opi, Inst* d, Inst* a, Inst* b, bool commut) {
    if (cImm(b)) { put(mI(opi, v(d), reg(a), b->imm)); return; }
    if (commut && cImm(a)) { put(mI(opi, v(d), reg(b), a->imm)); return; }
    u32 ra = reg(a), rb = reg(b);
    put(mR(opr, v(d), ra, rb));
  }

  void setcc(Inst* d, ::Op op, Inst* a, Inst* b) {
    u32 rd = v(d);
    switch (op) {
    case ::Op::LtS: rri(SLT, SLTI, d, a, b, false); break;
    case ::Op::LtU: rri(SLTU, SLTIU, d, a, b, false); break;
    case ::Op::LeS: case ::Op::LeU: {
      u32 ra = reg(a), rb = reg(b);
      put(mR(op == ::Op::LeS ? SLT : SLTU, rd, rb, ra));
      put(mI(XORI, rd, rd, 1));
      break;
    }
    case ::Op::Eq: case ::Op::Ne: {
      u32 t;
      if (isC(b) && b->imm == 0) t = reg(a);
      else if (cImm(b)) { t = newV(); put(mI(XORI, t, reg(a), b->imm)); }
      else { u32 ra = reg(a), rb = reg(b); t = newV(); put(mR(XOR, t, ra, rb)); }
      if (op == ::Op::Eq) put(mI(SLTIU, rd, t, 1));
      else put(mR(SLTU, rd, ZERO, t));
      break;
    }
    default: fatal("internal: bad compare");
    }
  }

  void ext(Inst* d, Inst* a, bool sign) {
    u32 bits = (u32)d->imm, rd = v(d), ra = reg(a);
    if (sign && bits == 32) { put(mI(ADDIW, rd, ra, 0)); return; }
    if (!sign && bits == 8) { put(mI(ANDI, rd, ra, 255)); return; }
    u32 t = newV();
    put(mI(SLLI, t, ra, 64 - bits));
    put(mI(sign ? SRAI : SRLI, rd, t, 64 - bits));
  }

  // fold slot and constant offsets into the memory operand
  void addrMode(Inst* a, MInst& m, u32 baseIdx) {
    i64 off = 0;
    if (a->op == ::Op::Add && cImm(a->args[1])) { off = a->args[1]->imm; a = a->args[0]; }
    if (a->op == ::Op::Slot) {
      m.r[baseIdx] = SP;
      m.flags = MF_FRAME;
      m.sym = (u32)a->imm;
    } else {
      m.r[baseIdx] = reg(a);
    }
    m.imm = off;
  }

  void load(Inst* i) {
    static const u16 ops[2][4] = {{LBU, LHU, LWU, LD}, {LB, LH, LW, LD}};
    u32 k = i->size == 1 ? 0 : i->size == 2 ? 1 : i->size == 4 ? 2 : 3;
    MInst m = mI(ops[i->sign][k], v(i), 0, 0);
    addrMode(i->args[0], m, 1);
    put(m);
  }

  void store(Inst* i) {
    static const u16 ops[4] = {SB, SH, SW, SD};
    u32 k = i->size == 1 ? 0 : i->size == 2 ? 1 : i->size == 4 ? 2 : 3;
    MInst m = mS(ops[k], 0, 0, 0);
    m.r[1] = reg(i->args[1]);
    addrMode(i->args[0], m, 0);
    put(m);
  }

  void call(Inst* i) {
    Vec<u32> av;
    for (Inst* a : i->args) av.push(reg(a));
    u32 n = av.n;
    for (u32 k = 8; k < n; k++) put(mS(SD, SP, av[k], 8 * (k - 8)));
    if (n > 8 && 8 * (n - 8) > mf.outArgs) mf.outArgs = 8 * (n - 8);
    for (u32 k = 0; k < n && k < 8; k++) put(mMV(A0 + k, av[k]));
    MInst c = mP(P_CALL);
    c.sym = (u32)i->imm;
    c.aux = n < 8 ? n : 8;
    put(c);
    mf.hasCalls = true;
    if (i->ty == IT_W && i->users.n) put(mMV(v(i), A0));
  }

  void syscall(Inst* i) {
    Vec<u32> av;
    for (Inst* a : i->args) av.push(reg(a));
    for (u32 k = 1; k < av.n; k++) put(mMV(A0 + k - 1, av[k]));
    put(mMV(A7, av[0]));
    MInst c = mP(ECALL);
    c.aux = av.n - 1;
    put(c);
    if (i->users.n) put(mMV(v(i), A0));
  }

  void phiCopies(Block* b) {
    for (u32 si = 0; si < b->succs.n; si++) {
      Block* s = b->succs[si];
      bool dup = false;
      for (u32 k = 0; k < si; k++) dup |= b->succs[k] == s;
      if (dup) continue;
      u32 pi = 0;
      while (s->preds[pi] != b) pi++;
      for (Inst* p : s->insts) {
        if (p->op != ::Op::Phi) break;
        copyTo(tmp(p), p->args[pi]);
      }
    }
  }

  void branch(Inst* t) {
    Inst* c = t->args[0];
    u32 tb = t->tgt[0]->id, fb = t->tgt[1]->id;
    if (folded[c->id]) {
      Inst* a = c->args[0], *b = c->args[1];
      u32 ra = reg(a), rb = reg(b);
      switch (c->op) {
      case ::Op::Eq: put(mB(BEQ, ra, rb, tb)); break;
      case ::Op::Ne: put(mB(BNE, ra, rb, tb)); break;
      case ::Op::LtS: put(mB(BLT, ra, rb, tb)); break;
      case ::Op::LtU: put(mB(BLTU, ra, rb, tb)); break;
      case ::Op::LeS: put(mB(BGE, rb, ra, tb)); break;
      case ::Op::LeU: put(mB(BGEU, rb, ra, tb)); break;
      default: fatal("internal: bad folded compare");
      }
    } else {
      put(mB(BNE, reg(c), ZERO, tb));
    }
    MInst j = mP(P_J);
    j.sym = fb;
    put(j);
  }

  void inst(Inst* i) {
    Inst* a = i->args.n > 0 ? i->args[0] : nullptr;
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    switch (i->op) {
    case ::Op::Const: case ::Op::Slot: case ::Op::Global: break;
    case ::Op::Arg:
      if (i->imm < 8) put(mMV(v(i), A0 + (u32)i->imm));
      else { MInst m = mI(LD, v(i), SP, 8 * (i->imm - 8)); m.flags = MF_INARG; put(m); }
      break;
    case ::Op::Phi: put(mMV(v(i), tmp(i))); break;
    case ::Op::Add: rri(ADD, ADDI, i, a, b, true); break;
    case ::Op::Sub:
      if (isC(b) && fits12(-b->imm)) put(mI(ADDI, v(i), reg(a), -b->imm));
      else { u32 ra = reg(a), rb = reg(b); put(mR(SUB, v(i), ra, rb)); }
      break;
    case ::Op::Mul: case ::Op::DivS: case ::Op::DivU: case ::Op::RemS: case ::Op::RemU: {
      static const u16 ops[] = {MUL, DIV, DIVU, REM, REMU};
      u32 ra = reg(a), rb = reg(b);
      put(mR(ops[(int)i->op - (int)::Op::Mul], v(i), ra, rb));
      break;
    }
    case ::Op::And: rri(AND, ANDI, i, a, b, true); break;
    case ::Op::Or: rri(OR, ORI, i, a, b, true); break;
    case ::Op::Xor: rri(XOR, XORI, i, a, b, true); break;
    case ::Op::Shl: case ::Op::ShrL: case ::Op::ShrA: {
      static const u16 rr[] = {SLL, SRL, SRA}, ri[] = {SLLI, SRLI, SRAI};
      int k = (int)i->op - (int)::Op::Shl;
      if (isC(b)) put(mI(ri[k], v(i), reg(a), b->imm & 63));
      else { u32 ra = reg(a), rb = reg(b); put(mR(rr[k], v(i), ra, rb)); }
      break;
    }
    case ::Op::Neg: put(mR(SUB, v(i), ZERO, reg(a))); break;
    case ::Op::Not: put(mI(XORI, v(i), reg(a), -1)); break;
    case ::Op::Eq: case ::Op::Ne: case ::Op::LtS: case ::Op::LeS: case ::Op::LtU: case ::Op::LeU:
      if (!folded[i->id]) setcc(i, i->op, a, b);
      break;
    case ::Op::SExt: ext(i, a, true); break;
    case ::Op::ZExt: ext(i, a, false); break;
    case ::Op::Load: load(i); break;
    case ::Op::Store: store(i); break;
    case ::Op::Call: call(i); break;
    case ::Op::Syscall: syscall(i); break;
    case ::Op::Br: { MInst j = mP(P_J); j.sym = i->tgt[0]->id; put(j); break; }
    case ::Op::CondBr: branch(i); break;
    case ::Op::Ret: {
      MInst r = mP(P_RET);
      if (a) { copyTo(A0, a); r.aux = 1; }
      put(r);
      break;
    }
    }
  }

  void run() {
    mf.name = f.name;
    mf.index = f.index;
    mf.nparams = f.nparams;
    mf.blocks.resize(f.blocks.n);
    for (Slot& s : f.slots) mf.slots.push(MSlot{s.size, s.align, 0});
    vr.resize(f.nextId);
    ptmp.resize(f.nextId);
    folded.resize(f.nextId);
    for (Block* b : f.blocks) {
      cb = &mf.blocks[b->id];
      if (b->id == 0) {
        MInst e = mP(P_ENTRY);
        e.aux = f.nparams < 8 ? f.nparams : 8;
        put(e);
      }
      Inst* t = b->term();
      if (t && t->op == ::Op::CondBr) {
        Inst* c = t->args[0];
        if (isCmp(c->op) && c->bb == b && c->users.n == 1) folded[c->id] = 1;
      }
      for (Inst* i : b->insts) {
        if (i == t) phiCopies(b);
        inst(i);
      }
      for (Block* s : b->succs) cb->succs.push(s->id);
    }
  }
};

void RV64::isel(IRModule& m, IRFunc& f, MFunc& mf) {
  Sel s(m, f, mf);
  s.run();
}

} // namespace rv
