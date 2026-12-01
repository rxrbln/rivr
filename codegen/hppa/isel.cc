// rivr - PA-RISC instruction selection
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "hppa.h"
#include "codegen/isel.h"

namespace hppa {

static bool fits14(i64 v) { return v >= -8192 && v <= 8191; }
static bool fits11(i64 v) { return v >= -1024 && v <= 1023; }
static bool fits5(i64 v) { return v >= -16 && v <= 15; }

// the argument and result registers of the aux masks: bits 0-7 these, 8-15 fr4-fr11
static const u32 intRegs[8] = {26, 25, 24, 23, RET0, RET1, R22, R21};
// result k of a class: r28, r29, then the argument registers downwards
static const u32 retInt[8] = {RET0, RET1, 26, 25, 24, 23, R22, R21};

static u32 maskBit(u32 r) {
  if (r >= F0) return 1u << (8 + r - FR4);
  for (u32 k = 0; k < 8; k++)
    if (intRegs[k] == r) return 1u << k;
  fatal("internal: r%u is no argument register", r);
}

struct Sel : ISel {
  Sel(IRModule& m, IRFunc& fn, MFunc& out) : ISel(m, fn, out) {}

  u32 count = 0;  // the register of the counted loops (CountSet, CountBr)
  u32 counter() { if (!count) count = newV(); return count; }

  bool fp(u32 r) { return isVreg(r) ? mf.vregClass(r) == RC_FP : r >= F0; }
  MInst mov(u32 d, u32 s) { MInst m = mMV(d, s); if (fp(d)) m.op = P_FMV; return m; }
  void li(u32 d, i64 v) { MInst m = mI(LI, d, 0, (i32)v); m.nu = 0; put(m); }

  // moves between the register files go through the frame marker's
  // scratch doubleword at -16(sp), as GCC's (5-bit float displacements)
  MInst atSlot(MInst m, i64 off) { m.imm = SCRATCH + off; return m; }

  // constant pool entry in read-only data, deduplicated by width and bits
  Vec<std::pair<u64, u32>> pool;
  u32 poolEntry(u64 bits, u32 size) {
    for (auto& p : pool)
      if (p.first == bits && M.globals[p.second].data.n == size) return p.second;
    Global& g = M.globals.add();
    char nm[32];
    snprintf(nm, sizeof nm, ".Lfp%u", M.globals.n - 1);
    g.name = strtab.intern(nm);
    g.align = size;
    for (u32 k = 0; k < size; k++) g.data.push((u8)(bits >> (8 * (size - 1 - k))));
    pool.push(std::make_pair(bits, M.globals.n - 1));
    return M.globals.n - 1;
  }
  void la(u32 d, u32 sym, bool func = false) {
    MInst m;
    m.op = func ? P_LAF : P_LA; m.nd = 1; m.r[0] = d; m.sym = sym;
    put(m);
  }
  void fconst(u32 d, u64 bits, bool single) {
    u32 t = newV();
    la(t, poolEntry(bits, single ? 4 : 8));
    put(mI(single ? FLDW : FLDD, d, t, 0));
  }

  u32 reg(Inst* i) {
    switch (i->op) {
    case ::Op::Const: {
      if (isFloatTy(i->ty)) { u32 d = newV(RC_FP); fconst(d, (u64)i->imm, i->ty == IT_F32); return d; }
      if (!(i32)i->imm) return R0;
      u32 t = newV();
      li(t, i->imm);
      return t;
    }
    case ::Op::Slot: {
      u32 t = newV();
      MInst m = mI(LDO, t, SP, 0);
      m.flags = MF_FRAME;
      m.sym = (u32)i->imm;
      put(m);
      return t;
    }
    case ::Op::Global: case ::Op::Func: {
      u32 t = newV();
      la(t, (u32)i->imm, i->op == ::Op::Func);
      return t;
    }
    default: return v(i);
    }
  }

  void copyTo(u32 dst, Inst* a) override {
    if (isC(a) && isFloatTy(a->ty)) fconst(dst, (u64)a->imm, a->ty == IT_F32);
    else if (isC(a)) li(dst, a->imm);
    else put(mov(dst, reg(a)));
  }

  void rr(u16 op, Inst* d, Inst* a, Inst* b) {
    u32 ra = reg(a), rb = reg(b);
    put(mR(op, v(d), ra, rb));
  }

  static Cond cond(::Op op) {
    switch (op) {
    case ::Op::Eq: return C_EQ;
    case ::Op::Ne: return C_NE;
    case ::Op::LtS: return C_LT;
    case ::Op::LeS: return C_LE;
    case ::Op::LtU: return C_LTU;
    case ::Op::LeU: return C_LEU;
    default: fatal("internal: bad compare");
    }
  }
  static u32 fcond(::Op op) {
    return op == ::Op::FEq ? FC_EQ : op == ::Op::FNe ? FC_NE : op == ::Op::FLt ? FC_LT : FC_LE;
  }

  bool dispOk(i64 d) override { return fits14(d); }
  // indexed loads (ldwx, flddx) unscaled or scaled by the size (,s); float
  // stores only, PA-RISC 1.1 has no indexed integer stores
  bool intStore = false;
  u32 indexShifts(u32 size) override {
    if (intStore) return 0;
    u32 s = size == 8 ? 3 : size == 4 ? 2 : size == 2 ? 1 : 0;
    return 1u | 1u << s;
  }

  void addrMode(Inst* a, MInst& m, u32 baseIdx, u32 size) {
    Addr r = address(a, size);
    if (r.index) {
      m.r[baseIdx] = reg(r.base);
      u32 x = m.nd + m.nu++;
      m.r[x] = reg(r.index);
      m.base = (u8)baseIdx;
      m.index = (u8)x;
      m.shift = (u8)r.shift;
      return;
    }
    if (r.slot >= 0) {
      m.r[baseIdx] = SP;
      m.flags = MF_FRAME;
      m.sym = (u32)r.slot;
    } else if (r.base->op == ::Op::Global) {
      // a global plus a displacement: ldil into r1 and the access at R'
      m.r[baseIdx] = R0;
      m.flags = MF_DATA;
      m.sym = (u32)r.base->imm;
    } else {
      m.r[baseIdx] = reg(r.base);
    }
    m.imm = r.disp;
  }

  // the increment p + c (c in 5 bits) after access m at address p in its
  // block, not yet taken: the access computes it (post-modify, ,ma)
  Inst* postInc(Inst* p, Inst* m) {
    if (p->op == ::Op::Const || p->op == ::Op::Slot || p->op == ::Op::Global || p->op == ::Op::Func) return nullptr;
    for (Inst* u : p->users) {
      if (u->op != ::Op::Add || u->bb != m->bb || folded[u->id] || onlyAddresses(u)) continue;
      Inst* c = u->args[0] == p ? u->args[1] : u->args[1] == p ? u->args[0] : nullptr;
      if (!c || !isC(c) || !fits5(c->imm)) continue;
      // the last access at p before u increments it
      bool after = false, seen = false, later = false;
      for (Inst* x : m->bb->insts) {
        if (x == m) seen = true;
        else if (x == u) { after = seen; break; }
        else if (seen && !x->dead && (x->op == ::Op::Load || x->op == ::Op::Store) && x->args[0] == p) later = true;
      }
      if (after && !later) return u;
    }
    return nullptr;
  }
  // an access at p updating p's increment u: from a copy of p
  void postAccess(MInst& m, Inst* p, Inst* u, bool store) {
    u32 nb = v(u);
    put(mov(nb, reg(p)));
    folded[u->id] = 2;
    Inst* c = u->args[0] == p ? u->args[1] : u->args[0];
    m.imm = c->imm;
    m.aux = 1;
    if (store) { m.nd = 1; m.nu = 2; m.r[2] = m.r[1]; m.r[1] = nb; m.r[0] = nb; return; }
    m.nd = 2; m.nu = 1; m.r[1] = nb; m.r[2] = nb;
  }

  void load(Inst* i) {
    static const u16 ops[3] = {LDB, LDH, LDW};
    bool f = isFloatTy(i->ty);
    u16 op = f ? (u16)(i->size == 4 ? FLDW : FLDD) : ops[i->size == 1 ? 0 : i->size == 2 ? 1 : 2];
    MInst m = mI(op, v(i), 0, 0);
    if (Inst* u = postInc(i->args[0], i)) postAccess(m, i->args[0], u, false);
    else addrMode(i->args[0], m, 1, i->size);
    put(m);
    if (!f && i->sign && i->size < 4) put(mI(EXTRS, v(i), v(i), 31 | (8 * i->size) << 8));
  }

  void store(Inst* i) {
    static const u16 ops[3] = {STB, STH, STW};
    bool f = isFloatTy(i->args[1]->ty);
    MInst m = mS(f ? (u16)(i->size == 4 ? FSTW : FSTD) : ops[i->size == 1 ? 0 : i->size == 2 ? 1 : 2], 0, 0, 0);
    m.r[1] = reg(i->args[1]);
    intStore = !f;
    if (Inst* u = postInc(i->args[0], i)) postAccess(m, i->args[0], u, true);
    else addrMode(i->args[0], m, 0, i->size);
    intStore = false;
    put(m);
  }

  // argument words 0-3 in r26..r23 (4: the result address in r28),
  // floats in fr4..fr7; results r28, r29, then r26 down, fr4 and up
  static u32 argReg(const ArgLoc& l) { return l.fp ? FR4 + l.reg : l.reg < NARG ? 26 - l.reg : (u32)RET0; }
  static u32 retReg(const ArgLoc& l) { return l.fp ? FR4 + l.reg : retInt[l.reg]; }
  static u16 stOp(u8 ty) { return ty == IT_F32 ? FSTW : ty == IT_F64 ? FSTD : STW; }
  static u16 ldOp(u8 ty) { return ty == IT_F32 ? FLDW : ty == IT_F64 ? FLDD : LDW; }

  // stack arguments at their (negative) offsets from the caller's sp
  void call(Inst* i) {
    const CallSig& g = callSig(i);
    u32 first = i->op == ::Op::CallInd ? 1 : 0, tgt = first ? reg(i->args[0]) : 0;
    Vec<u32> av;
    for (u32 k = first; k < i->args.n; k++) av.push(reg(i->args[k]));
    const Vec<ArgLoc>& al = g.locs;
    if (g.argStack > mf.outArgs) mf.outArgs = g.argStack;
    MInst c = mP(first ? P_CALLR : P_CALL);
    for (u32 k = 0; k < av.n; k++)
      if (al[k].stack) put(mS(stOp(i->args[k + first]->ty), SP, av[k], al[k].off));
    for (u32 k = 0; k < av.n; k++)
      if (!al[k].stack) { put(mov(argReg(al[k]), av[k])); c.aux |= maskBit(argReg(al[k])); }
    if (first) put(mMV(R22, tgt));
    else c.sym = (u32)i->imm;
    put(c);
    mf.hasCalls = true;
    if (i->ty != IT_VOID && i->users.n) put(mov(v(i), retReg(g.rets[0])));
  }

  // the other word of the same product later in the block (legalized
  // 64-bit products), which the same xmpyu gives
  Inst* otherWord(Inst* i) {
    ::Op o = i->op == ::Op::Mul ? ::Op::MulHU : ::Op::Mul;
    bool after = false;
    for (Inst* x : i->bb->insts) {
      if (x == i) { after = true; continue; }
      if (!after || x->dead || x->op != o || folded[x->id]) continue;
      if ((x->args[0] == i->args[0] && x->args[1] == i->args[1]) || (x->args[0] == i->args[1] && x->args[1] == i->args[0])) return x;
    }
    return nullptr;
  }
  // the 64-bit product of a and b by xmpyu in the float unit, through
  // memory: the low word (Mul), the high one (MulHU), or both
  void mul(Inst* i) {
    u32 ra = reg(i->args[0]), rb = reg(i->args[1]), t = newV(RC_FP), p = newV(RC_FP);
    Inst* o = otherWord(i);
    put(atSlot(mS(STW, SP, ra, 0), 0));
    put(atSlot(mS(STW, SP, rb, 0), 4));
    put(atSlot(mI(FLDD, t, SP, 0), 0));
    put(mI(XMPYU, p, t, 0));
    put(atSlot(mS(FSTD, SP, p, 0), 0));
    put(atSlot(mI(LDW, v(i), SP, 0), i->op == ::Op::MulHU ? 0 : 4));
    if (!o) return;
    put(atSlot(mI(LDW, v(o), SP, 0), o->op == ::Op::MulHU ? 0 : 4));
    folded[o->id] = 2;
  }

  void fop(Inst* i) {
    Inst* a = i->args[0];
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    u32 dbl = a->ty == IT_F64;
    switch (i->op) {
    case ::Op::FAdd: case ::Op::FSub: case ::Op::FMul: case ::Op::FDiv: {
      static const u16 ops[] = {FADD, FSUB, FMPY, FDIV};
      u32 ra = reg(a), rb = reg(b);
      MInst m = mR(ops[(int)i->op - (int)::Op::FAdd], v(i), ra, rb);
      m.imm = dbl;
      put(m);
      break;
    }
    // PA 1.1 has no fneg: a product with -1 flips the sign of zeros too
    case ::Op::FNeg: {
      u32 ra = reg(a), m1 = newV(RC_FP);
      fconst(m1, dbl ? 0xbff0000000000000ull : 0xbf800000ull, !dbl);
      MInst m = mR(FMPY, v(i), ra, m1);
      m.imm = dbl;
      put(m);
      break;
    }
    case ::Op::FAbs: put(mI(FABS, v(i), reg(a), dbl)); break;
    case ::Op::FSqrt: put(mI(FSQRT, v(i), reg(a), dbl)); break;
    case ::Op::FEq: case ::Op::FNe: case ::Op::FLt: case ::Op::FLe: {
      MInst m = mR(FSET, v(i), reg(a), reg(b));
      m.aux = fcond(i->op);
      m.imm = dbl;
      put(m);
      break;
    }
    // a signed word converts from fr.L, an unsigned one as the doubleword 0:x
    case ::Op::IToF: {
      u32 x = reg(a), t = newV(RC_FP), df = i->ty == IT_F64;
      if (i->sign) {
        put(atSlot(mS(STW, SP, x, 0), 0));
        put(atSlot(mI(FLDW, t, SP, 0), 0));
        put(mI(FCNV, v(i), t, 1 | df << 6));
      } else {
        put(atSlot(mS(STW, SP, R0, 0), 0));
        put(atSlot(mS(STW, SP, x, 0), 4));
        put(atSlot(mI(FLDD, t, SP, 0), 0));
        put(mI(FCNV, v(i), t, 1 | 1 << 4 | df << 6));
      }
      break;
    }
    // signed only, unsigned word conversions are runtime helpers
    case ::Op::FToI: {
      u32 t = newV(RC_FP);
      put(mI(FCNV, t, reg(a), 3 | dbl << 4));
      put(atSlot(mS(FSTW, SP, t, 0), 0));
      put(atSlot(mI(LDW, v(i), SP, 0), 0));
      break;
    }
    case ::Op::FConv: put(mI(FCNV, v(i), reg(a), dbl << 4 | (i->ty == IT_F64) << 6)); break;
    default: fatal("internal: bad float operation");
    }
  }

  // number in r20, arguments in r26..r21, the result in r28
  void syscall(Inst* i) {
    Vec<u32> av;
    for (Inst* a : i->args) av.push(reg(a));
    for (u32 k = 1; k < av.n; k++) put(mMV(26 - (k - 1), av[k]));
    put(mMV(R20, av[0]));
    MInst c = mP(P_SC);
    c.aux = av.n - 1;
    put(c);
    if (i->users.n) put(mMV(v(i), RET0));
  }

  bool foldsBranch(Inst* c) override { return isCmp(c->op) || isFCmp(c->op); }
  // selects nullify by cmpiclr: compares with an 11-bit constant
  bool foldsSelect(Inst* c) override {
    return isCmp(c->op) && ((isC(c->args[1]) && fits11((i32)c->args[1]->imm)) || (isC(c->args[0]) && fits11((i32)c->args[0]->imm)));
  }
  void select(Inst* i) {
    Inst* c = i->args[0];
    u32 rx = reg(i->args[1]), ry = reg(i->args[2]);
    MInst m;
    m.op = SEL; m.nd = 1; m.nu = 3; m.r[0] = v(i); m.r[1] = rx; m.r[2] = ry;
    if (folded[c->id]) {
      Inst* a = c->args[0], *b = c->args[1];
      Cond k = cond(c->op);
      if (isC(a)) { std::swap(a, b); k = commute(k); }
      m.r[3] = reg(a);
      m.imm = (i32)b->imm;
      m.aux = k;
    } else {
      m.r[3] = reg(c);
      m.aux = C_NE;
    }
    put(m);
  }

  static Cond commute(Cond c) {
    static const Cond t[] = {C_EQ, C_NE, C_GT, C_LE, C_GE, C_LT, C_GTU, C_LEU, C_GEU, C_LTU};
    return t[c];
  }
  // a cond b with a register a: by r0, a 5-bit immediate or a register
  void cmpBranch(Inst* a, Inst* b, Cond c, u32 blk) {
    if (isC(a) && !isC(b)) { std::swap(a, b); c = commute(c); }
    u32 ra = reg(a);
    MInst m;
    m.sym = blk;
    m.aux = c;
    if (isC(b) && (i32)b->imm && fits5((i32)b->imm)) {
      m.op = CMPIB; m.nu = 1; m.r[0] = ra; m.imm = (i32)b->imm;
    } else {
      m.op = CMPB; m.nu = 2; m.r[0] = ra; m.r[1] = reg(b);
    }
    put(m);
  }

  void branch(Inst* t) {
    Inst* c = t->args[0];
    u32 tb = t->tgt[0]->id;
    if (folded[c->id] && isFCmp(c->op)) {
      MInst m = mP(FBR);
      m.nu = 2;
      m.r[0] = reg(c->args[0]);
      m.r[1] = reg(c->args[1]);
      m.aux = fcond(c->op);
      m.imm = c->args[0]->ty == IT_F64;
      m.sym = tb;
      put(m);
    } else if (folded[c->id]) {
      cmpBranch(c->args[0], c->args[1], cond(c->op), tb);
    } else {
      MInst m;
      m.op = CMPB; m.nu = 2; m.r[0] = reg(c); m.r[1] = R0; m.aux = C_NE; m.sym = tb;
      put(m);
    }
    MInst j = mP(P_J);
    j.sym = t->tgt[1]->id;
    put(j);
  }

  // the table's address PC-relative, its entries the targets' offsets from it
  void jumpTable(Inst* i) {
    u32 t = newV(), a = newV(), e = newV(), q = newV();
    MInst l = mP(P_LAB);
    l.nd = 1;
    l.r[0] = t;
    l.sym = table(i->bb);
    put(l);
    put(mR(SH2ADD, a, reg(i->args[0]), t));
    put(mI(LDW, e, a, 0));
    put(mR(ADD, q, t, e));
    MInst j = mP(P_JR);
    j.nu = 1;
    j.r[0] = q;
    put(j);
  }

  // x << 1..3 used only by the sum
  Inst* shAdd(Inst* x, u32& n) {
    if (x->op != ::Op::Shl || !isC(x->args[1]) || x->args[1]->imm < 1 || x->args[1]->imm > 3 || realUsers(x) != 1) return nullptr;
    n = (u32)x->args[1]->imm;
    return x->args[0];
  }

  // the field of ones in mask m: lsb position and length, false if none
  static bool field(u32 m, u32& lsb, u32& len) {
    if (!m) return false;
    lsb = 0;
    while (!(m >> lsb & 1)) lsb++;
    u64 f = (u64)m >> lsb;
    if (f & (f + 1)) return false;
    len = 0;
    while (f >> len & 1) len++;
    return true;
  }
  static i64 fieldImm(u32 lsb, u32 len) { return (i64)(31 - lsb) | (i64)len << 8; }

  void inst(Inst* i) override {
    Inst* a = i->args.n > 0 ? i->args[0] : nullptr;
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    switch (i->op) {
    case ::Op::Const: case ::Op::Slot: case ::Op::Global: case ::Op::Func: break;
    case ::Op::Arg: {
      // split 64-bit parameters: aux 1 is the low, 2 the high word
      const ArgLoc& l = paramLoc(i);
      if (!l.stack) { put(mov(v(i), argReg(l))); break; }
      MInst m = mI(ldOp(i->ty), v(i), SP, l.off);
      m.flags = MF_INARG;
      put(m);
      break;
    }
    case ::Op::CallRes: put(mov(v(i), retReg(callSig(i->args[0]).rets[(u32)i->imm]))); break;
    case ::Op::FAdd: case ::Op::FSub: case ::Op::FMul: case ::Op::FDiv: case ::Op::FNeg:
    case ::Op::FSqrt: case ::Op::FAbs:
    case ::Op::FEq: case ::Op::FNe: case ::Op::FLt: case ::Op::FLe:
    case ::Op::IToF: case ::Op::FToI: case ::Op::FConv:
      if (folded[i->id]) break;
      fop(i);
      break;
    case ::Op::Phi: put(mov(v(i), tmp(i))); break;
    case ::Op::Add: {
      if (isC(a)) std::swap(a, b);
      if (isC(b) && fits14((i32)b->imm)) { put(mI(LDO, v(i), reg(a), (i32)b->imm)); break; }
      u32 n = 0;
      if (Inst* x = shAdd(a, n)) { u32 rx = reg(x), rb = reg(b); put(mR((u16)(SH1ADD + n - 1), v(i), rx, rb)); break; }
      if (Inst* x = shAdd(b, n)) { u32 rx = reg(x), ra = reg(a); put(mR((u16)(SH1ADD + n - 1), v(i), rx, ra)); break; }
      rr(ADD, i, a, b);
      break;
    }
    case ::Op::Sub:
      if (isC(b) && fits14(-(i64)(i32)b->imm)) put(mI(LDO, v(i), reg(a), -(i64)(i32)b->imm));
      else if (isC(a) && fits11((i32)a->imm)) put(mI(SUBI, v(i), reg(b), (i32)a->imm));
      else rr(SUB, i, a, b);
      break;
    // only in the target's helpers: the divide step sequences on r26, r25
    case ::Op::DivS: case ::Op::DivU: case ::Op::RemS: case ::Op::RemU: {
      u32 ra = reg(a), rb = reg(b);
      put(mMV(R26, ra));
      put(mMV(25, rb));
      put(mP((u16)(DIVS + ((int)i->op - (int)::Op::DivS))));
      put(mMV(v(i), RET0));
      break;
    }
    case ::Op::Mul: case ::Op::MulHU: mul(i); break;
    case ::Op::And: {
      if (isC(a)) std::swap(a, b);
      u32 lsb, len, c = (u32)b->imm;
      if (isC(b) && field(c, lsb, len) && !lsb) put(mI(EXTRU, v(i), reg(a), fieldImm(0, len)));
      else if (isC(b) && field(~c, lsb, len)) put(mI(DEPI0, v(i), reg(a), fieldImm(lsb, len)));
      else rr(AND, i, a, b);
      break;
    }
    case ::Op::Or: {
      if (isC(a)) std::swap(a, b);
      u32 lsb, len;
      if (isC(b) && field((u32)b->imm, lsb, len)) put(mI(DEPI1, v(i), reg(a), fieldImm(lsb, len)));
      else rr(OR, i, a, b);
      break;
    }
    case ::Op::Xor: rr(XOR, i, a, b); break;
    case ::Op::Shl: case ::Op::ShrL: case ::Op::ShrA: {
      int k = (int)i->op - (int)::Op::Shl;
      if (isC(b)) {
        u32 s = (u32)b->imm & 31;
        if (!s) put(mMV(v(i), reg(a)));
        else put(mI((u16)(SHLI + k), v(i), reg(a), s));
      } else {
        rr((u16)(SHLV + k), i, a, b);
      }
      break;
    }
    case ::Op::RotL: case ::Op::RotR:
      if (isC(b)) {
        u32 s = (u32)b->imm & 31;
        if (i->op == ::Op::RotL) s = (32 - s) & 31;
        if (!s) put(mMV(v(i), reg(a)));
        else put(mI(ROTRI, v(i), reg(a), s));
      } else {
        rr(i->op == ::Op::RotL ? ROTLV : ROTRV, i, a, b);
      }
      break;
    case ::Op::Neg: put(mR(SUB, v(i), R0, reg(a))); break;
    case ::Op::Not: put(mI(SUBI, v(i), reg(a), -1)); break;
    case ::Op::Bswap: put(mI(i->imm == 16 ? BSWAP16 : BSWAP32, v(i), reg(a), 0)); break;
    case ::Op::Eq: case ::Op::Ne: case ::Op::LtS: case ::Op::LeS: case ::Op::LtU: case ::Op::LeU: {
      if (folded[i->id]) break;
      Cond c = cond(i->op);
      if (isC(a) && !isC(b)) { std::swap(a, b); c = commute(c); }
      MInst m;
      if (isC(b) && fits11((i32)b->imm)) m = mI(SETCI, v(i), reg(a), (i32)b->imm);
      else { u32 ra = reg(a), rb = reg(b); m = mR(SETC, v(i), ra, rb); }
      m.aux = c;
      put(m);
      break;
    }
    case ::Op::SExt:
      if (i->imm >= 32) put(mMV(v(i), reg(a)));
      else put(mI(EXTRS, v(i), reg(a), 31 | i->imm << 8));
      break;
    case ::Op::ZExt:
      if (i->imm >= 32) put(mMV(v(i), reg(a)));
      else put(mI(EXTRU, v(i), reg(a), 31 | i->imm << 8));
      break;
    case ::Op::Select: select(i); break;
    case ::Op::Load: load(i); break;
    case ::Op::Store: store(i); break;
    case ::Op::Call: case ::Op::CallInd: call(i); break;
    case ::Op::Syscall: syscall(i); break;
    case ::Op::Br: { MInst j = mP(P_J); j.sym = i->tgt[0]->id; put(j); break; }
    case ::Op::CondBr: branch(i); break;
    // counted loops: the decrement and its test become addib,uv in the emitter
    case ::Op::CountSet: put(mMV(counter(), reg(a))); break;
    case ::Op::CountBr: {
      put(mI(LDO, counter(), counter(), -1));
      MInst m;
      m.op = CMPIB; m.nu = 1; m.r[0] = counter(); m.imm = -1; m.aux = C_NE; m.sym = i->tgt[0]->id;
      put(m);
      MInst j = mP(P_J);
      j.sym = i->tgt[1]->id;
      put(j);
      break;
    }
    case ::Op::JumpTable: jumpTable(i); break;
    case ::Op::Ret: {
      MInst r = mP(P_RET);
      for (u32 k = 0; k < i->args.n; k++) { copyTo(retReg(f.abi.rets[k]), i->args[k]); r.aux |= maskBit(retReg(f.abi.rets[k])); }
      put(r);
      break;
    }
    default: fatal("internal: unexpected '%s' for this target", opName(i->op));
    }
  }

  void entry() override {
    MInst e = mP(P_ENTRY);
    for (ArgLoc& l : f.abi.locs)
      if (!l.stack) e.aux |= maskBit(argReg(l));
    put(e);
  }
};

void HPPA::isel(IRModule& m, IRFunc& f, MFunc& mf) {
  Sel s(m, f, mf);
  s.run();
}

} // namespace hppa
