// rivr - SuperH SH-4 instruction selection
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "sh4.h"
#include "codegen/isel.h"

namespace sh4 {

namespace {

static const MemOps memOpTable = {{{LDUB, LDUW, LDL}, {LDB, LDW, LDL}}, {STB, STW, STL}, {0, FLDS, FLDD}, {0, FSTS, FSTD}};

struct Sel : ISel {
  Sel(IRModule& m, IRFunc& fn, MFunc& out, SH4& t) : ISel(m, fn, out) {
    memOps = memOpTable;
    tgt = &t;
    spReg = SP;
    laOp = P_LA;
    tlsOp = P_TLS;
    lafOp = P_LAF;
    slotOp = ADDI;
    stLdW = LDL;
    stStW = STL;
    stLdF32 = FLDS;
    stStF32 = FSTS;
    stLdF64 = FLDD;
    stStF64 = FSTD;
  }

  Vec<u8> argDone;  // by instruction: a register parameter copied at the entry
  Vec<u32> dotQ;    // by VDot: the quad of its fipr, which its one FAdd reads

  bool fp(u32 r) { return isVreg(r) ? mf.vregClass(r) == RC_FP : isFP(r); }
  RIVR_NOINLINE MInst& putMov(VReg d, VReg s, bool single) {
    u32 rs = s.get(this), rd = d.get(this);
    return putI(fp(rd) ? (u16)P_FMV : (u16)P_MV, rd, rs, fp(rd) ? (i64)(single || isFO(rd) || isFO(rs)) : 0);
  }
  RIVR_NOINLINE void li(u32 d, i64 v) {
    MInst& m = putI(P_LI, d, 0, (i32)(u32)v);
    m.nu = 0;
  }
  RIVR_NOINLINE void fconst(u32 d, Inst* c) {
    bool single = c->ty == IT_F32;
    MInst& m = putI(P_FLI, d, 0, single ? (i64)(u32)c->imm : c->imm);
    m.nu = 0;
    m.aux = single;
  }
  void fbits(u32 d, u64 bits) {
    MInst& m = putI(P_FLI, d, 0, (i64)bits);
    m.nu = 0;
  }

  void selImm(u32 d, i64 v) override { li(d, v); }
  void selFConst(u32 d, Inst* i) override { fconst(d, i); }
  u32 frame(u32 slot, i64 off) {
    u32 t = newV();
    putI(P_MV, t, SP, 0);
    MInst& m = put2i(ADDI, t, off);
    m.flags = MF_FRAME;
    m.sym = slot;
    return t;
  }
  u32 selSlot(u32 slot) override { return frame(slot, 0); }
  // the saved doubles at multiples of 8 bytes, as va_arg of the C library has them
  u32 vaBase() override {
    u32 t = frame((u32)vaSlot, 7), mask = newV();
    li(mask, -8);
    put2(AND, t, mask);
    return t;
  }
  void selMov(u32 d, u32 s, u8 ty) override { putMov(d, s, ty == IT_F32); }

  // d = a op b in two-address form: a copy of a, then the operation; of a
  // commutative one, the operand that dies here is copied
  RIVR_NOINLINE void two(u16 op, Inst* i, Inst* a, Inst* b, bool commut, i64 imm = 0) {
    if (commut && realUsers(b) == 1 && b->bb == i->bb && (realUsers(a) > 1 || a->bb != i->bb))
      std::swap(a, b);
    u32 rb = reg(b);
    copyTo(v(i), a);
    MInst& m = put2(op, v(i), rb);
    m.imm = imm;
  }
  // clrt and addc or subc setting T for the AddC or SubC after them (kept
  // though nothing else reads them)
  RIVR_NOINLINE void carry(u16 op, Inst* i, Inst* a, Inst* b) {
    MInst& c = putP(CLRT);
    c.flags |= MF_VOL;
    two(op, i, a, b, op == ADDC);
    cb->insts.back().flags |= MF_VOL;
  }
  RIVR_NOINLINE void twoImm(u16 op, Inst* i, Inst* a, i64 imm) {
    copyTo(v(i), a);
    put2i(op, v(i), imm);
  }

  // LtC of unsigned pairs: T the borrow of a - b, by cmp/hi of the low and
  // subc of the high words (no flag holds the sign of a difference)
  RIVR_NOINLINE u32 wideCmp(Inst* c) {
    u32 t = newV(), ral = reg(c->args[0]), rbl = reg(c->args[1]), rbh = reg(c->args[3]);
    copyTo(t, c->args[2]);
    putS(CMPHI, rbl, ral);
    put2(SUBC, t, rbh).flags |= MF_VOL;
    flagsSet(c, (u8)!c->imm);
    return !c->imm;
  }
  // --- compares set T; the sense is 1 when T holds for c, 0 when !T does ---
  RIVR_NOINLINE u32 cmp(Inst* c) {
    u8 cc;
    if (flagsHold(c, cc))
      return cc;
    if (c->op == ::Op::LtC)
      return wideCmp(c);
    Inst *a = c->args[0], *b = c->args[1];
    if (isFCmp(c->op)) {
      u32 dbl = a->ty == IT_F64, ra = reg(a), rb = reg(b);
      MInst m = mC(FCMPEQ, ra, rb);
      m.imm = dbl;
      u32 sense = 1;
      switch (c->op) {
      case ::Op::FEq: break;
      case ::Op::FNe: sense = 0; break;
      case ::Op::FLt:
        m.op = FCMPGT;
        m.r[0] = rb;
        m.r[1] = ra;
        break;
      default: m.op = FCMPLE; break;
      }
      put(m);
      flagsSet(c, (u8)sense);
      return sense;
    }
    bool za = isC(a) && !a->imm, zb = isC(b) && !b->imm;
    auto one = [&](u16 op, Inst* x) {
      MInst m = mP(op);
      m.nu = 1;
      m.r[0] = reg(x);
      if (op == TST) {
        m.nu = 2;
        m.r[1] = m.r[0];
      }
      put(m);
    };
    auto both = [&](u16 op, Inst* x, Inst* y) {
      u32 rx = reg(x), ry = reg(y);
      putS(op, rx, ry);
    };
    u32 sense = 1;
    switch (c->op) {
    case ::Op::Eq:
    case ::Op::Ne: {
      sense = c->op == ::Op::Eq;
      if (za)
        std::swap(a, b), std::swap(za, zb);
      if (zb) {
        one(TST, a);
        break;
      }
      if (isC(a) && !isC(b))
        std::swap(a, b);
      if (isC(b) && fits8(b->imm)) {
        u32 _h0 = reg(a);
        MInst& m = putP(CMPEQI);
        m.nu = 1;
        m.r[0] = _h0;
        m.imm = b->imm;
        break;
      }
      both(CMPEQ, a, b);
      break;
    }
    // a < b is b > a; against zero cmp/pz and cmp/pl
    case ::Op::LtS:
      if (zb) {
        one(CMPPZ, a);
        sense = 0;
      } else if (za) {
        one(CMPPL, b);
      } else {
        both(CMPGT, b, a);
      }
      break;
    case ::Op::LeS:
      if (zb) {
        one(CMPPL, a);
        sense = 0;
      } else if (za) {
        one(CMPPZ, b);
      } else {
        both(CMPGE, b, a);
      }
      break;
    case ::Op::LtU: both(CMPHI, b, a); break;
    case ::Op::LeU: both(CMPHS, b, a); break;
    default: fatal("internal: bad compare");
    }
    flagsSet(c, (u8)sense);
    return sense;
  }
  // the condition value c into T: c when folded, else c != 0 as !T
  RIVR_NOINLINE u32 test(Inst* c) {
    u8 cc;
    if (flagsHold(c, cc))
      return cc;
    if (folded[c->id])
      return cmp(c);
    u32 r = reg(c);
    putS(TST, r, r);
    return 0;
  }
  bool foldsBranch(Inst* c) override { return isCmp(c->op) || isFCmp(c->op) || c->op == ::Op::LtC; }
  bool foldsSelect(Inst* c) override { return foldsBranch(c); }
  RIVR_NOINLINE void setT(Inst* i) {
    u32 sense = cmp(i);
    MInst& s = putP(MOVT);
    s.nd = 1;
    s.r[0] = v(i);
    s.imm = !sense;
    // the inverse of T is computed through it (negc): T holds the compare no more
    if (s.imm)
      flagsCond = nullptr;
  }

  // --- memory: @Rn, @(disp,Rn) of words, @(r0,Rn) with an index or
  // other displacements in r0 ---
  bool dispOk(i64 d) override { return d >= INT32_MIN && d <= INT32_MAX; }
  bool dataNear(i64 d, u32) override { return fits8(d); }
  RIVR_NOINLINE void addrMode(Inst* a, MInst& m, u32 bi, u32 size) {
    placeAddr(address(a, size), m, bi, size);
  }
  // mov.l @rm+, rn and mov.l rm, @-rn (fmov.s alike, doubles in two)
  RIVR_NOINLINE bool updateForm(MInst& m, Inst* i, bool store) {
    Update up = update(i);
    if (!up.u)
      return false;
    updateRegs(m, up, store);
    m.imm = up.c;
    m.aux = AUX_UPD;
    return true;
  }
  void access(MInst& m, Inst* i, u32 bi, bool) override {
    if (!updateForm(m, i, !bi))
      addrMode(i->args[0], m, bi, i->size);
  }

  // --- calls: ArgLoc.reg is the register number (r2, r4-r7, fr0-fr11) ---
  RIVR_NOINLINE static u32 argReg(const ArgLoc& l, bool single) {
    if (!l.fp)
      return l.reg;
    return single || l.single ? regOfFR(l.reg) : D0 + l.reg / 2;
  }
  static u32 argBit(const ArgLoc& l) { return l.fp ? frBit(l.reg) : 1u << l.reg; }
  // register arguments by register: a single reloaded into fr2k loads the
  // pair, before fr2k+1 takes its own
  static u32 order(const ArgLoc& l) { return l.fp ? 16 + l.reg : l.reg; }

  void abiMoveArg(const ArgLoc& l, u32 val, u8 ty, bool) override {
    bool single = ty == IT_F32;
    putMov(argReg(l, single), val, single);
  }
  void abiMoveRet(u32, const ArgLoc&, u8) override {}
  bool abiSortArgs() override { return true; }
  u32 abiArgOrder(const ArgLoc& l) override { return order(l); }

  RIVR_NOINLINE void call(Inst* i) {
    stdCall(i, P_CALL, P_CALLR);
    // the results at once: r0 first (later copies may take r0 as a
    // temporary), r1, then the floats
    const CallSig& g = callSig(i);
    Vec<Inst*> rs;
    if (i->ty != IT_VOID && realUsers(i))
      rs.push(i);
    for (Inst* u : i->users)
      if (u->op == ::Op::CallRes)
        rs.push(u);
    auto piece = [&](Inst* x) { return x == i ? 0u : (u32)x->imm; };
    msort(rs, [&](Inst* x, Inst* y) { return order(g.rets[piece(x)]) < order(g.rets[piece(y)]); });
    for (Inst* x : rs) {
      bool single = x->ty == IT_F32;
      putMov(v(x), argReg(g.rets[piece(x)], single), single);
    }
  }

  bool tailOk(Inst*) override { return true; }
  bool tailStack() override { return true; }
  void tailCall(Inst* i) override { stdTailCall(i, P_TAIL); }

  // r0 last, the copies before may take it as a temporary
  RIVR_NOINLINE void syscall(Inst* i) { stdSyscall(i, TRAPA, P_MV, R3, R0, sysRegs, countof(sysRegs), R0); }

  RIVR_NOINLINE void branch(Inst* t) {
    auto _h0 = test(t->args[0]);
    MInst& b = putP(BCC);
    b.imm = _h0;
    b.sym = t->tgt[0]->id;
    putBr(P_J, t->tgt[1]->id);
  }

  // the table holds the targets' offsets from its start
  bool dot(Inst* x) { return x->op == ::Op::VDot && x->id < dotQ.n && dotQ[x->id]; }
  void fop(Inst* i) override {
    Inst* a = i->args[0];
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    u32 dbl = a->ty == IT_F64;
    switch (i->op) {
    case ::Op::FAdd:
    case ::Op::FSub:
    case ::Op::FMul:
    case ::Op::FDiv: {
      static const u16 ops[] = {FADD, FSUB, FMUL, FDIV};
      bool commut = i->op == ::Op::FAdd || i->op == ::Op::FMul;
      if (i->op == ::Op::FAdd && (dot(a) || dot(b))) {
        if (dot(a))
          std::swap(a, b);
        if (dot(a)) {
          putI(VEXT, v(a), dotQ[a->id], 0);
          dotQ[a->id] = 0;
        }
        copyTo(v(i), a);
        put2(FADDV, v(i), dotQ[b->id]);
        break;
      }
      if (commut && realUsers(b) == 1 && b->bb == i->bb && (realUsers(a) > 1 || a->bb != i->bb))
        std::swap(a, b);
      u32 rb = reg(b);
      copyTo(v(i), a);
      MInst& m = put2(ops[(u32)i->op - (u32)::Op::FAdd], v(i), rb);
      m.imm = dbl;
      break;
    }
    // fmac fr0, frm, frn: the multiplicand that dies here goes to fr0
    case ::Op::FMA: {
      Inst *y = i->args[1], *c = i->args[2];
      if (realUsers(a) > 1 && realUsers(y) == 1)
        std::swap(a, y);
      u32 ra = reg(a), ry = reg(y);
      copyTo(v(i), c);
      putMov(D0, ra, true);
      MInst& m = putR(FMAC, v(i), v(i), D0);
      m.nu = 3;
      m.r[3] = ry;
      break;
    }
    case ::Op::FNeg:
    case ::Op::FAbs:
    case ::Op::FSqrt:
      copyTo(v(i), a);
      put2i(i->op == ::Op::FNeg ? FNEG : i->op == ::Op::FAbs ? FABS
                                                             : FSQRT,
            v(i), dbl);
      break;
    case ::Op::FEq:
    case ::Op::FNe:
    case ::Op::FLt:
    case ::Op::FLe:
      if (!folded[i->id])
        setT(i);
      break;
    // in double precision: words convert exactly (unsigned ones are
    // expand.cc's); a single is the double rounded once
    case ::Op::IToF: {
      u32 ra = reg(a), d = i->ty == IT_F64 ? v(i) : newV(RC_FP);
      putI(FLOAT, d, ra, 0);
      if (i->ty == IT_F32)
        putI(FCNVDS, v(i), d, 0);
      break;
    }
    // signed words (unsigned ones are expand.cc's), truncated in double
    // precision: a single converts exactly
    case ::Op::FToI: {
      u32 ra = reg(a);
      if (!dbl) {
        u32 t = newV(RC_FP);
        putI(FCNVSD, t, ra, 0);
        ra = t;
      }
      putI(FTRC, v(i), ra, 0);
      break;
    }
    case ::Op::FConv:
      if (i->ty == a->ty)
        putMov(v(i), reg(a), !dbl);
      else
        putI(i->ty == IT_F64 ? FCNVSD : FCNVDS, v(i), reg(a), 0);
      break;
    default: fatal("internal: bad float operation");
    }
  }

  RIVR_NOINLINE void shift(Inst* i) {
    static const u16 ri[] = {SHLI, SHRLI, SHRAI}, rr[] = {SHL, SHRL, SHRA};
    u32 k = (u32)i->op - (u32)::Op::Shl;
    Inst *a = i->args[0], *b = i->args[1];
    if (isC(b)) {
      u32 s = (u32)b->imm & 31;
      if (!s) {
        copyTo(v(i), a);
        return;
      }
      twoImm(ri[k], i, a, s);
      return;
    }
    // shld and shad take the count's sign as the direction: a count not
    // known below 32 is masked
    bool below = (b->zeroAbove && b->zeroAbove <= 5) || (b->op == ::Op::And && isC(b->args[1]) && (u64)b->args[1]->imm < 32);
    two(rr[k], i, a, b, false, below);
  }

  void inst(Inst* i) override {
    // the quads load, store, splat and take inner products only
    if (isVecTy(i->ty) && i->op != ::Op::VLoad && i->op != ::Op::VSplat)
      fatal("internal: '%s' of a vector on this target", opName(i->op));
    Inst* a = i->args.n > 0 ? i->args[0] : nullptr;
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    switch (i->op) {
    case ::Op::Const:
    case ::Op::Slot:
    case ::Op::Func:
    case ::Op::Global: break;
    case ::Op::Arg: {
      if (argDone[i->id])
        break;
      const ArgLoc& l = paramLoc(i);
      MInst& m = putI(abiStackOp(l, i->ty, true), v(i), SP, l.off);
      m.flags = MF_INARG;
      break;
    }
    case ::Op::CallRes: break;  // copied at the call
    case ::Op::Sp: putMov(v(i), SP, false); break;
    case ::Op::Bitcast: putI(isFloatTy(i->ty) ? FMOVSR : FMOVRS, v(i), reg(a), 0); break;
    case ::Op::Add:
      if (isC(a))
        std::swap(a, b);
      if (carryUser(i))
        carry(ADDC, i, a, b);
      else if (isC(b))
        twoImm(ADDI, i, a, (i32)(u32)b->imm);
      else
        two(ADD, i, a, b, true);
      break;
    case ::Op::Sub:
      if (carryUser(i))
        carry(SUBC, i, a, b);
      else if (isC(b))
        twoImm(ADDI, i, a, (i32)(u32)-b->imm);
      else
        two(SUB, i, a, b, false);
      break;
    case ::Op::AddC: two(ADDC, i, a, b, true); break;
    case ::Op::SubC: two(SUBC, i, a, b, false); break;
    case ::Op::Mul: {
      if (isC(a))
        std::swap(a, b);
      u32 c = isC(b) ? (u32)b->imm : 0;
      if (c > 1 && !(c & (c - 1))) {
        u32 s = 0;
        while ((1u << s) != c)
          s++;
        twoImm(SHLI, i, a, s);
        break;
      }
      u32 ra = reg(a), rb = reg(b);
      putR(MUL, v(i), ra, rb);
      break;
    }
    case ::Op::MulHS:
    case ::Op::MulHU: {
      u32 ra = reg(a), rb = reg(b);
      putR(i->op == ::Op::MulHS ? MULHS : MULHU, v(i), ra, rb);
      break;
    }
    case ::Op::And: {
      if (isC(a))
        std::swap(a, b);
      u32 c = isC(b) ? (u32)b->imm : 0;
      if (isC(b) && c == 0xff) {
        putI(EXTUB, v(i), reg(a), 0);
        break;
      }
      if (isC(b) && c == 0xffff) {
        putI(EXTUW, v(i), reg(a), 0);
        break;
      }
      if (isC(b) && c <= 0xff) {
        putI(ANDI, v(i), reg(a), c);
        break;
      }
      two(AND, i, a, b, true);
      break;
    }
    case ::Op::Or:
    case ::Op::Xor: {
      if (i->op == ::Op::Or) {
        Inst *hi, *lo;
        u32 k;
        bool w32;
        if (matchFunnelShift(i, hi, lo, k, w32) && hi == lo && k == 16) {
          putI(SWAPW, v(i), reg(hi), 0);
          break;
        }
      }
      if (isC(a))
        std::swap(a, b);
      bool o = i->op == ::Op::Or;
      if (isC(b) && (u32)b->imm <= 0xff) {
        putI(o ? ORI : XORI, v(i), reg(a), (u32)b->imm);
        break;
      }
      two(o ? OR : XOR, i, a, b, true);
      break;
    }
    case ::Op::Shl:
    case ::Op::ShrL:
    case ::Op::ShrA: shift(i); break;
    case ::Op::Neg: putI(NEG, v(i), reg(a), 0); break;
    case ::Op::Not: putI(NOT, v(i), reg(a), 0); break;
    // swap.b exchanges the low bytes, swap.w the halves
    case ::Op::Bswap: {
      u32 ra = reg(a);
      putI(SWAPB, v(i), ra, 0);
      if (i->imm == 16)
        putI(EXTUW, v(i), v(i), 0);
      else {
        putI(SWAPW, v(i), v(i), 0);
        putI(SWAPB, v(i), v(i), 0);
      }
      break;
    }
    case ::Op::Eq:
    case ::Op::Ne:
    case ::Op::LtS:
    case ::Op::LeS:
    case ::Op::LtU:
    case ::Op::LeU:
    case ::Op::LtC:
      if (!folded[i->id])
        setT(i);
      break;
    // a move skipped by bt or bf after the condition's compare
    case ::Op::Select: {
      bool f = isFloatTy(i->ty);
      u32 rx = reg(b), ry = reg(i->args[2]);
      u32 s = test(a);
      putRI(f ? FSEL : SEL, v(i), rx, ry, s | (i->ty == IT_F64 ? 2 : 0));
      break;
    }
    case ::Op::SExt:
    case ::Op::ZExt: {
      bool s = i->op == ::Op::SExt;
      u32 w = (u32)i->imm;
      if (w >= 32)
        copyTo(v(i), a);
      else if (w == 8)
        putI(s ? EXTSB : EXTUB, v(i), reg(a), 0);
      else if (w == 16)
        putI(s ? EXTSW : EXTUW, v(i), reg(a), 0);
      else if (s) {
        twoImm(SHLI, i, a, 32 - w);
        put2i(SHRAI, v(i), 32 - w);
      } else if (w < 8)
        putI(ANDI, v(i), reg(a), (1u << w) - 1);
      else {
        u32 m = newV(), ra = reg(a);
        li(m, (i64)((1u << w) - 1));
        putR(AND, v(i), ra, m);
      }
      break;
    }
    case ::Op::Load: stdLoad(i); break;
    case ::Op::Store: stdStore(i); break;
    case ::Op::Prefetch: {
      MInst m = mP(PREF);
      m.nu = 1;
      m.r[0] = reg(a);
      put(m);
      break;
    }
    case ::Op::VLoad: {
      MInst m = mI(VLD, v(i), 0, 0);
      if (!updateForm(m, i, false))
        addrMode(i->args[0], m, 1, i->size);
      put(m);
      break;
    }
    case ::Op::VStore: {
      MInst m = mS(VST, 0, reg(i->args[1]), 0);
      if (!updateForm(m, i, true))
        addrMode(i->args[0], m, 0, i->size);
      put(m);
      break;
    }
    case ::Op::VSplat: putI(VSPLAT, v(i), reg(a), 0); break;
    // fipr FVm, FVn puts the inner product into lane 3 of FVn: a copy of the
    // operand that dies here, read by its one FAdd onto a scalar or moved out
    case ::Op::VDot: {
      Inst* b = i->args[1];
      if (realUsers(a) > 1 && realUsers(b) == 1)
        std::swap(a, b);
      u32 q = newV(RC_VEC), rb = reg(b);
      putI(VMV, q, reg(a), 0);
      putR(FIPR, q, q, rb);
      Inst* u = nullptr;
      for (Inst* x : i->users)
        if (x->op != ::Op::DbgValue)
          u = x;
      if (realUsers(i) == 1 && u->op == ::Op::FAdd && u->bb == i->bb) {
        dotQ[i->id] = q;
        break;
      }
      putI(VEXT, v(i), q, 0);
      break;
    }
    case ::Op::Call:
    case ::Op::CallInd: call(i); break;
    case ::Op::Syscall: syscall(i); break;
    case ::Op::AtomicRmw:
    case ::Op::AtomicCmpXchg: stdAtomic(i, {ATOMIC_RMW, ATOMIC_CAS, R4, R4 + 1, R4 + 1, R4 + 2, R2}); break;
    case ::Op::Br: {
      putBr(P_J, i->tgt[0]->id);
      break;
    }
    case ::Op::CondBr: branch(i); break;
    case ::Op::JumpTable: stdJumpTable(i, {P_LAB, LDL, ADD, P_JR, SHLI, 0, 0, JT_IDX | JT_2ADDR_SHL}); break;
    case ::Op::Ret: {
      // the floats first, r0 last: loading another may take r0
      MInst r = mP(P_RET);
      Vec<u32> ks;
      for (u32 k = 0; k < i->args.n; k++)
        ks.push(k);
      msort(ks, [&](u32 x, u32 y) { return order(f.abi.rets[x]) > order(f.abi.rets[y]); });
      for (u32 k : ks) {
        const ArgLoc& l = f.abi.rets[k];
        copyTo(argReg(l, i->args[k]->ty == IT_F32), i->args[k]);
        r.aux |= argBit(l);
      }
      put(r);
      break;
    }
    default: fatal("internal: unexpected '%s' for this target", opName(i->op));
    }
  }

  // the register parameters copied at once, before any instruction that
  // may take the spill scratch registers
  u32 abiArgBit(const ArgLoc& l) override { return argBit(l); }
  u32 abiArgReg(const ArgLoc& l) override { return argReg(l, false); }
  void selRetAddr(u32 d) override {
    MInst& m = putP(MOVFPR);
    m.nd = 1;
    m.r[0] = d;
  }
  void entry() override {
    stdEntry(P_ENTRY);
    argDone.resize(f.nextId);
    dotQ.assign(f.nextId, 0);
    argDone.fill(0);
    for (Inst* i : f.blocks[0]->insts) {
      if (i->op != ::Op::Arg || i->dead)
        continue;
      const ArgLoc& l = paramLoc(i);
      if (l.stack)
        continue;
      bool single = i->ty == IT_F32;
      putMov(v(i), argReg(l, single), single);
      argDone[i->id] = 1;
    }
  }
};

}  // namespace

void SH4::isel(IRModule& m, IRFunc& f, MFunc& mf) {
  // fr0 is fmac's fixed operand: functions with them allocate dr0 last
  bool fma = false;
  for (Block* b : f.blocks)
    for (Inst* i : b->insts)
      fma |= !i->dead && i->op == ::Op::FMA;
  if (fma) {
    for (u32 r : ri.order[RC_FP])
      if (r != D0)
        mf.order[RC_FP].push(r);
    mf.order[RC_FP].push(D0);
  }
  Sel s(m, f, mf, *this);
  s.run();
}

}  // namespace sh4
