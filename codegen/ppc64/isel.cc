// rivr - PowerPC 64 instruction selection
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "ppc64.h"
#include "codegen/isel.h"

namespace ppc {

static bool fits16(i64 v) { return v >= -32768 && v <= 32767; }
static bool fitsU16(i64 v) { return v >= 0 && v <= 0xffff; }

void li(Vec<MInst>& out, u32 rd, i64 v) {
  auto orImm = [&](u16 op, u32 imm) {
    MInst m = mI(op, rd, rd, imm);
    out.push(m);
  };
  if (fits16(v)) { MInst m = mI(LI, rd, 0, v); m.nu = 0; out.push(m); return; }
  if (v >= INT32_MIN && v <= INT32_MAX) {
    MInst m = mI(LIS, rd, 0, (i16)(v >> 16));
    m.nu = 0;
    out.push(m);
    if (v & 0xffff) orImm(ORI, (u32)(v & 0xffff));
    return;
  }
  li(out, rd, (i32)(v >> 32));
  out.push(mI(SLDI, rd, rd, 32));
  if ((v >> 16) & 0xffff) orImm(ORIS, (u32)((v >> 16) & 0xffff));
  if (v & 0xffff) orImm(ORI, (u32)(v & 0xffff));
}

struct Sel : ISel {
  Sel(IRModule& m, IRFunc& fn, MFunc& out) : ISel(m, fn, out) {}

  u32 reg(Inst* i) {
    switch (i->op) {
    case ::Op::Const: {
      u32 t = newV();
      li(cb->insts, t, i->imm);
      return t;
    }
    case ::Op::Slot: {
      u32 t = newV();
      MInst m = mI(ADDI, t, R1, 0);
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
    if (isC(a)) li(cb->insts, dst, a->imm);
    else put(mMV(dst, reg(a)));
  }

  void rr(u16 op, Inst* d, Inst* a, Inst* b) {
    u32 ra = reg(a), rb = reg(b);
    put(mR(op, v(d), ra, rb));
  }

  // compare into cr0, signed or unsigned
  void cmp(Inst* a, Inst* b, bool uns) {
    u32 ra = reg(a);
    MInst m;
    m.r[0] = ra;
    if (isC(b) && (uns ? fitsU16(b->imm) : fits16(b->imm))) {
      m.op = uns ? CMPLDI : CMPDI; m.nu = 1; m.imm = b->imm;
    } else {
      m.op = uns ? CMPLD : CMPD; m.nu = 2; m.r[1] = reg(b);
    }
    put(m);
  }

  // cr0 bit and whether it must be set for the condition to hold
  static void cond(::Op op, u32& bit, bool& t, bool& uns) {
    uns = op == ::Op::LtU || op == ::Op::LeU;
    switch (op) {
    case ::Op::Eq: bit = CR_EQ; t = true; break;
    case ::Op::Ne: bit = CR_EQ; t = false; break;
    case ::Op::LtS: case ::Op::LtU: bit = CR_LT; t = true; break;
    case ::Op::LeS: case ::Op::LeU: bit = CR_GT; t = false; break;
    default: fatal("internal: bad compare");
    }
  }

  void addrMode(Inst* a, MInst& m, u32 baseIdx) {
    i64 off = 0;
    if (a->op == ::Op::Add && isC(a->args[1]) && fits16(a->args[1]->imm)) { off = a->args[1]->imm; a = a->args[0]; }
    if (a->op == ::Op::Slot) {
      m.r[baseIdx] = R1;
      m.flags = MF_FRAME;
      m.sym = (u32)a->imm;
    } else {
      m.r[baseIdx] = reg(a);
    }
    m.imm = off;
  }

  void load(Inst* i) {
    static const u16 ops[2][4] = {{LBZ, LHZ, LWZ, LD}, {LBZ, LHA, LWA, LD}};
    u32 k = i->size == 1 ? 0 : i->size == 2 ? 1 : i->size == 4 ? 2 : 3;
    MInst m = mI(ops[i->sign][k], v(i), 0, 0);
    addrMode(i->args[0], m, 1);
    put(m);
    if (i->sign && k == 0) put(mI(EXTSB, v(i), v(i), 0));
  }

  void store(Inst* i) {
    static const u16 ops[4] = {STB, STH, STW, STD};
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
    // ELFv2: a parameter save area covering all arguments once any is on the stack
    for (u32 k = 8; k < n; k++) put(mS(STD, R1, av[k], 32 + 8 * k));
    if (n > 8 && 8 * n > mf.outArgs) mf.outArgs = 8 * n;
    for (u32 k = 0; k < n && k < 8; k++) put(mMV(R3 + k, av[k]));
    MInst c = mP(P_CALL);
    c.sym = (u32)i->imm;
    c.aux = n < 8 ? n : 8;
    put(c);
    mf.hasCalls = true;
    if (i->ty == IT_W && i->users.n) put(mMV(v(i), R3));
  }

  // r0 also serves as temporary for large offsets, so it is written last
  void syscall(Inst* i) {
    Vec<u32> av;
    for (Inst* a : i->args) av.push(reg(a));
    for (u32 k = 1; k < av.n; k++) put(mMV(R3 + k - 1, av[k]));
    put(mMV(R0, av[0]));
    MInst c = mP(SC);
    c.aux = av.n - 1;
    put(c);
    if (i->users.n) put(mMV(v(i), R3));
  }

  void branch(Inst* t) {
    Inst* c = t->args[0];
    MInst b = mP(BC);
    b.sym = t->tgt[0]->id;
    if (folded[c->id]) {
      u32 bit;
      bool tr, uns;
      cond(c->op, bit, tr, uns);
      cmp(c->args[0], c->args[1], uns);
      b.imm = bit | (tr ? 0x10 : 0);
    } else {
      MInst m;
      m.op = CMPDI; m.nu = 1; m.r[0] = reg(c); m.imm = 0;
      put(m);
      b.imm = CR_EQ;
    }
    put(b);
    MInst j = mP(P_J);
    j.sym = t->tgt[1]->id;
    put(j);
  }

  void inst(Inst* i) override {
    Inst* a = i->args.n > 0 ? i->args[0] : nullptr;
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    switch (i->op) {
    case ::Op::Const: case ::Op::Slot: case ::Op::Global: break;
    case ::Op::Arg:
      if (i->imm < 8) put(mMV(v(i), R3 + (u32)i->imm));
      else { MInst m = mI(LD, v(i), R1, 32 + 8 * i->imm); m.flags = MF_INARG; put(m); }
      break;
    case ::Op::Phi: put(mMV(v(i), tmp(i))); break;
    case ::Op::Add:
      if (isC(a)) std::swap(a, b);
      if (isC(b) && fits16(b->imm)) put(mI(ADDI, v(i), reg(a), b->imm));
      else rr(ADD, i, a, b);
      break;
    case ::Op::Sub:
      if (isC(b) && fits16(-b->imm)) put(mI(ADDI, v(i), reg(a), -b->imm));
      else rr(SUBF, i, b, a);
      break;
    case ::Op::Mul: rr(MULLD, i, a, b); break;
    case ::Op::DivS: rr(DIVD, i, a, b); break;
    case ::Op::DivU: rr(DIVDU, i, a, b); break;
    case ::Op::RemS: case ::Op::RemU: {
      u32 ra = reg(a), rb = reg(b), q = newV(), p = newV();
      put(mR(i->op == ::Op::RemS ? DIVD : DIVDU, q, ra, rb));
      put(mR(MULLD, p, q, rb));
      put(mR(SUBF, v(i), p, ra));
      break;
    }
    case ::Op::And:
      if (isC(a)) std::swap(a, b);
      if (isC(b) && fitsU16(b->imm)) put(mI(ANDI, v(i), reg(a), b->imm));
      else rr(AND, i, a, b);
      break;
    case ::Op::Or: rr(OR, i, a, b); break;
    case ::Op::Xor: rr(XOR, i, a, b); break;
    case ::Op::Shl: case ::Op::ShrL: case ::Op::ShrA: {
      int k = (int)i->op - (int)::Op::Shl;
      if (isC(b)) {
        u32 s = (u32)(b->imm & 63);
        if (!s) put(mMV(v(i), reg(a)));
        else put(mI((u16)(SLDI + k), v(i), reg(a), s));
      } else {
        // shift amounts are taken modulo 64 like on the other targets
        u32 ra = reg(a), rb = reg(b), t = newV();
        put(mI(ANDI, t, rb, 63));
        put(mR((u16)(SLD + k), v(i), ra, t));
      }
      break;
    }
    case ::Op::Neg: put(mI(NEG, v(i), reg(a), 0)); break;
    case ::Op::Not: { u32 ra = reg(a); put(mR(NOR, v(i), ra, ra)); break; }
    case ::Op::Eq: case ::Op::Ne: case ::Op::LtS: case ::Op::LeS: case ::Op::LtU: case ::Op::LeU:
      if (!folded[i->id]) {
        u32 bit;
        bool tr, uns;
        cond(i->op, bit, tr, uns);
        cmp(a, b, uns);
        MInst m = mP(SETCR);
        m.nd = 1;
        m.r[0] = v(i);
        m.imm = bit | (tr ? 0 : 0x10);
        put(m);
      }
      break;
    case ::Op::SExt:
      put(mI(i->imm == 8 ? EXTSB : i->imm == 16 ? EXTSH : EXTSW, v(i), reg(a), 0));
      break;
    case ::Op::ZExt: put(mI(CLRLDI, v(i), reg(a), 64 - i->imm)); break;
    case ::Op::Load: load(i); break;
    case ::Op::Store: store(i); break;
    case ::Op::Call: call(i); break;
    case ::Op::Syscall: syscall(i); break;
    case ::Op::Br: { MInst j = mP(P_J); j.sym = i->tgt[0]->id; put(j); break; }
    case ::Op::CondBr: branch(i); break;
    case ::Op::Ret: {
      MInst r = mP(P_RET);
      if (a) { copyTo(R3, a); r.aux = 1; }
      put(r);
      break;
    }
    default: fatal("floating point is not implemented for this target yet");
    }
  }

  void entry() override {
    MInst e = mP(P_ENTRY);
    e.aux = f.nparams < 8 ? f.nparams : 8;
    put(e);
  }
};

void PPC64::isel(IRModule& m, IRFunc& f, MFunc& mf) {
  Sel s(m, f, mf);
  s.run();
}

} // namespace ppc
