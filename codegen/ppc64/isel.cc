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

  Vec<ArgLoc> plocs;

  bool fp(u32 r) { return isVreg(r) ? mf.vregClass(r) == RC_FP : r >= F0; }
  MInst mov(u32 d, u32 s) { MInst m = mMV(d, s); if (fp(d)) m.op = P_FMV; return m; }

  // FPRs hold singles in double format, so f32 constants use the double bits
  void fconst(u32 d, Inst* c) {
    u64 bits = (u64)c->imm;
    if (c->ty == IT_F32) {
      float fl;
      u32 u = (u32)bits;
      memcpy(&fl, &u, 4);
      double db = fl;
      memcpy(&bits, &db, 8);
    }
    u32 t = newV();
    li(cb->insts, t, (i64)bits);
    put(mI(MTVSRD, d, t, 0));
  }

  u32 reg(Inst* i) {
    switch (i->op) {
    case ::Op::Const: {
      if (isFloatTy(i->ty)) { u32 d = newV(RC_FP); fconst(d, i); return d; }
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
    if (isC(a) && isFloatTy(a->ty)) fconst(dst, a);
    else if (isC(a)) li(cb->insts, dst, a->imm);
    else put(mov(dst, reg(a)));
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
    u16 op = isFloatTy(i->ty) ? (u16)(i->size == 4 ? LFS : LFD) : ops[i->sign][k];
    MInst m = mI(op, v(i), 0, 0);
    addrMode(i->args[0], m, 1);
    put(m);
    if (!isFloatTy(i->ty) && i->sign && k == 0) put(mI(EXTSB, v(i), v(i), 0));
  }

  void store(Inst* i) {
    static const u16 ops[4] = {STB, STH, STW, STD};
    u32 k = i->size == 1 ? 0 : i->size == 2 ? 1 : i->size == 4 ? 2 : 3;
    bool f = isFloatTy(i->args[1]->ty);
    MInst m = mS(f ? (u16)(i->size == 4 ? STFS : STFD) : ops[k], 0, 0, 0);
    m.r[1] = reg(i->args[1]);
    addrMode(i->args[0], m, 0);
    put(m);
  }

  // ELFv2: argument k owns parameter save area doubleword k and, if an
  // integer, r3+k; floats take the next of f1-f13 and skip their GPR
  static bool locs(const Vec<u8>& tys, Vec<ArgLoc>& out) {
    u32 kf = 0;
    bool stack = false;
    for (u32 k = 0; k < tys.n; k++) {
      ArgLoc l{false, 0, 32 + 8 * (i64)k};
      if (isFloatTy(tys[k]) ? kf < 13 : k < 8) l.reg = isFloatTy(tys[k]) ? F1 + kf++ : R3 + k;
      else l.stack = stack = true;
      out.push(l);
    }
    return stack;
  }
  static u32 argBit(u32 r) { return r >= F1 ? 1u << (8 + r - F1) : 1u << (r - R3); }

  void call(Inst* i) {
    Vec<u32> av;
    Vec<u8> tys;
    for (Inst* a : i->args) { av.push(reg(a)); tys.push(a->ty); }
    Vec<ArgLoc> al;
    // a parameter save area covering all arguments once any is on the stack
    if (locs(tys, al) && 8 * av.n > mf.outArgs) mf.outArgs = 8 * av.n;
    MInst c = mP(P_CALL);
    for (u32 k = 0; k < av.n; k++)
      if (al[k].stack) put(mS(fp(av[k]) ? STFD : STD, R1, av[k], al[k].off));
    for (u32 k = 0; k < av.n; k++)
      if (!al[k].stack) { put(mov(al[k].reg, av[k])); c.aux |= argBit(al[k].reg); }
    c.sym = (u32)i->imm;
    put(c);
    mf.hasCalls = true;
    if (i->ty != IT_VOID && i->users.n) put(mov(v(i), isFloatTy(i->ty) ? F1 : R3));
  }

  void fop(Inst* i) {
    Inst* a = i->args[0];
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    u32 single = a->ty == IT_F32;
    switch (i->op) {
    case ::Op::FAdd: case ::Op::FSub: case ::Op::FMul: case ::Op::FDiv: {
      static const u16 ops[] = {FADD, FSUB, FMUL, FDIV};
      u32 ra = reg(a), rb = reg(b);
      MInst m = mR(ops[(int)i->op - (int)::Op::FAdd], v(i), ra, rb);
      m.imm = single;
      put(m);
      break;
    }
    case ::Op::FNeg: put(mI(FNEG, v(i), reg(a), 0)); break;
    case ::Op::FEq: case ::Op::FNe: case ::Op::FLt: case ::Op::FLe: {
      MInst c = mP(FCMPU);
      c.nu = 2;
      c.r[0] = reg(a);
      c.r[1] = reg(b);
      put(c);
      // unordered leaves LT, GT and EQ clear; a <= b ors LT into EQ first
      MInst s = mP(SETCR);
      s.nd = 1;
      s.r[0] = v(i);
      s.imm = i->op == ::Op::FLt ? CR_LT : i->op == ::Op::FNe ? (CR_EQ | 0x10)
            : i->op == ::Op::FLe ? (CR_EQ | 0x20) : CR_EQ;
      put(s);
      break;
    }
    case ::Op::IToF: {
      u32 t = newV(RC_FP);
      put(mI(MTVSRD, t, reg(a), 0));
      put(mI(FCFID, v(i), t, (i->ty == IT_F32) | (i->sign ? 0 : 2)));
      break;
    }
    case ::Op::FToI: {
      u32 t = newV(RC_FP);
      put(mI(FCTIDZ, t, reg(a), i->sign ? 0 : 2));
      put(mI(MFVSRD, v(i), t, 0));
      break;
    }
    // singles already are in double format
    case ::Op::FConv:
      if (i->ty == IT_F32) put(mI(FRSP, v(i), reg(a), 0));
      else put(mov(v(i), reg(a)));
      break;
    default: fatal("internal: bad float operation");
    }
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
    case ::Op::Arg: {
      ArgLoc& l = plocs[i->imm];
      if (!l.stack) put(mov(v(i), l.reg));
      else { MInst m = mI(isFloatTy(i->ty) ? LFD : LD, v(i), R1, l.off); m.flags = MF_INARG; put(m); }
      break;
    }
    case ::Op::FAdd: case ::Op::FSub: case ::Op::FMul: case ::Op::FDiv: case ::Op::FNeg:
    case ::Op::FEq: case ::Op::FNe: case ::Op::FLt: case ::Op::FLe:
    case ::Op::IToF: case ::Op::FToI: case ::Op::FConv:
      fop(i);
      break;
    case ::Op::Phi: put(mov(v(i), tmp(i))); break;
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
      if (a && isFloatTy(a->ty)) { copyTo(F1, a); r.aux = 2; }
      else if (a) { copyTo(R3, a); r.aux = 1; }
      put(r);
      break;
    }
    }
  }

  void entry() override {
    MInst e = mP(P_ENTRY);
    locs(f.paramTy, plocs);
    for (ArgLoc& l : plocs)
      if (!l.stack) e.aux |= argBit(l.reg);
    put(e);
  }
};

void PPC64::isel(IRModule& m, IRFunc& f, MFunc& mf) {
  Sel s(m, f, mf);
  s.run();
}

} // namespace ppc
