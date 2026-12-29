// rivr - eBPF instruction selection (64-bit, two-address ALU, negative frame offsets from r10)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "bpf.h"
#include "codegen/isel.h"

namespace bpf {

namespace {

struct Sel : ISel {
  u32 exts;
  struct JtFix {
    static constexpr bool relocatable = true;
    u32 blk, idx;
    Vec<u32> targets;
  };
  Vec<JtFix> jtFixes;
  Sel(IRModule& m, IRFunc& fn, MFunc& out, u32 ext) : ISel(m, fn, out), exts(ext) {
    spReg = R10;
    slotOp = LASLOT;
    laOp = LA;
    lafOp = LAF;
  }

  bool foldsSelect(Inst* c) override { return isCmp(c->op); }
  bool testsAnd(Inst*, Inst* u) override { return isCmp(u->op); }

  u8 cls(Inst* i) override {
    if (isVecTy(i->ty))
      fatal("internal: no vector registers on bpf");
    return RC_INT;
  }

  RIVR_NOINLINE void emitImm(u32 dst, i64 imm) {
    if (fits32(imm))
      putU(MOV64I, dst, imm);
    else if ((u64)imm <= UINT32_MAX)
      putU(MOV32I, dst, (i32)(u32)imm);
    else
      putU(LDDW, dst, imm);
  }

  void selImm(u32 d, i64 v) override { emitImm(d, v); }
  u32 selSlot(u32 slot) override {
    u32 t = newV();
    MInst& m = putFrame(LASLOT, t, R10, slot);
    m.base = 1;
    return t;
  }
  void selMov(u32 d, u32 s, u8) override { putI(P_MV, d, s); }

  bool dispOk(i64 d) override { return fits16(d); }

  RIVR_NOINLINE void addBase(MInst& m, Inst* a, u32 size) {
    u32 bi = m.nd + m.nu++;
    placeAddr(address(a, size), m, bi, size);
    m.base = (u8)bi;
  }

  RIVR_NOINLINE void load(Inst* i) {
    bool v4 = (exts & EXT_V4) != 0;
    u32 d = v(i);
    MInst m;
    if (i->sign && i->size < 8 && v4)
      m.op = i->size == 1 ? LDXSB : i->size == 2 ? LDXSH
                                                 : LDXSW;
    else
      m.op = i->size == 1 ? LDXB : i->size == 2 ? LDXH
                               : i->size == 4   ? LDXW
                                                : LDXDW;
    m.nd = 1;
    m.r[0] = d;
    addBase(m, i->args[0], i->size);
    put(m);
    if (i->sign && i->size < 8 && !v4) {
      u32 sh = 64 - i->size * 8u;
      put2i(LSH64I, d, sh);
      put2i(ARSH64I, d, sh);
    }
  }

  RIVR_NOINLINE void store(Inst* i) {
    Inst* val = i->args[1];
    MInst m;
    if (isC(val) && fits32w(val->imm, i->size < 8)) {
      m.op = i->size == 1 ? STB : i->size == 2 ? STH
                              : i->size == 4   ? STW
                                               : STDW;
      addBase(m, i->args[0], i->size);
      // Keep disp in imm (so patchFrame adjusts it for MF_FRAME) and store value in coff.
      m.coff = (i32)val->imm;
      put(m);
      return;
    }
    u32 rv = reg(val);
    m.op = i->size == 1 ? STXB : i->size == 2 ? STXH
                             : i->size == 4   ? STXW
                                              : STXDW;
    addBase(m, i->args[0], i->size);
    m.r[m.nd + m.nu++] = rv;
    put(m);
  }

  // Two-address ALU: d = a op b
  RIVR_NOINLINE void alu(u16 rr, u16 ri, Inst* d, Inst* a, Inst* b, bool commut) {
    if (commut && isC(a) && !isC(b))
      std::swap(a, b);
    u32 rd = v(d);
    bool w32 = d->imm == 32;
    if (ri != OP_COUNT && isC(b) && fits32w(b->imm, w32)) {
      copyTo(rd, a);
      put2i(ri, rd, (i32)b->imm);
      return;
    }
    u32 rb = reg(b);
    copyTo(rd, a);
    put2(rr, rd, rb);
  }

  // 64x64 -> high 64 unsigned (and signed) multiply via 32-bit halves
  RIVR_NOINLINE void mulHi(Inst* i, bool sgn) {
    u32 d = v(i);
    u32 a = newV(), b = newV();
    copyTo(a, i->args[0]);
    copyTo(b, i->args[1]);
    u32 al = newV(), ah = newV(), bl = newV(), bh = newV();
    putI(MOV32, al, a);
    putI(P_MV, ah, a);
    put2i(RSH64I, ah, 32);
    putI(MOV32, bl, b);
    putI(P_MV, bh, b);
    put2i(RSH64I, bh, 32);
    u32 lo = newV(), m1 = newV(), m2 = newV(), hi = newV();
    putI(P_MV, lo, al);
    put2(MUL64, lo, bl);
    put2i(RSH64I, lo, 32);
    putI(P_MV, m1, ah);
    put2(MUL64, m1, bl);
    put2(ADD64, m1, lo);
    putI(MOV32, m2, m1);
    put2i(RSH64I, m1, 32);
    u32 t = newV();
    putI(P_MV, t, al);
    put2(MUL64, t, bh);
    put2(ADD64, m2, t);
    put2i(RSH64I, m2, 32);
    putI(P_MV, hi, ah);
    put2(MUL64, hi, bh);
    put2(ADD64, hi, m1);
    put2(ADD64, hi, m2);
    if (sgn) {
      u32 sa = newV(), sb = newV();
      putI(P_MV, sa, a);
      put2i(ARSH64I, sa, 63);
      put2(AND64, sa, b);
      put2(SUB64, hi, sa);
      putI(P_MV, sb, b);
      put2i(ARSH64I, sb, 63);
      put2(AND64, sb, a);
      put2(SUB64, hi, sb);
    }
    putI(P_MV, d, hi);
  }

  // Branchless 64-bit signed div/rem for baseline eBPF (without ISA v4 sdiv/smod)
  RIVR_NOINLINE void sdivRem(Inst* i, bool rem) {
    bool w32 = i->imm == 32;
    u32 d = v(i);
    if (exts & EXT_V4) {
      u16 rr = rem ? (w32 ? SMOD32 : SMOD64) : (w32 ? SDIV32 : SDIV64);
      u16 ri = rem ? (w32 ? SMOD32I : SMOD64I) : (w32 ? SDIV32I : SDIV64I);
      alu(rr, ri, i, i->args[0], i->args[1], false);
      if (w32 && !(i->lowBits && i->lowBits <= 32))
        putI(MOVSX, d, d, 32);
      return;
    }
    u32 a = newV(), b = newV(), sa = newV(), sb = newV();
    copyTo(a, i->args[0]);
    copyTo(b, i->args[1]);
    if (w32) {
      put2i(LSH64I, a, 32);
      put2i(ARSH64I, a, 32);
      put2i(LSH64I, b, 32);
      put2i(ARSH64I, b, 32);
    }
    putI(P_MV, sa, a);
    put2i(ARSH64I, sa, 63);
    put2(XOR64, a, sa);
    put2(SUB64, a, sa);
    putI(P_MV, sb, b);
    put2i(ARSH64I, sb, 63);
    put2(XOR64, b, sb);
    put2(SUB64, b, sb);
    put2(rem ? MOD64 : DIV64, a, b);
    if (!rem)
      put2(XOR64, sa, sb);
    put2(XOR64, a, sa);
    put2(SUB64, a, sa);
    putI(P_MV, d, a);
  }

  static u8 cmpCond(::Op op) {
    switch (op) {
    case ::Op::Eq: return CEQ;
    case ::Op::Ne: return CNE;
    case ::Op::LtS: return CLTS;
    case ::Op::LeS: return CLES;
    case ::Op::LtU: return CLTU;
    case ::Op::LeU: return CLEU;
    default: return CNE;
    }
  }

  static u8 swapCond(u8 c) {
    u8 w = c & CW32;
    switch (c & ~CW32) {
    case CLTS: return CGTS | w;
    case CLES: return CGES | w;
    case CGTS: return CLTS | w;
    case CGES: return CLES | w;
    case CLTU: return CGTU | w;
    case CLEU: return CGEU | w;
    case CGTU: return CLTU | w;
    case CGEU: return CLEU | w;
    default: return c;
    }
  }

  // Prepare compare operands (a cc b), moving a fits32(w) constant to the right.
  // Also recognizes Eq/Ne of a folded And against 0 for native BPF_JSET.
  void prepCmp(Inst* c, Inst*& a, Inst*& b, u8& cc) {
    if (Inst* ta = tested(c)) {
      a = ta->args[0];
      b = ta->args[1];
      cc = c->op == ::Op::Eq ? CNSET : CSET;
      bool w32 = ta->imm == 32 || c->imm == 32;
      if (w32)
        cc |= CW32;
      if (isC(a) && fits32w(a->imm, w32) && !(isC(b) && fits32w(b->imm, w32)))
        std::swap(a, b);
      return;
    }
    a = c->args[0];
    b = c->args[1];
    cc = cmpCond(c->op);
    bool w32 = c->imm == 32;
    if (w32)
      cc |= CW32;
    if (isC(a) && fits32w(a->imm, w32) && !(isC(b) && fits32w(b->imm, w32))) {
      std::swap(a, b);
      cc = swapCond(cc);
    }
  }

  RIVR_NOINLINE void selectCmp(Inst* c) {
    Inst *a, *b;
    u8 cc;
    prepCmp(c, a, b, cc);
    u32 rd = v(c);
    if (isC(b) && fits32w(b->imm, (cc & CW32) != 0)) {
      u32 ra = reg(a);
      MInst m = mI(SETCCI, rd, ra, (i32)b->imm);
      m.aux = cc;
      put(m);
    } else {
      u32 ra = reg(a), rb = reg(b);
      MInst m = mR(SETCC, rd, ra, rb);
      m.aux = cc;
      put(m);
    }
  }

  RIVR_NOINLINE void emitJcc(Inst* a, Inst* b, u8 cc, u32 tgt) {
    MInst j;
    if (isC(b) && fits32w(b->imm, (cc & CW32) != 0)) {
      j.op = JCCI;
      j.nu = 1;
      j.r[0] = reg(a);
      j.imm = (i32)b->imm;
    } else {
      j.op = JCC;
      j.nu = 2;
      j.r[0] = reg(a);
      j.r[1] = reg(b);
    }
    j.aux = cc;
    j.sym = tgt;
    put(j);
  }

  RIVR_NOINLINE void branch(Inst* t) {
    Inst* c = t->args[0];
    u32 tgt = t->tgt[0]->id;
    if (folded[c->id]) {
      Inst *a, *b;
      u8 cc;
      prepCmp(c, a, b, cc);
      emitJcc(a, b, cc, tgt);
      return;
    }
    MInst j;
    j.op = JCCI;
    j.nu = 1;
    j.r[0] = reg(c);
    j.imm = 0;
    j.aux = CNE;
    j.sym = tgt;
    put(j);
  }

  RIVR_NOINLINE void condBr(Inst* t) {
    Inst* c = t->args[0];
    // For Eq(And(x, y), 0), swap targets so the conditional jump uses 1-insn JSET.
    if (folded[c->id] && tested(c) && c->op == ::Op::Eq) {
      Inst *a, *b;
      u8 cc;
      prepCmp(c, a, b, cc);
      emitJcc(a, b, invCond(cc), t->tgt[1]->id);
      putBr(P_J, t->tgt[0]->id);
      return;
    }
    branch(t);
    putBr(P_J, t->tgt[1]->id);
  }

  static bool isZeroExt32(Inst* x) {
    switch (x->op) {
    case ::Op::Const: return (u64)x->imm <= UINT32_MAX;
    case ::Op::Load: return !x->sign && x->size <= 4;
    case ::Op::AtomicRmw:
    case ::Op::AtomicCmpXchg: return x->size == 4;
    case ::Op::ZExt: return x->imm <= 32;
    case ::Op::Bswap: return x->imm && x->imm <= 32;
    case ::Op::Eq:
    case ::Op::Ne:
    case ::Op::LtS:
    case ::Op::LeS:
    case ::Op::LtU:
    case ::Op::LeU: return true;
    case ::Op::Add:
    case ::Op::Sub:
    case ::Op::Mul:
    case ::Op::DivU:
    case ::Op::RemU:
    case ::Op::Or:
    case ::Op::And:
    case ::Op::Xor:
    case ::Op::Shl:
    case ::Op::ShrL:
    case ::Op::ShrA:
    case ::Op::Neg:
    case ::Op::Not: return x->imm == 32;
    default: return false;
    }
  }

  RIVR_NOINLINE void extend(Inst* i) {
    u32 bits = (u32)i->imm, d = v(i);
    if (bits >= 64) {
      copyTo(d, i->args[0]);
      return;
    }
    if (i->op == ::Op::ZExt) {
      if (bits == 32) {
        if (isC(i->args[0]))
          putU(MOV32I, d, (i32)(u32)i->args[0]->imm);
        else if (isZeroExt32(i->args[0]))
          putI(P_MV, d, reg(i->args[0]));
        else
          putI(MOV32, d, reg(i->args[0]));
        return;
      }
      copyTo(d, i->args[0]);
      if (bits < 32) {
        put2i(AND64I, d, (i64)((1ull << bits) - 1));
      } else {
        put2i(LSH64I, d, 64 - bits);
        put2i(RSH64I, d, 64 - bits);
      }
      return;
    }
    if ((exts & EXT_V4) && (bits == 8 || bits == 16 || bits == 32)) {
      putI(MOVSX, d, reg(i->args[0]), (i64)bits);
      return;
    }
    copyTo(d, i->args[0]);
    put2i(LSH64I, d, 64 - bits);
    put2i(ARSH64I, d, 64 - bits);
  }

  static u32 bit(u32 p) { return 1u << p; }
  u32 abiArgBit(const ArgLoc& l) override { return bit(R1 + l.reg); }
  void abiStoreArg(const ArgLoc& l, u32 val, u8, bool) override {
    if (exts & EXT_KERNEL)
      fatal("bpf(+kernel): function call with more than 5 arguments not allowed by verifier");
    u32 addr = newV();
    putI(P_MV, addr, R10);
    put2i(ADD64I, addr, -131072 + 8 + l.off);
    putS(STXDW, addr, val, 0);
  }
  void abiMoveArg(const ArgLoc& l, u32 val, u8, bool) override { putI(P_MV, R1 + l.reg, val); }
  void abiMoveRet(u32 dst, const ArgLoc& l, u8) override { putI(P_MV, dst, R0 + l.reg); }
  u32 abiRetReg(const ArgLoc& l) override { return R0 + l.reg; }
  u32 abiRetBit(const ArgLoc& l) override { return bit(R0 + l.reg); }
  void call(Inst* i) { stdCall(i, P_CALL, P_CALLR); }
  bool tailOk(Inst*) override { return !(exts & EXT_KERNEL); }
  void tailCall(Inst* i) override { stdTailCall(i, P_TAIL); }

  RIVR_NOINLINE void selectSyscall(Inst* i) {
    if (!i->args.n || !isC(i->args[0]))
      fatal("bpf: syscall/helper number must be a constant");
    i64 id = i->args[0]->imm;
    u32 nargs = i->args.n - 1;
    if (nargs > 5)
      nargs = 5;
    u32 mask = 0;
    for (u32 k = 1; k <= nargs; k++) {
      u32 pr = R1 + (k - 1);
      copyTo(pr, i->args[k]);
      mask |= 1u << pr;
    }
    MInst c;
    c.op = CALL_HELPER;
    c.imm = id;
    c.aux = (u16)mask;
    put(c);
    if (hasRealUser(i))
      putI(P_MV, v(i), R0);
  }

  void inst(Inst* i) override {
    switch (i->op) {
    case ::Op::Const:
    case ::Op::Slot:
    case ::Op::Func:
    case ::Op::Global: break;
    case ::Op::Sp: putI(P_MV, v(i), R10); break;
    case ::Op::Arg: {
      const ArgLoc& l = paramLoc(i);
      if (!l.stack) {
        putI(P_MV, v(i), R1 + l.reg);
        break;
      }
      if (exts & EXT_KERNEL)
        fatal("bpf(+kernel): function parameter beyond 5 registers not allowed by verifier");
      MInst m = mI(LDXDW, v(i), R10, 8 + l.off);
      m.base = 1;
      put(m);
      break;
    }
    case ::Op::CallRes: {
      const CallSig& sig = callSig(i->args[0]);
      u32 pr = R0 + sig.rets[(u32)i->imm].reg;
      putI(P_MV, v(i), pr);
      break;
    }
    case ::Op::Load: load(i); break;
    case ::Op::Store: store(i); break;
    case ::Op::Add: alu(i->imm == 32 ? ADD32 : ADD64, i->imm == 32 ? ADD32I : ADD64I, i, i->args[0], i->args[1], true); break;
    case ::Op::Sub: alu(i->imm == 32 ? SUB32 : SUB64, i->imm == 32 ? SUB32I : SUB64I, i, i->args[0], i->args[1], false); break;
    case ::Op::Mul: alu(i->imm == 32 ? MUL32 : MUL64, i->imm == 32 ? MUL32I : MUL64I, i, i->args[0], i->args[1], true); break;
    case ::Op::MulHU: mulHi(i, false); break;
    case ::Op::MulHS: mulHi(i, true); break;
    case ::Op::DivU: alu(i->imm == 32 ? DIV32 : DIV64, i->imm == 32 ? DIV32I : DIV64I, i, i->args[0], i->args[1], false); break;
    case ::Op::RemU: alu(i->imm == 32 ? MOD32 : MOD64, i->imm == 32 ? MOD32I : MOD64I, i, i->args[0], i->args[1], false); break;
    case ::Op::DivS: sdivRem(i, false); break;
    case ::Op::RemS: sdivRem(i, true); break;
    case ::Op::Or: alu(i->imm == 32 ? OR32 : OR64, i->imm == 32 ? OR32I : OR64I, i, i->args[0], i->args[1], true); break;
    case ::Op::And:
      if (!folded[i->id])
        alu(i->imm == 32 ? AND32 : AND64, i->imm == 32 ? AND32I : AND64I, i, i->args[0], i->args[1], true);
      break;
    case ::Op::Xor: alu(i->imm == 32 ? XOR32 : XOR64, i->imm == 32 ? XOR32I : XOR64I, i, i->args[0], i->args[1], true); break;
    case ::Op::Shl: alu(i->imm == 32 ? LSH32 : LSH64, i->imm == 32 ? LSH32I : LSH64I, i, i->args[0], i->args[1], false); break;
    case ::Op::ShrL: alu(i->imm == 32 ? RSH32 : RSH64, i->imm == 32 ? RSH32I : RSH64I, i, i->args[0], i->args[1], false); break;
    case ::Op::ShrA: alu(i->imm == 32 ? ARSH32 : ARSH64, i->imm == 32 ? ARSH32I : ARSH64I, i, i->args[0], i->args[1], false); break;
    case ::Op::Neg: {
      u32 d = v(i);
      copyTo(d, i->args[0]);
      put2i(i->imm == 32 ? NEG32 : NEG64, d, 0);
      break;
    }
    case ::Op::Not: {
      u32 d = v(i);
      copyTo(d, i->args[0]);
      put2i(i->imm == 32 ? XOR32I : XOR64I, d, -1);
      break;
    }
    case ::Op::SExt:
    case ::Op::ZExt: extend(i); break;
    case ::Op::Bswap: {
      u32 d = v(i);
      copyTo(d, i->args[0]);
      put2i(BSWAP, d, i->imm ? i->imm : 64);
      break;
    }
    case ::Op::Eq:
    case ::Op::Ne:
    case ::Op::LtS:
    case ::Op::LeS:
    case ::Op::LtU:
    case ::Op::LeU:
      if (!folded[i->id])
        selectCmp(i);
      break;
    case ::Op::Select: {
      Inst* c = i->args[0];
      u32 d = v(i);
      if (folded[c->id]) {
        Inst *a, *b;
        u8 cc;
        prepCmp(c, a, b, cc);
        u32 ra = reg(a), tv = reg(i->args[1]), fv = reg(i->args[2]);
        MInst m;
        if (isC(b) && fits32w(b->imm, (cc & CW32) != 0)) {
          m.op = SELECTCCI;
          m.nd = 1;
          m.nu = 3;
          m.r[0] = d;
          m.r[1] = ra;
          m.r[2] = tv;
          m.r[3] = fv;
          m.imm = (i32)b->imm;
          m.aux = cc;
        } else {
          u32 rb = reg(b);
          m.op = SELECTCC;
          m.nd = 1;
          m.nu = 4;
          m.r[0] = d;
          m.r[1] = ra;
          m.r[2] = rb;
          m.r[3] = tv;
          m.r[4] = fv;
          m.aux = cc;
        }
        put(m);
        break;
      }
      u32 rc = reg(c), ra = reg(i->args[1]), rb = reg(i->args[2]);
      MInst m;
      m.op = SELECT;
      m.nd = 1;
      m.nu = 3;
      m.r[0] = d;
      m.r[1] = rc;
      m.r[2] = ra;
      m.r[3] = rb;
      put(m);
      break;
    }
    case ::Op::Call: call(i); break;
    case ::Op::CallInd:
      if (exts & EXT_KERNEL)
        fatal("bpf(+kernel): indirect call (callx) not allowed by verifier");
      call(i);
      break;
    case ::Op::Syscall: selectSyscall(i); break;
    case ::Op::AtomicRmw: {
      if (isFence(i)) {
        MInst& f = putP(P_FENCE);
        f.flags = MF_SIDE;
        break;
      }
      bool fetch = hasRealUser(i) || i->imm == AO_XCHG;
      MInst m;
      m.op = i->size == 4 ? ATOMIC32 : ATOMIC64;
      m.coff = (i32)(i->imm | (fetch ? 1 : 0));
      m.flags = MF_VOL;
      if (fetch) {
        u32 d = v(i);
        copyTo(d, i->args[1]);
        m.nd = 1;
        m.nu = 1;
        m.r[0] = d;
        m.r[1] = d;
        addBase(m, i->args[0], i->size);
      } else {
        u32 rv = reg(i->args[1]);
        addBase(m, i->args[0], i->size);
        m.r[m.nd + m.nu++] = rv;
      }
      put(m);
      break;
    }
    case ::Op::AtomicCmpXchg: {
      u32 des = reg(i->args[2]);
      copyTo(R0, i->args[1]);
      MInst m;
      m.op = i->size == 4 ? ATOMIC_CMPXCHG32 : ATOMIC_CMPXCHG64;
      m.flags = MF_VOL;
      addBase(m, i->args[0], i->size);
      m.r[m.nd + m.nu++] = des;
      put(m);
      if (hasRealUser(i))
        putI(P_MV, v(i), R0);
      break;
    }
    case ::Op::Br: putBr(P_J, i->tgt[0]->id); break;
    case ::Op::CondBr: condBr(i); break;
    case ::Op::JumpTable: {
      u32 idx = reg(i->args[0]);
      u32 n = i->bb->succs.n;
      if (!n)
        break;
      if (n < 8) {
        for (u32 k = 0; k + 1 < n; k++) {
          MInst j;
          j.op = JCCI;
          j.nu = 1;
          j.r[0] = idx;
          j.imm = (i64)k;
          j.aux = CEQ;
          j.sym = i->bb->succs[k]->id;
          put(j);
        }
        putBr(P_J, i->bb->succs.back()->id);
        break;
      }
      JtFix fix;
      fix.blk = i->bb->id;
      fix.idx = idx;
      for (Block* s : i->bb->succs)
        fix.targets.push(s->id);
      jtFixes.push(std::move(fix));
      break;
    }
    case ::Op::Ret: stdRet(i, P_RET); break;
    default: fatal("internal: unhandled op '%s' on bpf", opName(i->op));
    }
  }

  void entry() override { stdEntry(P_ENTRY); }
};

}  // namespace

void BPF::isel(IRModule& m, IRFunc& f, MFunc& mf) {
  Sel s(m, f, mf, ext);
  s.tgt = this;
  s.run();
  // Expand large JumpTables (>= 8 targets) into O(log N) binary search trees
  for (Sel::JtFix& fix : s.jtFixes) {
    struct Range {
      u32 blk, lo, hi;
    };
    Vec<Range> work;
    work.push(Range{fix.blk, 0, fix.targets.n});
    while (work.n) {
      Range r = work.back();
      work.pop();
      mf.blocks[r.blk].succs.clear();
      mf.blocks[r.blk].weight.clear();
      if (r.hi - r.lo <= 4) {
        MBlock& mb = mf.blocks[r.blk];
        u32 last = fix.targets[r.hi - 1];
        for (u32 k = r.lo; k + 1 < r.hi; k++) {
          if (fix.targets[k] == last)
            continue;
          MInst j;
          j.op = JCCI;
          j.nu = 1;
          j.r[0] = fix.idx;
          j.imm = (i64)k;
          j.aux = CEQ;
          j.sym = fix.targets[k];
          mb.insts.push(j);
          bool dup = false;
          for (u32 t : mb.succs)
            dup |= t == j.sym;
          if (!dup)
            mb.succs.push(j.sym);
        }
        MInst br;
        br.op = P_J;
        br.sym = last;
        mb.insts.push(br);
        mb.succs.push(last);
        continue;
      }
      u32 mid = r.lo + (r.hi - r.lo) / 2;
      u32 loBlk = mf.blocks.n;
      mf.blocks.add();
      u32 hiBlk = mf.blocks.n;
      mf.blocks.add();
      MBlock& mb = mf.blocks[r.blk];
      MInst j;
      j.op = JCCI;
      j.nu = 1;
      j.r[0] = fix.idx;
      j.imm = (i64)mid;
      j.aux = CLTU;
      j.sym = loBlk;
      mb.insts.push(j);
      MInst br;
      br.op = P_J;
      br.sym = hiBlk;
      mb.insts.push(br);
      mb.succs.push(loBlk);
      mb.succs.push(hiBlk);
      work.push(Range{hiBlk, mid, r.hi});
      work.push(Range{loBlk, r.lo, mid});
    }
  }
}

}  // namespace bpf
