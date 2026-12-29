// rivr - Atmel AVR32 instruction selection
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "avr32.h"
#include "codegen/isel.h"

namespace avr32 {

namespace {

struct Sel : ISel {
  Sel(IRModule& m, IRFunc& fn, MFunc& out) : ISel(m, fn, out) {
    spReg = SP;
    slotOp = ADDI;
    laOp = LA;
    lafOp = LAF;
    stLdW = LDW;
    stStW = STW;
    memOps = {
        {{LDUB, LDUH, LDW, 0}, {LDSB, LDSH, LDW, 0}},
        {STB, STH, STW, 0},
        {},
        {},
    };
  }

  bool dispOk(i64 d) override { return fits16(d); }
  bool tailOk(Inst*) override { return true; }
  void tailCall(Inst* i) override { stdTailCall(i, TAIL); }
  bool foldsBranch(Inst* c) override { return isCmp(c->op) || c->op == ::Op::LtC; }
  bool foldsSelect(Inst* c) override { return foldsBranch(c); }
  void foldMore(Block* b) override {
    if (M.level)
      pairProducts(b);
  }

  // Rp++ and --Rp, not of sign extended bytes, the stored value not Rp
  bool updateOk(Inst* m, Inst* u, i64 c, bool pre) override {
    bool load = m->op == ::Op::Load;
    return ISel::updateOk(m, u, c, pre) && !(load && m->size == 1 && m->sign) && !(!load && (m->args[1] == u || m->args[1] == u->args[0]));
  }
  void access(MInst& m, Inst* i, u32 bi, bool) override {
    Update up = update(i);
    if (up.u) {
      updateRegs(m, up, !bi);
      m.imm = up.c;
      m.aux = AUX_UPD;
    } else
      placeAddr(address(i->args[0], i->size), m, bi, i->size);
  }

  bool hasInsert() override { return true; }
  // the width field has 5 bits
  bool insertOk(const Insert& r) override { return r.y && r.width < 32; }
  void insert(Inst* i, const Insert& r) {
    u32 s = reg(r.y);
    if (r.off) {
      u32 t = newV();
      putI(LSRI, t, s, r.off);
      s = t;
    }
    putI(MOV, v(i), reg(r.x));
    putR(BFINS, v(i), v(i), s).imm = r.width | r.lsb << 5;
  }

  // x of x << n, n up to 3, that an add or sub shifts itself
  Inst* shifted(Inst* x, u32& n) {
    if (x->op != ::Op::Shl || !isC(x->args[1]) || x->args[1]->imm < 1 || x->args[1]->imm > 3 || realUsers(x) != 1)
      return nullptr;
    n = (u32)x->args[1]->imm;
    return x->args[0];
  }

  // a + b or a - b for the carry of the AddC or SubC after it
  void carry(Inst* i) {
    Inst *a = i->args[0], *b = i->args[1];
    bool sub = i->op == ::Op::Sub;
    if (sub && isC(b) && fits16((i32)b->imm))
      putI(ADDI, v(i), reg(a), -(i64)(i32)b->imm).flags |= MF_VOL;
    else {
      u32 ra = reg(a), rb = reg(b);
      putR(sub ? SUB : ADD, v(i), ra, rb).flags |= MF_VOL;
    }
  }

  void entry() override { putP(P_ENTRY); }
  void selImm(u32 d, i64 val) override { putU(LI, d, (i32)val); }
  void selMov(u32 d, u32 s, u8) override { putI(MOV, d, s); }

  u32 abiArgReg(const ArgLoc& l) override {
    if (l.reg < countof(argRegs))
      return argRegs[l.reg];
    fatal("internal: avr32 argReg %u", l.reg);
  }
  u32 abiArgBit(const ArgLoc& l) override { return 1u << l.reg; }

  u8 cmpCond(::Op op) {
    switch (op) {
    case ::Op::Eq: return EQ;
    case ::Op::Ne: return NE;
    case ::Op::LtS: return LT;
    case ::Op::LeS: return LE;
    case ::Op::LtU: return CS;
    case ::Op::LeU: return LS;
    default: fatal("internal: avr32 cmp %d", (int)op);
    }
  }

  u8 emitCmp(Inst* a, Inst* b, ::Op op) {
    u8 cc = cmpCond(op);
    if (isC(b) && fits21((i32)b->imm)) {
      u32 ra = reg(a);
      MInst m;
      m.op = CPWI;
      m.nu = 1;
      m.r[0] = ra;
      m.imm = (i32)b->imm;
      put(m);
      return cc;
    }
    if (isC(a) && fits21((i32)a->imm)) {
      u32 rb = reg(b);
      MInst m;
      m.op = CPWI;
      m.nu = 1;
      m.r[0] = rb;
      m.imm = (i32)a->imm;
      put(m);
      static constexpr u8 swap[16] = {EQ, NE, LS, HI, LE, GT, MI, PL, CC, LT, GE, CS, VS, VC, QS, AL};
      return swap[cc];
    }
    u32 ra = reg(a), rb = reg(b);
    MInst m;
    m.op = CPW;
    m.nu = 2;
    m.r[0] = ra;
    m.r[1] = rb;
    put(m);
    return cc;
  }

  u8 emitCond(Inst* c) {
    if (c->op == ::Op::LtC) {
      u32 al = reg(c->args[0]), bl = reg(c->args[1]), ah = reg(c->args[2]), bh = reg(c->args[3]);
      putS(CPW, al, bl);
      putS(CPC, ah, bh);
      return c->imm ? (c->sign ? GE : CC) : (c->sign ? LT : CS);
    }
    if (isCmp(c->op))
      return emitCmp(c->args[0], c->args[1], c->op);
    u32 rc = reg(c);
    MInst m;
    m.op = CPWI;
    m.nu = 1;
    m.r[0] = rc;
    m.imm = 0;
    put(m);
    return NE;
  }

  // d = cc ? b : a
  void movCC(u32 d, u32 a, u32 b, u8 cc) {
    putI(MOV, d, a);
    putR(MOVCC, d, d, b).imm = cc;
  }

  void inst(Inst* i) override {
    if (i->op == ::Op::Phi || i->op == ::Op::SlotEnd)
      return;
    if (i->op == ::Op::CallRes) {
      putI(MOV, v(i), abiRetReg(callSig(i->args[0]).rets[(u32)i->imm]));
      return;
    }
    if (folded[i->id] == F_COND)
      return;
    if (Inst* p = productMate(i)) {
      bool low = i->op == ::Op::Mul;
      u32 a = reg(i->args[0]), b = reg(i->args[1]);
      putR(MULUD, R6, a, b);
      putI(MOV, v(low ? i : p), R6);
      putI(MOV, v(low ? p : i), R7);
      return;
    }
    if (const Insert* r = insertAt(i)) {
      insert(i, *r);
      return;
    }
    Inst* x;
    u32 lsb, w, n;
    bool sgn;
    if (bitField(i, 32, x, lsb, w, sgn) && inReg(x) && lsb + w < 32 && (lsb || (w != 8 && w != 16))) {
      putI(sgn ? BFEXTS : BFEXTU, v(i), reg(x), w | lsb << 5);
      return;
    }
    switch (i->op) {
    case ::Op::Const:
    case ::Op::Slot:
    case ::Op::Global:
    case ::Op::Func:
      return;

    case ::Op::Arg:
      stdArg(i);
      return;

    case ::Op::Bitcast:
      copyTo(v(i), i->args[0]);
      return;

    case ::Op::Add: {
      if (carryUser(i)) {
        carry(i);
        return;
      }
      u32 d = v(i);
      if (isC(i->args[1]) && fits16(-(i64)(i32)i->args[1]->imm)) {
        putI(ADDI, d, reg(i->args[0]), (i32)i->args[1]->imm);
        return;
      }
      if (isC(i->args[0]) && fits16(-(i64)(i32)i->args[0]->imm)) {
        putI(ADDI, d, reg(i->args[1]), (i32)i->args[0]->imm);
        return;
      }
      Inst *a = i->args[0], *b = i->args[1];
      n = 0;
      if ((x = shifted(b, n)))
        b = x;
      else if ((x = shifted(a, n))) {
        a = b;
        b = x;
      }
      u32 ra = reg(a), rb = reg(b);
      putR(ADD, d, ra, rb).imm = n;
      return;
    }

    case ::Op::AddC:
    case ::Op::SubC: {
      u32 a = reg(i->args[0]), b = reg(i->args[1]);
      putR(i->op == ::Op::AddC ? ADC : SBC, v(i), a, b).flags |= carryUser(i) ? MF_VOL : 0;
      return;
    }

    case ::Op::Sub: {
      if (carryUser(i)) {
        carry(i);
        return;
      }
      u32 d = v(i);
      if (isC(i->args[1]) && fits16((i32)i->args[1]->imm)) {
        putI(ADDI, d, reg(i->args[0]), -(i64)(i32)i->args[1]->imm);
        return;
      }
      if (isC(i->args[0]) && fits8((i32)i->args[0]->imm)) {
        putI(RSUBI, d, reg(i->args[1]), (i32)i->args[0]->imm);
        return;
      }
      n = 0;
      Inst* b = i->args[1];
      if ((x = shifted(b, n)))
        b = x;
      u32 ra = reg(i->args[0]), rb = reg(b);
      putR(SUB, d, ra, rb).imm = n;
      return;
    }

    // signed ones by one instruction, unsigned ones by a compare
    case ::Op::SMin:
    case ::Op::SMax:
    case ::Op::UMin:
    case ::Op::UMax: {
      u32 a = reg(i->args[0]), b = reg(i->args[1]);
      if (i->op == ::Op::SMin || i->op == ::Op::SMax) {
        putR(i->op == ::Op::SMin ? MIN : MAX, v(i), a, b);
        return;
      }
      putS(CPW, a, b);
      movCC(v(i), a, b, i->op == ::Op::UMin ? CC : CS);
      return;
    }

    case ::Op::And:
    case ::Op::Or:
    case ::Op::Xor: {
      u32 d = v(i);
      Inst* a = i->args[0];
      Inst* b = i->args[1];
      if (isC(a) && !isC(b))
        std::swap(a, b);
      u32 imm = isC(b) ? (u32)b->imm : 0, half;
      if (i->op == ::Op::And && imm && isPow2(imm + 1) && imm != INT32_MAX) {
        u32 w = (u32)__builtin_ctz(imm + 1);
        if (w == 8 || w == 16) {
          putI(MOV, d, reg(a));
          put2i(w == 8 ? CASTUB : CASTUH, d, 0);
        } else {
          putI(BFEXTU, d, reg(a), w);
        }
        return;
      }
      if (Op op = isC(b) ? maskForm(i->op, imm, half) : OP_COUNT; op != OP_COUNT) {
        putI(MOV, d, reg(a));
        put2i(op, d, half);
        return;
      }
      putR(i->op == ::Op::And ? AND : i->op == ::Op::Or ? OR
                                                        : EOR,
           d, reg(a), reg(b));
      return;
    }

    case ::Op::Shl:
    case ::Op::ShrL:
    case ::Op::ShrA: {
      u32 d = v(i);
      if (isC(i->args[1])) {
        u32 sh = (u32)i->args[1]->imm & 31;
        putI(i->op == ::Op::Shl ? LSLI : i->op == ::Op::ShrL ? LSRI
                                                             : ASRI,
             d, reg(i->args[0]), sh);
      } else {
        putR(i->op == ::Op::Shl ? LSL : i->op == ::Op::ShrL ? LSR
                                                            : ASR,
             d, reg(i->args[0]), reg(i->args[1]));
      }
      return;
    }

    case ::Op::Mul:
      if (isC(i->args[1]) && fits8((i32)i->args[1]->imm)) {
        putI(MULI, v(i), reg(i->args[0]), (i32)i->args[1]->imm);
        return;
      }
      putR(MUL, v(i), reg(i->args[0]), reg(i->args[1]));
      return;

    case ::Op::MulHS:
    case ::Op::MulHU: {
      u32 d = v(i);
      u32 a = reg(i->args[0]), b = reg(i->args[1]);
      // muls.d/mulu.d write R7:R6 = Rx * Ry (high word in R7).
      putR(i->op == ::Op::MulHS ? MULSD : MULUD, R6, a, b);
      putI(MOV, d, R7);
      return;
    }

    case ::Op::DivS:
    case ::Op::DivU:
    case ::Op::RemS:
    case ::Op::RemU: {
      u32 d = v(i);
      u32 a = reg(i->args[0]), b = reg(i->args[1]);
      bool sig = i->op == ::Op::DivS || i->op == ::Op::RemS;
      bool rem = i->op == ::Op::RemS || i->op == ::Op::RemU;
      // divs/divu write quotient to even R6 and remainder to R7.
      putR(sig ? DIVS : DIVU, R6, a, b);
      putI(MOV, d, rem ? R7 : R6);
      return;
    }

    case ::Op::Neg:
      putI(MOV, v(i), reg(i->args[0]));
      put2i(NEG, v(i), 0);
      return;

    case ::Op::Not:
      putI(MOV, v(i), reg(i->args[0]));
      put2i(COM, v(i), 0);
      return;

    case ::Op::Abs:
      putI(MOV, v(i), reg(i->args[0]));
      put2i(ABS, v(i), 0);
      return;

    case ::Op::Clz: {
      u32 d = v(i), s = reg(i->args[0]);
      if (i->imm > 0 && i->imm < 32) {
        u32 t = newV();
        putI(LSLI, t, s, 32 - i->imm);
        putI(CLZ, d, t);
      } else {
        putI(CLZ, d, s);
      }
      return;
    }

    case ::Op::Bswap: {
      u32 d = v(i);
      putI(MOV, d, reg(i->args[0]));
      put2i(SWAPB, d, 0);
      if (i->imm == 16)
        putI(LSRI, d, d, 16);
      return;
    }

    case ::Op::BitRev: {
      u32 d = v(i);
      putI(MOV, d, reg(i->args[0]));
      put2i(BREV, d, 0);
      if (i->imm > 0 && i->imm < 32)
        putI(LSRI, d, d, 32 - i->imm);
      return;
    }

    case ::Op::SExt:
    case ::Op::ZExt: {
      u32 d = v(i);
      putI(MOV, d, reg(i->args[0]));
      if (i->imm == 8)
        put2i(i->op == ::Op::SExt ? CASTSB : CASTUB, d, 0);
      else if (i->imm == 16)
        put2i(i->op == ::Op::SExt ? CASTSH : CASTUH, d, 0);
      else if (i->imm > 0 && i->imm < 32) {
        u32 sh = 32 - (u32)i->imm;
        putI(LSLI, d, d, sh);
        putI(i->op == ::Op::SExt ? ASRI : LSRI, d, d, sh);
      }
      return;
    }

    case ::Op::Load:
      stdLoad(i);
      return;

    case ::Op::Store:
      stdStore(i);
      return;

    case ::Op::Eq:
    case ::Op::Ne:
    case ::Op::LtS:
    case ::Op::LeS:
    case ::Op::LtU:
    case ::Op::LeU:
    case ::Op::LtC: {
      u8 cc = emitCond(i);
      putU(SRCC, v(i), cc);
      return;
    }

    case ::Op::Select: {
      u32 d = v(i);
      u32 tv = reg(i->args[1]), fv = reg(i->args[2]);
      u8 cc = emitCond(i->args[0]);
      movCC(d, fv, tv, cc);
      return;
    }

    case ::Op::Br:
      putBr(BR, i->tgt[0]->id);
      return;

    case ::Op::CondBr: {
      u8 cc = emitCond(i->args[0]);
      MInst m;
      m.op = BRCC;
      m.sym = i->tgt[0]->id;
      m.imm = cc;
      put(m);
      putBr(BR, i->tgt[1]->id);
      return;
    }

    case ::Op::JumpTable: {
      static constexpr JumpTableOps jt = {LAB, LDW, ADD, JMPT, LSLI, 0, 0, 0};
      stdJumpTable(i, jt);
      return;
    }

    case ::Op::Call:
    case ::Op::CallInd:
      stdCall(i, CALL, ICALL);
      return;

    case ::Op::Ret:
      stdRet(i, RET);
      return;

    case ::Op::Syscall:
      stdSyscall(i, SCALL, MOV, R8, R12, sysRegs, countof(sysRegs));
      return;

    case ::Op::Sp:
    case ::Op::StackSave:
      putI(MOV, v(i), SP);
      return;

    case ::Op::Pc:
      putI(MOV, v(i), PC);
      return;

    case ::Op::StackRestore:
      putI(MOV, SP, reg(i->args[0]));
      return;

    case ::Op::Prefetch:
      return;

    case ::Op::AtomicRmw:
    case ::Op::AtomicCmpXchg:
      stdAtomic(i, {ATOMIC_RMW, ATOMIC_CAS, R12, R11, R11, R10, R8});
      return;

    case ::Op::Asm:
      selectAsm(i);
      return;

    default:
      fatal("internal: avr32 cannot select op %d", (int)i->op);
    }
  }
};

}  // namespace

void AVR32::isel(IRModule& m, IRFunc& f, MFunc& mf) {
  Sel s(m, f, mf);
  s.tgt = this;
  s.run();
}

}  // namespace avr32
