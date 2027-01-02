// rivr - MIPS instruction selection (o32 and n64)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "mips.h"
#include "codegen/isel.h"

namespace mips {

// lui sign extends on 64-bit cores; wider constants are built 16 bits at
// a time from their top, trailing zero chunks by one shift
RIVR_NOINLINE void li(Vec<MInst>& out, u32 rd, i64 v, bool w64) {
  if (!w64)
    v = (i32)v;
  if (fits16(v)) {
    pushI(out, ADDIU, rd, ZERO, v);
    return;
  }
  if (fitsU16(v)) {
    pushI(out, ORI, rd, ZERO, v);
    return;
  }
  if (v >= INT32_MIN && v <= INT32_MAX) {
    MInst& m = pushI(out, LUI, rd, 0, (v >> 16) & 0xffff);
    m.nu = 0;
    if (v & 0xffff)
      pushI(out, ORI, rd, rd, v & 0xffff);
    return;
  }
  if (w64 && (v & 0xffff) && !(v & 0xffff0000ull)) {
    li(out, rd, v >> 32, true);
    pushI(out, SLL, rd, rd, 32);
    pushI(out, ORI, rd, rd, v & 0xffff);
    return;
  }
  u32 s = 0;
  while (!(v & 0xffff)) {
    v >>= 16;
    s += 16;
  }
  if (s) {
    li(out, rd, v, true);
    pushI(out, SLL, rd, rd, s);
    return;
  }
  li(out, rd, v >> 16, true);
  pushI(out, SLL, rd, rd, 16);
  pushI(out, ORI, rd, rd, v & 0xffff);
}

namespace {

static const MemOps memOpTable = {{{LBU, LHU, LWU, LD}, {LB, LH, LW, LD}}, {SB, SH, SW, SD}, {0, LWC1, LDC1}, {0, SWC1, SDC1}};

static constexpr VecForm msaForms[] = {
    {::Op::Add, VL_INT, VS_BIN, V_ADDV},
    {::Op::Sub, VL_INT, VS_BIN, V_SUBV},
    {::Op::Neg, VL_INT, VS_NEG, V_SUBV},
    {::Op::Mul, VL_INT, VS_BIN, V_MULV},
    {::Op::And, VL_INT | VL_FLOAT, VS_BIN, V_AND},
    {::Op::Or, VL_INT | VL_FLOAT, VS_BIN, V_OR},
    {::Op::Xor, VL_INT | VL_FLOAT, VS_BIN, V_XOR},
    {::Op::Not, VL_INT | VL_FLOAT, VS_SELF, V_NOR},
    {::Op::Shl, VL_INT, VS_SHIFT, V_SLLI},
    {::Op::ShrL, VL_INT, VS_SHIFT, V_SRLI},
    {::Op::ShrA, VL_INT, VS_SHIFT, V_SRAI},
    {::Op::Eq, VL_INT, VS_BIN, V_CEQ},
    {::Op::LtS, VL_INT, VS_BIN, V_CLT_S},
    {::Op::LtU, VL_INT, VS_BIN, V_CLT_U},
    {::Op::LeS, VL_INT, VS_BIN, V_CLE_S},
    {::Op::LeU, VL_INT, VS_BIN, V_CLE_U},
    {::Op::SMin, VL_INT, VS_BIN, V_MIN_S},
    {::Op::SMax, VL_INT, VS_BIN, V_MAX_S},
    {::Op::UMin, VL_INT, VS_BIN, V_MIN_U},
    {::Op::UMax, VL_INT, VS_BIN, V_MAX_U},
    {::Op::UAddSat, VL_INT, VS_BIN, V_ADDS_U},
    {::Op::UAvg, VL_8 | VL_16, VS_BIN, V_AVER_U},
    {::Op::UAbd, VL_8 | VL_16 | VL_32, VS_BIN, V_ASUB_U},
    {::Op::Clz, VL_INT, VS_UN, V_NLZC},
    {::Op::Popcnt, VL_INT, VS_UN, V_PCNT},
    {::Op::FAdd, VL_FLOAT, VS_BIN, V_FADD},
    {::Op::FSub, VL_FLOAT, VS_BIN, V_FSUB},
    {::Op::FMul, VL_FLOAT, VS_BIN, V_FMUL},
    {::Op::FDiv, VL_FLOAT, VS_BIN, V_FDIV},
    {::Op::FSqrt, VL_FLOAT, VS_UN, V_FSQRT},
    {::Op::FRound, VL_FLOAT, VS_UN, V_FRINT},
    {::Op::FMin, VL_FLOAT, VS_BIN, V_FMIN},
    {::Op::FMax, VL_FLOAT, VS_BIN, V_FMAX},
    {::Op::FEq, VL_FLOAT | VL_32 | VL_64, VS_BIN, V_FCEQ},
    {::Op::FNe, VL_FLOAT | VL_32 | VL_64, VS_BIN, V_FCUNE},
    {::Op::FLt, VL_FLOAT | VL_32 | VL_64, VS_BIN, V_FCLT},
    {::Op::FLe, VL_FLOAT | VL_32 | VL_64, VS_BIN, V_FCLE},
    {::Op::IToF, VL_FLOAT, VS_UN, V_FFINT_S},
    {::Op::FToI, VL_32 | VL_64, VS_UN, V_FTRUNC_S},
};

struct Sel : ISel {
  bool w64, be, r1, r2, msa;
  bool pic;
  u32 base = 0;  // pic: the function's address, t9 at its entry
  i8 vMemDf = -1;
  Vec<Inst*> vmac;
  Vec<BitMux> vbsel;
  Sel(IRModule& m, IRFunc& fn, MFunc& out, bool n64, bool bigEndian, bool rev1, bool rev2, bool hasMsa, bool p)
      : ISel(m, fn, out), w64(n64), be(bigEndian), r1(rev1), r2(rev2), msa(hasMsa), pic(p) {
    memOps = memOpTable;
    if (!w64)
      memOps.ld[0][2] = LW;
    if (msa) {
      vec = msaForms;
      nvec = countof(msaForms);
    }
    foldsData = !w64 && !pic;
    zeroReg = ZERO;
    spReg = SP;
    slotOp = ADDIU;
    stLdW = w64 ? LD : LW;
    stStW = w64 ? SD : SW;
    stLdF32 = LWC1;
    stStF32 = SWC1;
    stLdF64 = LDC1;
    stStF64 = SDC1;
    if (foldsData)
      findLoops();
  }
  // the address operand of pic addresses and calls
  RIVR_NOINLINE void addBase(MInst& m) {
    if (!pic)
      return;
    if (!base)
      base = newV();
    m.r[m.nd + m.nu++] = base;
  }

  u32 W() const { return w64 ? 64 : 32; }
  // integer constants at the word width (o32 words are 32 bits)
  i64 cv(Inst* c) const { return w64 ? c->imm : (i64)(i32)c->imm; }
  bool cI(Inst* c) const { return isC(c) && !isFloatTy(c->ty); }
  bool fp(u32 r) { return isVreg(r) ? mf.vregClass(r) == RC_FP : r >= F0; }
  bool vreg(u32 r) { return isVreg(r) && mf.vregClass(r) == RC_VEC; }
  // FPR copies in the value's format: mov.d of a single is unpredictable (the R12000 loses it)
  RIVR_NOINLINE MInst& putMov(VReg d, VReg s, bool single = false) {
    u32 rs = s.get(this), rd = d.get(this);
    if (vreg(rd) || vreg(rs))
      return putI(V_MV, rd, rs, 0);
    return putI(fp(rd) ? (u16)P_FMV : (u16)P_MV, rd, rs, fp(rd) ? (i64)single : 0);
  }

  i32 cvtSlot = -1;  // o32: a stack slot for unsigned conversions
  u32 slot() { return cachedSlot(cvtSlot); }
  RIVR_NOINLINE void atSlot(MInst& m, i64 off) {
    m.flags = MF_FRAME;
    m.sym = slot();
    m.imm = off;
  }

  RIVR_NOINLINE void la(u32 d, u32 sym, bool func = false) {
    MInst m;
    m.op = func ? P_LAF : M.globals[sym].tls ? P_TLS
                                             : P_LA;
    m.nd = 1;
    m.r[0] = d;
    m.sym = sym;
    if (m.op != P_TLS)
      addBase(m);
    put(m);
  }

  // n64 moves the bits through an integer register; o32 doubles (two FPRs
  // in the FR=0 mode of MIPS II) come from the pool, +0.0 converted from 0
  RIVR_NOINLINE void fconst(u32 d, Inst* c) {
    bool single = c->ty == IT_F32;
    u64 bits = single ? (u64)(u32)c->imm : (u64)c->imm;
    if (!single && !w64) {
      if (!bits) {
        putI(MTC1, d, ZERO, 0);
        putI(CVT, d, d, FMT_D | FMT_W << 8);
        return;
      }
      u32 sym = tgt->poolEntry(M, bits, 8);
      if (foldsData) {
        MInst& m = putI(LDC1, d, ZERO, 0);
        m.flags = MF_DATA;
        m.sym = sym;
        m.aux = 1;
        return;
      }
      u32 t = newV();
      la(t, sym);
      putIA(LDC1, d, t, 0, 1);
      return;
    }
    u32 t = ZERO;
    if (bits) {
      t = newV();
      li(cb->insts, t, (i64)bits, w64);
    }
    putI(single ? MTC1 : DMTC1, d, t, 0);
  }

  void selImm(u32 d, i64 v) override { li(cb->insts, d, w64 ? v : (i32)v, w64); }
  void selFConst(u32 d, Inst* i) override { fconst(d, i); }
  void selLa(u32 d, Inst* i) override { la(d, (u32)i->imm, i->op == ::Op::Func); }
  void selMov(u32 d, u32 s, u8 ty) override {
    if (isVecTy(ty))
      putI(V_MV, d, s, 0);
    else
      putMov(d, s, ty == IT_F32);
  }
  // lld compares a 32-bit expected value sign extended
  u32 casExpected(Inst* i) override { return w64 && i->size == 4 ? sext32(i->args[1]) : reg(i->args[1]); }

  // a word product of the low 32 bits: mult, for the low half only
  bool mul32(Inst* i) const { return w64 && i->op == ::Op::Mul && i->lowBits && i->lowBits <= 32; }
  // x's register holds a sign extended 32-bit value: narrow loads and
  // extensions, values below 2^31 and the results of the 32-bit forms
  RIVR_NOINLINE bool isSext32(Inst* x) const {
    if (cI(x))
      return cv(x) == (i32)cv(x);
    if ((x->op == ::Op::Load || x->op == ::Op::Arg) && x->size && x->size * 8u <= (x->sign ? 32u : 31u))
      return true;
    if ((x->op == ::Op::SExt && x->imm <= 32) || (x->zeroAbove && x->zeroAbove <= 31) || mul32(x))
      return true;
    bool uns = x->op == ::Op::DivU || x->op == ::Op::RemU;
    bool div = x->op == ::Op::DivS || x->op == ::Op::RemS || (uns && x->lowBits && x->lowBits <= 32);
    return w64 && div && x->imm == 32;
  }
  RIVR_NOINLINE u32 sext32(Inst* x) {
    u32 r = reg(x);
    if (isSext32(x))
      return r;
    u32 t = newV();
    putI(SLL32, t, r, 0);
    return t;
  }
  // HI and LO of the block's last multiply or divide hold op of a, b (lo:
  // the low product, mult's and multu's alike) unless something since
  // changed a or b or called: a quotient and remainder share one div
  RIVR_NOINLINE bool hiloOf(u16 op, u32 a, u32 b, bool lo, bool w) {
    for (u32 k = cb->insts.n; k-- > 0;) {
      const MInst& m = cb->insts[k];
      if (m.flags & MF_DBG)
        continue;
      if (m.op == MUL)
        return false;
      if (m.op >= MULT && m.op <= DIVU) {
        bool mul = op <= MULTU && m.op <= MULTU;
        bool same = (m.r[2] == a && m.r[3] == b) || (mul && m.r[2] == b && m.r[3] == a);
        return same && m.aux == w && (m.op == op || (mul && lo));
      }
      if (m.op == OP_ASM || m.op == P_CALL || m.op == P_CALLR || m.op == SYSCALL)
        return false;
      for (u32 j = 0; j < m.nd; j++)
        if (m.r[j] == a || m.r[j] == b)
          return false;
    }
    return false;
  }

  // d = a op b, op with a 16-bit immediate where b (or a, commutative) fits
  RIVR_NOINLINE void rri(u16 opr, u16 opi, Inst* d, Inst* a, Inst* b, bool commut, bool uimm) {
    auto ok = [&](Inst* c) { return cI(c) && (uimm ? fitsU16(cv(c)) : fits16(cv(c))); };
    if (commut && ok(a) && !ok(b))
      std::swap(a, b);
    if (ok(b)) {
      putI(opi, v(d), reg(a), cv(b));
      return;
    }
    u32 ra = reg(a), rb = reg(b);
    putR(opr, v(d), ra, rb);
  }

  // n for a constant of n low ones (2^n - 1) in the word, else 0
  u32 maskWidthOf(Inst* c) { return cI(c) && cv(c) ? maskWidth((u64)cv(c) & lowMask(w64 ? 64 : 32)) : 0; }

  // the low n bits of a, zero extended
  RIVR_NOINLINE void zext(u32 d, u32 a, u32 n) {
    if (n <= 16) {
      putI(ANDI, d, a, (1 << n) - 1);
      return;
    }
    if (n >= W()) {
      putI(P_MV, d, a);
      return;
    }
    if (r2) {
      putI(DEXT, d, a, n << 8);
      return;
    }
    u32 t = newV();
    putI(SLL, t, a, W() - n);
    putI(SRL, d, t, W() - n);
  }
  RIVR_NOINLINE void sext(u32 d, u32 a, u32 n) {
    if (n >= W()) {
      putI(P_MV, d, a);
      return;
    }
    if (n == 32) {
      putI(SLL32, d, a, 0);
      return;
    }
    if (r2 && (n == 8 || n == 16)) {
      putI(n == 8 ? SEB : SEH, d, a, 0);
      return;
    }
    u32 t = newV();
    putI(SLL, t, a, W() - n);
    putI(SRA, d, t, W() - n);
  }

  // the register of compare c and whether it holds when that is nonzero
  // (else when it is zero)
  RIVR_NOINLINE u32 condReg(Inst* c, bool& nz) {
    Inst *a = c->args[0], *b = c->args[1];
    u32 t = newV();
    nz = true;
    switch (c->op) {
    case ::Op::Eq:
    case ::Op::Ne:
      nz = c->op == ::Op::Ne;
      if (cI(b) && !cv(b))
        return reg(a);
      if (cI(a) && !cv(a))
        return reg(b);
      if (cI(a))
        std::swap(a, b);
      if (cI(b) && fitsU16(cv(b))) {
        putI(XORI, t, reg(a), cv(b));
        return t;
      }
      {
        u32 ra = reg(a), rb = reg(b);
        putR(XOR, t, ra, rb);
      }
      return t;
    case ::Op::LtS:
    case ::Op::LtU: {
      bool u = c->op == ::Op::LtU;
      if (cI(b) && fits16(cv(b))) {
        putI(u ? SLTIU : SLTI, t, reg(a), cv(b));
        return t;
      }
      u32 ra = reg(a), rb = reg(b);
      putR(u ? SLTU : SLT, t, ra, rb);
      return t;
    }
    case ::Op::LeS:
    case ::Op::LeU: {
      // a <= c is a < c + 1 below the largest value, else !(b < a)
      bool u = c->op == ::Op::LeU;
      if (cI(b)) {
        i64 n = (i64)((u64)cv(b) + 1);
        // cv() sign extends: the largest unsigned value is -1 in both widths
        bool wraps = u ? cv(b) == -1 : cv(b) == (w64 ? INT64_MAX : INT32_MAX);
        if (!w64)
          n = (i32)n;
        if (!wraps && fits16(n)) {
          putI(u ? SLTIU : SLTI, t, reg(a), n);
          return t;
        }
      }
      u32 ra = reg(a), rb = reg(b);
      putR(u ? SLTU : SLT, t, rb, ra);
      nz = false;
      return t;
    }
    default: fatal("internal: bad compare");
    }
  }
  RIVR_NOINLINE void setcc(Inst* i) {
    Inst *a = i->args[0], *b = i->args[1];
    u32 d = v(i);
    if (i->op == ::Op::Eq || i->op == ::Op::Ne) {
      u32 x;
      if (cI(b) && !cv(b))
        x = reg(a);
      else if (cI(b) && fitsU16(cv(b))) {
        x = newV();
        putI(XORI, x, reg(a), cv(b));
      } else {
        u32 ra = reg(a), rb = reg(b);
        x = newV();
        putR(XOR, x, ra, rb);
      }
      if (i->op == ::Op::Eq)
        putI(SLTIU, d, x, 1);
      else
        putR(SLTU, d, ZERO, x);
      return;
    }
    bool nz;
    u32 t = condReg(i, nz);
    if (nz)
      putI(P_MV, d, t);
    else
      putI(XORI, d, t, 1);
  }

  // c.cond code of a float compare, the branch or value inverted for FNe
  static u32 fcond(::Op op, bool& inv) {
    inv = op == ::Op::FNe;
    return op == ::Op::FLt ? C_OLT : op == ::Op::FLe ? C_OLE
                                                     : C_EQ;
  }
  RIVR_NOINLINE void fcmp(Inst* c, bool& inv) {
    u32 ra = reg(c->args[0]), rb = reg(c->args[1]);
    auto _h0 = fcond(c->op, inv) | (c->args[0]->ty == IT_F32 ? 0x10 : 0);
    MInst& m = putP(FCMP);
    m.nu = 2;
    m.r[0] = ra;
    m.r[1] = rb;
    m.imm = _h0;
  }

  // MIPS IV / MIPS32r2 (FT_MADD): msub takes a negated addend, nmadd and nmsub
  // negate the rounded sum, which signed zeros (c - a * b) do not permit for a negated product;
  // MSA fmsub.df computes wd - ws * wt (negated product)
  u32 fmaNegs(u8 ty) override { return isVecFloat(ty) ? 1 : (w64 || r2 ? 2 : 0); }
  bool fmaNegSum(u8 ty) override { return !isVecFloat(ty) && (w64 || r2); }
  RIVR_NOINLINE void madd(Inst* d, Inst* f, bool negSum) {
    u32 neg = 0, ra = reg(fmaArg(f, 0, neg)), rb = reg(fmaArg(f, 1, neg)), rc = reg(fmaArg(f, 2, neg));
    MInst& m = putR((u16)(FMADD + (negSum ? 2 : 0) + (neg >> 1)), v(d), ra, rb);
    m.nu = 3;
    m.r[3] = rc;
    m.imm = f->ty == IT_F32;
  }

  bool foldsBranch(Inst* c) override { return isCmp(c->op) || isFCmp(c->op) || (msa && c->op == ::Op::VAll); }
  bool foldsSelect(Inst* c) override { return (w64 || r1) && (isCmp(c->op) || isFCmp(c->op)); }
  bool hasInsert() override { return true; }
  bool insertOk(const Insert& r) override {
    return r2 && r.bits == W() && (r.y || !r.k) && (!r.off || r.off + r.width <= W());
  }
  RIVR_NOINLINE void insert(Inst* i, const Insert& r) {
    u32 s = r.y ? u32(reg(r.y)) : ZERO;
    if (r.off) {
      u32 t = newV();
      putI(DEXT, t, s, r.off | r.width << 8);
      s = t;
    }
    u32 d = v(i);
    putI(P_MV, d, reg(r.x));
    putRI(DINS, d, s, d, r.lsb | r.width << 8);
  }
  RIVR_NOINLINE MInst br2(u16 op, u32 a, u32 b, u32 blk) {
    MInst m = mP(op);
    m.nu = 2;
    m.r[0] = a;
    m.r[1] = b;
    m.sym = blk;
    return m;
  }
  MInst br1(u16 op, u32 a, u32 blk) {
    MInst m = mP(op);
    m.nu = 1;
    m.r[0] = a;
    m.sym = blk;
    return m;
  }
  RIVR_NOINLINE void branch(Inst* t) {
    Inst* c = t->args[0];
    u32 tb = t->tgt[0]->id;
    if (folded[c->id] && c->op == ::Op::VAll) {
      Inst* m0 = c->args[0];
      if (isNotCmpMask(m0)) {
        MInst m = br1(VBZ, reg(m0->args[0]), tb);
        m.imm = 4;  // bz.v: all 128 bits zero <=> every lane of Not(cmp) is nonzero
        put(m);
      } else {
        MInst m = br1(VBNZ, reg(m0), tb);
        m.imm = vdf(m0->ty);
        put(m);
      }
    } else if (folded[c->id] && isFCmp(c->op)) {
      bool inv;
      fcmp(c, inv);
      putBr(inv ? BC1F : BC1T, tb);
    } else if (folded[c->id]) {
      Inst *a = c->args[0], *b = c->args[1];
      bool z0 = cI(a) && !cv(a), z1 = cI(b) && !cv(b);
      switch (c->op) {
      case ::Op::Eq:
      case ::Op::Ne: {
        u32 ra = reg(a), rb = reg(b);
        put(br2(c->op == ::Op::Eq ? BEQ : BNE, ra, rb, tb));
        break;
      }
      // compares with zero branch on the sign
      case ::Op::LtS:
      case ::Op::LeS:
        if (z1) {
          put(br1(c->op == ::Op::LtS ? BLTZ : BLEZ, reg(a), tb));
          break;
        }
        if (z0) {
          put(br1(c->op == ::Op::LtS ? BGTZ : BGEZ, reg(b), tb));
          break;
        }
        [[fallthrough]];
      default: {
        if (c->op == ::Op::LtU && z0) {
          put(br2(BNE, reg(b), ZERO, tb));
          break;
        }
        if (c->op == ::Op::LeU && z1) {
          put(br2(BEQ, reg(a), ZERO, tb));
          break;
        }
        bool nz;
        u32 r = condReg(c, nz);
        put(br2(nz ? BNE : BEQ, r, ZERO, tb));
      }
      }
    } else {
      put(br2(BNE, reg(c), ZERO, tb));
    }
    putBr(P_J, t->tgt[1]->id);
  }

  // base + signed 16-bit displacement; n64/r2 float accesses also base + index
  bool dataFold(Inst*, i64, u32) override { return foldsData && !curInLoop(); }
  bool dispOk(i64 d) override {
    if (vMemDf >= 0)
      return !(d & ((1 << vMemDf) - 1)) && fits10(d >> vMemDf);
    return fits16(d);
  }
  bool fpMem = false;
  u32 indexShifts(u32 size) override { return fpMem && (M.features & FT_INDEXED) ? ISel::indexShifts(size) : 0; }
  RIVR_NOINLINE void addrMode(Inst* a, MInst& m, u32 baseIdx, u32 size, bool fl) {
    fpMem = fl;
    Addr r = address(a, size);
    fpMem = false;
    placeAddr(r, m, baseIdx, size, ZERO, true);
    if (r.index)
      m.op = (u16)(m.op - LWC1 + LWXC1);
  }
  void access(MInst& m, Inst* i, u32 bi, bool fl) override { addrMode(i->args[0], m, bi, i->size, fl); }

  // argument registers a0-a7 and f12-f19 (o32: f12, f14), results v0, v1
  // (more of rivr's own in a0..) and f0, f2, ...; P_ENTRY and P_CALL aux
  // bits 0-7 are $4-$11, 8-15 f12-f19, P_RET's the result registers
  static u32 argReg(const ArgLoc& l) { return l.fp ? F12 + l.reg : A0 + l.reg; }
  static u32 argBit(u32 r) { return r >= F0 ? 1u << (AUX_REGS + r - F12) : 1u << (r - A0); }
  // (high: f1, the second half of a struct of one long double)
  static u32 resReg(const ArgLoc& l) { return l.high ? F0 + 1 : l.fp    ? F0 + 2 * l.reg
                                                            : l.reg < 2 ? V0 + l.reg
                                                                        : A0 + l.reg - 2; }
  static u32 resBit(const ArgLoc& l) { return 1u << (l.high ? 2 * AUX_REGS : l.fp ? AUX_REGS + l.reg
                                                                                  : l.reg); }
  u32 abiArgBit(const ArgLoc& l) override { return argBit(argReg(l)); }
  u32 abiArgReg(const ArgLoc& l) override { return argReg(l); }
  void abiMoveArg(const ArgLoc& l, u32 val, u8 ty, bool) override {
    u32 r = argReg(l);
    // the helper calls of the expansion pass an o32 single for an
    // integer register as it is: its bits
    if (fp(val) != fp(r)) {
      if (ty == IT_F64)
        fatal("internal: a double for an integer register pair");
      putI(fp(r) ? MTC1 : MFC1, r, val, 0);
    } else {
      putMov(r, val, ty == IT_F32);
    }
  }
  u32 abiRetReg(const ArgLoc& l) override { return resReg(l); }
  u32 abiRetBit(const ArgLoc& l) override { return resBit(l); }
  void abiCallDir(MInst& c, u32 sym) override {
    c.sym = sym;
    addBase(c);
  }
  void call(Inst* i) { stdCall(i, P_CALL, P_CALLR); }

  // pic opts out: its calls go through t9 from the function's base
  bool tailOk(Inst* i) override { return !pic; }
  bool tailStack() override { return true; }
  void tailCall(Inst* i) override { stdTailCall(i, P_TAIL); }

  // o32 passes the fifth and sixth argument at 16(sp) and 20(sp); the
  // number goes into v0 last
  RIVR_NOINLINE void syscall(Inst* i) {
    Vec<u32> av;
    for (u32 k = 1; k < i->args.n; k++)
      av.push(reg(i->args[k]));
    u32 nreg = w64 ? 8 : 4;
    for (u32 k = nreg; k < av.n; k++)
      putS(SW, SP, av[k], 4 * k);
    if (av.n > nreg && 4 * av.n > mf.outArgs)
      mf.outArgs = 4 * av.n;
    for (u32 k = 0; k < av.n && k < nreg; k++)
      putI(P_MV, A0 + k, av[k]);
    copyTo(V0, i->args[0]);
    MInst& c = putP(SYSCALL);
    c.aux = av.n;
    if (hasRealUser(i))
      putI(P_MV, v(i), V0);
  }

  void fop(Inst* i) override {
    Inst* a = i->args[0];
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    u32 single = a->ty == IT_F32;
    switch (i->op) {
    case ::Op::FAdd:
    case ::Op::FSub:
    case ::Op::FMul:
    case ::Op::FDiv: {
      static const u16 ops[] = {FADD, FSUB, FMUL, FDIV};
      floatArith(i, ops, single);
      break;
    }
    case ::Op::FNeg:
      if (folded[a->id] == F_NEG)
        madd(i, a, true);
      else
        putI(FNEG, v(i), reg(a), single);
      break;
    case ::Op::FMA: madd(i, i, false); break;
    case ::Op::FAbs: putI(FABS, v(i), reg(a), single); break;
    case ::Op::FSqrt: putI(FSQRT, v(i), reg(a), single); break;
    case ::Op::FMin:
    case ::Op::FMax: {
      u32 ra = reg(a), rb = reg(b);
      putRI(FMINMAX, v(i), ra, rb, single | (i->op == ::Op::FMax ? 2 : 0));
      break;
    }
    case ::Op::FEq:
    case ::Op::FNe:
    case ::Op::FLt:
    case ::Op::FLe: {
      bool inv;
      u32 ra = reg(a), rb = reg(b);
      MInst m = mR(FSET, v(i), ra, rb);
      m.imm = fcond(i->op, inv) | (single ? 0x10 : 0);
      if (inv)
        m.imm |= 0x20;
      put(m);
      break;
    }
    case ::Op::IToF: {
      u32 to = i->ty == IT_F32 ? FMT_S : FMT_D;
      // unsigned words are expand.cc's
      u32 t = newV(RC_FP);
      putI(w64 ? DMTC1 : MTC1, t, reg(a), 0);
      putI(CVT, v(i), t, to | (w64 ? FMT_L : FMT_W) << 8);
      break;
    }
    case ::Op::FToI: {
      u32 from = single ? FMT_S : FMT_D;
      u32 t = newV(RC_FP);
      putI(TRUNC, t, reg(a), from | (w64 ? 0x100 : 0));
      putI(w64 ? DMFC1 : MFC1, v(i), t, 0);
      break;
    }
    case ::Op::FConv: {
      u32 to = i->ty == IT_F32 ? FMT_S : FMT_D;
      putI(CVT, v(i), reg(a), to | (single ? FMT_S : FMT_D) << 8);
      break;
    }
    default: fatal("internal: bad float operation");
    }
  }

  RIVR_NOINLINE void rotate(Inst* i) {
    Inst *a = i->args[0], *b = i->args[1];
    u32 bits = (u32)i->imm;
    bool left = i->op == ::Op::RotL, word = w64 && bits == 32;
    // n64's word rotates read sign extended words and sign extend
    u32 x = reg(a);
    if (word) {
      u32 t = newV();
      putI(SLL32, t, x, 0);
      x = t;
    }
    bool fix = word && !(i->lowBits && i->lowBits <= 32);
    u32 d = fix ? newV() : v(i);
    if (cI(b)) {
      u32 s = (u32)cv(b) & (bits - 1);
      if (left)
        s = (bits - s) & (bits - 1);
      putI(word ? ROTR32 : ROTR, d, x, s);
    } else {
      u32 rb = reg(b);
      if (left) {
        u32 t = newV();
        putR(SUBU, t, ZERO, rb);
        rb = t;
      }
      putR(word ? ROTRV32 : ROTRV, d, x, rb);
    }
    if (fix)
      zext(v(i), d, 32);
  }
  // r2: bytes swapped within halfwords, then halfwords within the word
  RIVR_NOINLINE void bswap(Inst* i) {
    u32 bits = (u32)i->imm, x = reg(i->args[0]);
    if (!w64) {
      u32 t = bits == 16 ? newV() : v(i);
      putI(WSBH, t, x, 0);
      if (bits == 16)
        putI(ANDI, v(i), t, 0xffff);
      else
        putI(ROTR, v(i), t, 16);
      return;
    }
    u32 t = newV();
    putI(DSBH, t, x, 0);
    if (bits == 16) {
      putI(ANDI, v(i), t, 0xffff);
      return;
    }
    u32 h = bits == 64 ? v(i) : newV();
    putI(DSHD, h, t, 0);
    if (bits == 32)
      putI(SRL, v(i), h, 32);
  }

  // --- MIPS MSA (128-bit SIMD) ---
  static u32 vdf(u8 ty) { return (u32)__builtin_ctz(laneBytes(ty)); }
  static u32 fdf(u8 ty) { return laneBytes(ty) == 8 ? 1u : 0u; }

  u32 vldi(u32 df, i64 val) {
    u32 d = newV(RC_VEC);
    MInst& m = putU(V_LDI, d, val);
    m.aux = df;
    return d;
  }
  u32 vecZero() override { return vldi(0, 0); }

  void vecPut(MInst& m, const VecForm& f, Inst* i) override {
    if (m.op == V_FFINT_S && !i->sign)
      m.op = V_FFINT_U;
    else if (m.op == V_FTRUNC_S && !i->sign)
      m.op = V_FTRUNC_U;
    if (f.shape == VS_SHIFT)
      m.aux = vdf(i->ty);
    else if (m.op >= V_FADD && m.op <= V_FTRUNC_U)
      m.imm = fdf(i->op == ::Op::FToI ? i->args[0]->ty : i->ty);
    else if (m.op >= V_AND && m.op <= V_BSEL)
      m.imm = 0;
    else
      m.imm = vdf(i->ty);
    put(m);
  }
  void vecShiftBy(MInst& m, Inst* i) override {
    m.op = i->op == ::Op::Shl ? V_SLL : i->op == ::Op::ShrA ? V_SRA
                                                            : V_SRL;
    m.nu = 2;
    m.r[2] = reg(i->args[1]);
    m.imm = vdf(i->ty);
    put(m);
  }

  RIVR_NOINLINE void vmemAddr(Inst* a, MInst& m, u32 bi, u32 df) {
    vMemDf = (i8)df;
    Addr r = address(a, 16);
    vMemDf = -1;
    placeAddr(r, m, bi, 16, ZERO, false);
    m.aux = df;
  }

  // reverse bytes within each lane of `bytes` bytes (for Bswap and BE memory-order conversions)
  RIVR_NOINLINE u32 bswapLanes(u32 x, u32 bytes, u32 dst = 0) {
    if (bytes <= 1) {
      if (dst)
        putI(V_MV, dst, x, 0);
      return dst ? dst : x;
    }
    u32 d = dst ? dst : newV(RC_VEC);
    if (bytes == 2) {
      u32 hi = newV(RC_VEC), lo = newV(RC_VEC);
      putIA(V_SLLI, hi, x, 8, 1);
      putIA(V_SRLI, lo, x, 8, 1);
      putR(V_OR, d, hi, lo);
    } else if (bytes == 4) {
      putIA(V_SHF, d, x, 0x1b, 0);
    } else {
      u32 t = newV(RC_VEC);
      putIA(V_SHF, t, x, 0x1b, 0);
      putIA(V_SHF, d, t, 0xb1, 2);
    }
    return d;
  }

  // on big-endian, convert a vector between lane widths preserving memory byte order
  RIVR_NOINLINE u32 vcastOrder(u32 r, u8 fromTy, u8 toTy, u32 dst = 0) {
    if (!be || laneBytes(fromTy) == laneBytes(toTy)) {
      if (dst)
        putI(V_MV, dst, r, 0);
      return dst ? dst : r;
    }
    u32 a = laneBytes(fromTy) > 1 ? bswapLanes(r, laneBytes(fromTy)) : r;
    return bswapLanes(a, laneBytes(toTy), dst);
  }

  // 16-byte nibble bit-reversal table for MSA BitRev, cached per module
  RIVR_NOINLINE u32 brevTable() {
    MIPS& T = *static_cast<MIPS*>(tgt);
    Sym name = strtab.intern(".Lmsabrev");
    if (T.brevMod != &M) {
      T.brevMod = &M;
      T.brevGlobal = ~0u;
    }
    if (T.brevGlobal < M.globals.n && M.globals[T.brevGlobal].name == name)
      return T.brevGlobal;
    static constexpr u8 lut[16] = {0x0, 0x8, 0x4, 0xc, 0x2, 0xa, 0x6, 0xe, 0x1, 0x9, 0x5, 0xd, 0x3, 0xb, 0x7, 0xf};
    Global& gl = M.globals.add();
    gl.name = name;
    gl.align = 16;
    gl.sect = Global::RODATA;
    for (u8 b : lut)
      gl.data.push(b);
    T.brevGlobal = M.globals.n - 1;
    return T.brevGlobal;
  }

  RIVR_NOINLINE void vunpack(Inst* i) {
    u32 s = (u32)__builtin_ctz(i->size), L = vdf(i->ty);
    u32 x = reg(i->args[0]), z = i->sign ? 0 : vecZero();
    for (u32 l = s; l < L; l++) {
      bool hi = ((u64)i->imm >> (L - 1 - l)) & 1;
      u32 extReg = z;
      if (i->sign) {
        extReg = newV(RC_VEC);
        putIA(V_SRAI, extReg, x, (8u << l) - 1, l);
      }
      u32 d = l + 1 == L ? v(i) : newV(RC_VEC);
      putRI(hi ? V_ILVL : V_ILVR, d, extReg, x, l);
      x = d;
    }
  }

  RIVR_NOINLINE void vsplat(Inst* i, Inst* a, u8 t) {
    u32 df = vdf(t);
    if (!isVecFloat(t) && isC(a)) {
      i64 c = df == 0 ? (i8)a->imm : df == 1 ? (i16)a->imm
                                 : df == 2   ? (i32)a->imm
                                             : a->imm;
      if (fits10(c)) {
        MInst& m = putU(V_LDI, v(i), c);
        m.aux = df;
        return;
      }
    }
    if (isVecFloat(t) && isC(a)) {
      if (!a->imm) {
        MInst& m = putU(V_LDI, v(i), 0);
        m.aux = 0;
        return;
      }
      if (t == IT_VF32 || w64) {
        u32 g = newV();
        li(cb->insts, g, t == IT_VF32 ? (i32)a->imm : a->imm, w64);
        putI(V_FILL, v(i), g, df);
        return;
      }
    }
    if (splatted(a)) {
      putIA(V_SPLATI, v(i), reg(a->args[0]), a->imm, df);
      return;
    }
    if (isVecFloat(t)) {
      putIA(V_SPLATI, v(i), reg(a), 0, df);
      return;
    }
    putI(V_FILL, v(i), reg(a), df);
  }

  RIVR_NOINLINE void vred(Inst* i, Inst* a, u8 t) {
    ::Op op = (::Op)i->imm;
    u32 ra = reg(a);
    if (isVecFloat(t)) {
      u16 fop = op == ::Op::FMin ? V_FMIN : op == ::Op::FMax ? V_FMAX
                                                             : V_FADD;
      u32 f = fdf(t), t1 = newV(RC_VEC), s1 = newV(RC_VEC);
      putIA(V_SHF, t1, ra, 0x4e, 2);
      putRI(fop, s1, ra, t1, f);
      if (t == IT_VF32) {
        u32 t2 = newV(RC_VEC), s2 = newV(RC_VEC);
        putIA(V_SHF, t2, s1, 0xb1, 2);
        putRI(fop, s2, s1, t2, f);
        s1 = s2;
      }
      putI(V_MV, v(i), s1, 0);
      return;
    }
    u32 df = vdf(t);
    if (op == ::Op::Add && i->aux == 1 && laneBytes(t) < (w64 ? 8u : 4u)) {
      u32 cur = ra;
      for (u32 d = df + 1; d <= 3; d++) {
        u32 nxt = newV(RC_VEC);
        putRI(V_HADD_U, nxt, cur, cur, d);
        cur = nxt;
      }
      u32 sw = newV(RC_VEC), s = newV(RC_VEC);
      putIA(V_SHF, sw, cur, 0x4e, 2);
      putRI(V_ADDV, s, cur, sw, 3);
      if (df == 0)
        putIA(V_COPY_U, v(i), s, 0, 1);
      else if (df == 1)
        putIA(V_COPY_S, v(i), s, 0, 2);
      else
        putIA(V_COPY_S, v(i), s, 0, 3);
      return;
    }
    u16 mop = op == ::Op::Add ? V_ADDV : op == ::Op::And ? V_AND
                                     : op == ::Op::Or    ? V_OR
                                     : op == ::Op::Xor   ? V_XOR
                                     : op == ::Op::SMin  ? V_MIN_S
                                     : op == ::Op::SMax  ? V_MAX_S
                                     : op == ::Op::UMin  ? V_MIN_U
                                     : op == ::Op::UMax  ? V_MAX_U
                                                         : 0;
    if (!mop)
      fatal("internal: unsupported VRed '%s' for MIPS MSA", opName(op));
    bool isBit = mop >= V_AND && mop <= V_XOR;
    u32 cur = ra;
    auto fold = [&](u32 shfDf, u32 imm8) {
      u32 sw = newV(RC_VEC), nxt = newV(RC_VEC);
      putIA(V_SHF, sw, cur, imm8, shfDf);
      putRI(mop, nxt, cur, sw, isBit ? 0 : df);
      cur = nxt;
    };
    fold(2, 0x4e);
    if (df < 3)
      fold(2, 0xb1);
    if (df < 2)
      fold(1, 0xb1);
    if (df < 1)
      fold(0, 0xb1);
    bool sgn = op == ::Op::SMin || op == ::Op::SMax;
    u16 cop = df == 3 || (!w64 && df == 2) || sgn ? V_COPY_S : V_COPY_U;
    putIA(cop, v(i), cur, 0, df);
  }

  // a Not of a vector compare mask: its zero lanes are the compare's all-ones lanes
  static bool isNotCmpMask(Inst* x) {
    if (x->op != ::Op::Not || !isVecTy(x->ty))
      return false;
    ::Op op = x->args[0]->op;
    return isCmp(op) || isFCmp(op);
  }

  // index of the first zero lane via ceq + byte-reverse + nlzc (branchless, endian-independent)
  RIVR_NOINLINE void vfirst(Inst* i, Inst* a) {
    u32 df = vdf(a->ty), z;
    if (isNotCmpMask(a)) {
      z = reg(a->args[0]);
    } else {
      z = newV(RC_VEC);
      putRI(V_CEQ, z, reg(a), vecZero(), df);
    }
    if (df == 3) {
      u32 b0 = newV();
      putIA(V_COPY_U, b0, z, 0, 0);
      putI(SLTIU, v(i), b0, 1);
      return;
    }
    if (df == 2) {
      u32 p1 = newV(RC_VEC), p2 = newV(RC_VEC), rev = newV(RC_VEC), lz = newV(RC_VEC), c = newV();
      putRI(V_PCKEV, p1, z, z, 1);
      putRI(V_PCKEV, p2, p1, p1, 0);
      putIA(V_SHF, rev, p2, 0x1b, 0);
      putI(V_NLZC, lz, rev, 2);
      putIA(V_COPY_U, c, lz, 0, 0);
      putI(SRL, v(i), c, 3);
      return;
    }
    if (df == 1) {
      u32 p1 = newV(RC_VEC), r1 = newV(RC_VEC), r2 = newV(RC_VEC), lz = newV(RC_VEC), c = newV();
      putRI(V_PCKEV, p1, z, z, 0);
      putIA(V_SHF, r1, p1, 0x1b, 0);
      putIA(V_SHF, r2, r1, 0xb1, 2);
      putI(V_NLZC, lz, r2, 3);
      putIA(V_COPY_U, c, lz, 0, 0);
      putI(SRL, v(i), c, 3);
      return;
    }
    u32 r1 = newV(RC_VEC), r2 = newV(RC_VEC), lz = newV(RC_VEC);
    u32 c0 = newV(), c1 = newV(), hi = newV(), mk = newV(), add = newV(), tot = newV();
    putIA(V_SHF, r1, z, 0x1b, 0);
    putIA(V_SHF, r2, r1, 0xb1, 2);
    putI(V_NLZC, lz, r2, 3);
    putIA(V_COPY_U, c0, lz, 0, 0);
    putIA(V_COPY_U, c1, lz, 8, 0);
    putI(SRL, hi, c0, 6);
    putR(SUBU, mk, ZERO, hi);
    putR(AND, add, c1, mk);
    putR(ADDU, tot, c0, add);
    putI(SRL, v(i), tot, 3);
  }

  void foldMore(Block* b) override {
    if (!M.level || !msa)
      return;
    for (u32 k = b->insts.n; k-- > 0;) {
      Inst* i = b->insts[k];
      if (i->dead || !isVecTy(i->ty) || folded[i->id])
        continue;
      BitMux bm;
      if (matchBitMux(i, bm) && !folded[bm.s0->id] && !folded[bm.s1->id] && (!bm.s2 || !folded[bm.s2->id])) {
        if (!vbsel.n)
          vbsel.assign(f.nextId, BitMux{});
        vbsel[i->id] = bm;
        folded[bm.s0->id] = folded[bm.s1->id] = F_MAC;
        if (bm.s2)
          folded[bm.s2->id] = F_MAC;
        continue;
      }
      if (!isVecFloat(i->ty) && (i->op == ::Op::Add || i->op == ::Op::Sub)) {
        Inst* mul = nullptr;
        if (i->args[1]->op == ::Op::Mul && i->args[1]->bb == b && !folded[i->args[1]->id] && realUsers(i->args[1]) == 1)
          mul = i->args[1];
        else if (i->op == ::Op::Add && i->args[0]->op == ::Op::Mul && i->args[0]->bb == b && !folded[i->args[0]->id] &&
                 realUsers(i->args[0]) == 1)
          mul = i->args[0];
        if (mul) {
          if (!vmac.n)
            vmac.assign(f.nextId, nullptr);
          vmac[i->id] = mul;
          folded[mul->id] = F_MAC;
        }
      }
    }
  }

  RIVR_NOINLINE void vinst(Inst* i) {
    if (folded[i->id] == F_MAC || folded[i->id] == F_NEG)
      return;
    if (vbsel.n && vbsel[i->id].m) {
      const BitMux& bm = vbsel[i->id];
      u32 rm = reg(bm.m), rtv = reg(bm.tv), rev = reg(bm.ev), d = v(i);
      putI(V_MV, d, rm, 0);
      putR3(V_BSEL, d, rev, rtv, d);
      return;
    }
    if (vmac.n && vmac[i->id]) {
      Inst* mul = vmac[i->id];
      Inst* acc = i->args[0] == mul ? i->args[1] : i->args[0];
      u32 ra = reg(mul->args[0]), rb = reg(mul->args[1]), rc = reg(acc), d = v(i);
      putI(V_MV, d, rc, 0);
      MInst& m = putR3(i->op == ::Op::Sub ? V_MSUBV : V_MADDV, d, ra, rb, d);
      m.imm = vdf(i->ty);
      return;
    }
    if (vecForm(i))
      return;
    Inst* a = i->args.n > 0 ? i->args[0] : nullptr;
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    u8 t = i->op == ::Op::VStore ? b->ty : i->op == ::Op::VAll || i->op == ::Op::VFirst || i->op == ::Op::VRed ? a->ty
                                                                                                               : i->ty;
    switch (i->op) {
    case ::Op::VLoad: {
      MInst m = mI(V_LD, v(i), 0, 0);
      vmemAddr(a, m, 1, vdf(t));
      put(m);
      break;
    }
    case ::Op::VStore: {
      MInst m = mS(V_ST, 0, reg(b), 0);
      vmemAddr(a, m, 0, vdf(t));
      put(m);
      break;
    }
    case ::Op::VSplat: vsplat(i, a, t); break;
    case ::Op::VAll:
      if (!folded[i->id])
        putIA(VALL_SET, v(i), reg(a), 0, vdf(a->ty));
      break;
    case ::Op::VFirst: vfirst(i, a); break;
    case ::Op::VRed: vred(i, a, t); break;
    case ::Op::VExtract: {
      if (splatted(i))
        break;
      u8 wantTy = i->size == 1 ? IT_V8 : i->size == 2 ? IT_V16
                                     : i->size == 4   ? IT_V32
                                                      : IT_V64;
      u32 ra = vcastOrder(reg(a), a->ty, wantTy);
      if (i->ty == IT_F32 || i->ty == IT_F64) {
        if (!i->imm) {
          putI(V_MV, v(i), ra, 0);
        } else {
          u32 tmp = newV(RC_VEC);
          putIA(V_SPLATI, tmp, ra, i->imm, i->ty == IT_F64 ? 3 : 2);
          putI(V_MV, v(i), tmp, 0);
        }
        break;
      }
      u32 df = (u32)__builtin_ctz(i->size);
      u16 cop = df == 3 || (!w64 && df == 2) ? V_COPY_S : V_COPY_U;
      putIA(cop, v(i), ra, i->imm, df);
      break;
    }
    case ::Op::VInsertLane: {
      u32 sz = i->size ? i->size : laneBytes(t), df = (u32)__builtin_ctz(sz);
      u32 d = v(i), ra = reg(a), rb = reg(b);
      putI(V_MV, d, ra, 0);
      MInst& m = putRI(isFloatTy(b->ty) ? V_INSVE : V_INSERT, d, rb, d, i->imm);
      m.aux = df;
      break;
    }
    case ::Op::VZip: {
      static constexpr u16 zops[4] = {V_ILVR, V_ILVL, V_PCKEV, V_PCKOD};
      u32 ra = vcastOrder(reg(a), a->ty, t), rb = vcastOrder(reg(b), b->ty, t);
      putRI(zops[i->imm & 3], v(i), rb, ra, vdf(t));
      break;
    }
    case ::Op::VPerm: {
      u32 ra = vcastOrder(reg(a), a->ty, IT_V8), rc = reg(b);
      bool swapOut = be && laneBytes(t) > 1;
      u32 d = (i->args.n > 2 || swapOut) ? newV(RC_VEC) : v(i);
      putI(V_MV, d, rc, 0);
      putR3(V_VSHF, d, ra, ra, d);
      if (swapOut)
        d = vcastOrder(d, IT_V8, t, i->args.n > 2 ? 0 : v(i));
      if (i->args.n > 2)
        putR(V_OR, v(i), d, reg(i->args[2]));
      break;
    }
    case ::Op::VUnpack: vunpack(i); break;
    case ::Op::VNarrow: {
      u32 ra = reg(a), rb = reg(b);
      putRI(V_PCKEV, v(i), rb, ra, vdf(t));
      break;
    }
    case ::Op::VReverse: {
      u32 df = vdf(t), ra = reg(a);
      if (df == 3) {
        putIA(V_SHF, v(i), ra, 0x4e, 2);
      } else if (df == 2) {
        putIA(V_SHF, v(i), ra, 0x1b, 2);
      } else if (df == 1) {
        u32 tmp = newV(RC_VEC);
        putIA(V_SHF, tmp, ra, 0x1b, 1);
        putIA(V_SHF, v(i), tmp, 0x4e, 2);
      } else {
        u32 tmp = newV(RC_VEC);
        putIA(V_SHF, tmp, ra, 0x1b, 0);
        putIA(V_SHF, v(i), tmp, 0x1b, 2);
      }
      break;
    }
    case ::Op::VShuffle: putIA(V_SHF, v(i), reg(a), i->imm & 0xff, 2); break;
    case ::Op::VSwap: putIA(V_SHF, v(i), reg(a), 0x4e, 2); break;
    case ::Op::Bswap: bswapLanes(reg(a), laneBytes(t), v(i)); break;
    case ::Op::Ctz: {
      u32 df = vdf(t), ra = reg(a), one = vldi(df, 1);
      u32 m1 = newV(RC_VEC), nx = newV(RC_VEC), tz = newV(RC_VEC);
      putRI(V_SUBV, m1, ra, one, df);
      putR(V_NOR, nx, ra, ra);
      putR(V_AND, tz, m1, nx);
      putI(V_PCNT, v(i), tz, df);
      break;
    }
    case ::Op::BitRev: {
      u32 ra = reg(a), addr = newV(), lut = newV(RC_VEC);
      la(addr, brevTable());
      putIA(V_LD, lut, addr, 0, 4);
      u32 m0f = vldi(0, 0x0f), lo = newV(RC_VEC), hi = newV(RC_VEC);
      u32 rlo = newV(RC_VEC), rhi = newV(RC_VEC), sh = newV(RC_VEC);
      putR(V_AND, lo, ra, m0f);
      putIA(V_SRLI, hi, ra, 4, 0);
      putI(V_MV, rlo, lo, 0);
      putR3(V_VSHF, rlo, lut, lut, rlo);
      putI(V_MV, rhi, hi, 0);
      putR3(V_VSHF, rhi, lut, lut, rhi);
      putIA(V_SLLI, sh, rlo, 4, 0);
      u32 b8 = laneBytes(t) == 1 ? v(i) : newV(RC_VEC);
      putR(V_OR, b8, sh, rhi);
      if (laneBytes(t) > 1)
        bswapLanes(b8, laneBytes(t), v(i));
      break;
    }
    case ::Op::VPack: {
      if (isVecFloat(t)) {
        if (i->args.n == 2) {
          u32 ra = reg(a), rb = reg(b);
          putRI(V_ILVR, v(i), rb, ra, t == IT_VF64 ? 3 : 2);
        } else {
          u32 r0 = reg(i->args[0]), r1 = reg(i->args[1]), r2 = reg(i->args[2]), r3 = reg(i->args[3]);
          u32 lo = newV(RC_VEC), hi = newV(RC_VEC);
          putRI(V_ILVR, lo, r1, r0, 2);
          putRI(V_ILVR, hi, r3, r2, 2);
          putRI(V_ILVR, v(i), hi, lo, 3);
        }
      } else {
        u32 df = vdf(t), d = v(i);
        putI(V_FILL, d, reg(i->args[0]), df);
        for (u32 k = 1; k < i->args.n; k++) {
          MInst& m = putRI(V_INSERT, d, reg(i->args[k]), d, k);
          m.aux = df;
        }
      }
      break;
    }
    case ::Op::VAccW: {
      u32 ra = reg(a), rb = reg(b), d = v(i);
      if (b->ty == IT_V16) {
        u32 rc = reg(i->args[2]);
        putI(V_MV, d, ra, 0);
        MInst& m = putR3(V_DPADD_S, d, rb, rc, d);
        m.imm = 2;
      } else {
        u32 src = rb;
        if (i->args.n > 2) {
          src = newV(RC_VEC);
          putRI(V_ASUB_U, src, rb, reg(i->args[2]), 0);
        }
        u32 ones = vldi(0, 1);
        putI(V_MV, d, ra, 0);
        MInst& m = putR3(V_DPADD_U, d, src, ones, d);
        m.imm = 1;
      }
      break;
    }
    case ::Op::Abs: putRI(V_ASUB_S, v(i), reg(a), vecZero(), vdf(t)); break;
    case ::Op::FNeg: putIA(V_BNEGI, v(i), reg(a), t == IT_VF64 ? 63 : 31, vdf(t)); break;
    case ::Op::FAbs: putIA(V_BCLRI, v(i), reg(a), t == IT_VF64 ? 63 : 31, vdf(t)); break;
    case ::Op::FMA: {
      u32 neg = 0, ra = reg(fmaArg(i, 0, neg)), rb = reg(fmaArg(i, 1, neg)), rc = reg(fmaArg(i, 2, neg)), d = v(i);
      putI(V_MV, d, rc, 0);
      MInst& m = putR3((neg & 1) ? V_FMSUB : V_FMADD, d, ra, rb, d);
      m.imm = fdf(t);
      break;
    }
    case ::Op::Ne: {
      u32 ra = reg(a), rb = reg(b), eq = newV(RC_VEC);
      putRI(V_CEQ, eq, ra, rb, vdf(t));
      putR(V_NOR, v(i), eq, eq);
      break;
    }
    case ::Op::Select: {
      u32 rm = isVecTy(a->ty) ? (u32)reg(a) : 0;
      if (!rm) {
        u32 nz = newV(), mk = newV();
        putR(SLTU, nz, ZERO, reg(a));
        putR(SUBU, mk, ZERO, nz);
        rm = newV(RC_VEC);
        putI(V_FILL, rm, mk, 2);
      }
      u32 rtv = reg(b), rev = reg(i->args[2]), d = v(i);
      putI(V_MV, d, rm, 0);
      putR3(V_BSEL, d, rev, rtv, d);
      break;
    }
    case ::Op::Bitcast:
    case ::Op::VMach:
      vcastOrder(reg(a), isVecTy(a->ty) ? a->ty : t, t, v(i));
      break;
    default: fatal("internal: no MIPS MSA form of vector '%s'", opName(i->op));
    }
  }

  void inst(Inst* i) override {
    if (isVecTy(i->ty) || i->op == ::Op::VStore || i->op == ::Op::VAll || i->op == ::Op::VFirst ||
        i->op == ::Op::VRed || i->op == ::Op::VExtract) {
      vinst(i);
      return;
    }
    Inst *a = i->args.n > 0 ? i->args[0] : nullptr, *x;
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    u32 lsb, bw;
    bool sgn;
    if (r2 && bitField(i, W(), x, lsb, bw, sgn) && !sgn && lsb + bw <= W()) {
      putI(DEXT, v(i), reg(x), lsb | bw << 8);
      return;
    }
    if (const Insert* r = insertAt(i)) {
      insert(i, *r);
      return;
    }
    switch (i->op) {
    case ::Op::Const:
    case ::Op::Slot:
    case ::Op::Func:
    case ::Op::Global: break;
    case ::Op::Arg: stdArg(i); break;
    case ::Op::CallRes: putMov(v(i), resReg(callSig(i->args[0]).rets[(u32)i->imm]), i->ty == IT_F32); break;
    case ::Op::Sp: putMov(v(i), SP); break;
    // mfc1 sign extends a single's bits on n64: zero extended unless only
    // the low word is read
    case ::Op::Bitcast:
      if (isFloatTy(i->ty)) {
        putI(i->ty == IT_F32 ? MTC1 : DMTC1, v(i), reg(a), 0);
        break;
      }
      if (a->ty == IT_F32 && w64 && (!i->lowBits || i->lowBits > 32)) {
        u32 t = newV();
        putI(MFC1, t, reg(a), 0);
        zext(v(i), t, 32);
      } else {
        putI(a->ty == IT_F32 ? MFC1 : DMFC1, v(i), reg(a), 0);
      }
      break;
    case ::Op::Add: rri(ADDU, ADDIU, i, a, b, true, false); break;
    case ::Op::Sub:
      if (cI(b) && fits16(-cv(b))) {
        putI(ADDIU, v(i), reg(a), -cv(b));
        break;
      }
      {
        u32 ra = reg(a), rb = reg(b);
        putR(SUBU, v(i), ra, rb);
      }
      break;
    case ::Op::Mul:
      if (r1 && (!w64 || mul32(i))) {
        bool w = mul32(i);
        u32 _h0 = w ? sext32(b) : reg(b);
        putR(MUL, v(i), w ? sext32(a) : reg(a), _h0);
        break;
      }
      [[fallthrough]];
    case ::Op::DivS:
    case ::Op::DivU:
    case ::Op::RemS:
    case ::Op::RemU:
    case ::Op::MulHU: {
      u16 op = i->op == ::Op::Mul ? MULT : i->op == ::Op::MulHU                     ? MULTU
                                       : i->op == ::Op::DivS || i->op == ::Op::RemS ? DIV
                                                                                    : DIVU;
      bool hi = i->op == ::Op::MulHU || i->op == ::Op::RemS || i->op == ::Op::RemU;
      // n64 divides of the low 32 bits and products read in the low 32
      // bits only (aux 1): of sign extended operands (MIPS64 leaves mult of
      // others unpredictable), with sign extended results
      bool w = mul32(i) || (w64 && i->op != ::Op::Mul && i->op != ::Op::MulHU && i->imm == 32);
      u32 ra = w ? sext32(a) : reg(a), rb = w ? sext32(b) : reg(b);
      if (!hiloOf(op, ra, rb, !hi, w)) {
        MInst m;
        m.op = op;
        m.nd = 2;
        m.nu = 2;
        m.r[0] = HI;
        m.r[1] = LO;
        m.r[2] = ra;
        m.r[3] = rb;
        m.aux = w;
        put(m);
      }
      bool zx = w && op == DIVU && !(i->lowBits && i->lowBits <= 32);
      u32 d = zx ? newV() : v(i);
      putIA(hi ? MFHI : MFLO, d, hi ? HI : LO, 0, w);
      if (zx)
        zext(v(i), d, 32);
      break;
    }
    case ::Op::And: {
      u32 n = maskWidthOf(cI(a) ? a : b);
      if (n > 16) {
        u32 _h1 = reg(cI(a) ? b : a);
        zext(v(i), _h1, n);
        break;
      }
      rri(AND, ANDI, i, a, b, true, true);
      break;
    }
    case ::Op::Or: rri(OR, ORI, i, a, b, true, true); break;
    case ::Op::Xor: rri(XOR, XORI, i, a, b, true, true); break;
    case ::Op::Shl:
    case ::Op::ShrL:
    case ::Op::ShrA: {
      int k = (int)i->op - (int)::Op::Shl;
      if (cI(b)) {
        u32 s = (u32)cv(b) & (W() - 1);
        if (!s)
          putI(P_MV, v(i), reg(a));
        else
          putI((u16)(SLL + k), v(i), reg(a), s);
      } else {
        // the shift instructions take the count modulo the word size
        u32 ra = reg(a), rb = reg(b);
        putR((u16)(SLLV + k), v(i), ra, rb);
      }
      break;
    }
    case ::Op::RotL:
    case ::Op::RotR: rotate(i); break;
    case ::Op::Bswap: bswap(i); break;
    // n the word or 32, narrower counts are expand.cc's
    case ::Op::Clz: {
      bool n32 = i->imm == 32;
      putIA(CLZ, v(i), w64 && n32 ? sext32(a) : reg(a), 0, n32);
      break;
    }
    case ::Op::Neg: putR(SUBU, v(i), ZERO, reg(a)); break;
    case ::Op::Not: putR(NOR, v(i), reg(a), ZERO); break;
    case ::Op::Eq:
    case ::Op::Ne:
    case ::Op::LtS:
    case ::Op::LeS:
    case ::Op::LtU:
    case ::Op::LeU:
      if (!folded[i->id])
        setcc(i);
      break;
    // MIPS IV: the value for a false condition, replaced where it holds
    case ::Op::Select: {
      if (isFCmp(a->op) && folded[a->id]) {
        bool inv;
        fcmp(a, inv);
        u32 rx = reg(b), ry = reg(i->args[2]), d = v(i);
        putMov(d, ry, i->ty == IT_F32);
        MInst& m = putR(FCMOV, d, rx, d);
        m.imm = inv;
        m.aux = i->ty == IT_F32 ? 1 : i->ty == IT_F64 ? 2
                                                      : 0;
        break;
      }
      bool nz = true;
      u32 t = folded[a->id] ? condReg(a, nz) : reg(a);
      u32 rx = reg(b), ry = reg(i->args[2]), d = v(i);
      putMov(d, ry, i->ty == IT_F32);
      MInst& m = putR(nz ? MOVN : MOVZ, d, rx, t);
      m.nu = 3;
      m.r[3] = d;
      m.aux = i->ty == IT_F32 ? 1 : i->ty == IT_F64 ? 2
                                                    : 0;
      break;
    }
    case ::Op::SExt: {
      u32 _h2 = reg(a);
      sext(v(i), _h2, (u32)i->imm);
    } break;
    case ::Op::ZExt: {
      u32 _h3 = reg(a);
      zext(v(i), _h3, (u32)i->imm);
    } break;
    case ::Op::Load: stdLoad(i); break;
    case ::Op::Store: stdStore(i); break;
    case ::Op::Prefetch: {
      MInst m = mP(PREF);
      m.nu = 1;
      addrMode(a, m, 0, 1, false);
      m.aux = i->imm ? 1 : 0;
      put(m);
      break;
    }
    case ::Op::Call:
    case ::Op::CallInd: call(i); break;
    case ::Op::Syscall: syscall(i); break;
    case ::Op::AtomicRmw:
    case ::Op::AtomicCmpXchg: stdAtomic(i, {ATOMIC_RMW, ATOMIC_CAS, A0, A0 + 1, A0 + 1, A0 + 2, V0}); break;
    case ::Op::Br: {
      putBr(P_J, i->tgt[0]->id);
      break;
    }
    case ::Op::CondBr: branch(i); break;
    // the table holds the targets' offsets from its start
    case ::Op::JumpTable:
      stdJumpTable(i, {P_LAB, LW, ADDU, P_JR, SLL, 0, 0, 0, 0, 0, pic ? (base ? base : base = newV()) : 0});
      break;
    case ::Op::Ret: stdRet(i, P_RET); break;
    default: fatal("internal: unexpected '%s' for this target", opName(i->op));
    }
  }

  // a 64-bit sll of a constant below 32 is the 32-bit sll, which sign
  // extends its result
  ::Op ext32() override { return w64 ? ::Op::SExt : ::Op::Const; }
  bool w32(MInst& m, bool last) override {
    if (m.op == SLL && m.imm < 32) {
      m.op = SLL32;
      return true;
    }
    if (m.op == MUL)
      return true;
    // moves from a 32-bit divide's HI or LO
    if ((m.op == MFLO || m.op == MFHI) && m.aux)
      return true;
    return m.op == P_MV && !last;
  }

  void entry() override { stdEntry(P_ENTRY); }
};

}  // namespace

void MIPS::isel(IRModule& m, IRFunc& f, MFunc& mf) {
  // pic long jumps keep ra in t8
  ri.scratchFree[RC_INT] = pic ? 2 : 3;
  Sel s(m, f, mf, w64, bigEndian, ext & EXT_R1, ext & EXT_R2, ext & EXT_MSA, pic);
  s.tgt = this;
  s.run();
  // pic: the function's address from t9, which calls set (the MIPS ABI's
  // convention), after P_ENTRY
  if (s.base) {
    MInst c = mMV(s.base, T9);
    Vec<MInst>& e = mf.blocks[0].insts;
    u32 k = 0;
    while (k < e.n && e[k].op != P_ENTRY)
      k++;
    if (k == e.n)
      fatal("internal: no entry");
    c.line = e[k].line;
    c.file = e[k].file;
    e.insert(k + 1, c);
  }
}

}  // namespace mips
