// rivr - x86-64 instruction selection
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "x64.h"
#include "codegen/isel.h"

namespace x64 {

const u32 argRegs[6] = {RDI, RSI, RDX, RCX, R8, R9};

static bool fits32(i64 v) { return v >= INT32_MIN && v <= INT32_MAX; }

struct Sel : ISel {
  Sel(IRModule& m, IRFunc& fn, MFunc& out) : ISel(m, fn, out) {}

  u32 reg(Inst* i) {
    switch (i->op) {
    case ::Op::Const: {
      u32 t = newV();
      put(mRI(t, i->imm));
      return t;
    }
    case ::Op::Slot: {
      u32 t = newV();
      MInst m = mLd(LEA, t, RSP, 0);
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

  void copyTo(u32 dst, Inst* a) override {
    if (isC(a)) put(mRI(dst, a->imm));
    else put(mMV(dst, reg(a)));
  }

  static bool cImm(Inst* i) { return isC(i) && fits32(i->imm); }

  // d = a op b in two-address form
  void alu(u16 rr, u16 ri, Inst* d, Inst* a, Inst* b, bool commut) {
    if (commut && cImm(a) && !cImm(b)) std::swap(a, b);
    u32 ra = reg(a);
    if (ri != OP_COUNT && cImm(b)) {
      put(mMV(v(d), ra));
      put(m2i(ri, v(d), b->imm));
      return;
    }
    u32 rb = reg(b);
    put(mMV(v(d), ra));
    put(m2(rr, v(d), rb));
  }

  void cmp(Inst* a, Inst* b) {
    u32 ra = reg(a);
    MInst m;
    m.op = CMP;
    m.r[0] = ra;
    if (cImm(b)) { m.op = CMPI; m.nu = 1; m.imm = b->imm; }
    else { m.nu = 2; m.r[1] = reg(b); }
    put(m);
  }

  static u8 cond(::Op op) {
    switch (op) {
    case ::Op::Eq: return CE;
    case ::Op::Ne: return CNE;
    case ::Op::LtS: return CL;
    case ::Op::LeS: return CLE;
    case ::Op::LtU: return CB;
    case ::Op::LeU: return CBE;
    default: fatal("internal: bad compare");
    }
  }

  void addrMode(Inst* a, MInst& m, u32 baseIdx) {
    i64 off = 0;
    if (a->op == ::Op::Add && cImm(a->args[1])) { off = a->args[1]->imm; a = a->args[0]; }
    if (a->op == ::Op::Slot) {
      m.r[baseIdx] = RSP;
      m.flags = MF_FRAME;
      m.sym = (u32)a->imm;
    } else {
      m.r[baseIdx] = reg(a);
    }
    m.imm = off;
  }

  void load(Inst* i) {
    static const u16 ops[2][4] = {{LD8U, LD16U, LD32U, LD64}, {LD8S, LD16S, LD32S, LD64}};
    u32 k = i->size == 1 ? 0 : i->size == 2 ? 1 : i->size == 4 ? 2 : 3;
    MInst m = mLd(ops[i->sign][k], v(i), 0, 0);
    addrMode(i->args[0], m, 1);
    put(m);
  }

  void store(Inst* i) {
    static const u16 ops[4] = {ST8, ST16, ST32, ST64};
    u32 k = i->size == 1 ? 0 : i->size == 2 ? 1 : i->size == 4 ? 2 : 3;
    MInst m = mSt(ops[k], 0, 0, 0);
    m.r[1] = reg(i->args[1]);
    addrMode(i->args[0], m, 0);
    put(m);
  }

  void divide(Inst* i, bool sign, bool rem) {
    u32 ra = reg(i->args[0]), rb = reg(i->args[1]);
    put(mMV(RAX, ra));
    if (sign) put(mP(CQO));
    else put(mRI(RDX, 0));
    MInst d = mP(sign ? IDIV : DIV);
    d.nu = 1;
    d.r[0] = rb;
    put(d);
    put(mMV(v(i), rem ? RDX : RAX));
  }

  void call(Inst* i) {
    Vec<u32> av;
    for (Inst* a : i->args) av.push(reg(a));
    u32 n = av.n;
    for (u32 k = 6; k < n; k++) put(mSt(ST64, RSP, av[k], 8 * (k - 6)));
    if (n > 6 && 8 * (n - 6) > mf.outArgs) mf.outArgs = 8 * (n - 6);
    for (u32 k = 0; k < n && k < 6; k++) put(mMV(argRegs[k], av[k]));
    MInst c = mP(P_CALL);
    c.sym = (u32)i->imm;
    c.aux = n < 6 ? n : 6;
    put(c);
    mf.hasCalls = true;
    if (i->ty == IT_W && i->users.n) put(mMV(v(i), RAX));
  }

  // r10 is a spill scratch register too, so it is written last
  void syscall(Inst* i) {
    static const u32 sysRegs[6] = {RDI, RSI, RDX, R10, R8, R9};
    Vec<u32> av;
    for (Inst* a : i->args) av.push(reg(a));
    put(mMV(RAX, av[0]));
    for (u32 k = 1; k < av.n; k++)
      if (k != 4) put(mMV(sysRegs[k - 1], av[k]));
    if (av.n > 4) put(mMV(R10, av[4]));
    MInst c = mP(SYSCALL);
    c.aux = av.n - 1;
    put(c);
    if (i->users.n) put(mMV(v(i), RAX));
  }

  void branch(Inst* t) {
    Inst* c = t->args[0];
    MInst j = mP(JCC);
    j.sym = t->tgt[0]->id;
    if (folded[c->id]) {
      cmp(c->args[0], c->args[1]);
      j.imm = cond(c->op);
    } else {
      MInst m = mP(TEST);
      m.nu = 1;
      m.r[0] = reg(c);
      put(m);
      j.imm = CNE;
    }
    put(j);
    MInst jj = mP(P_J);
    jj.sym = t->tgt[1]->id;
    put(jj);
  }

  void ext(Inst* i, bool sign) {
    u32 bits = (u32)i->imm, ra = reg(i->args[0]);
    u16 op = sign ? (bits == 8 ? MOVSX8R : bits == 16 ? MOVSX16R : MOVSXDR)
                  : (bits == 8 ? MOVZX8R : bits == 16 ? MOVZX16R : MOV32R);
    put(mRR(op, v(i), ra));
  }

  void inst(Inst* i) override {
    Inst* a = i->args.n > 0 ? i->args[0] : nullptr;
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    switch (i->op) {
    case ::Op::Const: case ::Op::Slot: case ::Op::Global: break;
    case ::Op::Arg:
      if (i->imm < 6) put(mMV(v(i), argRegs[i->imm]));
      else { MInst m = mLd(LD64, v(i), RSP, 8 + 8 * (i->imm - 6)); m.flags = MF_INARG; put(m); }
      break;
    case ::Op::Phi: put(mMV(v(i), tmp(i))); break;
    case ::Op::Add:
      if (cImm(b) || cImm(a)) {
        if (cImm(a)) std::swap(a, b);
        put(mLd(LEA, v(i), reg(a), b->imm));
      } else {
        alu(ADD, OP_COUNT, i, a, b, true);
      }
      break;
    case ::Op::Sub:
      if (isC(b) && fits32(-b->imm)) put(mLd(LEA, v(i), reg(a), -b->imm));
      else alu(SUB, OP_COUNT, i, a, b, false);
      break;
    case ::Op::Mul:
      if (cImm(a)) std::swap(a, b);
      if (cImm(b)) put(mLd(IMUL3, v(i), reg(a), b->imm));
      else alu(IMUL, OP_COUNT, i, a, b, true);
      break;
    case ::Op::DivS: divide(i, true, false); break;
    case ::Op::DivU: divide(i, false, false); break;
    case ::Op::RemS: divide(i, true, true); break;
    case ::Op::RemU: divide(i, false, true); break;
    case ::Op::And: alu(AND, ANDI, i, a, b, true); break;
    case ::Op::Or: alu(OR, ORI, i, a, b, true); break;
    case ::Op::Xor: alu(XOR, XORI, i, a, b, true); break;
    case ::Op::Shl: case ::Op::ShrL: case ::Op::ShrA: {
      int k = (int)i->op - (int)::Op::Shl;
      u32 ra = reg(a);
      if (isC(b)) {
        put(mMV(v(i), ra));
        put(m2i((u16)(SHLI + k), v(i), b->imm & 63));
      } else {
        u32 rb = reg(b);
        put(mMV(v(i), ra));
        put(mMV(RCX, rb));
        MInst m;
        m.op = (u16)(SHL + k); m.nd = 1; m.nu = 1; m.r[0] = v(i); m.r[1] = v(i);
        put(m);
      }
      break;
    }
    case ::Op::Neg: case ::Op::Not: {
      u32 ra = reg(a);
      put(mMV(v(i), ra));
      MInst m;
      m.op = i->op == ::Op::Neg ? NEG : NOT; m.nd = 1; m.nu = 1; m.r[0] = v(i); m.r[1] = v(i);
      put(m);
      break;
    }
    case ::Op::Eq: case ::Op::Ne: case ::Op::LtS: case ::Op::LeS: case ::Op::LtU: case ::Op::LeU:
      if (!folded[i->id]) {
        cmp(a, b);
        MInst s = mP(SETCC);
        s.nd = 1;
        s.r[0] = v(i);
        s.imm = cond(i->op);
        put(s);
        put(mRR(MOVZX8R, v(i), v(i)));
      }
      break;
    case ::Op::SExt: ext(i, true); break;
    case ::Op::ZExt: ext(i, false); break;
    case ::Op::Load: load(i); break;
    case ::Op::Store: store(i); break;
    case ::Op::Call: call(i); break;
    case ::Op::Syscall: syscall(i); break;
    case ::Op::Br: { MInst j = mP(P_J); j.sym = i->tgt[0]->id; put(j); break; }
    case ::Op::CondBr: branch(i); break;
    case ::Op::Ret: {
      MInst r = mP(P_RET);
      if (a) { copyTo(RAX, a); r.aux = 1; }
      put(r);
      break;
    }
    default: fatal("floating point is not implemented for this target yet");
    }
  }

  void entry() override {
    MInst e = mP(P_ENTRY);
    e.aux = f.nparams < 6 ? f.nparams : 6;
    put(e);
  }
};

void X64::isel(IRModule& m, IRFunc& f, MFunc& mf) {
  Sel s(m, f, mf);
  s.run();
}

} // namespace x64
