// rivr - Motorola 68k instruction selection
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "m68k.h"
#include "codegen/isel.h"
#include "comp/simplify.h"

namespace m68k {

namespace {

struct Sel : ISel {
  Sel(IRModule& m, IRFunc& fn, MFunc& out, bool i, bool p, bool e, u32 x) : ISel(m, fn, out), ieee(i), pic(p), extended(e), m020(x & EXT_020), m040(x & EXT_040), m060(x & EXT_060) {
    rmw = rmwForms;
    nrmw = countof(rmwForms);
    spReg = SP;
    slotOp = LEA;
    laOp = P_LA;
    tlsOp = P_TLS;
    lafOp = P_LAF;
    addrCls = RC_ADDR;
    inargOff = 4;
    stLdW = LD32;
    stStW = ST32;
    stLdF32 = FLDS;
    stStF32 = FSTS;
    stLdF64 = FLDD;
    stStF64 = FSTD;
  }
  bool ieee;         // -mieee
  bool pic;          // globals PC-relative, never written through such operands
  bool extended;     // f128 values: the FPCR at extended precision
  bool m020;         // else the 68000
  bool m040, m060;   // without the instructions these CPUs lack
  u32 crSlot = 0;    // the caller's FPCR
  i32 fixSlot = -1;  // FFIX's slot: the result, the first operand

  Vec<u8> inA;       // by instruction: its value is computed in an address register
  i32 rndSlot = -1;  // the slot that rounds float results to their format

  u8 cls(Inst* i) override {
    if (isFloatTy(i->ty))
      return RC_FP;
    return i->id < inA.n && inA[i->id] ? RC_ADDR : RC_INT;
  }
  u8 rc(u32 r) { return isVreg(r) ? mf.vregClass(r) : r >= FP0 ? (u8)RC_FP
                                                  : r >= A0    ? (u8)RC_ADDR
                                                               : (u8)RC_INT; }
  RIVR_NOINLINE MInst& putMov(VReg d, VReg s) {
    u32 rs = s.get(this), rd = d.get(this);
    return putI(rc(rd) == RC_FP ? (u16)P_FMV : (u16)P_MV, rd, rs);
  }

  // --- register classes: a value an address register can compute goes
  // there when it is the base of memory accesses, the target of indirect
  // calls, or a phi web with one (its other values join it) ---
  RIVR_NOINLINE static bool canAddr(Inst* x) {
    if (x->ty != IT_W)
      return false;
    switch (x->op) {
    case ::Op::Add:
    case ::Op::Sub: return !carryUser(x);
    case ::Op::Arg:
    case ::Op::CallRes:
    case ::Op::Phi:
    case ::Op::Call:
    case ::Op::CallInd: return true;
    case ::Op::Load: return x->size == 4 || (x->size == 2 && x->sign);
    default: return false;
    }
  }
  // the access's base and index without shift are interchangeable: the
  // address register takes the pointer, as far as it is known
  RIVR_NOINLINE void classify() {
    u32 n = f.nextId;
    Vec<u8> want, ptr;
    Vec<u32> up;
    want.assign(n, 0);
    ptr.assign(n, 0);
    up.resize(n);
    for (u32 k = 0; k < n; k++)
      up[k] = k;
    auto find = [&](u32 x) { while (up[x] != x) x = up[x] = up[up[x]]; return x; };
    Vec<Pair<Inst*, Inst*>> pairs;
    auto access = [&](Inst* a, u32 size) {
      Addr r = address(a, size);
      if (!r.base)
        return;
      if (r.index && !r.shift) {
        pairs.push(makePair(r.base, r.index));
        return;
      }
      want[r.base->id] = 1;
    };
    Vec<Inst*> phis;
    for (Block* b : f.blocks)
      for (Inst* i : b->insts) {
        if (i->op == ::Op::Load || i->op == ::Op::Store)
          access(i->args[0], i->size);
        else if (i->op == ::Op::CallInd)
          want[i->args[0]->id] = 1;
        else if (i->op == ::Op::Phi) {
          phis.push(i);
          for (Inst* a : i->args)
            if (a->op != ::Op::Const && a->op != ::Op::Slot && a->op != ::Op::Global && a->op != ::Op::Func)
              up[find(a->id)] = find(i->id);
        }
      }
    // pointers: bases, addresses, sums and phis of them
    for (u32 k = 0; k < n; k++)
      ptr[k] = want[k];
    for (bool again = true; again;) {
      again = false;
      for (Block* b : f.blocks)
        for (Inst* i : b->insts) {
          bool p = ptr[i->id];
          if (i->op == ::Op::Slot || isData(i) || i->op == ::Op::Func)
            p = true;
          else if (i->op == ::Op::Add)
            p |= ptr[i->args[0]->id] || ptr[i->args[1]->id];
          else if (i->op == ::Op::Sub)
            p |= ptr[i->args[0]->id] && isC(i->args[1]);
          else if (i->op == ::Op::Phi)
            for (Inst* a : i->args)
              p |= ptr[a->id];
          if (p && !ptr[i->id]) {
            ptr[i->id] = 1;
            again = true;
          }
        }
      for (Inst* p : phis)
        if (ptr[p->id])
          for (Inst* a : p->args)
            if (!ptr[a->id] && a->op != ::Op::Const) {
              ptr[a->id] = 1;
              again = true;
            }
    }
    for (auto& pr : pairs) {
      Inst* b = ptr[pr.second->id] && !ptr[pr.first->id] ? pr.second : pr.first;
      want[b->id] = 1;
    }
    Vec<u8> web;
    web.assign(n, 0);
    for (u32 k = 0; k < n; k++)
      web[find(k)] |= want[k];
    inA.assign(n, 0);
    for (Block* b : f.blocks)
      for (Inst* i : b->insts)
        inA[i->id] = web[find(i->id)] && canAddr(i);
  }

  // --- registers of values ---

  RIVR_NOINLINE void fconst(u32 d, Inst* c) {
    u64 bits = (u64)c->imm;
    MInst m;
    m.op = FMOVEI;
    m.nd = 1;
    m.r[0] = d;
    if (c->ty == IT_F32) {
      m.imm = (i64)(bits & 0xffffffff);
      m.aux = 1;
      put(m);
      return;
    }
    // a double that a single holds exactly is the shorter immediate
    double x;
    memcpy(&x, &bits, 8);
    float s = (float)x;
    u32 sb;
    memcpy(&sb, &s, 4);
    if ((double)s == x && x == x) {
      m.imm = sb;
      m.aux = 1;
    } else
      m.imm = (i64)bits;
    put(m);
  }
  void selImm(u32 d, i64 v) override { putU(MOVEI, d, v); }
  void selFConst(u32 d, Inst* i) override { fconst(d, i); }
  void selMov(u32 d, u32 s, u8) override { putMov(d, s); }
  // the value in a register of class c, copied where it is in the other
  RIVR_NOINLINE u32 regc(Inst* i, u8 c) {
    if (isC(i) && !isFloatTy(i->ty)) {
      u32* shared = c == RC_ADDR ? absRegOf(i) : nullptr;
      if (shared && *shared)
        return *shared;
      u32 t = newV(c);
      putU(MOVEI, t, i->imm);
      if (shared)
        *shared = t;
      return t;
    }
    u32 r = reg(i);
    if (rc(r) == c)
      return r;
    u32 t = newV(c);
    putI(P_MV, t, r);
    return t;
  }
  u32 dr(Inst* i) { return regc(i, RC_INT); }
  u32 ar(Inst* i) { return regc(i, RC_ADDR); }

  // --- memory operands: (d, An), (d, An, Dn.l * 1/2/4/8), absolute
  // globals with an optional index; any 32-bit displacement (the 68020's
  // full extension word; the 68000: 16 bits, 8 with an index) ---
  bool dispOk(i64 d) override { return m020 ? fits32(d) : fits16(d); }
  bool dataNear(i64 d, u32) override { return fits16(d); }

  struct Mem {
    Addr r;
    u32 base = 0, index = 0;
    bool data = false;
  };
  // write: a destination, which PC-relative modes cannot be (pic)
  Mem memOf(Inst* a, u32 size, bool write = false, bool self = false) {
    Mem x;
    x.r = address(a, size, self);
    Addr& r = x.r;
    // an unshifted index that is in an address register is the base
    if (r.index && !r.shift && r.base && !isData(r.base) && cls(r.base) != RC_ADDR && !isC(r.index) &&
        r.index->op != ::Op::Slot && cls(r.index) == RC_ADDR)
      std::swap(r.base, r.index);
    if (r.slot >= 0)
      x.base = SP;
    else if (isData(r.base) && !(!m020 && r.index) && !(pic && write))
      x.data = true;
    else
      x.base = ar(r.base);
    // the 68000 adds an index to a register
    if (r.index && !m020 && (r.slot >= 0 || !fits8(r.disp))) {
      MInst m = mP(LEA);
      m.nd = 1;
      m.r[0] = newV(RC_ADDR);
      addBase(m, x);
      x.base = m.r[0];
      r.slot = -1;
      r.disp = 0;
      put(m);
    }
    if (r.index)
      x.index = dr(r.index);
    return x;
  }
  RIVR_NOINLINE void addBase(MInst& m, const Mem& x) {
    m.imm = x.r.disp;
    if (x.r.slot >= 0) {
      m.flags |= MF_FRAME;
      m.sym = (u32)x.r.slot;
    }
    if (x.data) {
      m.flags |= MF_DATA;
      m.sym = (u32)x.r.base->imm;
      return;
    }
    m.base = (u8)(m.nd + m.nu);
    m.r[m.nd + m.nu++] = x.base;
  }
  RIVR_NOINLINE void addIndex(MInst& m, const Mem& x) {
    if (!x.index)
      return;
    u32 k = m.nd + m.nu++;
    m.r[k] = x.index;
    m.setIndex(k, x.r.shift);
    m.flags |= x.r.far ? MF_FAR : 0;
  }

  // (an)+ and -(an): a step in an address register, no immediate stores
  bool updateOk(Inst* m, Inst* u, i64 c, bool pre) override {
    if (cls(u) != RC_ADDR || m->size == 12 || (m->op == ::Op::Store && !isFloatTy(m->args[1]->ty) && isC(m->args[1])))
      return false;
    return ISel::updateOk(m, u, c, pre);
  }
  RIVR_NOINLINE bool updateForm(MInst& m, Inst* i, bool store) {
    Update up = ISel::update(i);
    if (!up.u)
      return false;
    updateRegs(m, up, store);
    m.base = store ? 1 : 2;
    m.aux = up.pre ? AUX_PRE : AUX_POST;
    return true;
  }

  RIVR_NOINLINE void load(Inst* i) {
    MInst m;
    m.nd = 1;
    m.r[0] = v(i);
    if (isFloatTy(i->ty))
      m.op = i->ty == IT_F128 ? FLDX : i->size == 4 ? FLDS
                                                    : FLDD;
    else
      m.op = i->size == 1 ? (i->sign ? LD8S : LD8U) : i->size == 2 ? (i->sign ? LD16S : LD16U)
                                                                   : LD32;
    if (!updateForm(m, i, false)) {
      Mem x = memOf(i->args[0], i->size);
      addBase(m, x);
      addIndex(m, x);
    }
    put(m);
  }

  RIVR_NOINLINE void store(Inst* i) {
    Inst* val = i->args[1];
    if (folded[val->id] == F_RMW) {
      update(i, val);
      return;
    }
    MInst m;
    Mem x = memOf(i->args[0], i->size, true);
    u32 rv = 0;
    bool imm = !isFloatTy(val->ty) && isC(val);
    if (isFloatTy(val->ty)) {
      m.op = val->ty == IT_F128 ? FSTX : i->size == 4 ? FSTS
                                                      : FSTD;
      rv = reg(val);
    } else if (imm) {
      m.op = i->size == 1 ? STI8 : i->size == 2 ? STI16
                                                : STI32;
      m.aux = (u32)val->imm;
    } else {
      m.op = i->size == 1 ? ST8 : i->size == 2 ? ST16
                                               : ST32;
      rv = i->size == 1 ? dr(val) : reg(val);
    }
    m.r[1] = rv;
    if (updateForm(m, i, true)) {
      put(m);
      return;
    }
    m.r[1] = 0;
    if (i->vol)
      m.flags |= MF_VOL;
    addBase(m, x);
    if (!imm)
      m.r[m.nd + m.nu++] = rv;
    addIndex(m, x);
    put(m);
  }

  // --- memory operands: long words, floats of their format ---
  bool hasMemOps() override { return true; }
  bool memSource(Inst* u, Inst* l) override {
    Inst *a = u->args[0], *b = u->args.n > 1 ? u->args[1] : nullptr;
    if (isFloatTy(l->ty)) {
      switch (u->op) {
      case ::Op::FAdd:
      case ::Op::FMul: return dies(a == l ? b : a, u) && !fixed(u);
      case ::Op::FEq:
      case ::Op::FNe:
      case ::Op::FLt:
      case ::Op::FLe: return true;
      case ::Op::FSub:
      case ::Op::FDiv: return b == l && !fixed(u);
      default: return false;
      }
    }
    if (l->ty != IT_W || l->size != 4)
      return false;
    if (isCmp(u->op))
      return true;
    if (folded[u->id])
      return false;
    Inst* x = a == l ? b : a;
    switch (u->op) {
    // in an address register only a sum lea would take from two registers,
    // and only without a copy (ISel::dies)
    case ::Op::Add: {
      if (isC(x) || x->op == ::Op::Slot)
        return false;
      if (cls(u) != RC_ADDR)
        return true;
      Addr r = address(u, 4, true);
      return dies(x, u) && (!r.index || (!r.shift && !r.disp && r.slot < 0));
    }
    case ::Op::And:
    case ::Op::Or: return !isC(x);
    case ::Op::Sub: return b == l;
    case ::Op::Mul: return m020 && !isC(x);
    case ::Op::DivS:
    case ::Op::DivU: return m020 && b == l;
    default: return false;
    }
  }
  // m's memory operand is load l's, after its registers
  RIVR_NOINLINE void memAt(MInst& m, Inst* l) {
    Mem x = memOf(l->args[0], l->size);
    addBase(m, x);
    addIndex(m, x);
  }
  // d = a op [m], b the folded load after commuting; false without one
  RIVR_NOINLINE bool aluMem(u16 op, Inst* d, Inst* a, Inst* b, bool commut) {
    if (commut && memLoad(a))
      std::swap(a, b);
    if (!memLoad(b))
      return false;
    u32 rd = v(d);
    MInst m = m2(op, rd, 0);
    m.nu = 1;
    m.msize = b->size;
    memAt(m, b);
    copyTo(rd, a);
    put(m);
    return true;
  }
  // the store of u as one instruction on its memory
  RIVR_NOINLINE void update(Inst* s, Inst* u) {
    Inst* x = rmwOperand(u);
    bool imm = isC(x);
    MInst m = rmwInst(s, u, imm);
    u32 rx = imm ? 0 : dr(x);
    Mem mm = memOf(s->args[0], s->size, true);
    addBase(m, mm);
    if (!imm)
      m.r[m.nd + m.nu++] = rx;
    addIndex(m, mm);
    put(m);
  }

  // d = a op b in two-address form
  RIVR_NOINLINE void alu(u16 rr, u16 ri, Inst* d, Inst* a, Inst* b, bool commut, bool dataSrc) {
    if (commut && isC(a) && !isC(b))
      std::swap(a, b);
    u32 rd = v(d);
    if (ri != OP_COUNT && isC(b)) {
      copyTo(rd, a);
      put2i(ri, rd, b->imm);
      return;
    }
    u32 rb = dataSrc ? dr(b) : reg(b);
    copyTo(rd, a);
    put2(rr, rd, rb);
  }
  // add.l and sub.l into a data register setting X for the AddC or SubC
  // after them (kept though nothing else reads them)
  RIVR_NOINLINE void carry(u16 rm, u16 rr, u16 ri, Inst* d, Inst* a, Inst* b) {
    if (!aluMem(rm, d, a, b, rr == ADD))
      alu(rr, ri, d, a, b, rr == ADD, false);
    cb->insts.back().flags |= MF_VOL;
  }
  // sums in address registers are lea where they scale, add a constant
  // or a slot address (three-address)
  RIVR_NOINLINE void add(Inst* i) {
    if (carryUser(i)) {
      carry(ADDM, ADD, ADDIX, i, i->args[0], i->args[1]);
      return;
    }
    if (aluMem(ADDM, i, i->args[0], i->args[1], true))
      return;
    if (cls(i) != RC_ADDR) {
      alu(ADD, ADDI, i, i->args[0], i->args[1], true, false);
      return;
    }
    Mem x = memOf(i, 4, false, true);
    if (!x.index && !x.r.disp && x.r.slot < 0 && !x.data) {
      // a plain sum: the base's copy plus the other operand
      Inst *a = i->args[0], *b = i->args[1];
      if (cls(a) != RC_ADDR && cls(b) == RC_ADDR)
        std::swap(a, b);
      u32 rb = reg(b);
      copyTo(v(i), a);
      put2(ADD, v(i), rb);
      return;
    }
    MInst m = mP(LEA);
    m.nd = 1;
    m.r[0] = v(i);
    addBase(m, x);
    addIndex(m, x);
    put(m);
  }

  RIVR_NOINLINE void shift(Inst* i) {
    static const u16 rr[] = {LSL, LSR, ASR}, ri[] = {LSLI, LSRI, ASRI};
    u32 k = (u32)i->op - (u32)::Op::Shl;
    Inst *a = i->args[0], *b = i->args[1];
    if (isC(b)) {
      u32 s = (u32)b->imm & 31;
      copyTo(v(i), a);
      if (s)
        put2i(ri[k], v(i), s);
      return;
    }
    // counts modulo the word size, like the other targets (the 68k takes them modulo 64)
    u32 t = newV(), rb = dr(b);
    putU(MOVEI, t, 31);
    put2(AND, t, rb);
    copyTo(v(i), a);
    put2(rr[k], v(i), t);
  }

  RIVR_NOINLINE static u8 cond(::Op op) {
    switch (op) {
    case ::Op::Eq: return CEQ;
    case ::Op::Ne: return CNE;
    case ::Op::LtS: return CLT;
    case ::Op::LeS: return CLE;
    case ::Op::LtU: return CCS;
    case ::Op::LeU: return CLS;
    default: fatal("internal: bad compare");
    }
  }
  // the condition for swapped operands
  RIVR_NOINLINE static u8 mirror(u8 cc) {
    switch (cc) {
    case CLT: return CGT;
    case CLE: return CGE;
    case CCS: return CHI;
    case CLS: return CCC;
    default: return cc;
    }
  }
  // LtC: the flags of a - b by sub.l of the low and subx.l of the high words
  // (cmp sets no X)
  RIVR_NOINLINE u8 wideCmp(Inst* c) {
    Inst* bl = c->args[1];
    u32 lo = newV(), hi = newV(), rbl = isC(bl) ? 0u : reg(bl), rbh = dr(c->args[3]);
    copyTo(lo, c->args[0]);
    copyTo(hi, c->args[2]);
    MInst& s = isC(bl) ? put2i(SUBIX, lo, bl->imm) : put2(SUB, lo, rbl);
    s.flags |= MF_VOL;
    put2(SUBX, hi, rbh).flags |= MF_VOL;
    return c->imm ? (c->sign ? CGE : CCC) : (c->sign ? CLT : CCS);
  }
  // bits of data registers, a variable one or a tested one (btst)
  bool hasBit() override { return true; }
  bool bitOk(Inst* i, const Bit& r) override {
    return r.kind < Bit::LCLR && !r.ext && (r.kind == Bit::TEST || r.kind == Bit::EXT ? folded[i->id] == F_AND : r.n != nullptr);
  }
  bool testsAnd(Inst* a, Inst* u) override {
    Bit r;
    return M.level && u->op != ::Op::Select && singleBit(a, r) && (r.kind == Bit::TEST || r.kind == Bit::EXT);
  }
  RIVR_NOINLINE void bitOp(Inst* i, const Bit& r) {
    static const u16 ops[] = {BSET, BCLR, BCHG, BTST, BTST};
    u32 rn = r.n ? dr(r.n) : 0;
    MInst m = mP(ops[r.kind]);
    if (m.op == BTST) {
      m.r[m.nu++] = dr(r.x);
    } else {
      copyTo(v(i), r.x);
      m.nd = m.nu = 1;
      m.r[0] = m.r[1] = v(i);
    }
    if (r.n)
      m.r[m.nd + m.nu++] = rn;
    m.imm = r.k;
    put(m);
  }
  // the flags of the bit that And t tests (F_AND), else t's value
  RIVR_NOINLINE bool testBit(Inst* t) {
    if (folded[t->id] != F_AND)
      return false;
    if (const Bit* r = bitAt(t)) {
      bitOp(t, *r);
      return true;
    }
    folded[t->id] = 0;
    alu(AND, ANDI, t, t->args[0], t->args[1], true, true);
    return false;
  }
  // the flags of a - b for compare c; the condition that holds for c
  RIVR_NOINLINE u8 cmp(Inst* c) {
    if (c->op == ::Op::LtC)
      return wideCmp(c);
    Inst *a = c->args[0], *b = c->args[1];
    u8 cc = cond(c->op);
    if (Inst* t = tested(c); t && testBit(t))
      return cc;
    if (isC(a) && !isC(b)) {
      std::swap(a, b);
      cc = mirror(cc);
    }
    // a folded load: cmp.l <ea>, Rn as the second operand, else tst.l and
    // cmpi.l on it
    if (memLoad(a) && !isC(b)) {
      std::swap(a, b);
      cc = mirror(cc);
    }
    if (memLoad(b) || memLoad(a)) {
      MInst m = mP(memLoad(b) ? CMPM : isC(b) && !b->imm ? TSTM
                                                         : CMPIM);
      if (memLoad(b))
        m.r[m.nu++] = reg(a);
      else
        m.aux = (u32)b->imm;
      m.msize = 4;
      memAt(m, memLoad(b) ? b : a);
      put(m);
      return cc;
    }
    MInst m;
    m.r[0] = reg(a);
    if (isC(b) && !b->imm) {
      m.op = TST;
      m.nu = 1;
    } else if (isC(b) && fits32(b->imm)) {
      m.op = CMPI;
      m.nu = 1;
      m.imm = b->imm;
    } else {
      m.op = CMP;
      m.nu = 2;
      m.r[1] = reg(b);
    }
    put(m);
    return cc;
  }
  static u8 fcond(::Op op) {
    return op == ::Op::FEq ? FEQ : op == ::Op::FNe ? FNE
                               : op == ::Op::FLt   ? FOLT
                                                   : FOLE;
  }
  // the flags of a - b, b a register or a folded load; the predicate of c
  RIVR_NOINLINE u8 fcmp(Inst* c) {
    Inst *a = c->args[0], *b = c->args[1];
    u8 p = fcond(c->op);
    if (memLoad(a)) {
      std::swap(a, b);
      p = p == FOLT ? (u8)FOGT : p == FOLE ? (u8)FOGE
                                           : p;
    }
    MInst m = mP(memLoad(b) ? FCMPM : FCMP);
    m.nu = 1;
    m.r[0] = reg(a);
    if (memLoad(b)) {
      m.msize = b->size;
      memAt(m, b);
    } else
      m.r[m.nu++] = reg(b);
    put(m);
    return p;
  }

  // the mask -(a < b): scc and extb without neg
  bool hasFoldsUse() override { return true; }
  bool foldsUse(Inst* c, Inst* u) override { return u->op == ::Op::Neg && isCmp(c->op); }
  bool foldsBranch(Inst* c) override { return isCmp(c->op) || isFCmp(c->op) || c->op == ::Op::LtC; }
  RIVR_NOINLINE void branch(Inst* t) {
    Inst* c = t->args[0];
    MInst j = mP(BCC);
    j.sym = t->tgt[0]->id;
    if (folded[c->id] && isFCmp(c->op)) {
      j.imm = fcmp(c);
      j.op = FBCC;
    } else if (folded[c->id] && folded[c->id] != F_AND) {
      j.imm = cmp(c);
    } else if (testBit(c)) {
      j.imm = CNE;
    } else {
      u32 rc = reg(c);
      MInst& m = putP(TST);
      m.nu = 1;
      m.r[0] = rc;
      j.imm = CNE;
    }
    put(j);
    putBr(P_J, t->tgt[1]->id);
  }

  // --- 68881: registers are extended precision; with the FPCR at double
  // precision (_start) every result is rounded once to 53 bits, then to its
  // format through memory, which also gives the format's exponent range ---
  RIVR_NOINLINE void round(u32 d, u8 ty) {
    if (ty == IT_F128)
      return;
    if (m040) {
      putI(FMOVER, d, d).aux = rounded(ty);
      return;
    }
    MInst& m = put2(FRND, d, SP);
    m.flags = MF_FRAME;
    m.sym = cachedSlot(rndSlot, 8, 4);
    m.aux = ty == IT_F32 ? 4 : 8;
  }
  // -mieee: a double product or quotient rounds to 53 bits in the extended
  // exponent range, then again where subnormal; FFIX corrects it (sums and
  // singles round once as they are)
  // rounded to 53 bits by the FPCR also where it is at extended precision
  RIVR_NOINLINE MInst& prec(MInst& m, u8 ty) {
    if (m040)
      m.aux |= rounded(ty);
    else if (extended && ty != IT_F128)
      m.aux |= AUX_F64;
    return m;
  }
  // 68040: an operation rounds once to its format, its exponent range too (the
  // 68040 manual, 9.7.5)
  static u32 rounded(u8 ty) { return ty == IT_F32 ? AUX_FS : ty == IT_F64 ? AUX_FD
                                                                          : 0; }
  bool fixed(Inst* i) { return ieee && !m040 && i->ty == IT_F64 && (i->op == ::Op::FMul || i->op == ::Op::FDiv); }
  RIVR_NOINLINE u32 two31() {
    u32 c = newV(RC_FP);
    MInst& m = putU(FMOVEI, c, 0x4F000000);
    m.aux = 1;
    return c;
  }
  void fop(Inst* i) override {
    Inst* a = i->args[0];
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    switch (i->op) {
    case ::Op::FAdd:
    case ::Op::FSub:
    case ::Op::FMul:
    case ::Op::FDiv: {
      static const u16 ops[] = {FADD, FSUB, FMUL, FDIV};
      if ((i->op == ::Op::FAdd || i->op == ::Op::FMul) && realUsers(b) == 1 && b->bb == i->bb &&
          (realUsers(a) > 1 || a->bb != i->bb))
        std::swap(a, b);
      if (memLoad(a))
        std::swap(a, b);
      if (fixed(i)) {
        u32 ra = reg(a), rb = reg(b);
        auto _h0 = cachedSlot(fixSlot, 16, 8);
        MInst& st = putS(FSTD, SP, ra, 8);
        st.flags = MF_FRAME;
        st.sym = _h0;
        putMov(v(i), ra);
        prec(put2(ops[(u32)i->op - (u32)::Op::FAdd], v(i), rb), i->ty);
        MInst& x = put2(FFIX, v(i), rb);
        x.flags = MF_FRAME;
        x.sym = (u32)fixSlot;
        x.aux = i->op == ::Op::FMul;
        prec(x, i->ty);
        break;
      }
      if (memLoad(b)) {
        u32 ra = reg(a);
        MInst m = m2((u16)(FADDM + ((u32)i->op - (u32)::Op::FAdd)), v(i), 0);
        m.nu = 1;
        m.msize = b->size;
        memAt(m, b);
        putMov(v(i), ra);
        put(prec(m, i->ty));
      } else {
        u32 ra = reg(a), rb = reg(b);
        putMov(v(i), ra);
        prec(put2(ops[(u32)i->op - (u32)::Op::FAdd], v(i), rb), i->ty);
      }
      if (!m040)
        round(v(i), i->ty);
      break;
    }
    case ::Op::FNeg:
      putI(FNEG, v(i), reg(a)).aux = m040 ? rounded(i->ty) : 0;
      break;
    case ::Op::FAbs:
      putI(FABS, v(i), reg(a)).aux = m040 ? rounded(i->ty) : 0;
      break;
    case ::Op::FSqrt:
      prec(putI(FSQRT, v(i), reg(a)), i->ty);
      if (!m040)
        round(v(i), i->ty);
      break;
    case ::Op::FEq:
    case ::Op::FNe:
    case ::Op::FLt:
    case ::Op::FLe: {
      u8 p = fcmp(i);
      MInst& s = putP(FSCC);
      s.nd = 1;
      s.r[0] = v(i);
      s.imm = p;
      break;
    }
    // words convert exactly (unsigned ones are expand.cc's, but to f128: x - 2^31 + 2^31)
    case ::Op::IToF: {
      if (i->ty == IT_F128 && !i->sign) {
        u32 t = newV();
        copyTo(t, a);
        put2i(EORI, t, 0x80000000);
        putI(FFROMI, v(i), t);
        put2(FADD, v(i), two31());
        break;
      }
      MInst& m = putI(FFROMI, v(i), dr(a));
      if (i->ty == IT_F32 && m040)
        m.aux = AUX_FS;
      else if (i->ty == IT_F32)
        round(v(i), i->ty);
      break;
    }
    // signed words: truncated to an integer, then moved exactly
    case ::Op::FToI: {
      u32 t = newV(RC_FP);
      bool high = a->ty == IT_F128 && !i->sign;
      if (m040 && !m060) {
        u32 ra = reg(a), cr = newV();
        if (high)
          putMov(t, ra);
        MInst m;
        m.op = high ? FTOIU : FTOIZ;
        m.nd = high ? 3 : 2;
        m.nu = 1;
        m.r[0] = v(i);
        m.r[1] = cr;
        m.r[2] = high ? t : ra;
        m.r[3] = t;
        put(m);
        if (high)
          put2i(EORI, v(i), 0x80000000);
        break;
      }
      putI(FINTRZ, t, reg(a));
      if (high) {
        put2(FSUB, t, two31());
        putI(FTOI, v(i), t);
        put2i(EORI, v(i), 0x80000000);
        break;
      }
      putI(FTOI, v(i), t);
      break;
    }
    case ::Op::FConv:
      if (m040 && (i->ty == IT_F32 || a->ty == IT_F128)) {
        putI(FMOVER, v(i), reg(a)).aux = rounded(i->ty);
        break;
      }
      putMov(v(i), reg(a));
      if (i->ty == IT_F32 || a->ty == IT_F128)
        round(v(i), i->ty);
      break;
    default: fatal("internal: bad float operation");
    }
  }

  // --- calls: arguments in the outgoing area at sp, results in d0/d1 or
  // fp0/fp1, the result address in a1 ---
  static u32 retReg(const ArgLoc& l) { return l.fp ? FP0 + l.reg : D0 + l.reg; }
  static u32 bit(u32 r) { return r == D0 ? B_D0 : r == D1 ? B_D1
                                              : r == A0   ? B_A0
                                              : r == A1   ? B_A1
                                              : r == FP0  ? B_FP0
                                                          : B_FP1; }

  u32 abiArgBit(const ArgLoc&) override { return B_A1; }
  u32 abiArgReg(const ArgLoc&) override { return A1; }
  u32 abiRetReg(const ArgLoc& l) override { return retReg(l); }
  void abiCallInd(MInst& c, u32 tgt) override {
    if (rc(tgt) != RC_ADDR) {
      u32 t = newV(RC_ADDR);
      putI(P_MV, t, tgt);
      tgt = t;
    }
    c.nu = 1;
    c.r[0] = tgt;
  }
  u16 abiStackOp(const ArgLoc& l, u8 ty, bool load) override {
    return ty != IT_F128 ? ISel::abiStackOp(l, ty, load) : load ? (u16)FLDX
                                                                : (u16)FSTX;
  }
  MInst crAt(u16 op) {
    MInst m = mP(op);
    m.nu = 1;
    m.r[0] = SP;
    m.flags = MF_FRAME;
    m.sym = crSlot;
    return m;
  }
  // the callee at the caller's precision, its result taken at extended precision
  RIVR_NOINLINE void call(Inst* i) {
    stdCall(i, P_CALL, P_CALLR);
    if (!extended)
      return;
    u32 k = cb->insts.n - 1;
    while (cb->insts[k].op != P_CALL && cb->insts[k].op != P_CALLR)
      k--;
    MInst c = cb->insts[k], r = crAt(FLDCR), x = mP(FSETX);
    r.line = x.line = c.line;
    r.file = x.file = c.file;
    r.site = x.site = c.site;
    cb->insts.insert(k + 1, x);
    cb->insts.insert(k, r);
  }
  bool tailOk(Inst*) override { return !extended; }
  bool tailStack() override { return true; }
  void tailCall(Inst* i) override { stdTailCall(i, P_TAIL); }

  RIVR_NOINLINE void syscall(Inst* i) { stdSyscall(i, TRAP, P_MV, D0, D0, sysRegs, countof(sysRegs)); }

  // bfins of y's low bits, a field of y elsewhere extracted first (bfextu);
  // constants stay andi and ori, as short
  bool hasInsert() override { return m020; }
  bool insertOk(const Insert& r) override { return r.y; }
  // the field of x at lsb into the data register d
  void bfext(u32 d, u32 x, u32 lsb, u32 w, bool sgn) {
    auto _h0 = (32 - lsb - w) | w << 8;
    MInst& m = putI(sgn ? BFEXTS : BFEXTU, d, x);
    m.imm = _h0;
  }
  // a data register for i, moved to an address register i is in
  u32 dataV(Inst* i) { return rc(v(i)) == RC_INT ? v(i) : newV(RC_INT); }
  RIVR_NOINLINE void insert(Inst* i, const Insert& r) {
    u32 s = dr(r.y), d = dataV(i);
    if (r.off) {
      u32 t = newV(RC_INT);
      bfext(t, s, r.off, r.width, false);
      s = t;
    }
    copyTo(d, r.x);
    MInst& m = put2(BFINS, d, s);
    m.imm = (32 - r.lsb - r.width) | r.width << 8;
    if (d != v(i))
      putMov(v(i), d);
  }

  // --- 68000: products and quotients of 16-bit halves ---
  bool zext16(Inst* x) { return isC(x) ? !((u32)x->imm >> 16) : !(~knownZeroBits(x, 32, true) & 0xffff0000); }
  bool sext16(Inst* x) {
    return isC(x)                ? fits16((i32)x->imm)
           : x->op == ::Op::SExt ? x->imm <= 16
                                 : (x->op == ::Op::Load && x->sign && x->size <= 2) || !(~knownZeroBits(x, 32, true) & 0xffff8000);
  }
  // x's halves exchanged in a new register
  u32 swapped(u32 x) {
    u32 t = newV();
    putMov(t, x);
    put2i(ROLI, t, 16);
    return t;
  }
  // a b = al bl + (ah bl + al bh) 2^16
  RIVR_NOINLINE void mulW(Inst* i, Inst* a, Inst* b) {
    if (zext16(a))
      std::swap(a, b);
    bool zb = zext16(b), za = zb && zext16(a), s = !za && sext16(a) && sext16(b);
    u32 ra = dr(a), rb = dr(b), t = 0;
    if (!za && !s) {
      t = swapped(ra);
      put2(MULUW, t, rb);
      if (!zb) {
        u32 u = swapped(rb);
        put2(MULUW, u, ra);
        put2(ADD, t, u);
      }
      put2i(LSLI, t, 16);
    }
    putMov(v(i), ra);
    put2(s ? MULSW : MULUW, v(i), rb);
    if (t)
      put2(ADD, v(i), t);
  }
  // the high word: m = al bh + (al bl >> 16) fits a word, m += ah bl leaves a
  // carry c in X; ah bh + (c:m >> 16)
  RIVR_NOINLINE void mulHU(Inst* i, Inst* a, Inst* b) {
    u32 ra = dr(a), rb = dr(b), l = newV(), h = v(i);
    putMov(l, ra);
    put2(MULUW, l, rb);
    put2i(LSRI, l, 16);
    u32 m = swapped(rb), n = swapped(ra), c = newV(), p = newV();
    putMov(p, m);
    put2(MULUW, p, n);
    put2(MULUW, m, ra);
    put2(ADD, m, l);
    put2(MULUW, n, rb);
    putU(MOVEI, c, 0);
    put2(ADD, m, n).flags |= MF_VOL;
    put2(ADDX, c, c);
    put2(MOVEW, m, c);
    put2i(ROLI, m, 16);
    put2(ADD, p, m);
    putMov(h, p);
  }

  // the outcome of compare c in i's register, as 1 or as a mask
  void setCc(Inst* i, Inst* c, bool mask) {
    u8 cc = cmp(c);
    MInst& s = putP(SCC);
    s.nd = 1;
    s.r[0] = v(i);
    s.imm = cc;
    s.aux = mask;
  }

  void inst(Inst* i) override {
    Inst* a = i->args.n > 0 ? i->args[0] : nullptr;
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    if (const Insert* r = insertAt(i)) {
      insert(i, *r);
      return;
    }
    // bfextu and bfexts where a shift and a mask or two shifts would extract
    // (2 clocks of the 68060, its bit fields 6)
    Inst* x;
    u32 lsb, w;
    bool sgn;
    if (m020 && !m060 && bitField(i, 32, x, lsb, w, sgn) && inReg(x) && lsb + w < 32 && (lsb || (sgn && w != 8 && w != 16))) {
      u32 d = dataV(i);
      bfext(d, dr(x), lsb, w, sgn);
      if (d != v(i))
        putMov(v(i), d);
      return;
    }
    switch (i->op) {
    case ::Op::Const:
    case ::Op::Slot:
    case ::Op::Func:
    case ::Op::Global: break;
    case ::Op::Arg: {
      const ArgLoc& l = paramLoc(i);
      if (!l.stack) {
        putMov(v(i), A1);
        break;
      }
      // above the return address
      MInst m = mLd(abiStackOp(l, i->ty, true), v(i), SP, 4 + l.off);
      m.flags = MF_INARG;
      put(m);
      break;
    }
    case ::Op::CallRes: putMov(v(i), retReg(callSig(i->args[0]).rets[(u32)i->imm])); break;
    case ::Op::Sp: putMov(v(i), SP); break;
    case ::Op::Add: add(i); break;
    case ::Op::Sub:
      if (carryUser(i)) {
        carry(SUBM, SUB, SUBIX, i, a, b);
        break;
      }
      if (aluMem(SUBM, i, a, b, false))
        break;
      if (isC(b) && cls(i) == RC_ADDR && fits32(-b->imm)) {
        u32 _h1 = ar(a);
        MInst m = mLd(LEA, v(i), _h1, -b->imm);
        put(m);
      } else {
        alu(SUB, SUBI, i, a, b, false, false);
      }
      break;
    case ::Op::AddC:
      if (isK0(a))
        std::swap(a, b);
      // a + X as -(-a - X), without a register of zero
      if (isK0(b)) {
        copyTo(v(i), a);
        putI(NEGX, v(i), v(i));
        putI(NEG, v(i), v(i));
      } else {
        alu(ADDX, OP_COUNT, i, a, b, true, true);
      }
      break;
    case ::Op::SubC: alu(SUBX, OP_COUNT, i, a, b, false, true); break;
    case ::Op::Mul:
      if (!m020)
        mulW(i, a, b);
      else if (!aluMem(MULSM, i, a, b, true))
        alu(MULS, MULSI, i, a, b, true, true);
      break;
    case ::Op::DivS:
      if (!aluMem(DIVSM, i, a, b, false))
        alu(DIVS, OP_COUNT, i, a, b, false, true);
      break;
    case ::Op::DivU:
      if (!m020) {
        // in the helpers only, whose quotients have 16 bits
        alu(DIVUW, OP_COUNT, i, a, b, false, true);
        put2(ZEXTW, v(i), 0).nu = 1;
      } else if (!aluMem(DIVUM, i, a, b, false))
        alu(DIVU, OP_COUNT, i, a, b, false, true);
      break;
    case ::Op::RemS:
    case ::Op::RemU:
    case ::Op::MulHU: {
      if (i->op == ::Op::MulHU && (!m020 || m060)) {
        mulHU(i, a, b);
        break;
      }
      if (!m020) {
        alu(DIVUW, OP_COUNT, i, a, b, false, true);
        put2i(LSRI, v(i), 16);
        break;
      }
      // two results: the remainder (high product) in r[0], the quotient (low) in r[1]
      u32 rb = dr(b), q = newV();
      copyTo(q, a);
      MInst m;
      m.op = i->op == ::Op::RemS ? DIVSL : i->op == ::Op::RemU ? DIVUL
                                                               : MULUL;
      m.nd = 2;
      m.nu = 2;
      m.r[0] = v(i);
      m.r[1] = q;
      m.r[2] = q;
      m.r[3] = rb;
      put(m);
      break;
    }
    case ::Op::And:
      if (const Bit* r = bitAt(i))
        bitOp(i, *r);
      else if (!aluMem(ANDM, i, a, b, true))
        alu(AND, ANDI, i, a, b, true, true);
      break;
    case ::Op::Or:
      if (const Bit* r = bitAt(i))
        bitOp(i, *r);
      else if (!aluMem(ORM, i, a, b, true))
        alu(OR, ORI, i, a, b, true, true);
      break;
    case ::Op::Xor:
      if (const Bit* r = bitAt(i))
        bitOp(i, *r);
      else
        alu(EOR, EORI, i, a, b, true, true);
      break;
    case ::Op::Shl:
    case ::Op::ShrL:
    case ::Op::ShrA: shift(i); break;
    case ::Op::RotL:
    case ::Op::RotR: {
      bool left = i->op == ::Op::RotL;
      if (isC(b)) {
        u32 s = (u32)b->imm & 31;
        copyTo(v(i), a);
        if (s)
          put2i(left ? ROLI : RORI, v(i), s);
      } else {
        u32 rb = dr(b);
        copyTo(v(i), a);
        put2(left ? ROL : ROR, v(i), rb);
      }
      break;
    }
    case ::Op::Clz: {
      u32 d = dataV(i);
      putI(BFFFO, d, dr(a));
      if (d != v(i))
        putMov(v(i), d);
      break;
    }
    case ::Op::Neg:
      if (folded[a->id]) {
        setCc(i, a, true);
        break;
      }
      [[fallthrough]];
    case ::Op::Not:
    case ::Op::SExt:
    case ::Op::ZExt:
    case ::Op::Bswap: {
      u16 op = i->op == ::Op::Neg ? NEG : i->op == ::Op::Not ? NOT
                                      : i->op == ::Op::SExt  ? (i->imm == 8 ? EXTB : EXTW)
                                      : i->op == ::Op::ZExt  ? (i->imm == 8 ? ZEXTB : ZEXTW)
                                                             : (i->imm == 16 ? BSWAP16 : BSWAP32);
      copyTo(v(i), a);
      MInst m;
      m.op = op;
      m.nd = 1;
      m.nu = 1;
      m.r[0] = m.r[1] = v(i);
      put(m);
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
        setCc(i, i, false);
      break;
    case ::Op::Load: load(i); break;
    case ::Op::Store: store(i); break;
    case ::Op::Call:
    case ::Op::CallInd: call(i); break;
    case ::Op::Syscall: syscall(i); break;
    case ::Op::AtomicRmw:
    case ::Op::AtomicCmpXchg: stdAtomic(i, {ATOMIC_RMW, ATOMIC_CAS, A0, D1, D0, D1, D0}); break;
    case ::Op::Br: {
      putBr(P_J, i->tgt[0]->id);
      break;
    }
    case ::Op::CondBr: branch(i); break;
    // the table holds the targets' offsets from its start
    case ::Op::JumpTable: {
      u32 t = newV(RC_ADDR), e = newV(), x = dr(a);
      auto _h0 = table(i->bb);
      MInst& l = putP(LEAB);
      l.nd = 1;
      l.r[0] = t;
      l.sym = _h0;
      MInst ld = mLd(LD32, e, t, 0);
      ld.nu = 2;
      if (!m020) {
        u32 s = newV();
        putMov(s, x);
        put2i(LSLI, s, 2);
        x = s;
      }
      ld.r[2] = x;
      ld.index = 2;
      ld.shift = m020 ? 2 : 0;
      put(ld);
      MInst& j = putP(JMPX);
      j.nu = 2;
      j.r[0] = t;
      j.r[1] = e;
      break;
    }
    case ::Op::Ret: {
      MInst r = mP(P_RET);
      for (u32 k = 0; k < i->args.n; k++) {
        const ArgLoc& l = f.abi.rets[k];
        u32 rr = retReg(l);
        copyTo(rr, i->args[k]);
        r.aux |= bit(rr);
        // pointers in a0 as well
        if (l.ptr) {
          putI(P_MV, A0, rr);
          r.aux |= B_A0;
        }
      }
      if (extended)
        put(crAt(FLDCR));
      put(r);
      break;
    }
    default: fatal("internal: unexpected '%s' for this target", opName(i->op));
    }
  }

  void entry() override {
    stdEntry(P_ENTRY);
    if (!extended)
      return;
    crSlot = mf.slots.n;
    mf.slots.push(MSlot{4, 4, 0});
    put(crAt(FSVCR));
    putP(FSETX);
  }
};

}  // namespace

void M68K::isel(IRModule& m, IRFunc& f, MFunc& mf) {
  extended = false;
  for (Block* b : f.blocks)
    for (Inst* i : b->insts) {
      extended |= i->ty == IT_F128;
      for (Inst* a : i->args)
        extended |= a->ty == IT_F128;
    }
  Sel s(m, f, mf, ieee, this->pic && ext & EXT_020, extended, ext);
  s.tgt = this;
  s.classify();
  s.run();
}

}  // namespace m68k
