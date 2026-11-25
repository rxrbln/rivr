// rivr - AArch64 instruction selection
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "arm64.h"
#include "codegen/isel.h"

namespace a64 {

void li(Vec<MInst>& out, u32 rd, i64 v) {
  liGen((u64)v, [&](u16 op, u32 imm, u32 hw) {
    MInst m;
    m.op = op;
    m.nd = 1;
    m.r[0] = rd;
    m.imm = imm | hw << 16;
    if (op == MOVK) { m.nu = 1; m.r[1] = rd; }
    out.push(m);
  });
}

static bool addImm(i64 v) { return v > -4096 && v < 4096; }

struct Sel : ISel {
  Sel(IRModule& m, IRFunc& fn, MFunc& out) : ISel(m, fn, out) {}

  u32 reg(Inst* i) {
    switch (i->op) {
    case ::Op::Const: {
      if (!i->imm) return XZR;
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

  // operand positions where encoding 31 means SP must not get XZR
  u32 regN(Inst* i) {
    u32 r = reg(i);
    if (r != XZR) return r;
    u32 t = newV();
    li(cb->insts, t, 0);
    return t;
  }

  void copyTo(u32 dst, Inst* a) override {
    if (isC(a)) li(cb->insts, dst, a->imm);
    else put(mMV(dst, reg(a)));
  }

  void addSub(Inst* d, Inst* a, Inst* b, bool sub) {
    if (isC(b) && addImm(b->imm)) {
      i64 c = sub ? -b->imm : b->imm;
      put(mI(c < 0 ? SUBI : ADDI, v(d), regN(a), c < 0 ? -c : c));
      return;
    }
    if (!sub && isC(a) && addImm(a->imm)) {
      put(mI(a->imm < 0 ? SUBI : ADDI, v(d), regN(b), a->imm < 0 ? -a->imm : a->imm));
      return;
    }
    u32 ra = reg(a), rb = reg(b);
    put(mR(sub ? SUB : ADD, v(d), ra, rb));
  }

  void cmp(Inst* a, Inst* b) {
    if (isC(b) && addImm(b->imm)) {
      MInst m;
      m.op = CMPI; m.nu = 1; m.r[0] = regN(a); m.imm = b->imm;
      put(m);
      return;
    }
    MInst m;
    m.op = CMP; m.nu = 2;
    m.r[0] = reg(a);
    m.r[1] = reg(b);
    put(m);
  }

  static u8 cond(::Op op) {
    switch (op) {
    case ::Op::Eq: return EQ;
    case ::Op::Ne: return NE;
    case ::Op::LtS: return LT;
    case ::Op::LeS: return LE;
    case ::Op::LtU: return LO;
    case ::Op::LeU: return LS;
    default: fatal("internal: bad compare");
    }
  }

  void addrMode(Inst* a, MInst& m, u32 baseIdx) {
    i64 off = 0;
    if (a->op == ::Op::Add && isC(a->args[1])) { off = a->args[1]->imm; a = a->args[0]; }
    if (a->op == ::Op::Slot) {
      m.r[baseIdx] = SP;
      m.flags = MF_FRAME;
      m.sym = (u32)a->imm;
    } else {
      m.r[baseIdx] = regN(a);
    }
    m.imm = off;
  }

  void load(Inst* i) {
    static const u16 ops[2][4] = {{LDRB, LDRH, LDRW, LDRX}, {LDRSB, LDRSH, LDRSW, LDRX}};
    u32 k = i->size == 1 ? 0 : i->size == 2 ? 1 : i->size == 4 ? 2 : 3;
    MInst m = mI(ops[i->sign][k], v(i), 0, 0);
    addrMode(i->args[0], m, 1);
    put(m);
  }

  void store(Inst* i) {
    static const u16 ops[4] = {STRB, STRH, STRW, STRX};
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
    for (u32 k = 8; k < n; k++) put(mS(STRX, SP, av[k], 8 * (k - 8)));
    if (n > 8 && 8 * (n - 8) > mf.outArgs) mf.outArgs = 8 * (n - 8);
    for (u32 k = 0; k < n && k < 8; k++) put(mMV(X0 + k, av[k]));
    MInst c = mP(P_CALL);
    c.sym = (u32)i->imm;
    c.aux = n < 8 ? n : 8;
    put(c);
    mf.hasCalls = true;
    if (i->ty == IT_W && i->users.n) put(mMV(v(i), X0));
  }

  void syscall(Inst* i) {
    Vec<u32> av;
    for (Inst* a : i->args) av.push(reg(a));
    for (u32 k = 1; k < av.n; k++) put(mMV(X0 + k - 1, av[k]));
    put(mMV(X8, av[0]));
    MInst c = mP(SVC);
    c.aux = av.n - 1;
    put(c);
    if (i->users.n) put(mMV(v(i), X0));
  }

  void branch(Inst* t) {
    Inst* c = t->args[0];
    if (folded[c->id]) {
      cmp(c->args[0], c->args[1]);
      MInst b = mP(BCC);
      b.imm = cond(c->op);
      b.sym = t->tgt[0]->id;
      put(b);
    } else {
      MInst b = mP(CBNZ);
      b.nu = 1;
      b.r[0] = reg(c);
      b.sym = t->tgt[0]->id;
      put(b);
    }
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
      if (i->imm < 8) put(mMV(v(i), X0 + (u32)i->imm));
      else { MInst m = mI(LDRX, v(i), SP, 8 * (i->imm - 8)); m.flags = MF_INARG; put(m); }
      break;
    case ::Op::Phi: put(mMV(v(i), tmp(i))); break;
    case ::Op::Add: addSub(i, a, b, false); break;
    case ::Op::Sub: addSub(i, a, b, true); break;
    case ::Op::Mul: case ::Op::DivS: case ::Op::DivU: case ::Op::And: case ::Op::Or: case ::Op::Xor: {
      u16 op = i->op == ::Op::Mul ? MUL : i->op == ::Op::DivS ? SDIV : i->op == ::Op::DivU ? UDIV
             : i->op == ::Op::And ? AND : i->op == ::Op::Or ? ORR : EOR;
      u32 ra = reg(a), rb = reg(b);
      put(mR(op, v(i), ra, rb));
      break;
    }
    case ::Op::RemS: case ::Op::RemU: {
      u32 ra = reg(a), rb = reg(b), q = newV(), p = newV();
      put(mR(i->op == ::Op::RemS ? SDIV : UDIV, q, ra, rb));
      put(mR(MUL, p, q, rb));
      put(mR(SUB, v(i), ra, p));
      break;
    }
    case ::Op::Shl: case ::Op::ShrL: case ::Op::ShrA: {
      if (isC(b)) {
        u32 s = (u32)(b->imm & 63);
        if (i->op == ::Op::Shl) put(mI(UBFM, v(i), reg(a), ((64 - s) & 63) | (63 - s) << 8));
        else put(mI(i->op == ::Op::ShrL ? UBFM : SBFM, v(i), reg(a), s | 63 << 8));
      } else {
        u32 ra = reg(a), rb = reg(b);
        put(mR(i->op == ::Op::Shl ? LSLV : i->op == ::Op::ShrL ? LSRV : ASRV, v(i), ra, rb));
      }
      break;
    }
    case ::Op::Neg: put(mR(SUB, v(i), XZR, reg(a))); break;
    case ::Op::Not: put(mR(ORN, v(i), XZR, reg(a))); break;
    case ::Op::Eq: case ::Op::Ne: case ::Op::LtS: case ::Op::LeS: case ::Op::LtU: case ::Op::LeU:
      if (!folded[i->id]) {
        cmp(a, b);
        MInst m = mP(CSET);
        m.nd = 1;
        m.r[0] = v(i);
        m.imm = cond(i->op);
        put(m);
      }
      break;
    case ::Op::SExt: put(mI(SBFM, v(i), reg(a), (i->imm - 1) << 8)); break;
    case ::Op::ZExt: put(mI(UBFM, v(i), reg(a), (i->imm - 1) << 8)); break;
    case ::Op::Load: load(i); break;
    case ::Op::Store: store(i); break;
    case ::Op::Call: call(i); break;
    case ::Op::Syscall: syscall(i); break;
    case ::Op::Br: { MInst j = mP(P_J); j.sym = i->tgt[0]->id; put(j); break; }
    case ::Op::CondBr: branch(i); break;
    case ::Op::Ret: {
      MInst r = mP(P_RET);
      if (a) { copyTo(X0, a); r.aux = 1; }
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

void ARM64::isel(IRModule& m, IRFunc& f, MFunc& mf) {
  Sel s(m, f, mf);
  s.run();
}

} // namespace a64
