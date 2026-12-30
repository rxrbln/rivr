// rivr - Analog Devices Blackfin instruction selection
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "bfin.h"
#include "codegen/isel.h"

namespace bfin {

namespace {

struct Sel : ISel {
  Sel(IRModule& m, IRFunc& fn, MFunc& out) : ISel(m, fn, out) {
    spReg = SP;
    slotOp = LEA;
    addrCls = RC_ADDR;
  }

  Vec<u8> inP;  // by instruction id: value lives in RC_ADDR (P0-P5)

  u8 cls(Inst* i) override {
    if (isVecTy(i->ty))
      return RC_INT;
    return i->id < inP.n && inP[i->id] ? RC_ADDR : RC_INT;
  }
  u8 rc(u32 r) const { return isVreg(r) ? mf.vregClass(r) : isP(r) ? (u8)RC_ADDR
                                                                   : (u8)RC_INT; }
  bool dispOk(i64 d) override { return fits16(d); }

  // Classify values that naturally live in pointer registers P0-P5:
  // slots, globals, functions, bases of memory accesses, indirect call targets,
  // and what they are computed from: phi webs and the sums and differences
  // feeding them. A pointer register read after a move from a data register
  // stalls four cycles (EE-197, register move latencies).
  RIVR_NOINLINE static bool canP(Inst* x) {
    if (x->ty != IT_W)
      return false;
    switch (x->op) {
    case ::Op::Slot:
    case ::Op::VaStack:
    case ::Op::Alloca:
    case ::Op::Global:
    case ::Op::Func:
    case ::Op::Add:
    case ::Op::Sub:
    case ::Op::Phi:
    case ::Op::Arg:
    case ::Op::Call:
    case ::Op::CallInd:
    case ::Op::CallRes: return true;
    case ::Op::Load: return x->size == 4;
    default: return false;
    }
  }

  RIVR_NOINLINE void classify() {
    u32 n = f.nextId;
    inP.assign(n, 0);
    Vec<u8> want;
    want.assign(n, 0);
    for (Block* b : f.blocks)
      for (Inst* i : b->insts) {
        bool lanes = i->op == ::Op::VLoad || i->op == ::Op::VStore;
        if (i->op == ::Op::Load || i->op == ::Op::Store || lanes) {
          Addr r = address(i->args[0], lanes ? 4 : i->size);
          if (r.base)
            want[r.base->id] = 1;
        } else if (i->op == ::Op::CallInd) {
          want[i->args[0]->id] = 1;
        } else if (i->op == ::Op::Slot || i->op == ::Op::Global || i->op == ::Op::Func) {
          want[i->id] = 1;
        }
      }
    // Propagate through Phis whose inputs are all P-capable or constants
    for (bool again = true; again;) {
      again = false;
      for (Block* b : f.blocks)
        for (Inst* i : b->insts) {
          if (!canP(i))
            continue;
          if (want[i->id] && !inP[i->id]) {
            inP[i->id] = 1;
            again = true;
          }
          if ((i->op == ::Op::Phi || i->op == ::Op::Add || i->op == ::Op::Sub) && inP[i->id]) {
            for (Inst* a : i->args)
              if (canP(a) && !inP[a->id]) {
                inP[a->id] = 1;
                again = true;
              }
          }
        }
    }
  }

  RIVR_NOINLINE u32 toR(Inst* x) {
    if (isC(x)) {
      u32 d = newV(RC_INT);
      putU(LI, d, (i32)x->imm);
      return d;
    }
    u32 r = v(x);
    if (rc(r) == RC_INT)
      return r;
    u32 d = newV(RC_INT);
    putI(P_MV, d, r);
    return d;
  }

  RIVR_NOINLINE u32 toP(Inst* x) {
    if (isC(x)) {
      u32 d = newV(RC_ADDR);
      putU(LI, d, (i32)x->imm);
      return d;
    }
    u32 r = v(x);
    if (rc(r) == RC_ADDR)
      return r;
    u32 d = newV(RC_ADDR);
    putI(P_MV, d, r);
    return d;
  }

  bool tailOk(Inst*) override { return true; }
  void tailCall(Inst* i) override { stdTailCall(i, P_TAIL); }

  void copyTo(u32 dst, Inst* x) override {
    if (isC(x)) {
      putU(LI, dst, (i32)x->imm);
      return;
    }
    putI(P_MV, dst, v(x));
  }

  bool foldsSelect(Inst* c) override { return isCmp(c->op); }

  void selRetAddr(u32 d) override { putI(P_MV, d, RETS); }
  void entry() override { stdEntry(P_ENTRY); }
  void selMov(u32 d, u32 s, u8) override { putI(P_MV, d, s); }

  void emitJump(u32 b) {
    putBr(P_J, b);
  }

  RIVR_NOINLINE void emitFrameAddr(u32 d, u32 slot, i64 disp, bool inarg = false) {
    MInst& m = putP(LEA);
    m.nd = 1;
    m.r[0] = d;
    m.sym = slot;
    m.imm = disp;
    m.flags = inarg ? MF_INARG : MF_FRAME;
  }

  // [Preg++]: the step and its operand in pointer registers; a store of the
  // base itself would read it while it steps
  bool updateOk(Inst* m, Inst* u, i64 c, bool pre) override {
    Inst* p = u->args[0];
    return ISel::updateOk(m, u, c, pre) && inP[u->id] && inP[p->id] && !(m->op == ::Op::Store && m->args[1] == p);
  }

  // up: the access steps its base (r is unused)
  RIVR_NOINLINE void emitLoad(u32 d, const Addr& r, u32 size, bool sgn, bool vol, const Update* up = nullptr) {
    Op op = size == 1 ? (sgn ? LD8S : LD8U) : size == 2 ? (sgn ? LD16S : LD16U)
                                                        : LD32;
    u32 ldDst = (op != LD32 && rc(d) != RC_INT) ? newV(RC_INT) : d;
    MInst m;
    m.op = op;
    m.nd = 1;
    m.nu = 1;
    m.r[0] = ldDst;
    if (up) {
      updateRegs(m, *up, false);
      m.aux = 1;
    } else if (r.slot >= 0) {
      m.r[1] = SP;
      m.sym = (u32)r.slot;
      m.flags = MF_FRAME;
    } else {
      m.r[1] = toP(r.base);
    }
    m.imm = r.disp;
    if (vol)
      m.flags |= MF_VOL;
    put(m);
    if (ldDst != d)
      putI(P_MV, d, ldDst);
  }

  RIVR_NOINLINE void emitStore(const Addr& r, Inst* val, u32 size, bool vol, const Update* up = nullptr) {
    Op op = size == 1 ? ST8 : size == 2 ? ST16
                                        : ST32;
    u32 vr = op == ST32 ? (isC(val) ? toR(val) : v(val)) : toR(val);
    MInst m;
    m.op = op;
    m.nd = 0;
    m.nu = 2;
    m.r[1] = vr;
    if (up) {
      updateRegs(m, *up, true);
      m.aux = 1;
    } else if (r.slot >= 0) {
      m.r[0] = SP;
      m.sym = (u32)r.slot;
      m.flags = MF_FRAME;
    } else {
      m.r[0] = toP(r.base);
    }
    m.imm = r.disp;
    if (vol)
      m.flags |= MF_VOL;
    put(m);
  }

  // Emit comparison setting CC; returns sense (1 = IF CC, 0 = IF !CC)
  RIVR_NOINLINE u8 emitCmp(Inst* cond) {
    Inst* a = cond->args[0];
    Inst* b = cond->args[1];
    u8 cc = CC_EQ, sense = 1;
    switch (cond->op) {
    case ::Op::Eq: cc = CC_EQ; break;
    case ::Op::Ne:
      cc = CC_EQ;
      sense = 0;
      break;
    case ::Op::LtS: cc = CC_LT; break;
    case ::Op::LeS: cc = CC_LE; break;
    case ::Op::LtU: cc = CC_LTU; break;
    case ::Op::LeU: cc = CC_LEU; break;
    default: fatal("internal: bfin cmp");
    }
    bool uns = cc == CC_LTU || cc == CC_LEU;
    if (isC(b)) {
      i32 k = (i32)b->imm;
      bool ok = uns ? ((u32)k <= 7) : (k >= -4 && k <= 3);
      if (ok) {
        u32 ra = isC(a) ? toR(a) : v(a);
        MInst& m = putP(CMPI);
        m.nu = 1;
        m.r[0] = ra;
        m.aux = cc;
        m.imm = k;
        return sense;
      }
    }
    // Both operands must be in the same register class
    bool useP = !isC(a) && !isC(b) && rc(v(a)) == RC_ADDR && rc(v(b)) == RC_ADDR;
    u32 ra = useP ? toP(a) : toR(a);
    u32 rb = useP ? toP(b) : toR(b);
    MInst& m = putP(CMP);
    m.nu = 2;
    m.r[0] = ra;
    m.r[1] = rb;
    m.imm = cc;
    return sense;
  }

  RIVR_NOINLINE u8 emitCond(Inst* c) {
    if (isCmp(c->op))
      return emitCmp(c);
    u32 r = isC(c) ? toR(c) : v(c);
    MInst& m = putP(CMPI);
    m.nu = 1;
    m.r[0] = r;
    m.aux = CC_EQ;
    m.imm = 0;
    return 0;  // IF !CC (i.e. != 0)
  }

  // the product of two halves (bit 0 of hi: a's high half, bit 1: b's)
  void mul16(u32 d, u32 a, u32 b, u32 hi, bool sgn) {
    MInst& m = putR(MUL16, d, a, b);
    m.imm = hi;
    m.aux = sgn;
  }

  // x is the extension of its low 16 bits (zero, or sign with sgn)
  RIVR_NOINLINE static bool half(Inst* x, bool sgn) {
    if (isC(x))
      return sgn ? fits16((i32)x->imm) : (u32)x->imm <= 0xFFFF;
    if (x->zeroAbove && x->zeroAbove <= (sgn ? 15u : 16u))
      return true;
    return sgn && ((x->op == ::Op::SExt && x->imm <= 16) || (x->op == ::Op::Load && x->size <= 2 && x->sign));
  }

  // The operands of sum or difference i through the sums and differences only
  // it uses, their products of 16-bit values first: true if an accumulator
  // sums two or more of these without saturating, sgn as signed values
  // (multiply-accumulate; a difference's left side may wrap below 0 only there)
  struct Term {
    Inst* x;
    bool neg, mul;
  };
  Vec<Term> terms;
  Vec<Inst*> inner;

  RIVR_NOINLINE bool macTerms(Inst* i, bool& sgn) {
    terms.clear();
    inner.clear();
    if (!M.level || i->ty != IT_W || inP[i->id])
      return false;
    terms.push(Term{i, false, false});
    u32 np = 0, pos = 0;
    bool uns = true, sg = true;
    for (u32 k = 0; k < terms.n;) {
      Term t = terms[k];
      Inst *x = t.x, *a = x->args.n > 1 ? x->args[0] : nullptr, *b = a ? x->args[1] : nullptr;
      bool own = x == i || (x->ty == IT_W && x->bb == i->bb && realUsers(x) == 1 && !inP[x->id]);
      if (own && (x->op == ::Op::Add || x->op == ::Op::Sub)) {
        if (x != i)
          inner.push(x);
        terms[k] = {a, t.neg, false};
        terms.push(Term{b, t.neg != (x->op == ::Op::Sub), false});
        continue;
      }
      if (own && x->op == ::Op::Mul && ((half(a, false) && half(b, false)) || (half(a, true) && half(b, true)))) {
        uns &= half(a, false) && half(b, false) && !t.neg;
        sg &= half(a, true) && half(b, true);
        pos += !t.neg;
        terms[k] = terms[np];
        terms[np++] = {x, t.neg, true};
      }
      k++;
    }
    sgn = !uns;
    if (np < 2 || (sgn && !sg))
      return false;
    // a sum of subtracted products is subtracted from an added operand
    bool add = pos;
    for (u32 k = np; !add && k < terms.n; k++)
      add = !terms[k].neg;
    u64 sum = 0;
    for (u32 k = 0; k < np; k++)
      sum += mag(terms[k].x->args[0], sgn) * mag(terms[k].x->args[1], sgn);
    return add && sum <= (sgn ? 0x7FFFFFFFu : 0xFFFFFFFFu);
  }

  // the largest magnitude of a 16-bit operand
  static u64 mag(Inst* x, bool sgn) {
    if (isC(x))
      return sgn && (i32)x->imm < 0 ? -(i64)(i32)x->imm : (u32)x->imm;
    return x->zeroAbove ? lowMask(x->zeroAbove) : 0x8000;
  }

  // an SAA chain over streams (the Programming Reference's SAD loop, 18-39):
  // each operand realigned from the aligned words at base + off + 4 j and that
  // + 3 (VLoad aux 3), j the chain's index, or none
  struct SadRow {
    Inst* base[2];
    i64 off[2];
    u32 n;
  };
  Vec<SadRow> rows;
  Vec<u32> rowAt;  // by VAccW id: 1 + its row at the chain's first, ~0u at the others

  static Inst* addrOf(Inst* a, i64& off) {
    for (off = 0; a->op == ::Op::Add && isC(a->args[1]); a = a->args[0])
      off += a->args[1]->imm;
    return a;
  }
  static bool alignedLoad(Inst* v) { return v->op == ::Op::VLoad && v->aux == 3; }
  RIVR_NOINLINE void sadRows(Block* b) {
    Vec<Inst*> c, lds;
    for (Inst* i : b->insts) {
      if (i->dead || i->op != ::Op::VAccW || accChain(i, false))
        continue;
      c.clear();
      for (Inst* x = i; x; x = accChain(x, true))
        c.push(x);
      SadRow r = {{nullptr, nullptr}, {0, 0}, c.n};
      bool ok = true;
      for (u32 k = 0; k < 2 && ok; k++)
        for (u32 j = 0; j < c.n && ok; j++) {
          Inst* x = k + 1 < c[j]->args.n ? c[j]->args[k + 1] : nullptr;
          if (!x) {
            ok = !r.base[k];
            continue;
          }
          i64 lo = 0, hi = 0;
          ok = x->op == ::Op::VRealign && realUsers(x) == 1 && alignedLoad(x->args[0]) && alignedLoad(x->args[1]);
          Inst* lb = ok ? addrOf(x->args[0]->args[0], lo) : nullptr;
          ok = ok && addrOf(x->args[1]->args[0], hi) == lb && hi == lo + 3 &&
               (!j || (lb == r.base[k] && lo == r.off[k] + 4 * (i64)j));
          if (ok && !j) {
            r.base[k] = lb;
            r.off[k] = lo;
          }
        }
      if (!ok || !r.base[0])
        continue;
      rowAt[i->id] = 1 + rows.n;
      rows.push(r);
      for (Inst* x : c) {
        rowAt[x->id] = x == i ? rowAt[i->id] : ~0u;
        for (u32 k = 1; k < x->args.n; k++) {
          folded[x->args[k]->id] = F_RAL;
          lds.push(x->args[k]->args[0]);
          lds.push(x->args[k]->args[1]);
        }
      }
    }
    for (Inst* v : lds) {
      bool all = true;
      for (Inst* u : v->users)
        if (!u->dead && u->op != ::Op::DbgValue && folded[u->id] != F_RAL)
          all = false;
      if (all)
        folded[v->id] = F_RAL;
    }
  }

  void prepare(Block* b) override {
    if (rowAt.n < f.nextId)
      rowAt.resize(f.nextId);
    sadRows(b);
    for (u32 k = b->insts.n; k--;) {
      Inst* i = b->insts[k];
      bool sgn;
      if (i->dead || folded[i->id] || (i->op != ::Op::Add && i->op != ::Op::Sub) || !macTerms(i, sgn))
        continue;
      for (Inst* x : inner)
        folded[x->id] = F_MAC;
      for (u32 j = 0; j < terms.n && terms[j].mul; j++)
        folded[terms[j].x->id] = F_MAC;
    }
  }

  // the sum prepare found: its products, with only constants and copies
  // between the accumulator's instructions, then the other operands. Two
  // constant factors share a register, the second in its high half
  RIVR_NOINLINE void mac(Inst* i) {
    bool sgn;
    macTerms(i, sgn);
    u32 np = 0, first = 0;
    while (np < terms.n && terms[np].mul)
      np++;
    while (first + 1 < np && terms[first].neg)
      first++;
    bool neg = terms[first].neg;
    Term t0 = terms[first];
    terms[first] = terms[0];
    terms[0] = t0;
    u32 left = terms.n - np, cur = left ? newV() : v(i), two = 0;
    bool high = false;
    for (u32 k = 0; k < np; k++) {
      Inst* b = terms[k].x->args[1];
      u32 ra = toR(terms[k].x->args[0]), j = k + 1, hi = high;
      while (j < np && !isC(terms[j].x->args[1]))
        j++;
      if (isC(b) && !high && j < np) {
        two = newV();
        putU(LI, two, (i32)((u32)b->imm & 0xFFFF) | (i32)((u32)terms[j].x->args[1]->imm << 16));
      }
      if (isC(b))
        high = !high && j < np;
      MInst& m = putR(MAC, cur, ra, isC(b) && (hi || high) ? two : toR(b));
      if (k + 1 < np) {
        m.nd = 0;
        m.r[0] = m.r[1];
        m.r[1] = m.r[2];
      }
      m.imm = k ? 1 + (terms[k].neg != neg) : 0;
      m.aux = sgn | (isC(b) && hi) << 1;
    }
    for (u32 k = np; neg && k < terms.n; k++)
      if (!terms[k].neg) {
        Term t = terms[k];
        terms[k] = terms[np];
        terms[np] = t;
        break;
      }
    for (u32 k = np; k < terms.n; k++) {
      Inst* x = terms[k].x;
      u32 d = --left ? newV() : v(i);
      i64 c = isC(x) ? (terms[k].neg ? -(i64)(i32)x->imm : (i32)x->imm) : 64;
      if (neg) {
        putR(SUB, d, toR(x), cur);
        neg = false;
      } else if (fits7(c)) {
        putI(P_MV, d, cur);
        if (c)
          putI(ADDI, d, d, c);
      } else {
        putR(terms[k].neg ? SUB : ADD, d, cur, toR(x));
      }
      cur = d;
    }
  }

  // SIGNBITS counts a word's sign bits less one, the leading zeros of half its
  // value; 0 is counted by a compare unless the word is known nonzero (narrower
  // fields expand.cc's, FT_CLZNZ)
  RIVR_NOINLINE void clz(Inst* i) {
    u32 x = toR(i->args[0]), t = newV(), c = newV();
    putI(P_MV, t, x);
    putI(SHRLI, t, t, 1);
    putI(SIGNBITS, c, t);
    if (i->sign) {
      putI(ZEXTW, v(i), c);
      return;
    }
    u32 lo = newV(), z = newV();
    putI(ZEXTW, lo, c);
    MInst& m = putP(CMPI);
    m.nu = 1;
    m.r[0] = x;
    m.aux = CC_EQ;
    MInst& c2 = putP(CC2D);
    c2.nd = 1;
    c2.r[0] = z;
    putR(ADD, v(i), lo, z);
  }

  RIVR_NOINLINE void addP(u32 d, Inst* a, Inst* b) {
    if (isC(b) && fits7((i32)b->imm)) {
      putI(P_MV, d, toP(a));
      if ((i32)b->imm != 0)
        putI(ADDI, d, d, (i32)b->imm);
      return;
    }
    // Check P + (x << 1) or P + (x << 2)
    auto shAdd = [&](Inst* base, Inst* off) -> bool {
      if (off->op == ::Op::Shl && isC(off->args[1]) && (off->args[1]->imm == 1 || off->args[1]->imm == 2)) {
        u32 _h0 = toP(off->args[0]);
        putR(off->args[1]->imm == 1 ? PADD1 : PADD2, d, toP(base), _h0);
        return true;
      }
      return false;
    };
    if (shAdd(a, b) || shAdd(b, a))
      return;
    u32 _h1 = toP(b);
    putR(PADD, d, toP(a), _h1);
  }

  void inst(Inst* i) override {
    if (i->op == ::Op::Phi || i->op == ::Op::SlotEnd)
      return;
    if (i->op == ::Op::CallRes) {
      putI(P_MV, v(i), R0 + callSig(i->args[0]).rets[(u32)i->imm].reg);
      return;
    }
    if (folded[i->id] == F_COND)
      return;
    Inst* a = i->args.n ? i->args[0] : nullptr;
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    switch (i->op) {
    case ::Op::Const:
      break;
    case ::Op::Arg: {
      const ArgLoc& l = paramLoc(i);
      if (l.stack) {
        MInst m;
        m.op = LD32;
        m.nd = 1;
        m.nu = 1;
        m.r[0] = v(i);
        m.r[1] = SP;
        m.imm = l.off;
        m.flags = MF_INARG;
        put(m);
      } else {
        putI(P_MV, v(i), argRegs[l.reg]);
      }
      break;
    }
    case ::Op::Slot:
      emitFrameAddr(v(i), (u32)i->imm, 0);
      break;
    case ::Op::Global: {
      MInst& m = putP(LA);
      m.nd = 1;
      m.r[0] = v(i);
      m.sym = (u32)i->imm;
      break;
    }
    case ::Op::Func: {
      MInst& m = putP(LAF);
      m.nd = 1;
      m.r[0] = v(i);
      m.sym = (u32)i->imm == FUNC_HERE ? mf.index : (u32)i->imm;
      if ((u32)i->imm == FUNC_HERE)
        m.flags |= MF_HERE;
      break;
    }
    case ::Op::Add: {
      u32 d = v(i);
      if (isVecTy(i->ty)) {
        u32 _h1 = toR(b);
        putR(VADD16, d, toR(a), _h1);
      } else if (folded[a->id] == F_MAC || folded[b->id] == F_MAC) {
        mac(i);
      } else if (rc(d) == RC_ADDR) {
        addP(d, a, b);
      } else if (isC(b) && fits7((i32)b->imm)) {
        putI(P_MV, d, toR(a));
        if ((i32)b->imm != 0)
          putI(ADDI, d, d, (i32)b->imm);
      } else {
        u32 _h2 = toR(b);
        putR(ADD, d, toR(a), _h2);
      }
      break;
    }
    case ::Op::Sub: {
      u32 d = v(i);
      if (isVecTy(i->ty)) {
        u32 _h3 = toR(b);
        putR(VSUB16, d, toR(a), _h3);
      } else if (folded[a->id] == F_MAC || folded[b->id] == F_MAC) {
        mac(i);
      } else if (rc(d) == RC_ADDR) {
        if (isC(b) && fits7((i32)(0 - (u32)b->imm))) {
          putI(P_MV, d, toP(a));
          if ((i32)b->imm != 0)
            putI(ADDI, d, d, (i32)(0 - (u32)b->imm));
        } else {
          putI(P_MV, d, toP(a));
          put2(PSUB, d, toP(b));
        }
      } else if (isC(b) && fits7((i32)(0 - (u32)b->imm))) {
        putI(P_MV, d, toR(a));
        if ((i32)b->imm != 0)
          putI(ADDI, d, d, (i32)(0 - (u32)b->imm));
      } else {
        u32 _h4 = toR(b);
        putR(SUB, d, toR(a), _h4);
      }
      break;
    }
    case ::Op::Mul: {
      u32 d = v(i);
      u32 ra = toR(a), rb = toR(b);
      bool sgn = !(half(a, false) && half(b, false));
      if (half(a, sgn) && half(b, sgn)) {
        mul16(d, ra, rb, 0, sgn);
        break;
      }
      putI(P_MV, d, ra);
      put2(MUL, d, rb);
      break;
    }
    case ::Op::MulHU: {
      u32 ra = toR(i->args[0]);
      putR(MULHU, v(i), ra, toR(i->args[1]));
      break;
    }
    case ::Op::Clz:
      clz(i);
      break;
    case ::Op::And:
    case ::Op::Or:
    case ::Op::Xor: {
      Op op = i->op == ::Op::And ? AND : i->op == ::Op::Or ? OR
                                                           : XOR;
      u32 _h5 = toR(b);
      putR(op, v(i), toR(a), _h5);
      break;
    }
    case ::Op::Shl:
    case ::Op::ShrL:
    case ::Op::ShrA: {
      u32 d = v(i);
      if (isVecTy(i->ty)) {
        // both halves by a constant: 16 or more leave nothing, or the sign alone
        u32 n = (u32)b->imm;
        if (!isC(b))
          fatal("internal: lanes shifted by a variable count");
        if (n >= 16 && i->op != ::Op::ShrA)
          putU(LI, d, 0);
        else if (!n)
          putI(P_MV, d, toR(a));
        else
          putI(i->op == ::Op::Shl ? VSHL16 : i->op == ::Op::ShrL ? VSHRL16
                                                                 : VSHRA16,
               d, toR(a), n < 15 ? n : 15);
        break;
      }
      putI(P_MV, d, toR(a));
      if (isC(b)) {
        u32 sh = (u32)b->imm & 31;
        if (sh) {
          Op op = i->op == ::Op::Shl ? SHLI : i->op == ::Op::ShrL ? SHRLI
                                                                  : SHRAI;
          putI(op, d, d, sh);
        }
      } else {
        // Mask count to 0..31 (Blackfin ALU2op shifts saturate at >=32)
        u32 cnt = newV();
        u32 m31 = newV();
        putU(LI, m31, 31);
        putR(AND, cnt, toR(b), m31);
        Op op = i->op == ::Op::Shl ? SHL : i->op == ::Op::ShrL ? SHRL
                                                               : SHRA;
        put2(op, d, cnt);
      }
      break;
    }
    case ::Op::Neg:
      if (isVecTy(i->ty)) {
        u32 z = newV();
        putU(LI, z, 0);
        putR(VSUB16, v(i), z, toR(a));
      } else {
        putI(NEG, v(i), toR(a));
      }
      break;
    case ::Op::Not:
      putI(NOT, v(i), toR(a));
      break;
    // ABS (V) saturates: the wrapping one is the greater of x and 0 - x
    case ::Op::Abs: {
      if (!isVecTy(i->ty)) {
        putI(ABS, v(i), toR(a));
        break;
      }
      u32 x = toR(a), z = newV(), n = newV();
      putU(LI, z, 0);
      putR(VSUB16, n, z, x);
      putR(VMAX16, v(i), x, n);
      break;
    }
    case ::Op::SMin: {
      u32 _h6 = toR(b);
      putR(VMIN16, v(i), toR(a), _h6);
    } break;
    case ::Op::SMax: {
      u32 _h7 = toR(b);
      putR(VMAX16, v(i), toR(a), _h7);
    } break;
    case ::Op::SExt:
    case ::Op::ZExt: {
      u32 d = v(i);
      u32 ra = toR(a);
      if (i->imm == 8)
        putI(i->op == ::Op::SExt ? SEXTB : ZEXTB, d, ra);
      else if (i->imm == 16)
        putI(i->op == ::Op::SExt ? SEXTW : ZEXTW, d, ra);
      else
        putI(P_MV, d, ra);
      break;
    }
    case ::Op::Eq:
    case ::Op::Ne:
    case ::Op::LtS:
    case ::Op::LeS:
    case ::Op::LtU:
    case ::Op::LeU: {
      u8 sense = emitCmp(i);
      if (!sense)
        putP(CCNOT);
      MInst& m = putP(CC2D);
      m.nd = 1;
      m.r[0] = v(i);
      break;
    }
    case ::Op::Select: {
      u32 d = v(i);
      u8 sense = emitCond(a);
      u32 tv = rc(d) == RC_ADDR ? toP(b) : toR(b);
      u32 fv = rc(d) == RC_ADDR ? toP(i->args[2]) : toR(i->args[2]);
      putI(P_MV, d, fv);
      MInst& m = put2(CCMV, d, tv);
      m.imm = sense;
      break;
    }
    case ::Op::Load: {
      Update up = update(i);
      emitLoad(v(i), up.u ? Addr() : address(a, i->size), i->size, i->sign, i->vol, up.u ? &up : nullptr);
      break;
    }
    case ::Op::Store: {
      Update up = update(i);
      emitStore(up.u ? Addr() : address(a, i->size), b, i->size, i->vol, up.u ? &up : nullptr);
      break;
    }
    case ::Op::Call:
    case ::Op::CallInd:
      stdCall(i, CALL, CALLR);
      break;
    case ::Op::Syscall:
      stdSyscall(i, EXCPT, P_MV, P0, R0, nullptr, 6);
      break;
    case ::Op::Br:
      emitJump(i->tgt[0]->id);
      break;
    case ::Op::CondBr: {
      u8 sense = emitCond(a);
      MInst& br = putP(BRCC);
      br.imm = sense;
      br.aux = i->aux;
      br.sym = i->tgt[0]->id;
      emitJump(i->tgt[1]->id);
      break;
    }
    case ::Op::JumpTable: {
      u32 tb = table(i->bb);
      u32 pTab = newV(RC_ADDR);
      MInst& la = putP(LAB);
      la.nd = 1;
      la.r[0] = pTab;
      la.sym = tb;
      u32 pEntry = newV(RC_ADDR);
      putR(PADD2, pEntry, pTab, toP(a));
      u32 pOff = newV(RC_ADDR);
      MInst ld;
      ld.op = LD32;
      ld.nd = 1;
      ld.nu = 1;
      ld.r[0] = pOff;
      ld.r[1] = pEntry;
      put(ld);
      u32 pDest = newV(RC_ADDR);
      putR(PADD, pDest, pTab, pOff);
      MInst& j = putP(JMPX);
      j.nu = 1;
      j.r[0] = pDest;
      break;
    }
    case ::Op::CountSet: {
      auto _h0 = toP(a);
      MInst& m = putP(LC0_SET);
      m.nu = 1;
      m.r[0] = _h0;
      break;
    }
    case ::Op::CountBr: {
      putBr(LC0_BR, i->tgt[0]->id);
      emitJump(i->tgt[1]->id);
      break;
    }
    case ::Op::Ret: stdRet(i, P_RET); break;
    // --- 2x16-bit DSP SIMD (in R0-R7) ---
    case ::Op::VLoad: {
      if (i->aux == 3) {
        u32 m = newV(RC_INT), p = newV(RC_INT), pa = newV(RC_ADDR);
        putU(LI, m, -4);
        putR(AND, p, toR(a), m);
        putI(P_MV, pa, p);
        MInst ld = mI(LD32, v(i), pa, 0);
        if (i->vol)
          ld.flags |= MF_VOL;
        put(ld);
        break;
      }
      Addr r = address(a, 4);
      emitLoad(v(i), r, 4, false, i->vol);
      break;
    }
    case ::Op::VStore: {
      Addr r = address(a, 4);
      emitStore(r, b, 4, i->vol);
      break;
    }
    // x in every lane: halves packed, a byte in both bytes of the halves first
    case ::Op::VSplat: {
      if (i->ty == IT_V32) {
        putI(P_MV, v(i), toR(a));
        break;
      }
      u32 s = toR(a);
      if (i->ty == IT_V8) {
        u32 z = newV(RC_INT), h = newV(RC_INT), o = newV(RC_INT);
        putI(ZEXTB, z, s, 0);
        putI(SHLI, h, z, 8);
        putR(OR, o, h, z);
        s = o;
      }
      putR(VPACKLL, v(i), s, s);
      break;
    }
    // VAccW: SAA of the bytes and the second operand's (none: zero, the bytes
    // themselves), realigned ones as rows (sadRows); a chain of them in a block
    // accumulates in A0 and A1, summed at its end and added to the accumulator
    case ::Op::VAccW: {
      Inst *pv = accChain(i, false), *nx = accChain(i, true), *root = i;
      u32 ra = rowAt[i->id];
      if (ra && ra != ~0u)
        sadRow(rows[ra - 1]);
      else if (!ra)
        saa(i, pv);
      if (nx)
        break;
      while (Inst* p = accChain(root, false))
        root = p;
      MInst e = mI(SAX, R0, R2, 0);
      e.nd = 2;
      e.nu = 0;
      put(e);
      u32 t = newV(RC_INT);
      putR(ADD, t, R0, R2);
      putR(ADD, v(i), toR(root->args[0]), t);
      break;
    }
    // the control of a realignment SAA takes: the address (its low two bits)
    case ::Op::VAlignCtl:
      putI(P_MV, v(i), toR(a));
      break;
    case ::Op::VRealign: {
      u32 m3 = newV(RC_INT), sh = newV(RC_INT), c32 = newV(RC_INT), rsh = newV(RC_INT);
      u32 lo = newV(RC_INT), hi = newV(RC_INT);
      putU(LI, m3, 3);
      putR(AND, sh, toR(i->args[2]), m3);
      putI(SHLI, sh, sh, 3);
      putU(LI, c32, 32);
      putR(SUB, rsh, c32, sh);
      putI(P_MV, lo, toR(a));
      put2(SHRL, lo, sh);
      putI(P_MV, hi, toR(b));
      put2(SHL, hi, rsh);
      putR(OR, v(i), lo, hi);
      break;
    }
    case ::Op::VRed: {
      u32 ra = toR(a), hi = newV(), sum = newV();
      putI(P_MV, hi, ra);
      putI(SHRLI, hi, hi, 16);
      putR(ADD, sum, ra, hi);
      putI(i->sign ? SEXTW : ZEXTW, v(i), sum);
      break;
    }
    case ::Op::Sp:
    case ::Op::StackSave: putI(P_MV, v(i), SP); break;
    case ::Op::StackRestore: putI(P_MV, SP, toP(a)).flags |= MF_SIDE; break;
    case ::Op::Alloca: {
      // above the outgoing arguments
      const i32 out = (i32)alignUp((i64)std::max(mf.outArgs, 12u), 4);
      u32 at = newV(RC_INT), low = newV(RC_INT), up = newV(RC_INT), down = newV(RC_INT);
      putI(P_MV, at, SP);
      putR(SUB, low, at, toR(a));
      putU(LI, up, out);
      putR(ADD, low, low, up);
      putI(SHRLI, low, low, 4);
      putI(SHLI, low, low, 4);
      putU(LI, down, -out);
      putR(ADD, at, low, down);
      putI(P_MV, SP, at).flags |= MF_SIDE;
      putI(P_MV, v(i), low);
      break;
    }
    case ::Op::DbgValue:
      dbg(i);
      break;
    default:
      fatal("internal: bfin cannot select op %d", (int)i->op);
    }
  }

  // a stream's address plus k in a new register
  RIVR_NOINLINE u32 plus(Inst* a, i64 k) {
    u32 d = newV(RC_INT);
    putI(P_MV, d, toR(a));
    if (fits7((i32)k)) {
      if (k)
        putI(ADDI, d, d, (i32)k);
    } else {
      u32 t = newV(RC_INT);
      putU(LI, t, (i32)k);
      putR(ADD, d, d, t);
    }
    return d;
  }
  // the chain of a SadRow as one SADROW: each stream's address and that of its last byte
  void sadRow(const SadRow& r) {
    MInst m = mI(SADROW, 0, 0, r.n);
    m.nd = m.nu = 0;
    for (u32 k = 0; k < 2; k++)
      if (r.base[k]) {
        m.r[m.nu++] = plus(r.base[k], r.off[k]);
        m.r[m.nu++] = plus(r.base[k], r.off[k] + 4 * (i64)r.n - 1);
        m.aux |= 1 << k;
      }
    put(m);
  }
  // one SAA of aligned words in R0 and R2 (pv: an SAA before it)
  void saa(Inst* i, Inst* pv) {
    putI(P_MV, R0, toR(i->args[1]));
    if (i->args.n > 2)
      putI(P_MV, R2, toR(i->args[2]));
    else
      putU(LI, R2, 0);
    MInst m = mI(SAA, 0, 0, 0);
    m.nd = m.nu = 0;
    m.aux = !pv;
    put(m);
  }

  // the VAccW before or after i in its accumulator chain in the block (its only
  // user), with only loads, realignments and sums of no products between,
  // which leave A0 and A1 alone (capped at 64 so 16-bit SAX halves never saturate)
  RIVR_NOINLINE Inst* accLink(Inst* i, bool next) {
    Inst* n = nullptr;
    Inst* u0 = next ? i : i->args[0];
    if (!next && u0->op != ::Op::VAccW)
      return nullptr;
    for (Inst* u : u0->users)
      if (!u->dead && u->op != ::Op::DbgValue) {
        if (n)
          return nullptr;
        n = u;
      }
    if (!n || n->op != ::Op::VAccW || n->args[0] != u0 || u0->bb != n->bb)
      return nullptr;
    Inst *a = u0, *b = n;
    bool in = false;
    for (Inst* x : i->bb->insts) {
      if (x == b)
        return next ? n : u0;
      if (x == a)
        in = true;
      else if (in && !x->dead && x->op != ::Op::Load && x->op != ::Op::VLoad && x->op != ::Op::Const && x->op != ::Op::DbgValue &&
               x->op != ::Op::VAlignCtl && x->op != ::Op::VRealign &&
               !((x->op == ::Op::Add || x->op == ::Op::Sub) && x->args[0]->op != ::Op::Mul && x->args[1]->op != ::Op::Mul))
        return nullptr;
    }
    return nullptr;
  }
  RIVR_NOINLINE Inst* accChain(Inst* i, bool next) {
    Inst* l = accLink(i, next);
    if (!l)
      return nullptr;
    u32 pos = 0;
    for (Inst* p = accLink(i, false); p; p = accLink(p, false))
      pos++;
    return (next ? (pos + 1) % 64 == 0 : pos % 64 == 0) ? nullptr : l;
  }

  u32 abiArgBit(const ArgLoc& l) override { return 1u << l.reg; }
  u32 abiReg(Inst* x) override { return isC(x) ? toR(x) : v(x); }
  void abiStoreArg(const ArgLoc& l, u32 val, u8, bool in) override { putS(ST32, SP, val, l.off).flags = in ? MF_INARG : 0; }
  u32 abiArgReg(const ArgLoc& l) override { return argRegs[l.reg]; }
  void abiMoveArg(const ArgLoc& l, u32 val, u8, bool) override { putI(P_MV, argRegs[l.reg], val); }
  void abiMoveRet(u32 dst, const ArgLoc& l, u8) override { putI(P_MV, dst, R0 + l.reg); }
  void abiCallInd(MInst& c, u32 tgt) override {
    if (rc(tgt) != RC_ADDR) {
      u32 p = newV(RC_ADDR);
      putI(P_MV, p, tgt);
      tgt = p;
    }
    c.nu = 1;
    c.r[0] = tgt;
  }
  u32 abiRetReg(const ArgLoc& l) override { return R0 + l.reg; }
  void run() {
    classify();
    ISel::run();
  }
};

}  // namespace

void BFIN::isel(IRModule& m, IRFunc& f, MFunc& mf) {
  Sel s(m, f, mf);
  s.tgt = this;
  s.run();
}

}  // namespace bfin
