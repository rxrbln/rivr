// rivr - x86-64 instruction selection
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "x86.h"
#include "codegen/cfg.h"
#include "codegen/isel.h"
#include "comp/abi.h"

namespace x86 {

// 3DNow!'s f32 pairs, the integer rows, SSE's floats: MMX units take the
// first two parts, SSE and AVX the last two; two-address without VEX (vecPut).
// 3DNow! (AMD 21928): pfmin and pfmax are a < b ? a : b and a > b ? a : b
// (zeros give +0), a < b and a <= b are pfcmpgt and pfcmpge of b and a,
// pf2id truncates (saturating), pi2fd too (VecUnit::cvtBits); the bit
// operations of the masks on f32 lanes
static const VecForm vecForms[] = {
    {::Op::FAdd, VL_F32, VS_BIN, PFADD},
    {::Op::FSub, VL_F32, VS_BIN, PFSUB},
    {::Op::FMul, VL_F32, VS_BIN, PFMUL},
    {::Op::FMin, VL_F32, VS_BIN, PFMIN},
    {::Op::FMax, VL_F32, VS_BIN, PFMAX},
    {::Op::FEq, VL_F32, VS_BIN, PFCMPEQ},
    {::Op::FLt, VL_F32, VS_REV, PFCMPGT},
    {::Op::FLe, VL_F32, VS_REV, PFCMPGE},
    {::Op::IToF, VL_F32, VS_UN, PI2FD},
    {::Op::FToI, VL_32, VS_UN, PF2ID},
    {::Op::And, VL_F32, VS_BIN, PAND},
    {::Op::Or, VL_F32, VS_BIN, POR},
    {::Op::Xor, VL_F32, VS_BIN, PXOR},
    {::Op::Add, VL_8, VS_BIN, PADDB},
    {::Op::Add, VL_16, VS_BIN, PADDW},
    {::Op::Add, VL_32, VS_BIN, PADDD},
    {::Op::Add, VL_64, VS_BIN, PADDQ},
    {::Op::UAddSat, VL_8, VS_BIN, PADDUSB},
    {::Op::UAddSat, VL_16, VS_BIN, PADDUSW},
    {::Op::UAvg, VL_8, VS_BIN, PAVGB},
    {::Op::UAvg, VL_16, VS_BIN, PAVGW},
    {::Op::Abs, VL_8, VS_UN, PABSB},
    {::Op::Abs, VL_16, VS_UN, PABSW},
    {::Op::Abs, VL_32, VS_UN, PABSD},
    {::Op::Abs, VL_64, VS_UN, PABSQ},
    {::Op::SMin, VL_8, VS_BIN, PMINSB},
    {::Op::SMin, VL_16, VS_BIN, PMINSW},
    {::Op::SMin, VL_32 | VL_64, VS_BIN, PMINSD},
    {::Op::SMax, VL_8, VS_BIN, PMAXSB},
    {::Op::SMax, VL_16, VS_BIN, PMAXSW},
    {::Op::SMax, VL_32 | VL_64, VS_BIN, PMAXSD},
    {::Op::UMin, VL_8, VS_BIN, PMINUB},
    {::Op::UMin, VL_16, VS_BIN, PMINUW},
    {::Op::UMin, VL_32 | VL_64, VS_BIN, PMINUD},
    {::Op::UMax, VL_8, VS_BIN, PMAXUB},
    {::Op::UMax, VL_16, VS_BIN, PMAXUW},
    {::Op::UMax, VL_32 | VL_64, VS_BIN, PMAXUD},
    {::Op::Sub, VL_8, VS_BIN, PSUBB},
    {::Op::Sub, VL_16, VS_BIN, PSUBW},
    {::Op::Sub, VL_32, VS_BIN, PSUBD},
    {::Op::Sub, VL_64, VS_BIN, PSUBQ},
    {::Op::Neg, VL_8, VS_NEG, PSUBB},
    {::Op::Neg, VL_16, VS_NEG, PSUBW},
    {::Op::Neg, VL_32, VS_NEG, PSUBD},
    {::Op::Neg, VL_64, VS_NEG, PSUBQ},
    {::Op::And, VL_INT | VL_F32 | VL_F64 | VL_F16, VS_BIN, PAND},
    {::Op::Or, VL_INT | VL_F32 | VL_F64 | VL_F16, VS_BIN, POR},
    {::Op::Xor, VL_INT | VL_F32 | VL_F64 | VL_F16, VS_BIN, PXOR},
    // EVEX.W1 turns vpmulld into vpmullq, vpsrad into vpsraq
    {::Op::Mul, VL_16, VS_BIN, PMULLW},
    {::Op::MulHU, VL_16, VS_BIN, PMULHUW},
    {::Op::MulHS, VL_16, VS_BIN, PMULHW},
    {::Op::MulHRS, VL_16, VS_BIN, PMULHRSW},
    {::Op::Mul, VL_32 | VL_64, VS_BIN, PMULLD},
    {::Op::Shl, VL_16, VS_SHIFT, PSLLW},
    {::Op::Shl, VL_32, VS_SHIFT, PSLLD},
    {::Op::Shl, VL_64, VS_SHIFT, PSLLQ},
    {::Op::ShrL, VL_16, VS_SHIFT, PSRLW},
    {::Op::ShrL, VL_32, VS_SHIFT, PSRLD},
    {::Op::ShrL, VL_64, VS_SHIFT, PSRLQ},
    {::Op::ShrA, VL_16, VS_SHIFT, PSRAW},
    {::Op::ShrA, VL_32 | VL_64, VS_SHIFT, PSRAD},
    {::Op::RotL, VL_32 | VL_64, VS_ROTL, VPROLI},
    {::Op::RotR, VL_32 | VL_64, VS_ROTL, VPROLI},
    {::Op::FToI, VL_32, VS_UN, CVTTPS2DQ},
    {::Op::IToF, VL_F32, VS_UN, CVTDQ2PS},
    {::Op::FAdd, VL_F32, VS_BIN, ADDPS},
    {::Op::FAdd, VL_F64, VS_BIN, ADDPD},
    {::Op::FSub, VL_F32, VS_BIN, SUBPS},
    {::Op::FSub, VL_F64, VS_BIN, SUBPD},
    {::Op::FMul, VL_F32, VS_BIN, MULPS},
    {::Op::FMul, VL_F64, VS_BIN, MULPD},
    {::Op::FDiv, VL_F32, VS_BIN, DIVPS},
    {::Op::FDiv, VL_F64, VS_BIN, DIVPD},
    {::Op::FMin, VL_F32, VS_BIN, MINPS},
    {::Op::FMin, VL_F64, VS_BIN, MINPD},
    {::Op::FMax, VL_F32, VS_BIN, MAXPS},
    {::Op::FMax, VL_F64, VS_BIN, MAXPD},
    {::Op::FSqrt, VL_F32, VS_UN, SQRTPS},
    {::Op::FSqrt, VL_F64, VS_UN, SQRTPD},
    {::Op::FAdd, VL_F16, VS_BIN, ADDPH},
    {::Op::FSub, VL_F16, VS_BIN, SUBPH},
    {::Op::FMul, VL_F16, VS_BIN, MULPH},
    {::Op::FDiv, VL_F16, VS_BIN, DIVPH},
    {::Op::FMin, VL_F16, VS_BIN, MINPH},
    {::Op::FMax, VL_F16, VS_BIN, MAXPH},
    {::Op::FSqrt, VL_F16, VS_UN, SQRTPH},
};
const u32 N3DNOW = 13, NSSEF = 22, NVEC = countof(vecForms);

namespace {

struct X86SelScratch {
  Vec<u8> blkDone, muxFold, vredFold, opBytes;
  Vec<Inst*> ternlogChild;
};
static thread_local X86SelScratch x86SelScratch;

struct Sel : ISel {
  Sel(IRModule& m, IRFunc& fn, MFunc& out) : ISel(m, fn, out) {
    rmw = rmwForms;
    nrmw = countof(rmwForms);
    spReg = RSP;
    slotOp = LEA;
    blkDone = std::move(x86SelScratch.blkDone);
    muxFold = std::move(x86SelScratch.muxFold);
    vredFold = std::move(x86SelScratch.vredFold);
    opBytes = std::move(x86SelScratch.opBytes);
    ternlogChild = std::move(x86SelScratch.ternlogChild);
    blkDone.assign(fn.nextId, 0);
    muxFold.clear();
    vredFold.clear();
    opBytes.clear();
    ternlogChild.clear();
  }
  ~Sel() override {
    auto putBack = [](Vec<u8>& dst, Vec<u8>& src) {
      if (src.cap > 16384)
        src.reset();
      else
        dst = std::move(src);
    };
    putBack(x86SelScratch.blkDone, blkDone);
    putBack(x86SelScratch.muxFold, muxFold);
    putBack(x86SelScratch.vredFold, vredFold);
    putBack(x86SelScratch.opBytes, opBytes);
    if ((size_t)ternlogChild.cap * sizeof(Inst*) > 16384)
      ternlogChild.reset();
    else
      x86SelScratch.ternlogChild = std::move(ternlogChild);
  }

  Vec<u8> blkDone;
  Vec<Inst*> ternlogChild;
  struct FMask {
    Inst* cond;
    u32 reg;
    u8 prec;
  };
  Vec<FMask> fmasks;
  bool m32 = false;  // i386
  bool picObject = false;
  // a float type in SSE registers (i386: by the extensions in scal, none
  // where vectors hold the xmm registers; else the x87)
  u32 scal = 0;
  u32 kreg = 0;
  bool avx512fp16() const { return (unit & EXT_AVX512FP16) != 0; }
  u32 fprec(u8 ty) const { return ty == IT_F64 ? 1u : (ty == IT_F16 && avx512fp16()) ? FP_F16
                                                                                     : 0u; }
  bool sseF(u8 ty) { return ty != IT_F128 && (!m32 || (scal & (ty == IT_F32 ? EXT_SSE | EXT_SSE2 : EXT_SSE2))); }
  u8 cls(Inst* i) override { return isFloatTy(i->ty) && !sseF(i->ty) ? (u8)RC_X87 : ISel::cls(i); }
  bool fp(u32 r) { return isVreg(r) ? mf.vregClass(r) == RC_FP : r >= XMM0 && !isX87(r); }
  bool x87(u32 r) { return isVreg(r) ? mf.vregClass(r) == RC_X87 : isX87(r); }
  MInst& putMv(VReg d, VReg s) { return putI(P_MV, d, s, 0); }
  RIVR_NOINLINE MInst& putMov(VReg d, VReg s) {
    u32 rs = s.get(this), rd = d.get(this);
    return putI(x87(rd) ? (u16)P_XMV : fp(rd) ? (u16)P_FMV
                                              : (u16)P_MV,
                rd, rs, 0);
  }
  RIVR_NOINLINE MInst& putSse(u16 op, u32 d, u32 b, u32 prec) {
    MInst& m = putR(op, d, d, b);
    m.aux = prec;
    return m;
  }
  RIVR_NOINLINE void putSse3(u16 op, u32 d, u32 a, u32 b, u32 prec) {
    if (!vexScalar())
      putMov(d, a);
    MInst& m = putSse(op, d, a == b && !vexScalar() ? d : b, prec);  // (a square: its operand may end at the copy)
    if (vexScalar())
      m.r[1] = a;
  }
  RIVR_NOINLINE MInst& putSse1(u16 op, VReg d, VReg s, u32 prec) {
    MInst& m = putI(op, d, s, 0);
    m.aux = prec;
    return m;
  }
  RIVR_NOINLINE MInst& putVcvt(u16 op, u32 d, u32 s) {
    MInst& m = putI(op, d, s, 0);
    m.aux = X_VEX | X_V128;
    return m;
  }

  // float constants from the read-only pool (RIP-relative on x86-64)
  RIVR_NOINLINE void fconst(u32 d, Inst* c) {
    if (m32 || c->ty == IT_F128) {
      fconst32(d, c);
      return;
    }
    if (!c->imm) {
      MInst& m = putP(VZERO);
      m.nd = 1;
      m.r[0] = d;
      return;
    }
    u32 sz = c->ty == IT_F16 && avx512fp16() ? 2u : c->ty == IT_F32 ? 4u
                                                                    : 8u;
    u64 bits = sz == 2 ? (u64)(u16)c->imm : sz == 4 ? (u64)(u32)c->imm
                                                    : (u64)c->imm;
    putPoolLoad(LDF, d, bits, sz);
  }
  RIVR_NOINLINE u32 fbits(u64 bits, u8 cls = RC_FP) {
    u32 x = newV(cls);
    putPoolLoad(LDF, x, bits, bits >> 32 ? 8 : 4);
    return x;
  }

  bool curCallJit = false;
  bool isJitCC(const CallSig& g) const { return (g.cc ? g.cc : M.cc) == CC_JIT; }

  // SSE4.1 rounding control (precision exception suppressed): even 0, down
  // 1, up 2, toward zero 3; halves away from zero truncate x plus
  // copysign(pred(0.5), x), exact
  RIVR_NOINLINE void fround(Inst* i, u32 d, u32 a, u8 cls) {
    static const u8 rc[] = {3, 1, 2, 3, 0};
    u32 p = fprec(i->ty);
    if (i->imm == FR_ROUND) {
      u64 hbits = p & FP_F16 ? 0x37ffull : p ? 0x3fdfffffffffffffull
                                             : 0x3effffffull;
      u64 sbits = p & FP_F16 ? 0x8000ull : p ? 0x8000000000000000ull
                                             : 0x80000000ull;
      u32 t = newV(cls), h = fbits(hbits, cls);
      cls == RC_VEC ? vcopy(t, a) : (void)putMov(t, a);
      putSse(FAND, t, fbits(sbits, cls), p);
      putSse(FOR, t, h, p);
      putSse(FADD, t, a, p);
      a = t;
    }
    putSse1(ROUNDS, d, a, p).imm = 8 | rc[i->imm];
  }

  RIVR_NOINLINE u32 argBit(u32 r) {
    if (m32) {
      for (u32 k = 0; k < countof(retRegs32); k++)
        if (retRegs32[k] == r)
          return 1u << k;
      return r >= XMM0 ? 1u << (8 + r - XMM0) : 0;
    }
    if (r >= XMM0)
      return 1u << (8 + r - XMM0);
    if (r == R10)
      return 1u << 18;
    if (r == R11)
      return 1u << 19;
    if (T->pe) {
      if (r == RDI)
        return 1u << 21;
      if (r == RSI)
        return 1u << 22;
    }
    for (u32 k = 0; k < (T->pe ? countof(winRegs) : countof(argRegs)); k++)
      if (argRegOf(T->pe, k) == r)
        return 1u << k;
    return 0;
  }
  u32 argReg(const ArgLoc& l) {
    if (l.fp)
      return XMM0 + l.reg;
    if (m32)
      return retRegs32[l.reg];
    if (curCallJit)
      return jitArgRegs[l.reg];
    return argRegOf(T->pe, l.reg);
  }
  // results in rax, rdx and xmm0, xmm1; P_RET and P_CALL aux bits 1, 4 and 2, 8
  u32 retReg(const ArgLoc& l, u8 ty) {
    if (ty == IT_F128)
      return FP0 + l.reg;
    if (l.vec)
      return XMM0 + l.reg;
    if (m32)
      return l.fp ? (u32)FP0 : retRegs32[l.reg];
    return l.fp ? XMM0 + l.reg : retRegOf(T->pe, l.reg);
  }
  u32 retBit(const ArgLoc& l, u8 ty) {
    if (ty == IT_F128)
      return RET_X87 << l.reg;
    if (m32 && l.vec)
      return argBit(XMM0);
    if (m32)
      return l.fp ? RET_X87 : 1u << l.reg;
    return l.fp ? 2u << (2 * l.reg) : 1u << (2 * l.reg);
  }

  // setcc on the flags of the last compare, zero extended
  // i386: a byte value in eax-ebx (RegInfo::sub[1]), a copy of r unless
  // it is the vreg new
  RIVR_NOINLINE u32 byteReg(u32 r, bool fresh = false) {
    if (!m32)
      return r;
    u32 b = fresh ? r : newV();
    if (!fresh)
      putMv(b, r);
    mf.restrict(b, 1);
    return b;
  }
  RIVR_NOINLINE u32 flag(u8 cc) {
    u32 t = newV();
    u32 dst = m32 ? byteReg(newV(), true) : t;
    putU(SETCC, dst, cc);
    putRR(MOVZX8R, t, dst);
    return t;
  }
  // true when x has no later use in i's block and is not live out of it
  RIVR_NOINLINE bool diesHere(Inst* x, Inst* i) const {
    if (x->bb != i->bb || !at.n)
      return false;
    u32 ik = at[i->id];
    for (u32 k = x->users.n; k--;) {  // a later use is among the last
      const Inst* u = x->users[k];
      if (u->dead || u->op == ::Op::DbgValue || u == i)
        continue;
      if (u->bb != i->bb || u->op == ::Op::Phi || folded[u->id] || at[u->id] > ik)
        return false;
    }
    return true;
  }

  // The two-address form of a commutative i takes b's register rather than a's:
  // b dies here (of two that do the phi), or i is what the loop carries in it.
  RIVR_NOINLINE bool takes(Inst* b, Inst* a, Inst* i) const {
    auto carried = [&](Inst* x) {
      if (x->op == ::Op::Phi)
        for (Inst* y : x->args)
          if (y == i)
            return true;
      return false;
    };
    if (carried(a) != carried(b))
      return carried(b);
    return diesHere(b, i) && (!diesHere(a, i) || (b->op == ::Op::Phi && a->op != ::Op::Phi));
  }

  bool vexScalar() const { return !m32 && (T->ext & (EXT_AVX | EXT_AVX2 | EXT_AVX512)); }
  bool fpoolOk(Inst* c) const {
    return !m32 && !curInLoop() && isC(c) && (c->ty == IT_F32 || c->ty == IT_F64 || (c->ty == IT_F16 && avx512fp16())) && c->imm != 0;
  }
  // d = a op [m] for the folded load or non-loop constant b
  RIVR_NOINLINE bool fmem(u32 op, Inst* d, Inst* a, Inst* b, u32 p) {
    bool pool = !memLoad(b) && fpoolOk(b);
    if (!memLoad(b) && !pool)
      return false;
    u32 ra = reg(a);
    MInst m = m2((u16)op, v(d), 0);
    m.aux = p;
    if (pool) {
      u32 sz = b->ty == IT_F16 ? 2u : b->ty == IT_F32 ? 4u
                                                      : 8u;
      u64 bits = sz == 2 ? (u64)(u16)b->imm : sz == 4 ? (u64)(u32)b->imm
                                                      : (u64)b->imm;
      m.nu = 1;
      m.flags = MF_DATA;
      m.sym = T->poolEntry(M, bits, sz);
    } else {
      memAt(m, b, 2);
    }
    if (vexScalar())
      m.r[1] = ra;
    else
      putMov(v(d), ra);
    put(m);
    return true;
  }
  // the flags of x - y, y a register, folded load, or non-loop constant
  RIVR_NOINLINE void ucomi(Inst* x, Inst* y, u32 p) {
    bool ml = memLoad(y), pool = !ml && fpoolOk(y);
    MInst c = mP(ml || pool ? UCOMIM : UCOMI);
    c.nu = pool ? 1 : 2;
    c.r[0] = reg(x);
    c.aux = p;
    if (ml) {
      memAt(c, y, 1);
    } else if (pool) {
      u32 sz = y->ty == IT_F16 ? 2u : y->ty == IT_F32 ? 4u
                                                      : 8u;
      u64 bits = sz == 2 ? (u64)(u16)y->imm : sz == 4 ? (u64)(u32)y->imm
                                                      : (u64)y->imm;
      c.flags = MF_DATA;
      c.sym = T->poolEntry(M, bits, sz);
    } else {
      c.r[1] = reg(y);
    }
    put(c);
  }

  void fop(Inst* i) override {
    Inst* a = i->args[0];
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    u32 p = fprec(a->ty);
    if (!m32 && (a->ty == IT_F128 || i->ty == IT_F128)) {
      fop80(i);
      return;
    }
    if (m32 && fop32(i))
      return;
    switch (i->op) {
    case ::Op::FAdd:
    case ::Op::FSub:
    case ::Op::FMul:
    case ::Op::FDiv: {
      static const u16 ops[] = {FADD, FSUB, FMUL, FDIV};
      if ((i->op == ::Op::FAdd || i->op == ::Op::FMul) && takes(b, a, i))
        std::swap(a, b);
      if (memLoad(a) || ((i->op == ::Op::FAdd || i->op == ::Op::FMul) && fpoolOk(a) && !memLoad(b) && !fpoolOk(b)))
        std::swap(a, b);
      if (fmem(FADDM + ((int)i->op - (int)::Op::FAdd), i, a, b, p))
        break;
      u32 ra = reg(a), rb = reg(b);
      putSse3(ops[(int)i->op - (int)::Op::FAdd], v(i), ra, rb, p);
      break;
    }
    case ::Op::FSqrt: {
      if (memLoad(a)) {
        putMemLoad(FSQRTM, v(i), a, p);
        break;
      }
      u32 ra = reg(a);
      putSse1(FSQRT, v(i), ra, p);
      break;
    }
    case ::Op::FRound: fround(i, v(i), reg(a), RC_FP); break;
    case ::Op::FAbs: {
      u32 ra = reg(a), mask = fbits(p & FP_F16 ? 0x7fffull : p ? 0x7fffffffffffffffull
                                                               : 0x7fffffffull);
      putSse3(FAND, v(i), ra, mask, p);
      break;
    }
    // minsd and maxsd keep the destination where it is less (greater)
    case ::Op::FMin:
    case ::Op::FMax: {
      if (fmem(i->op == ::Op::FMin ? FMINM : FMAXM, i, a, b, p))
        break;
      u32 ra = reg(a), rb = reg(b);
      putSse3(i->op == ::Op::FMin ? FMIN : FMAX, v(i), ra, rb, p);
      break;
    }
    case ::Op::FMA: fma(i, p & FP_F16 ? (1u << X_LANE) : p); break;
    case ::Op::FNeg: {
      u32 ra = reg(a), mask = fbits(p & FP_F16 ? 0x8000ull : p ? 0x8000000000000000ull
                                                               : 0x80000000ull);
      putSse3(FXOR, v(i), ra, mask, p);
      break;
    }
    // unordered sets ZF, PF and CF: a < b is b above a, equality also needs !PF
    case ::Op::FLt:
    case ::Op::FLe: {
      ucomi(b, a, p);
      putMv(v(i), flag(i->op == ::Op::FLt ? CA : CAE));
      break;
    }
    case ::Op::FEq:
    case ::Op::FNe: {
      if (memLoad(a))
        std::swap(a, b);
      ucomi(a, b, p);
      bool eq = i->op == ::Op::FEq;
      u32 x = flag(eq ? CE : CNE), y = flag(eq ? CNP : CP);
      putMv(v(i), x);
      put2(eq ? AND : OR, v(i), y);
      break;
    }
    case ::Op::IToF: {
      u32 q = fprec(i->ty);
      if (i->sign) {
        if (memLoad(a)) {
          putMemLoad(CVTSI2FM, v(i), a, q | (!m32 && a->size == 4 ? 2u : 0u));
          break;
        }
        if (!m32 && a->op == ::Op::SExt && a->imm == 32 && inReg(a->args[0])) {
          putSse1(CVTSI2F, v(i), reg(a->args[0]), q | 2);
          break;
        }
        u32 s = reg(a);
        if (!m32 && a->zeroAbove && a->zeroAbove <= 31)
          q |= 2;
        putSse1(CVTSI2F, v(i), s, q);
        break;
      }
      // unsigned words: AVX-512's (FT_UITOF), else expand.cc's
      if (memLoad(a))
        putMemLoad(VCVTUSI2FM, v(i), a, q);
      else
        putSse1(VCVTUSI2F, v(i), reg(a), q);
      break;
    }
    case ::Op::FRint: putSse1(CVTF2SI, v(i), reg(a), p); break;
    case ::Op::FToI: {
      if (i->sign && memLoad(a)) {
        putMemLoad(CVTTF2SIM, v(i), a, p);
        break;
      }
      if (!i->sign && evex()) {
        if (memLoad(a))
          putMemLoad(VCVTTF2USIM, v(i), a, p);
        else
          putSse1(VCVTTF2USI, v(i), reg(a), p);
        break;
      }
      u32 s = reg(a);
      if (i->sign) {
        putSse1(CVTTF2SI, v(i), s, p);
        break;
      }
      // i386's u32: values from 2^31 convert as x - 2^31 and get the top bit back
      u32 r0 = newV(), r1 = newV(), t = newV(RC_FP), top = newV();
      u32 c = fbits(p ? 0x41E0000000000000ull : 0x4F000000ull);
      putSse1(CVTTF2SI, r0, s, p);
      putMov(t, s);
      putSse(FSUB, t, c, p);
      putSse1(CVTTF2SI, r1, t, p);
      putMv(top, r0);
      put2i(SARI, top, 31);
      put2(AND, r1, top);
      put2(OR, r0, r1);
      putMv(v(i), r0);
      break;
    }
    // f16 through f32 (F16C); f64 to f16 is the soft __truncdfhf2's (no double rounding);
    // with AVX-512 FP16, native vcvtsh2ss/vcvtss2sh/vcvtsh2sd/vcvtsd2sh
    case ::Op::FConv: {
      if (avx512fp16() && (a->ty == IT_F16 || i->ty == IT_F16)) {
        u32 ca = FP_F16 | (a->ty == IT_F16 ? (i->ty == IT_F64 ? 2u : 0u) : (a->ty == IT_F64 ? 3u : 1u));
        if (memLoad(a))
          putMemLoad(CVTF2FM, v(i), a, ca);
        else
          putSse1(CVTF2F, v(i), reg(a), ca);
        break;
      }
      if (memLoad(a)) {
        putMemLoad(CVTF2FM, v(i), a, p);
        break;
      }
      u32 s = reg(a);
      if (a->ty == IT_F16) {
        u32 t = i->ty == IT_F32 ? v(i) : newV(RC_FP);
        putVcvt(VCVTPH2PS, t, s);
        if (i->ty != IT_F32)
          putSse1(CVTF2F, v(i), t, 0);
      } else if (i->ty == IT_F16)
        putVcvt(VCVTPS2PH, v(i), s);
      else
        putSse1(CVTF2F, v(i), s, p);
      break;
    }
    default: fatal("internal: bad float operation");
    }
  }

  void selImm(u32 d, i64 v) override { putU(MOVRI, d, v); }
  void selFConst(u32 d, Inst* i) override { fconst(d, i); }
  bool globalViaGot(u32 index) const {
    if (T->macho)
      return T->object && (M.globals[index].undef || M.globals[index].sect == Global::TLV);
    return picObject && !M.globals[index].hidden && (M.globals[index].exported || M.globals[index].undef);
  }
  u32 selSym(Inst* i) override {
    if (laBlock != cb) {
      laBlock = cb;
      laCache.clear();
    }
    u16 op = i->op == ::Op::Func ? P_LAF : M.globals[(u32)i->imm].tls ? P_TLS
                                                                      : P_LA;
    bool here = op == P_LAF && (u32)i->imm == FUNC_HERE;
    if (!here)
      for (const LaEntry& e : laCache)
        if (e.op == op && e.sym == (u32)i->imm)
          return e.vreg;
    u32 t = newV();
    MInst m;
    m.op = op;
    m.nd = 1;
    m.r[0] = t;
    m.sym = (u32)i->imm;
    if (op == P_LA)
      m.imm = globalViaGot(m.sym);
    else if (op == P_LAF && T->macho)
      m.imm = machoGot(i);
    else if (op == P_LAF && !here && T->object && !m32 && !T->pe) {
      // the GOT: null for an absent weak function, one address of an imported
      // one in all modules (a linker takes lea's for its own PLT stub)
      const IRFunc& fn = *M.funcs[m.sym];
      m.imm = fn.weak || fn.imported || (picObject && fn.exported);
    }
    if (pcb) {
      m.nu = 1;
      m.r[1] = pcb;
    }
    put(m);
    if (!here)
      laCache.push(LaEntry{op, (u32)i->imm, t});
    return t;
  }
  void selMov(u32 d, u32 s, u8 ty) override {
    if (isVecTy(ty)) {
      vfl = isVecFloat(ty);
      lane = lgBytes(laneBytes(ty));
      vcopy(d, s);
    } else if (isFloatTy(ty) && x87(d) != x87(s))
      xfer(d, s, ty);
    else
      putMov(d, s);
  }

  static bool cImm(Inst* i) { return isC(i) && !isFloatTy(i->ty) && fits32(i->imm); }

  // d = a op b in two-address form
  RIVR_NOINLINE void alu(u16 rr, u16 ri, Inst* d, Inst* a, Inst* b, bool commut) {
    if (commut && cImm(a) && !cImm(b))
      std::swap(a, b);
    // the 32-bit form (narrow32, fuse32) takes the constant's low 32 bits
    if (ri != OP_COUNT && (cImm(b) || (isC(b) && !m32 && low32(d)))) {
      u32 ra = reg(a);
      putMv(v(d), ra);
      put2i(ri, v(d), cImm(b) ? b->imm : (i32)b->imm);
      if (rr == ADD || rr == SUB || rr == AND || rr == OR || rr == XOR)
        flagsSet(d, CNE);
      return;
    }
    if (commut && !isC(b) && (takes(b, a, d) || (isC(a) && diesHere(b, d))))
      std::swap(a, b);
    u32 ra = reg(a), rb = reg(b);
    putMv(v(d), ra);
    put2(rr, v(d), ra == rb ? v(d) : rb);
    if (rr == ADD || rr == SUB || rr == AND || rr == OR || rr == XOR)
      flagsSet(d, CNE);
  }

  // add and sub setting the carry of the AddC or SubC after them (kept
  // though nothing else reads them), adc and sbb
  RIVR_NOINLINE void carry(u16 rr, u16 ri, Inst* d, Inst* a, Inst* b) {
    bool lo = rr == ADD || rr == SUB;
    if (!(lo && aluMem(rr == ADD ? ADDM : SUBM, d, a, b, rr == ADD)))
      alu(rr, ri, d, a, b, rr == ADD || rr == ADC);
    if (lo)
      cb->insts.back().flags |= MF_VOL;
  }

  // a compare with 0 is a test: the same flags for every condition
  // compare c's operands, their low 32 bits for imm 32 (aux 1); the
  // condition of c, of the operands swapped when a constant comes first
  static bool one(u8 cc) { return cc == CB || cc == CAE || cc == CE || cc == CNE || cc == CS || cc == CNS; }
  RIVR_NOINLINE bool nonNeg(Inst* x, u32 cw) {
    if (isC(x))
      return cw == 32 ? (i32)x->imm >= 0 : x->imm >= 0;
    return x->zeroAbove && x->zeroAbove < cw;
  }
  // x & mask where mask = ~((1ULL << k) - 1), k in [33, 63]
  bool highTagMask(Inst* a, Inst*& x, u32& sh) const {
    if (m32 || a->op != ::Op::And || a->ty != IT_W || a->args.n != 2)
      return false;
    Inst *ax = a->args[0], *am = a->args[1];
    if (isC(ax))
      std::swap(ax, am);
    if (!isC(am) || isC(ax))
      return false;
    u64 m = (u64)am->imm;
    if (!m)
      return false;
    u32 k = (u32)__builtin_ctzll(m);
    if (k < 33 || k > 63 || m != (~0ull << k))
      return false;
    x = ax;
    sh = k;
    return true;
  }
  // ((x & mask) == tag) / != tag where mask = ~((1ULL << k) - 1), k in [33, 63],
  // and (tag & ~mask) == 0 folds to (x >> k) == (tag >> k) with a 32-bit immediate
  bool highTagShift(Inst* c, Inst*& x, u32& sh, u32& tag) const {
    if (m32 || (c->op != ::Op::Eq && c->op != ::Op::Ne) || c->imm == 32)
      return false;
    Inst *a = c->args[0], *b = c->args[1];
    if (isC(a))
      std::swap(a, b);
    if (!isC(b) || !b->imm || a->bb != c->bb || realUsers(a) != 1 || !highTagMask(a, x, sh))
      return false;
    u64 m = ~0ull << sh, tv = (u64)b->imm;
    if (tv & ~m)
      return false;
    tag = (u32)(tv >> sh);
    return true;
  }
  RIVR_NOINLINE u8 cmp(Inst* c, bool cmov = false) {
    if (c->op == ::Op::LtC)
      return wideCmp(c);
    // (x & y) == 0 as test x, y, x & y as a condition (prepare) != 0; a
    // single bit as bt or test
    bool self = c->op == ::Op::And;
    if (Inst* t = self ? c : tested(c); t && folded[t->id] == F_AND) {
      Inst *x = t->args[0], *y = t->args[1];
      auto u32Mask = [&](Inst* k) {
        return !m32 && isC(k) && !isFloatTy(k->ty) && (u64)k->imm > 0x7fffffffu && (u64)k->imm <= 0xffffffffu;
      };
      if (cImm(x) || u32Mask(x))
        std::swap(x, y);
      bool u32m = u32Mask(y);
      if (memLoad(x) && (cImm(y) || (u32m && x->size >= 4))) {
        MInst m = mP(TESTMI);
        m.nu = 1;
        m.aux = (u32)y->imm;
        m.msize = (u32m || (!self && c->imm == 32)) && x->size > 4 ? 4 : x->size;
        memAt(m, x, 0);
        put(m);
        return self ? (u8)CNE : cond(c->op);
      }
      if (const Bit* r = bitAt(t)) {
        u8 s = bitTest(*r);
        return self || c->op == ::Op::Ne ? s : s ^ 1;
      }
      MInst m = mP((cImm(y) || u32m) ? TESTI : TEST);
      m.r[0] = reg(x);
      m.nu = 1;
      m.aux = u32m || (!self && c->imm == 32);
      if (cImm(y) || u32m)
        m.imm = u32m ? (i32)y->imm : y->imm;
      else
        m.r[m.nu++] = reg(y);
      put(m);
      return self ? (u8)CNE : cond(c->op);
    }
    Inst* hx = nullptr;
    u32 hsh = 0, htag = 0;
    if (!self && !m32 && (c->op == ::Op::Eq || c->op == ::Op::Ne) && !c->imm) {
      Inst *ha = isC(c->args[0]) ? c->args[1] : c->args[0],
           *hb = isC(c->args[0]) ? c->args[0] : c->args[1];
      if (isC(hb) && !isC(ha) && folded[ha->id] == F_TAGM && highTagMask(ha, hx, hsh)) {
        MInst cm = mP(CMPI);
        cm.r[0] = reg(ha);
        cm.nu = 1;
        cm.imm = (i64)((u64)hb->imm >> hsh);
        cm.aux = 1;
        put(cm);
        return cond(c->op);
      }
    }
    if (!self && highTagShift(c, hx, hsh, htag)) {
      Inst* ha = isC(c->args[0]) ? c->args[1] : c->args[0];
      if (folded[ha->id] == F_TAG) {
        u32 t = newV();
        putMv(t, reg(hx));
        put2i(SHRI, t, (i64)hsh);
        MInst cm = mP(CMPI);
        cm.r[0] = t;
        cm.nu = 1;
        cm.imm = (i64)htag;
        cm.aux = 1;
        put(cm);
        return cond(c->op);
      }
    }
    Inst *a = c->args[0], *b = c->args[1];
    auto low = [](Inst* x) { return isC(x) ? (u64)x->imm >> 32 == 0 : x->zeroAbove && x->zeroAbove <= 32; };
    u8 cc = cond(c->op);
    bool w32 = c->imm == 32 || (c->op != ::Op::LtS && c->op != ::Op::LeS && low(a) && low(b) && ((isC(a) && !cImm(a)) || (isC(b) && !cImm(b))));
    u32 cw = w32 || m32 ? 32 : 64;
    // the low 32 bits compare with any constant
    auto cmpImm = [&](Inst* x) { return isC(x) && (cw == 32 || fits32(x->imm)); };
    auto val = [&](Inst* x) { return cw == 32 ? (i64)(i32)x->imm : x->imm; };
    // Comparing with the unsigned midpoint tests only the sign bit.
    if (cc == CB && isC(b) && (cw == 32 ? (u32)b->imm == 0x80000000u : (u64)b->imm == (1ull << 63)) && !memLoad(a)) {
      cmpOps(a, nullptr, 0, cw == 32);
      return CNS;
    }
    // signed compares of non-negative operands are unsigned (single-flag CF)
    if ((c->op == ::Op::LtS || c->op == ::Op::LeS) && nonNeg(a, cw) && nonNeg(b, cw))
      cc = c->op == ::Op::LtS ? (u8)CB : (u8)CBE;
    auto canInc = [&](u8 sc, i64 v) {
      u64 top = cw == 32 ? 0xffffffffull : ~0ull;
      return (sc == CA || sc == CBE) && ((u64)v & top) != top && fits32(v + 1);
    };
    // a cmov keeps a condition of one flag (two run at half throughput on Zen 5)
    if ((memLoad(b) && b->size < 4) ||
        (cmpImm(a) && !cmpImm(b) && (!cmov || !val(a) || one((u8)swappedCc(cc)) || canInc((u8)swappedCc(cc), val(a)) || !one(cc)))) {
      std::swap(a, b);
      cc = (u8)swappedCc(cc);
    }
    // reuse flags of a flag-setting ALU/logic op for == 0 / != 0
    u8 fcc;
    if ((c->op == ::Op::Eq || c->op == ::Op::Ne) && cmpImm(b) && !val(b) && flagsHold(a, fcc) && fcc == CNE &&
        (cw == 64 || m32 || (a->zeroAbove && a->zeroAbove <= 32) || (a->lowBits && a->lowBits <= 32)))
      return cc;
    // compare with 0 clears OF: SF alone for < 0 / >= 0
    if (cmpImm(b) && !val(b)) {
      if (cc == CL)
        cc = CS;
      else if (cc == CGE)
        cc = CNS;
    }
    i64 k = cmpImm(b) ? val(b) : 0;
    if (cmov && cmpImm(b) && !(memLoad(a) && a->size < 4) && canInc(cc, k)) {
      k++;
      cc = cc == CA ? (u8)CAE : (u8)CB;
    }
    cmpOps(a, cmpImm(b) ? nullptr : b, k, w32);
    return cc;
  }
  // the flags of a - b, of a - k without b
  RIVR_NOINLINE void cmpOps(Inst* a, Inst* b, i64 k, bool w32) {
    // a folded load: cmp a, [m]; cmp [m], b; cmp [m], imm
    if (b && memLoad(b)) {
      MInst m = mP(CMPM);
      m.r[0] = reg(a);
      m.nu = 2;
      m.aux = w32;
      memAt(m, b, 1);
      put(m);
      return;
    }
    if (memLoad(a)) {
      MInst m = mP(b ? CMPMR : CMPMI);
      m.msize = a->size < 4 ? a->size : (w32 || m32 ? 4 : 8);
      m.nu = 1;
      if (!b)
        m.aux = (u32)k;
      else
        m.r[m.nu++] = m.msize == 1 ? byteReg(reg(b)) : reg(b);
      memAt(m, a, 0);
      put(m);
      return;
    }
    u32 ra = reg(a);
    MInst m;
    m.op = CMP;
    m.r[0] = ra;
    m.aux = w32;
    if (!b && !k) {
      m.op = TEST;
      m.nu = 1;
    } else if (!b) {
      m.op = CMPI;
      m.nu = 1;
      m.imm = k;
    } else {
      m.nu = 2;
      m.r[1] = reg(b);
    }
    put(m);
  }

  // Compare c as the carry flag (CF = c, or !c with inv): LtU as it is,
  // LeU and ==/!= 0 (x <u 1) through the constant plus one, else swapped;
  // non-negative signed compares as unsigned, SSE FLe by ucomis b, a (CF = !(a <= b))
  RIVR_NOINLINE bool carryOf(Inst* c, bool& inv, Inst*& x, Inst*& y, i64& k) {
    if (c->op == ::Op::FLe) {
      if (!sseCmp(c))
        return false;
      inv = true;
      return true;
    }
    Inst *a = c->args[0], *b = c->args[1];
    u32 cw = c->imm == 32 || m32 ? 32 : 64;
    u32 msz = memLoad(a) && a->size < 4 ? a->size : memLoad(b) && b->size < 4 ? b->size
                                                                              : 0;
    u64 top = msz ? (1ull << (msz * 8)) - 1 : cw == 32 ? 0xffffffffull
                                                       : ~0ull;
    auto plus1 = [&](Inst* q) { return cImm(q) && ((u64)q->imm & top) != top && fits32(q->imm + 1); };
    ::Op op = c->op;
    if ((op == ::Op::LtS || op == ::Op::LeS) && nonNeg(a, cw) && nonNeg(b, cw))
      op = op == ::Op::LtS ? ::Op::LtU : ::Op::LeU;
    x = a;
    y = cImm(b) ? nullptr : b;
    k = cImm(b) ? b->imm : 0;
    switch (op) {
    case ::Op::LtU:
      inv = cImm(a);
      if (!inv)
        return !(y && memLoad(y) && y->size < 4);
      if (cImm(b) || !plus1(a))
        return false;
      x = b, y = nullptr, k = a->imm + 1;
      return true;
    case ::Op::LeU:
      inv = !cImm(b);
      if (inv) {
        x = b;
        y = cImm(a) ? nullptr : a;
        k = cImm(a) ? a->imm : 0;
        return !(y && memLoad(y) && y->size < 4);
      }
      if (!plus1(b))
        return false;
      k = b->imm + 1;
      return true;
    case ::Op::Eq:
    case ::Op::Ne:
      if (cImm(a))
        std::swap(a, b);
      if (!cImm(b) || b->imm || cImm(a) || folded[a->id] == F_AND)
        return false;
      inv = op == ::Op::Ne;
      x = a, y = nullptr, k = 1;
      return true;
    default: return false;
    }
  }
  RIVR_NOINLINE bool carry(Inst* c, bool& inv) {
    Inst *x, *y;
    i64 k;
    return (isCmp(c->op) || c->op == ::Op::FLe) && carryOf(c, inv, x, y, k);
  }
  // the flags of carry form c, its operands read first (reg)
  RIVR_NOINLINE void carryCmp(Inst* c) {
    if (c->op == ::Op::FLe) {
      ucomi(c->args[1], c->args[0], fprec(c->args[0]->ty));
      return;
    }
    bool inv;
    Inst *x, *y;
    i64 k;
    carryOf(c, inv, x, y, k);
    cmpOps(x, y, k, c->imm == 32);
  }

  RIVR_NOINLINE static u8 cond(::Op op) {
    switch (op) {
    case ::Op::Eq: return CE;
    case ::Op::Ne: return CNE;
    case ::Op::LtS: return CL;
    case ::Op::LeS: return CLE;
    case ::Op::LtU: return CB;
    case ::Op::LeU: return CBE;
    default: fatal("internal: bad compare");
    }
  }
  // base + index * 1, 2, 4 or 8 + disp32, stack slots as rsp-relative bases
  bool dispOk(i64 d) override { return fits32(d); }

  RIVR_NOINLINE void addrMode(Inst* a, MInst& m, u32 baseIdx, u32 size) { setAddr(address(a, size), m, baseIdx); }
  // r as a global plus a displacement in m, without a base register (MF_DATA): RIP
  // relative, or absolute with r's index the last use (i386, x86-64's addresses of 31 bits)
  RIVR_NOINLINE bool dataAddr(Addr r, MInst& m) {
    if (r.index && !r.shift && r.index->op == ::Op::Global)
      std::swap(r.base, r.index);
    // the small code model's largest offset from a symbol (AMD64 psABI, 3.5.1)
    const i64 maxDisp = 1 << 24;
    if (pcb || !r.base || r.base->op != ::Op::Global || M.globals[(u32)r.base->imm].tls || globalViaGot((u32)r.base->imm) ||
        (!m32 && ((r.index && !T->fixedLow) || r.disp >= maxDisp || r.disp <= -maxDisp)))
      return false;
    m.flags = MF_DATA;
    m.sym = (u32)r.base->imm;
    m.imm = r.disp;
    if (!r.index)
      return true;
    if (M.ptrBits < M.wordBits && m.op != LEA)
      m.flags |= MF_ADDR;
    m.r[m.nd + m.nu] = reg(r.index);
    m.setIndex(m.nd + m.nu, r.shift);
    m.flags |= r.far ? MF_FAR : 0;
    m.nu++;
    return true;
  }
  // whether v's register holds a pointer narrower than it as it was loaded or
  // passed (zero extended), also merged from such ones
  bool extended(const Inst* v, u32 depth = 2) const {
    if ((v->zeroAbove && v->zeroAbove <= M.ptrBits) || v->op == ::Op::Global)
      return true;
    if (v->op == ::Op::Load || v->op == ::Op::Arg)
      return !v->sign && v->size && v->size * 8u <= M.ptrBits;
    if (v->op == ::Op::Const)
      return !((u64)v->imm >> M.ptrBits);
    if ((v->op != ::Op::Phi && v->op != ::Op::Select) || !depth || v->args.n > 8)
      return false;
    for (u32 k = v->op == ::Op::Select; k < v->args.n; k++)
      if (v->args[k] != v && !extended(v->args[k], depth - 1))
        return false;
    return true;
  }
  // pointers narrower than registers: r is within the address space without
  // wrapping, or outside of it in the first or last page, never mapped
  bool inPlace(const Addr& r) const {
    if (r.index)
      return false;
    if (r.slot >= 0)
      return true;
    const i64 page = (i64)T->pageSize;
    return r.disp > -page && r.disp < page && extended(r.base);
  }
  RIVR_NOINLINE void setAddr(const Addr& r, MInst& m, u32 baseIdx) {
    if (r.slot >= 0) {
      m.r[baseIdx] = RSP;
      m.flags = MF_FRAME;
      m.sym = (u32)r.slot;
    } else if (pcb && r.base && r.base->op == ::Op::Global && !M.globals[(u32)r.base->imm].tls) {
      m.r[baseIdx] = pcb;
      m.flags |= MF_PCREL;
      m.sym = (u32)r.base->imm;
    } else {
      m.r[baseIdx] = reg(r.base);
    }
    m.imm = r.disp;
    if (M.ptrBits < M.wordBits && m.op != LEA && !inPlace(r))
      m.flags |= MF_ADDR;
    if (!r.index)
      return;
    u32 x = m.nd + m.nu++;
    m.r[x] = reg(r.index);
    m.base = (u8)baseIdx;
    m.setIndex(x, r.shift);
    m.flags |= r.far ? MF_FAR : 0;
  }

  // --- memory operands: integer loads of the operation's width (4 bytes
  // for 32-bit forms), float loads of its precision ---
  // u is computed in its 32-bit form: its users read only those bits, or
  // they hold its value
  bool low32(Inst* u) {
    return fuse32(u) || (u->ty == IT_W && ((u->lowBits && u->lowBits <= 32) || (u->zeroAbove && u->zeroAbove <= 32)));
  }
  static bool laneWise(const Inst* i) {
    return isLaneOp(i->op) && isVecTy(i->ty) && (!isVecFloat(i->ty) || i->ty == IT_VF32 || i->ty == IT_VF64);
  }
  // Propagate the widest store, reduction or lane read back through lane-wise arithmetic.
  // Unknown uses, including phis and unvisited blocks, need all lanes.
  Vec<u8> opBytes;
  u32 maxOpBytes = 0;
  RIVR_NOINLINE void narrowOps(Block* b) {
    for (u32 j = b->insts.n; j-- > 0;) {
      Inst* i = b->insts[j];
      if (i->dead)
        continue;
      if (i->op == ::Op::VPack && i->args.n == 4 && laneBytes(i->ty) == 8) {
        opBytes[i->id] = 32;
        maxOpBytes = std::max(maxOpBytes, 32u);
        continue;
      }
      if (!(laneWise(i) || (i->op == ::Op::VSplat && isVecTy(i->ty) && (!isVecFloat(i->ty) || i->ty == IT_VF32 || i->ty == IT_VF64 || i->ty == IT_VF16))))
        continue;
      u32 bytes = 0;
      for (Inst* u : i->users) {
        if (u->dead || u->op == ::Op::DbgValue)
          continue;
        u32 n = opBytes[u->id];
        if (u->op == ::Op::VStore && u->size == laneBytes(i->ty) && u->args[1] == i)
          n = irAccessBytes(u);
        else if (u->op == ::Op::VRed && isC(u->args[1]))
          n = (u32)u->args[1]->imm * laneBytes(i->ty);
        else if (u->op == ::Op::VExtract)
          n = (u32)(u->imm + 1) * u->size <= 16 ? 16 : 32;
        if (n != 16 && n != 32) {
          bytes = 0;
          break;
        }
        bytes = std::max(bytes, n);
      }
      // what has no value takes part in no operation, it could raise exceptions
      if (i->size && i->op != ::Op::VSplat && i->size <= 32)
        bytes = std::min(bytes ? bytes : 32u, i->size <= 16 ? 16u : 32u);
      opBytes[i->id] = bytes;
      if (i->op != ::Op::VSplat)
        maxOpBytes = std::max(maxOpBytes, bytes ? bytes : M.vec.width(i->ty));
    }
  }
  u32 opSize(Inst* i) const {
    u32 n = opBytes.n ? opBytes[i->id] : 0;
    return n == 16 ? (u32)X_V128 : n == 32 && evex() ? (u32)X_V256
                                                     : 0u;
  }
  bool hasMemOps() override { return true; }
  bool rmwFlags() override { return M.size; }
  bool memSource(Inst* u, Inst* l) override {
    // (the operations inside a bit multiplexer are not emitted)
    if (muxFold.n && muxFold[u->id])
      return false;
    Inst *a = u->args[0], *b = u->args.n > 1 ? u->args[1] : nullptr;
    // movd and movq
    if (u->op == ::Op::VMach)
      return !mmx() && l->op == ::Op::Load && l->ty == IT_W && (u->imm & 0xfff) == 0x56e && l->size == (u->imm & XM_W ? 8 : 4);
    if (l->op == ::Op::VLoad) {
      u32 width = opBytes.n && opBytes[u->id] ? opBytes[u->id] : M.vec.width(l->ty);
      if (l->aux == 4 || l->size != laneBytes(l->ty) || !isC(l->args[1]) || l->args.n > 2 ||
          (u64)l->args[1]->imm * laneBytes(l->ty) != width ||
          (!vex() && !evex() && !mmx() && !(l->aux & 2)) ||
          (avx1() && isVecFloat(l->ty) && !(l->aux & 2)) ||
          (u->op == ::Op::Mul && u->ty == IT_V32 && !sse41() && !evex() && !mmx()) ||
          (m32 && !(unit & EXT_SSE2) && !mmx() && u->op >= ::Op::And && u->op <= ::Op::Xor) ||  // (the ps forms)
          (u->op == ::Op::And && (andNot(a) || andNot(b))) || isTernlogFolded(u) || ternlogChildOf(u))
        return false;
      if (u->op == ::Op::FMA) {
        if (!(M.features & FT_FMA) || (!vex() && !evex()) || (u->ty != IT_VF32 && u->ty != IT_VF64))
          return false;
        u32 n = 0;
        for (Inst* x : u->args)
          n += x == l;
        return n == 1;
      }
      if (fusedEq(u)) {
        if (u->args[0] == u->args[1] || realUsers(u) != 1)
          return false;
        Inst* c = realUser(u);
        if (c->op == ::Op::Not) {
          if (c->bb != u->bb || realUsers(c) != 1)
            return false;
          c = realUser(c);
        }
        if (c->bb != u->bb)
          return false;
        if (folded[c->id] == F_COND) {
          if (realUsers(c) != 1)
            return false;
          c = realUser(c);
          if (c->bb != u->bb)
            return false;
        }
        return unchanged(l, at[c->id]);
      }
      if (evex() && (u->op == ::Op::Eq || u->op == ::Op::LtS || u->op == ::Op::LtU) && !isVecFloat(u->ty))
        return a != b;
      const VecForm* f = vecOf(u->op, u->ty);
      if (!f || f->shape != VS_BIN || !X86::vecFold(f->mop))
        return false;
      if (vecCommut(u->op))
        return vex() || evex() || dies(a == l ? b : a, u);
      return b == l && (vex() || evex() || dies(a, u));
    }
    if (isFloatTy(l->ty)) {
      if (l->ty != IT_F32 && l->ty != IT_F64 && !(l->ty == IT_F16 && avx512fp16()))
        return false;
      // conversions on the x87 load from memory (fist)
      if (m32 && u->op == ::Op::FToI && (u->imm || !sseF(l->ty)))
        return true;
      // x87: fadd, fmul, fsub(r), fdiv(r) with a memory operand, also the
      // product's and the sum's of a multiply-add
      if (!sseF(l->ty)) {
        u32 n = 0;
        for (Inst* x : u->args)
          n += x == l;
        return (u->op == ::Op::FAdd || u->op == ::Op::FMul || u->op == ::Op::FSub || u->op == ::Op::FDiv || u->op == ::Op::FMA) &&
               u->ty == l->ty && n == 1;
      }
      // a select of floats blends by the compare's mask (cmps), its operands in registers
      if (isFCmp(u->op) && (sse41() || evex()))
        for (Inst* c : u->users)
          if (!c->dead && c->op == ::Op::Select && c->ty == l->ty)
            return false;
      switch (u->op) {
      case ::Op::FAdd:
      case ::Op::FMul: return vexScalar() || dies(a == l ? b : a, u);
      case ::Op::FEq:
      case ::Op::FNe: return true;
      case ::Op::FSub:
      case ::Op::FDiv:
      case ::Op::FMin:
      case ::Op::FMax: return b == l;
      case ::Op::FLt:
      case ::Op::FLe: return a == l;  // ucomis b, a
      case ::Op::VSplat: return (avx() || avx1() || evex()) && laneBytes(u->ty) == l->size && l->size >= 4;
      case ::Op::FSqrt: return u->ty == l->ty;
      case ::Op::FConv: return (u->ty == IT_F32 || u->ty == IT_F64 || (u->ty == IT_F16 && avx512fp16())) && u->ty != l->ty && sseF(u->ty);
      case ::Op::FToI: return (u->sign || (evex() && !u->imm)) && !(m32 && u->imm);
      case ::Op::FMA: {
        if (!(M.features & FT_FMA) || u->ty != l->ty)
          return false;
        u32 n = 0;
        for (Inst* x : u->args)
          n += x == l;
        return n == 1;
      }
      default: return false;
      }
    }
    u32 W = M.wordBits / 8;
    if (l->ty == IT_W && u->op == ::Op::And && folded[u->id] == F_AND && l->size <= W &&
        (l->size == 1 || l->size == 2 || l->size == 4 || l->size == 8)) {
      Inst* x = a == l ? b : a;
      if (x == l)
        return false;
      bool u32m = !m32 && isC(x) && !isFloatTy(x->ty) && (u64)x->imm > 0x7fffffffu && (u64)x->imm <= 0xffffffffu;
      if (u32m)
        return l->size >= 4;
      if (!cImm(x))
        return false;
      if (l->size == 8)
        return fits32(x->imm);
      return x->imm >= 0 && (u64)x->imm < (1ull << (l->size * 8));
    }
    if (l->ty == IT_W && (l->size == 1 || l->size == 2) && isCmp(u->op)) {
      Inst* x = a == l ? b : a;
      if (x == l)
        return false;
      // adc and sbb read the compare as the carry flag: that form must still hold with l in memory
      for (Inst* c : u->users)
        if (c->op == ::Op::Add || c->op == ::Op::Sub || c->op == ::Op::Neg) {
          u8 was = folded[l->id];
          bool inv, form = carry(u, inv);
          folded[l->id] = F_MEM;
          bool ok = carry(u, inv);
          folded[l->id] = was;
          if (form && !ok)
            return false;
          break;
        }
      u32 bits = l->size * 8;
      if (!isC(x)) {
        if (l->sign)
          return ((x->signBits && x->signBits <= bits) || (x->zeroAbove && x->zeroAbove < bits)) &&
                 (u->op == ::Op::Eq || u->op == ::Op::Ne || u->op == ::Op::LtS || u->op == ::Op::LeS);
        return x->zeroAbove && x->zeroAbove <= bits &&
               (u->op == ::Op::Eq || u->op == ::Op::Ne || u->op == ::Op::LtU || u->op == ::Op::LeU) &&
               !(b == l && u->op == ::Op::LtU && realUsers(u) == 1 && realUser(u)->op == ::Op::Select);
      }
      if (l->sign)
        return (u->op == ::Op::Eq || u->op == ::Op::Ne || u->op == ::Op::LtS || u->op == ::Op::LeS) &&
               x->imm >= -(1ll << (bits - 1)) && x->imm < (1ll << (bits - 1));
      return (u->op == ::Op::Eq || u->op == ::Op::Ne || u->op == ::Op::LtU || u->op == ::Op::LeU) &&
             (u64)x->imm < (1ull << bits);
    }
    if (u->op == ::Op::Crc32)
      return l->ty == IT_W && b == l && (l->size == 1 || l->size == 2 || l->size == 4 || l->size == 8) && l->size == u->size && l->size <= W;
    if (l->ty != IT_W || (l->size != 8 && l->size != 4) || l->size > W)
      return false;
    if (u->op == ::Op::CallInd) {
      if (!M.size || m32 || l->size != W || a != l || sibling(u->bb) == u)
        return false;
      for (u32 k = 1; k < u->args.n; k++)
        if (u->args[k] == l)
          return false;
      return true;
    }
    if (u->op == ::Op::IToF)
      return u->args.n == 1 && sseF(u->ty) &&
             (u->sign ? l->size == W || (l->size == 4 && l->sign) : evex() && l->size == 8);
    if (isCmp(u->op))
      return l->size == W || u->imm == 32;
    if (u->op == ::Op::LtC)
      return l->size == W && (a == l) != (b == l) && u->args[2] != l && u->args[3] != l;
    if (l->size == 4 && W == 8 && !low32(u))
      return false;
    Inst* x = a == l ? b : a;
    switch (u->op) {
    // a sum the lea of two registers would compute, not one with a scaled
    // index or a displacement, and only without a copy (ISel::dies)
    case ::Op::Add: {
      if (isC(x) || x->op == ::Op::Slot || !dies(x, u))
        return false;
      Addr r = address(u, 8, true);
      return !r.index || (!r.shift && !r.disp && r.slot < 0);
    }
    case ::Op::Sub: return b == l;
    // andn takes no load (an and of a not)
    case ::Op::And: {
      Inst* y;
      bool w;
      return !cImm(x) && !notOf(u, y, w);
    }
    case ::Op::Mul:
    case ::Op::Or:
    case ::Op::Xor: return !cImm(x);
    case ::Op::Select:
      return !isFloatTy(u->ty) && (b == l) != (u->args[2] == l) && a != l &&
             !(a->op == ::Op::FEq || a->op == ::Op::FNe);
    default: return false;
    }
  }
  // m's memory operand at address a: the base at r[k], which nu counts;
  // globals may have none, the operands after it move up
  RIVR_NOINLINE void memAt(MInst& m, Inst* a, u32 size, u32 k) {
    Addr r = address(a, size);
    MInst d = m;
    d.nu--;
    for (u32 j = k; j < (u32)d.nd + d.nu; j++)
      d.r[j] = m.r[j + 1];
    if (dataAddr(r, d))
      m = d;
    else
      setAddr(r, m, k);
  }
  RIVR_NOINLINE void memAt(MInst& m, Inst* l, u32 k) { memAt(m, l->args[0], l->size, k); }
  RIVR_NOINLINE MInst& putMemLoad(u16 op, u32 d, Inst* l, u32 aux = 0) {
    MInst m = mLd(op, d, 0, 0);
    m.aux = aux;
    memAt(m, l, 1);
    return put(m);
  }
  RIVR_NOINLINE MInst& putAddrLd(u16 op, u32 d, Inst* a, u32 sz, u32 aux = 0) {
    MInst m = mLd(op, d, 0, 0);
    m.aux = aux;
    addrMode(a, m, 1, sz);
    return put(m);
  }
  RIVR_NOINLINE MInst& putAddrSt(u16 op, Inst* a, u32 val, u32 sz, u32 aux = 0) {
    MInst m = mSt(op, 0, val, 0);
    m.aux = aux;
    addrMode(a, m, 0, sz);
    return put(m);
  }
  // d = a op [m], b the folded load (after commuting), false without one
  RIVR_NOINLINE bool aluMem(u16 op, Inst* d, Inst* a, Inst* b, bool commut) {
    if (commut && memLoad(a))
      std::swap(a, b);
    if (!memLoad(b))
      return false;
    u32 ra = reg(a);
    MInst m = m2(op, v(d), 0);
    m.aux = b->size == 4;
    memAt(m, b, 2);
    putMv(v(d), ra);
    put(m);
    if (op != IMULM)
      flagsSet(d, CNE);
    return true;
  }
  // the store of u as one instruction on its memory
  RIVR_NOINLINE void update(Inst* s, Inst* u) {
    Inst* x = rmwOperand(u);
    bool imm = isC(x) && (s->size < 8 || fits32(x->imm));
    MInst m = rmwInst(s, u, imm);
    m.nu = 1;
    if (!imm)
      m.r[m.nu] = reg(x);
    if (!imm && s->size == 1)
      m.r[m.nu] = byteReg(m.r[m.nu]);
    if (!imm)
      m.nu++;
    memAt(m, rmwLoad(u), 0);
    put(m);
    if (s->size == M.wordBits / 8)
      flagsSet(u, CNE);
  }

  RIVR_NOINLINE void load(Inst* i) {
    static const u16 ops[][4] = {{LD8U, LD16U, LD32U, LD64}, {LD8S, LD16S, LD32S, LD64}};
    u32 k = std::min(log2u(i->size), 3u);  // 3: x87 and larger floats too
    // f16 (F16C, implies AVX): 16 bits directly into lane 0 of a zeroed xmm; AVX-512 FP16 uses vmovsh (LDF)
    if (i->ty == IT_F16 && !avx512fp16()) {
      u32 z = newV(RC_FP);
      MInst& vz = putP(VZERO);
      vz.nd = 1;
      vz.r[0] = z;
      vz.aux = X_VEX | X_V128;
      MInst l = {};
      l.op = VPINSRW;
      l.nd = 1;
      l.nu = 2;
      l.r[0] = v(i);
      l.r[1] = z;
      l.aux = X_VEX | X_V128;
      l.msize = 2;
      addrMode(i->args[0], l, 2, 2);
      put(l);
      return;
    }
    bool sgn = i->sign && !(i->lowBits && i->lowBits <= i->size * 8u);
    MInst m = mLd(ops[sgn][k], v(i), 0, 0);
    if (isFloatTy(i->ty)) {
      m.op = LDF;
      m.aux = fprec(i->ty);
    }
    if (x87(v(i))) {
      m.op = XLD;
      m.aux = xkind(i->ty);
    }
    memAt(m, i, 1);
    put(m);
  }

  RIVR_NOINLINE void store(Inst* i) {
    static const u16 ops[] = {ST8, ST16, ST32, ST64};
    u32 k = std::min(log2u(i->size), 3u);  // 3: x87 and larger floats too
    MInst m = mSt(ops[k], 0, 0, 0);
    Inst* val = i->args[1];
    if (folded[val->id] == F_RMW) {
      update(i, val);
      return;
    }
    if (val->ty == IT_F16 && !isC(val) && !avx512fp16()) {
      MInst st = mSt(VPEXTRW, 0, reg(val), 0);
      st.aux = X_VEX | X_V128;
      st.msize = 2;
      addrMode(i->args[0], st, 0, 2);
      put(st);
      return;
    }
    bool f = isFloatTy(val->ty) && (val->ty != IT_F16 || (avx512fp16() && !isC(val)));
    if (f) {
      m.op = STF;
      m.aux = fprec(val->ty);
    }
    if (f && !sseF(val->ty)) {
      m.op = XST;
      m.aux = xkind(val->ty);
    }
    // i386: a float constant as its bits, the words of a double
    if (f && m32 && isC(val) && val->ty != IT_F128) {
      m.op = STI32;
      m.aux = (u32)val->imm;
      m.nu = 1;
      memAt(m, i, 0);
      put(m);
      if (val->ty == IT_F64) {
        m.aux = (u32)((u64)val->imm >> 32);
        m.imm += 4;
        put(m);
      }
      return;
    }
    // a constant that fits the store's immediate needs no register
    if (!f && isC(val) && (i->size < 8 || fits32(val->imm))) {
      static const u16 imms[] = {STI8, STI16, STI32, STI64};
      m.op = imms[k];
      m.aux = (u32)val->imm;
      m.nu = 1;
      memAt(m, i, 0);
      put(m);
      return;
    }
    u32 rv = reg(val);
    if (i->size == 1 && !f)
      rv = byteReg(rv);
    m.r[1] = rv;
    memAt(m, i, 0);
    put(m);
  }

  static bool sameOpnd(Inst* x, Inst* y) {
    return x == y || (isC(x) && isC(y) && x->ty == y->ty && x->imm == y->imm);
  }
  RIVR_NOINLINE void wideMul(Inst* hi, Inst* lo) {
    u32 ra = reg(hi->args[0]), rb = reg(hi->args[1]);
    if (hi->op == ::Op::MulHU && bmi2()) {
      putMv(RDX, ra);
      MInst& m = putP(MULX);
      if (lo) {
        m.nd = 2;
        m.nu = 1;
        m.r[0] = v(hi);
        m.r[1] = v(lo);
        m.r[2] = rb;
      } else {
        m.nd = 1;
        m.nu = 1;
        m.r[0] = v(hi);
        m.r[1] = rb;
      }
      return;
    }
    putMv(RAX, ra);
    MInst& m = putP(hi->op == ::Op::MulHS ? IMULW : MULW);
    m.nu = 1;
    m.r[0] = rb;
    if (lo)
      putMv(v(lo), RAX);
    putMv(v(hi), RDX);
  }
  RIVR_NOINLINE void divide(Inst* i, bool sign, bool rem) {
    if (blkDone[i->id])
      return;
    // share one DIV/IDIV with a matching quotient/remainder later in the block
    ::Op peerOp = sign ? (rem ? ::Op::DivS : ::Op::RemS) : (rem ? ::Op::DivU : ::Op::RemU);
    Inst* peer = nullptr;
    for (u32 p = at[i->id] + 1; p < i->bb->insts.n; p++) {
      Inst* o = i->bb->insts[p];
      if (!o->dead && o->op == peerOp && o->ty == i->ty && o->imm == i->imm && !blkDone[o->id] &&
          sameOpnd(o->args[0], i->args[0]) && sameOpnd(o->args[1], i->args[1])) {
        peer = o;
        break;
      }
    }
    u32 ra = reg(i->args[0]), rb = reg(i->args[1]);
    bool w = i->imm == 32 && !m32;
    putMv(RAX, ra);
    if (sign)
      putP(CQO).aux = w;
    else
      putU(MOVRI, RDX, 0);
    MInst& d = putP(sign ? IDIV : DIV);
    d.nu = 1;
    d.r[0] = rb;
    d.aux = w;
    putMv(v(i), rem ? RDX : RAX);
    if (peer) {
      blkDone[peer->id] = 1;
      putMv(v(peer), rem ? RAX : RDX);
    }
    // divl and idivl zero extend: a signed result read in full is sign extended
    if (w && sign && !(i->lowBits && i->lowBits <= 32))
      putRR(MOVSXDR, v(i), v(i));
    if (peer && w && sign && !(peer->lowBits && peer->lowBits <= 32))
      putRR(MOVSXDR, v(peer), v(peer));
  }

  RIVR_NOINLINE void call(Inst* i) {
    bool ind = i->op == ::Op::CallInd;
    call(i, callSig(i), ind ? P_CALLR : P_CALL, ind ? 0 : (u32)i->imm);
  }
  // the call c of i's arguments by g. i386 Windows: the callee (stdcall) or
  // nobody (the C convention) pops them, unknown of a pointer's and an
  // imported function: esp is kept in ebx over their calls
  RIVR_NOINLINE void call(Inst* i, const CallSig& g, u16 op, u32 sym, i64 imm = 0) {
    // an indirect call's target comes first
    u32 first = i->op == ::Op::CallInd ? 1 : 0;
    bool callMem = first && memLoad(i->args[0]);
    u32 tgt = first && !callMem ? reg(i->args[0]) : 0;
    bool keep = m32 && T->pe && op != P_CALL;
    Vec<u32> av;
    for (u32 k = first; k < i->args.n; k++)
      av.push(reg(i->args[k]));
    const Vec<ArgLoc>& al = g.locs;
    if (g.argStack > mf.outArgs)
      mf.outArgs = g.argStack;
    if (!wide(al))
      endVec();
    for (u32 k = 0; k < av.n; k++) {
      if (!al[k].stack)
        continue;
      MInst& s = putSt(m32 ? ST32 : ST64, RSP, av[k], al[k].off);
      if (al[k].vec) {
        s.op = MOVDQU_ST;
        s.aux = vecAux(al[k]);
        continue;
      }
      if (fp(av[k])) {
        s.op = STF;
        s.aux = fprec(i->args[k + first]->ty);
      }
      if (x87(av[k])) {
        s.op = XST;
        s.aux = xkind(i->args[k + first]->ty);
      }
    }
    MInst c = mP(op);
    c.sym = sym;
    c.imm = imm;
    bool prevJit = curCallJit;
    bool calleeJit = !m32 && isJitCC(g);
    curCallJit = calleeJit;
    u32 fpArgs = 0;
    for (u32 k = 0; k < av.n; k++)
      if (!al[k].stack) {
        abiMoveArg(al[k], av[k], 0, false);
        c.aux |= argBit(argReg(al[k]));
        if (al[k].fp)
          fpArgs++;
        // Microsoft x64: a variadic function reads a float's integer register
        if (T->pe && !calleeJit && (op == WINCALL || g.variadic) && al[k].fp) {
          MInst& m = putRR(MOVQ_XF, winRegs[al[k].reg], av[k]);
          m.imm = i->args[k + first]->ty == IT_F32;
          c.aux |= argBit(winRegs[al[k].reg]);
        }
      }
    if (calleeJit)
      c.aux |= CALL_JIT_CLOBBER;
    curCallJit = prevJit;
    // System V x86-64 ABI §3.5.7: %al holds the count of vector/XMM arguments (0..8),
    // where the front end passes none, and for a library's function, which may be variadic
    if (!m32 && !T->pe && (op == WINCALL || g.variadic) && !(c.aux & argBit(RAX))) {
      putU(MOVRI, RAX, fpArgs > 8 ? 8u : fpArgs);
      c.aux |= argBit(RAX);
    }
    if (first) {
      c.nu = 1;
      if (callMem) {
        c.msize = 1;
        memAt(c, i->args[0], 0);
      } else {
        c.r[0] = tgt;
      }
    }
    // i386: a float result is on the x87 stack, the callee may pop the
    // hidden result pointer
    if (m32)
      for (const ArgLoc& l : g.rets)
        c.aux |= l.fp && !l.vec ? RET_X87 : 0;
    for (u32 k = 0; k < g.retTy.n; k++)
      if (g.retTy[k] == IT_F128)
        c.aux |= retBit(g.rets[k], IT_F128);
    // i386: the call itself brings esp back (X64Emitter::callEnd), so that
    // nothing placed after it addresses the frame from a moved esp
    if (keep) {
      putMv(RBX, RSP);
      if (op == P_CALLR)
        c.imm = -1;
    } else if (m32)
      c.imm = g.pop;
    put(c);
    mf.hasCalls = true;
    if (i->ty != IT_VOID && hasRealUser(i))
      retCopy(v(i), g.rets[0], i->ty);
  }
  // i386: not position independent (calls through the PLT want ebx, which
  // the epilogue restores), no x87 arguments or results
  bool tailOk(Inst* i) override {
    const CallSig& g = callSig(i);
    if (!m32) {
      for (Inst* a : i->args)
        if (a->ty == IT_F128)
          return false;
      for (u8 ty : g.retTy)
        if (ty == IT_F128)
          return false;
      return true;
    }
    bool x87 = false;
    for (const ArgLoc& l : g.locs)
      x87 |= l.fp && !l.vec;
    for (const ArgLoc& l : g.rets)
      x87 |= l.fp && !l.vec;
    if (i->op == ::Op::CallInd) {
      for (const ArgLoc& l : g.locs)
        x87 |= !l.stack;
      return !T->pe && !x87;
    }
    return !T->pic && !x87;
  }
  u32 abiArgBit(const ArgLoc& l) override { return argBit(argReg(l)); }
  u32 abiArgReg(const ArgLoc& l) override { return argReg(l); }
  void abiStoreArg(const ArgLoc& l, u32 val, u8 ty, bool tail) override {
    MInst& s = putSt(m32 ? ST32 : ST64, RSP, val, (tail ? inargOff : 0) + l.off);
    if (l.vec) {
      s.op = MOVDQU_ST;
      s.aux = vecAux(l);
    } else if (fp(val)) {
      s.op = STF;
      s.aux = fprec(ty);
    }
    if (tail)
      s.flags = MF_INARG;
  }
  void abiMoveArg(const ArgLoc& l, u32 val, u8, bool) override {
    if (l.vec)
      abiVec(argReg(l), val, l);
    else
      putMov(argReg(l), val);
  }
  bool tailStack() override { return true; }
  void tailCall(Inst* i) override {
    const CallSig& g = callSig(i);
    if (!wide(g.locs))
      endVec();
    bool prevJit = curCallJit;
    curCallJit = !m32 && isJitCC(g);
    stdTailCall(i, P_TAIL);
    curCallJit = prevJit;
  }
  u32 tailReg() override { return m32 ? RCX : curCallJit ? RAX
                                                         : R11; }
  // d = result l of type ty
  RIVR_NOINLINE void retCopy(u32 d, const ArgLoc& l, u8 ty) {
    if (m32 && l.fp && sseF(ty)) {
      xfer(d, FP0, ty);
      return;
    }
    if (l.vec)
      abiVec(d, retReg(l, ty), l);
    else
      putMov(d, retReg(l, ty));
  }
  // i386: values through memory (a float between the x87 and an SSE
  // register, rounding): a slot of the block, shared after scheduling
  RIVR_NOINLINE u32 tmpSlot(u32 size = 8) {
    mf.slots.push(MSlot{size, 8, 0});
    mf.slots.back().temp = true;
    return mf.slots.n - 1;
  }
  RIVR_NOINLINE MInst& putSlotLd(u16 op, u32 d, u32 slot, i64 imm = 0, u32 aux = 0) {
    MInst& m = putFrame(op, d, RSP, slot, imm);
    m.aux = aux;
    return m;
  }
  RIVR_NOINLINE MInst& putSlotSt(u16 op, u32 val, u32 slot, i64 imm = 0, u32 aux = 0) {
    MInst& m = putS(op, RSP, val, imm);
    m.flags = MF_FRAME;
    m.sym = slot;
    m.aux = aux;
    return m;
  }
  RIVR_NOINLINE void xfer(u32 d, u32 s, u8 ty) {
    u32 k = ty == IT_F32 ? XK_F32 : XK_F64, p = fprec(ty);
    u32 ts = tmpSlot();
    putSlotSt(x87(s) ? (u16)XST : (u16)STF, s, ts, 0, x87(s) ? k : p);
    putSlotLd(x87(d) ? (u16)XLD : (u16)LDF, d, ts, 0, x87(d) ? k : p);
  }

  // r10 is a spill scratch register too, so it is written last; i386: int
  // 0x80 with the arguments in ebx, ecx, edx, esi, edi, ebp
  RIVR_NOINLINE void syscall(Inst* i) {
    if (T->pe || i->ptr) {
      CallSig g;
      importSig(i, g);
      call(i, g, WINCALL, (u32)i->imm, g.argStack);
      return;
    }
    if (m32)
      stdSyscall(i, INT80, P_MV, RAX, RAX, sysRegs32, countof(sysRegs32));
    else
      stdSyscall(i, SYSCALL, P_MV, RAX, RAX, sysRegs, countof(sysRegs), R10);
  }

  bool foldsBranch(Inst* c) override { return isCmp(c->op) || c->op == ::Op::LtC || c->op == ::Op::VAll || sseCmp(c) || x87Cmp(c); }
  bool foldsSelect(Inst* c) override {
    for (Inst* u : c->users)
      if (u->op == ::Op::Select && isFloatTy(u->ty) && !sseF(u->ty))
        return false;
    return isCmp(c->op) || c->op == ::Op::LtC || sseCmp(c) || (m32 && (unit & EXT_CMOV) && x87Cmp(c));
  }
  // i = condition cc of the flags, setcc zero extended
  RIVR_NOINLINE void setFlag(Inst* i, u8 cc) {
    auto _h0 = m32 ? byteReg(newV(), true) : v(i);
    MInst& s = putP(SETCC);
    s.nd = 1;
    s.r[0] = _h0;
    s.imm = cc;
    putRR(MOVZX8R, v(i), s.r[0]);
  }
  // zero fresh dst before the compare at pos, then setcc into its low byte
  RIVR_NOINLINE void setFlagZero(u32 d, u32 pos, u8 cc) {
    u32 dst = m32 ? byteReg(newV(), true) : d;
    MInst z = mP(MOVRI);
    z.nd = 1;
    z.r[0] = dst;
    cb->insts.push(MInst{});
    for (u32 k = cb->insts.n - 1; k > pos; k--)
      cb->insts[k] = cb->insts[k - 1];
    cb->insts[pos] = z;
    MInst& s = putP(SETCC);
    s.nd = 1;
    s.nu = 1;
    s.r[0] = dst;
    s.r[1] = dst;
    s.imm = cc;
    if (m32)
      putMv(d, dst);
  }
  // Collect single-use compare leaves of an And/Or tree feeding CondBr in b.
  bool condTree(Inst* root, Block* b, u32 maxLeaves, bool checkUnfolded, SmallVec<Inst*, 8>& leaves,
                SmallVec<Inst*, 8>& nodes) {
    ::Op comb = root->op;
    bool any = comb == ::Op::Or;
    auto okInst = [&](Inst* x) {
      return x->bb == b && realUsers(x) == 1 && (checkUnfolded ? !folded[x->id] : folded[x->id] == F_COND);
    };
    auto walk = [&](auto&& self, Inst* x) -> bool {
      if (!okInst(x))
        return false;
      if (x->op == comb && x->ty == IT_W) {
        nodes.push(x);
        return self(self, x->args[0]) && self(self, x->args[1]);
      }
      if (leaves.n >= maxLeaves)
        return false;
      bool ic = isCmp(x->op) && x->ty == IT_W;
      bool fc = !ic && sseCmp(x);
      if (!ic && !fc)
        return false;
      leaves.push(x);
      return true;
    };
    if (!walk(walk, root) || leaves.n < 2)
      return false;
    // FNe in And (!FNe == FEq) and FEq in Or require two flags for a single branch,
    // so at most one such leaf may appear and it is placed last.
    i32 lastOnly = -1;
    for (u32 k = 0; k < leaves.n; k++) {
      ::Op op = leaves[k]->op;
      if ((!any && op == ::Op::FNe) || (any && op == ::Op::FEq)) {
        if (lastOnly >= 0)
          return false;
        lastOnly = (i32)k;
      }
    }
    if (lastOnly >= 0 && (u32)lastOnly != leaves.n - 1)
      std::swap(leaves[(u32)lastOnly], leaves[leaves.n - 1]);
    return true;
  }
  static bool localUsersOnly(Inst* i) {
    for (Inst* u : i->users)
      if (!u->dead && u->op != ::Op::DbgValue && u->bb != i->bb)
        return false;
    return true;
  }
  void prepare(Block* b) override {
    fmasks.clear();
    // a branch by compares joined by and or or: a branch each (2-way always,
    // up to 8-way for biased guards / deopt branches, including SSE float compares)
    Inst* t = M.level ? b->term() : nullptr;
    Inst* c = t && t->op == ::Op::CondBr ? t->args[0] : nullptr;
    if (c && (c->op == ::Op::And || c->op == ::Op::Or) && c->ty == IT_W) {
      bool biased = (t->aux && (t->aux >= 901 || t->aux <= 101)) || t->tgt[0]->isDeopt || t->tgt[1]->isDeopt;
      SmallVec<Inst*, 8> leaves, nodes;
      if (condTree(c, b, biased ? 8u : 2u, true, leaves, nodes)) {
        for (Inst* n : nodes)
          folded[n->id] = F_COND;
        for (Inst* lf : leaves)
          folded[lf->id] = F_COND;
      }
    }
    if (!m32)
      for (Inst* i : b->insts) {
        Inst* hx = nullptr;
        u32 hsh = 0, htag = 0;
        if (!i->dead && highTagShift(i, hx, hsh, htag)) {
          Inst* ha = isC(i->args[0]) ? i->args[1] : i->args[0];
          if (!folded[ha->id])
            folded[ha->id] = F_TAG;
        }
      }
    if (evex() && vecUsed) {
      if (!ternlogChild.n)
        ternlogChild.assign(f.nextId, nullptr);
      for (Inst* i : b->insts) {
        if (i->dead || !isVecBitOp(i) || tests(i) || (i->op == ::Op::Not && (fusedEq(i->args[0]) || andNot(i))))
          continue;
        if (i->op == ::Op::And && (andNot(i->args[0]) || andNot(i->args[1])))
          continue;
        for (Inst* x : i->args) {
          if (!isVecBitOp(x) || x->bb != b || realUsers(x) != 1)
            continue;
          if (x->op == ::Op::Not && (tests(x) || fusedEq(x->args[0]) || andNot(x)))
            continue;
          if (x->op == ::Op::And && (andNot(x->args[0]) || andNot(x->args[1])))
            continue;
          if (!ternlogChild[x->id]) {
            ternlogChild[i->id] = x;
            break;
          }
        }
      }
    }
    // a load only the halves of a pair convert (FT_FCVT64): fld from memory
    for (u32 k = 0; k < b->insts.n && M.level && m32; k++)
      at[b->insts[k]->id] = k;
    for (Inst* i : b->insts) {
      Inst* h = M.level && m32 && !i->dead && i->imm == 1 ? half(i) : nullptr;
      Inst* l = h ? i->args[0] : nullptr;
      if (l && l->op == ::Op::Load && !l->vol && l->bb == b && !folded[l->id] && realUsers(l) == 2 &&
          unchanged(l, std::min(at[i->id], at[h->id])))
        folded[l->id] = F_MEM;
    }
    // the words of a signed pair loaded from one place: fild from memory
    for (Inst* i : b->insts) {
      if (!M.level || !m32 || i->dead || i->op != ::Op::IToF || i->args.n != 2 || !i->sign)
        continue;
      Inst *lo = i->args[0], *hi = i->args[1];
      if (!single(lo, b) || !single(hi, b) || lo->size != 4 || hi->size != 4 || folded[lo->id] || folded[hi->id])
        continue;
      Addr x = address(lo->args[0], 4), y = address(hi->args[0], 4);
      if (x.base == y.base && x.slot == y.slot && x.index == y.index && x.shift == y.shift && y.disp == x.disp + 4 &&
          unchanged(lo, at[i->id]) && unchanged(hi, at[i->id]))
        folded[lo->id] = folded[hi->id] = F_MEM;
    }
    // the top bit's number clz(x) ^ (n - 1), x not 0: bsr alone
    for (Inst* i : b->insts) {
      Inst* a = i->dead || i->op != ::Op::Xor || (T->ext & EXT_LZCNT) ? nullptr : i->args[0];
      if (a && a->op == ::Op::Clz && a->sign && isC(i->args[1]) && i->args[1]->imm == a->imm - 1 && a->bb == b && !folded[a->id] && oneRealUse(a, i))
        folded[a->id] = F_PART;
    }
    // funnel shift right (lo >> k) | (hi << (W - k)): fold single-use shifts into shrd
    for (Inst* i : b->insts) {
      Inst *hi, *lo;
      u32 k;
      bool f32;
      if (!i->dead && !folded[i->id] && matchFunnelShift(i, hi, lo, k, f32)) {
        Inst *a = i->args[0], *c = i->args[1];
        if (a->bb == b && oneRealUse(a, i) && !folded[a->id])
          folded[a->id] = F_PART;
        if (c->bb == b && oneRealUse(c, i) && !folded[c->id])
          folded[c->id] = F_PART;
      }
    }
    // the same by a variable count: shld and shrd
    for (Inst* i : b->insts) {
      Inst *d, *s, *n;
      if (Inst* o = m32 && !i->dead && !folded[i->id] ? funnelVar(i, d, s, n) : nullptr) {
        for (Inst* x : {i->args[0], i->args[1], o->args[0]})
          folded[x->id] = F_PART;
        Inst* inv = o->args[1];
        if (inv->bb == b && !folded[inv->id] && oneRealUse(inv, o))
          folded[inv->id] = F_PART;
      }
    }
  }
  // d << n | (s >> 1) >> (31 - n), the halves of a wide shift (Legalize), or
  // d >> n | (s << 1) << (31 - n), nothing else reading its shifts: the shift
  // by 31 - n (a count that may be shared or hoisted), else null
  RIVR_NOINLINE Inst* funnelVar(Inst* i, Inst*& d, Inst*& s, Inst*& n) {
    if (i->op != ::Op::Or || i->ty != IT_W)
      return nullptr;
    for (u32 k = 0; k < 2; k++) {
      Inst *a = i->args[k], *o = i->args[1 - k];
      if ((a->op != ::Op::Shl && a->op != ::Op::ShrL) || o->op != (a->op == ::Op::Shl ? ::Op::ShrL : ::Op::Shl))
        continue;
      Inst *one = o->args[0], *inv = o->args[1];
      d = a->args[0];
      n = a->args[1];
      if (one->op != o->op || !isC(one->args[1]) || one->args[1]->imm != 1 || inv->op != ::Op::Xor || inv->args[0] != n ||
          !isC(inv->args[1]) || inv->args[1]->imm != 31 || n->op != ::Op::And || !isC(n->args[1]) || n->args[1]->imm != 31 ||
          !oneRealUse(a, i) || !oneRealUse(o, i) || !oneRealUse(one, o))
        continue;
      s = one->args[0];
      bool here = true;
      for (Inst* x : {a, o, one})
        here = here && x->bb == i->bb && (!folded[x->id] || folded[x->id] == F_PART);
      return here ? o : nullptr;
    }
    return nullptr;
  }
  // LtC: the flags of a - b by cmp of the low and sbb of the high words
  RIVR_NOINLINE u8 wideCmp(Inst* c) {
    Inst *yl = c->args[1], *xh = c->args[2], *yh = c->args[3];
    u32 t = newV(), rx = reg(xh), ry = cImm(yh) ? 0 : reg(yh);
    cmpOps(c->args[0], cImm(yl) ? nullptr : yl, cImm(yl) ? yl->imm : 0, false);
    putMv(t, rx);
    MInst s = cImm(yh) ? m2i(SBBI, t, yh->imm) : m2(SBB, t, ry);
    s.flags |= MF_VOL;
    put(s);
    return c->imm ? (c->sign ? CGE : CAE) : (c->sign ? CL : CB);
  }
  // x + c and x - c by adc and sbb, -c by sbb d, d (c as the carry flag)
  bool testsAnd(Inst* a, Inst*) override { return folded[a->id] != F_TAGM; }
  bool hasFoldsUse() override { return true; }
  bool foldsUse(Inst* c, Inst* u) override {
    bool inv;
    if (u->ty != IT_W || carryUser(u) || !carry(c, inv))
      return false;
    switch (u->op) {
    case ::Op::Add: return u->args[0] != u->args[1];
    case ::Op::Sub: return u->args[1] == c && u->args[0] != c;
    case ::Op::Neg: return true;
    default: return false;
    }
  }
  // d = x + c or x - c (sub), -c without x: CF = c, or !c with inv
  RIVR_NOINLINE void carryOp(Inst* d, Inst* x, Inst* c, bool sub) {
    bool inv;
    carry(c, inv);
    u32 rx = x ? reg(x) : 0;
    carryCmp(c);
    if (!x) {
      MInst& s = putRR(SBBR, v(d), v(d));
      s.nu = 0;
      if (inv)
        putRR(NOT, v(d), v(d));
      return;
    }
    putMv(v(d), rx);
    // x + 1 - CF, x - 1 + CF for the inverse
    put2i(sub != inv ? SBBI : ADCI, v(d), inv ? -1 : 0);
  }
  // select(c, k, 0) and select(c, 0, k) as the mask -CF (sbb d, d), its
  // inverse, and k; low bits k has set need no and
  RIVR_NOINLINE bool maskSelect(Inst* i) {
    Inst *c = i->args[0], *x = i->args[1], *y = i->args[2];
    bool inv;
    if (!folded[c->id] || !carry(c, inv) || !cImm(x) || !cImm(y) || (x->imm && y->imm))
      return false;
    i64 k = x->imm ? x->imm : y->imm;
    carryCmp(c);
    MInst& s = putRR(SBBR, v(i), v(i));
    s.nu = 0;
    if (inv == !y->imm)
      putRR(NOT, v(i), v(i));
    u64 low = i->lowBits && i->lowBits < 64 ? (1ull << i->lowBits) - 1 : ~0ull;
    if (((u64)k & low) != low)
      put2i(ANDI, v(i), k);
    return true;
  }
  // select(c, x +/- 1, x) or select(c, x, x +/- 1) by adc $0 / sbb $-1 when c is CF
  RIVR_NOINLINE bool incSelect(Inst* i) {
    Inst *c = i->args[0], *x = i->args[1], *y = i->args[2];
    bool inv;
    if (i->ty != IT_W || !folded[c->id] || !carry(c, inv))
      return false;
    auto step = [&](Inst* a, Inst* b, i64& d) {
      if (a->bb != i->bb || realUsers(a) != 1 || !inReg(b))
        return false;
      if (a->op == ::Op::Add && a->args[0] == b && isC(a->args[1]) && (a->args[1]->imm == 1 || a->args[1]->imm == -1)) {
        d = a->args[1]->imm;
        return true;
      }
      if (a->op == ::Op::Sub && a->args[0] == b && isC(a->args[1]) && (a->args[1]->imm == 1 || a->args[1]->imm == -1)) {
        d = -a->args[1]->imm;
        return true;
      }
      return false;
    };
    i64 d = 0;
    Inst* base = nullptr;
    bool flip = false;
    if (step(x, y, d))
      base = y;
    else if (step(y, x, d))
      base = x, flip = true;
    else
      return false;
    u32 rb = reg(base);
    carryCmp(c);
    putMv(v(i), rb);
    bool effInv = inv ^ flip, sub = d < 0;
    put2i(sub != effInv ? SBBI : ADCI, v(i), effInv ? -1 : 0);
    return true;
  }
  // select(x == 0, alt, x - 1) as sub $1, x; cmovb alt, x (CF iff x == 0)
  RIVR_NOINLINE bool decWrapSelect(Inst* i) {
    Inst *c = i->args[0], *x = i->args[1], *y = i->args[2];
    if (i->ty != IT_W || !folded[c->id] || (c->op != ::Op::Eq && c->op != ::Op::Ne))
      return false;
    Inst *a = c->args[0], *b = c->args[1];
    if (isK0(a))
      std::swap(a, b);
    if (!isK0(b) || isC(a) || folded[a->id] == F_AND || !inReg(a))
      return false;
    bool w32 = !m32 && c->imm == 32;
    if (w32 && !low32(i))
      return false;
    Inst *dec = c->op == ::Op::Eq ? y : x, *alt = c->op == ::Op::Eq ? x : y;
    if (dec->bb != i->bb || realUsers(dec) != 1 || !inReg(alt))
      return false;
    bool isDec = (dec->op == ::Op::Add && dec->args[0] == a && isC(dec->args[1]) && (w32 ? (i32)dec->args[1]->imm == -1 : dec->args[1]->imm == -1)) ||
                 (dec->op == ::Op::Sub && dec->args[0] == a && isC(dec->args[1]) && (w32 ? (i32)dec->args[1]->imm == 1 : dec->args[1]->imm == 1));
    if (!isDec)
      return false;
    u32 ra = reg(a), ralt = reg(alt);
    putMv(v(i), ra);
    MInst& sb = put2i(SUBI, v(i), 1);
    sb.aux = w32;
    MInst& cm = put2(CMOVCC, v(i), ralt);
    cm.imm = CB;
    cm.aux = w32;
    return true;
  }
  // shift count b without what keeps its bits modulo the word
  Inst* count(Inst* b) {
    Inst* n = bitNum(b);
    return inReg(n) ? n : b;
  }
  bool bmi() const { return T->ext & EXT_BMI; }
  bool bmi2() const { return T->ext & EXT_BMI2; }
  // y & ~z or y & zext32(~z) (that of 32 bits): z, else null
  RIVR_NOINLINE Inst* notOf(Inst* i, Inst*& y, bool& w32) {
    if (!bmi() || i->op != ::Op::And)
      return nullptr;
    for (u32 j = 0; j < 2; j++) {
      Inst* n = i->args[j];
      y = i->args[1 - j];
      w32 = !m32 && n->op == ::Op::ZExt && n->imm == 32;
      if (w32)
        n = n->args[0];
      if (n->op == ::Op::Not && n->ty == IT_W && !isC(y))
        return n->args[0];
    }
    return nullptr;
  }
  // BMI1's andn: no copy, no not
  RIVR_NOINLINE bool andn(Inst* i) {
    Inst* y;
    bool w32;
    Inst* z = notOf(i, y, w32);
    if (!z || !inReg(y) || !inReg(z))
      return false;
    // of 32 bits the low half of y
    if (w32 && y->op == ::Op::ZExt && y->imm == 32 && inReg(y->args[0]))
      y = y->args[0];
    u32 _h0 = reg(y);
    MInst& m = putI(ANDN, v(i), reg(z));
    m.nu = 2;
    m.r[2] = _h0;
    m.aux = w32;
    return true;
  }
  // x & ((1 << n) - 1) by BMI2's bzhi for n below the word (from 64 on bzhi
  // keeps every bit, the IR's shift by n % 64 none), of 32 bits for a mask
  // zero-extended from them
  RIVR_NOINLINE bool bzhi(Inst* i) {
    u32 W = M.wordBits;
    if (!bmi2() || i->op != ::Op::And)
      return false;
    for (u32 j = 0; j < 2; j++) {
      Inst *mk = i->args[j], *x = i->args[1 - j];
      bool w32 = !m32 && mk->op == ::Op::ZExt && mk->imm == 32;
      if (w32)
        mk = mk->args[0];
      if (mk->op != ::Op::Add || !isC(mk->args[1]) || ((u64)mk->args[1]->imm & lowMask(W)) != lowMask(W))
        continue;
      Inst* s = mk->args[0];
      if (s->op != ::Op::Shl || !isC(s->args[0]) || s->args[0]->imm != 1)
        continue;
      Inst* n = s->args[1];
      if (!n->zeroAbove || n->zeroAbove > (u32)__builtin_ctz(W) || isC(x) || !inReg(x) || !inReg(n))
        continue;
      if (w32 && x->op == ::Op::ZExt && x->imm == 32 && inReg(x->args[0]))
        x = x->args[0];
      u32 _h0 = reg(n);
      MInst& m = putI(BZHI, v(i), reg(x));
      m.nu = 2;
      m.r[2] = _h0;
      m.aux = w32;
      return true;
    }
    return false;
  }
  // -(x == 0)
  RIVR_NOINLINE u32 zeroMask(u32 x) {
    u32 k = newV();
    MInst& c = putP(CMPI);
    c.nu = 1;
    c.r[0] = x;
    c.imm = 1;
    putRR(SBBR, k, k).nu = 0;
    return k;
  }
  // d = clz of the low n bits of x by the 386's bsr, whose destination is
  // undefined for 0 (Intel SDM; AMD's leaves it): (n - 1) - bsr as an xor,
  // n 32 or 64; 0 takes 2n - 1 by cmov, without cmov -1 by
  // an or of -(x == 0) from sbb, n - 1 - -1 = n
  RIVR_NOINLINE void clzBsr(u32 d, u32 x, u32 n) {
    MInst b = mRR(BSR, d, d);
    b.aux = n == 32;
    if (!m32 || (unit & EXT_CMOV)) {
      u32 k = newV();
      putU(MOVRI, k, 2 * n - 1);
      b.r[1] = x;
      put(b);
      MInst& c = put2(CMOVCC, d, k);
      c.imm = CE;
    } else {
      u32 k = zeroMask(x);
      b.r[1] = x;
      put(b);
      put2(OR, d, k);
      putRR(NEG, d, d);
      put2i(ADDI, d, n - 1);
      return;
    }
    MInst& r = put2i(XORI, d, n - 1);
    r.aux = 1;
  }
  // --- single bits by the 386's bt, bts, btr and btc on registers, whose bit
  // number is taken modulo the operand width as the IR's shifts take it; a
  // constant bit only where its mask takes no imm32 (bts never faster than
  // and, or, xor with an immediate: Agner Fog's instruction tables), (x >>
  // k) & 1 tested by test x, 2^k; not where the model has slowBitOps ---
  // BMI1's blsr, blsi, blsmsk for the lowest set bit
  bool hasBit() override { return true; }
  bool bitOk(Inst* i, const Bit& r) override {
    if (r.kind >= Bit::LCLR)
      return bmi() && (!r.ext || (r.ext == 32 && !m32));
    if (r.kind == Bit::EXT && !r.n)
      return r.cond;
    if (r.n)
      return !T->slowBitOps;
    return !m32 && r.k >= 31 && (r.kind == Bit::TEST || !low32(i));
  }
  // the lowest set bit operation r into d, of 32 bits for r.ext
  RIVR_NOINLINE void lowBitOp(u32 d, const Bit& r) {
    u32 rx = reg(r.x);
    putRR(r.kind == Bit::LCLR ? BLSR : r.kind == Bit::LISO ? BLSI
                                                           : BLSMSK,
          d, rx)
        .aux = r.ext == 32;
  }
  // the flags of bit r of x: CF by bt, ZF by test for a bit an imm32 takes
  // or by blsr, blsi, blsmsk; the condition of a set bit (a non-zero result)
  RIVR_NOINLINE u8 bitTest(const Bit& r) {
    if (r.kind >= Bit::LCLR) {
      lowBitOp(newV(), r);
      cb->insts.back().flags |= MF_VOL;  // for its flags
      return CNE;
    }
    u32 rx = reg(r.x), rn = r.n ? reg(r.n) : 0;
    u16 op = r.n ? BT : r.k < 32 ? TESTI
                                 : BTI;
    MInst& m = putP(op);
    m.nu = 1;
    m.r[0] = rx;
    if (r.n)
      m.r[m.nu++] = rn;
    else
      m.imm = op == TESTI ? (i64)1 << r.k : r.k;
    return op == TESTI ? CNE : CB;
  }
  // i = x with the bit set, cleared or inverted (extended from r.ext bits),
  // or the bit itself
  RIVR_NOINLINE void bitOp(Inst* i, const Bit& r) {
    if (r.kind >= Bit::LCLR) {
      lowBitOp(v(i), r);
      if (r.sgn && !(i->lowBits && i->lowBits <= 32))
        putRR(MOVSXDR, v(i), v(i));
      return;
    }
    if (r.kind == Bit::EXT || r.kind == Bit::TEST) {
      u32 pos = cb->insts.n;
      u8 cc = bitTest(r);
      setFlagZero(v(i), pos, cc);
      return;
    }
    u32 rx = reg(r.x), rn = r.n ? reg(r.n) : 0;
    putMv(v(i), rx);
    if (r.n)
      put2((u16)(BTS + r.kind), v(i), rn);
    else
      put2i((u16)(BTSI + r.kind), v(i), r.k);
    if (!r.ext)
      return;
    u16 op = r.sgn ? (r.ext == 8 ? MOVSX8R : r.ext == 16 ? MOVSX16R
                                                         : MOVSXDR)
                   : (r.ext == 8 ? MOVZX8R : r.ext == 16 ? MOVZX16R
                                                         : MOV32R);
    putRR(op, v(i), v(i));
  }
  bool sseCmp(Inst* c) { return isFCmp(c->op) && (c->args[0]->ty == IT_F32 || c->args[0]->ty == IT_F64 || (c->args[0]->ty == IT_F16 && avx512fp16())) && sseF(c->args[0]->ty); }
  bool x87Cmp(Inst* c) { return isFCmp(c->op) && !sseF(c->args[0]->ty) && c->args[0]->ty != IT_F16; }
  // x87 float compare c: flags of fucomi (EXT_CMOV) or fnstsw+ahop, and condition of its result
  RIVR_NOINLINE u8 xfcmp(Inst* c) {
    Inst *a = c->args[0], *b = c->args[1];
    if (c->op == ::Op::FLt || c->op == ::Op::FLe) {
      xcmp(b, a);
      if (m32 && !(unit & EXT_CMOV)) {
        ahop(0, c->op == ::Op::FLt ? 0x41 : 0x01);
        return CE;
      }
      return c->op == ::Op::FLt ? CA : CAE;
    }
    if (dies(b, c) && !dies(a, c))
      std::swap(a, b);
    xcmp(a, b);
    if (m32 && !(unit & EXT_CMOV)) {
      ahop(1, 0x44);
      ahop(2, 0x40);
    }
    return c->op == ::Op::FEq ? CE : CNE;
  }
  // the flags of float compare c (ucomis) and the condition of its result
  RIVR_NOINLINE u8 fcmp(Inst* c) {
    Inst *a = c->args[0], *b = c->args[1];
    u32 p = fprec(a->ty);
    if (c->op == ::Op::FLt || c->op == ::Op::FLe) {
      ucomi(b, a, p);
      return c->op == ::Op::FLt ? CA : CAE;
    }
    if (memLoad(a))
      std::swap(a, b);
    ucomi(a, b, p);
    return c->op == ::Op::FEq ? CE : CNE;
  }
  // VAll: the byte sign bits of the mask, ZF when all are set (a compare,
  // no register result the allocator could find dead)
  // VAll(LtS(VSplat(-1), y)) on i8 lanes: every byte sign bit is 0
  RIVR_NOINLINE static bool isSignZero(Inst* x) {
    return x->op == ::Op::LtS && x->ty == IT_V8 && x->args[0]->op == ::Op::VSplat &&
           x->args[0]->args[0]->op == ::Op::Const && x->args[0]->args[0]->imm == -1;
  }
  RIVR_NOINLINE static bool vAllOnly(Inst* x) {
    bool any = false, sz = isSignZero(x);
    for (Inst* u : x->users) {
      if (u->op == ::Op::DbgValue)
        continue;
      if (u->op != ::Op::VAll && !(sz && u->op == ::Op::VFirst))
        return false;
      any = true;
    }
    return any;
  }
  // VAll: the flags and the condition that holds when every lane is set
  RIVR_NOINLINE u8 allLanes(Inst* c, u32 g) {
    Inst* x = c->args[0];
    vfl = isVecFloat(x->ty);
    lane = lgBytes(laneBytes(x->ty));
    // AVX-512: the mask's bytes into k2, all set (CF), or ~x's none (ZF);
    // the lanes of a compare only this tests directly; VAll's imm lanes: a
    // kortest of that many bits, byte signs as AVX2 (vpmovmskb: xmm0-15)
    if (evex()) {
      u32 kn = kwidth(c->imm ? (u32)c->imm * laneBytes(x->ty) : 64);
      if (isSignZero(x) && c->imm == 32) {
        u32 s = reg(x->args[1]);
        if (isVreg(s))
          mf.restrict(s, 1);
        putRR(PMOVMSKB, g, s).aux = X_VEX;
        MInst& m = putP(TEST);
        m.nu = 1;
        m.r[0] = g;
        m.aux = 1;
        return CE;
      }
      if (isSignZero(x)) {
        u32 _h0 = reg(x->args[1]);
        MInst& k = putP(VPMOVB2M);
        k.nu = 1;
        k.r[0] = _h0;
        putP(KORTESTQ).imm = kn;
        return CE;
      }
      bool nx = x->op == ::Op::Not;
      Inst* y = nx ? x->args[0] : x;
      if (fusedEq(y)) {
        u32 kl = kcompare(y);
        putP(KORTESTQ).imm = c->imm ? kwidth((u32)c->imm) : kl;
        return nx ? CE : CB;
      }
      u32 _h0 = reg(nx ? x->args[0] : x);
      MInst& k = putP(nx ? VPTESTMB : VPMOVB2M);
      k.nu = 1;
      k.r[0] = _h0;
      putP(KORTESTQ).imm = kn;
      return nx ? CE : CB;
    }
    if (!mmx() && isSignZero(x)) {
      putVmRR(PMOVMSKB, g, reg(x->args[1]));
      MInst& m = putP(TEST);
      m.nu = 1;
      m.r[0] = g;
      m.aux = 1;
      return CE;
    }
    // SSE4.1: every lane of ~x set is x zero, ZF of ptest x, x
    if (sse41() && x->op == ::Op::Not) {
      u32 r = reg(x->args[0]);
      vm(putS(PTEST, r, r));
      return CE;
    }
    if (x->op == ::Op::Not) {
      putVmRR(PMOVMSKB, g, reg(x->args[0]));
      MInst& m = putP(TEST);
      m.nu = 1;
      m.r[0] = g;
      m.aux = 1;
      return CE;
    }
    if (avx1() && vfl) {
      MInst& pm = putRR(PMOVMSKB, g, reg(c->args[0]));
      pm.aux = vaux() | (lane << X_LANE);
      MInst& m = putP(CMPI);
      m.nu = 1;
      m.r[0] = g;
      m.imm = lane == 3 ? 0x0F : 0xFF;
      return CE;
    }
    putVmRR(PMOVMSKB, g, reg(c->args[0]));
    MInst& m = putP(CMPI);
    m.nu = 1;
    m.r[0] = g;
    m.imm = avx() ? -1 : 0xFFFF;
    m.aux = avx() ? 1 : 0;  // 32-bit form for the 32 sign bits of a ymm
    return CE;
  }

  RIVR_NOINLINE void branch(Inst* t) {
    Inst* c = t->args[0];
    i64 cc;
    if (folded[c->id] && c->op == ::Op::VAll) {
      cc = allLanes(c, v(c));
    } else if (folded[c->id] && isFCmp(c->op)) {
      // unordered (PF) is false for ==, true for != (fnstsw+ahop already checks C2)
      bool x87 = x87Cmp(c);
      cc = x87 ? xfcmp(c) : fcmp(c);
      if ((!x87 || !m32 || (unit & EXT_CMOV)) && (c->op == ::Op::FEq || c->op == ::Op::FNe)) {
        MInst& p = putP(JCC);
        p.imm = CP;
        p.sym = t->tgt[c->op == ::Op::FEq ? 1 : 0]->id;
      }
    } else if (u8 fcc; flagsHold(c, fcc)) {
      cc = fcc;
    } else if (folded[c->id] == F_COND && (c->op == ::Op::And || c->op == ::Op::Or)) {
      bool any = c->op == ::Op::Or;
      SmallVec<Inst*, 8> leaves, nodes;
      condTree(c, t->bb, 8u, false, leaves, nodes);
      u32 shortTgt = t->tgt[any ? 0 : 1]->id;
      for (u32 k = 0; k + 1 < leaves.n; k++) {
        Inst* lf = leaves[k];
        if (isFCmp(lf->op)) {
          u8 lcc = fcmp(lf);
          if ((!any && lf->op == ::Op::FEq) || (any && lf->op == ::Op::FNe)) {
            MInst& p0 = putP(JCC);
            p0.imm = CP;
            p0.sym = shortTgt;
            MInst& p1 = putP(JCC);
            p1.imm = CNE;
            p1.sym = shortTgt;
          } else {
            MInst& p = putP(JCC);
            p.imm = any ? lcc : lcc ^ 1;
            p.sym = shortTgt;
          }
        } else {
          u8 lcc = cmp(lf);
          MInst& p = putP(JCC);
          p.imm = any ? lcc : lcc ^ 1;
          p.sym = shortTgt;
        }
      }
      Inst* last = leaves[leaves.n - 1];
      if (isFCmp(last->op)) {
        cc = fcmp(last);
        if (last->op == ::Op::FEq || last->op == ::Op::FNe) {
          MInst& p = putP(JCC);
          p.imm = CP;
          p.sym = t->tgt[last->op == ::Op::FEq ? 1 : 0]->id;
        }
      } else {
        cc = cmp(last);
      }
    } else if (folded[c->id]) {
      cc = cmp(c);
    } else {
      u32 _h0 = reg(c);
      MInst& m = putP(TEST);
      m.nu = 1;
      m.r[0] = _h0;
      cc = CNE;
    }
    MInst& j = putBr(JCC, t->tgt[0]->id);
    j.imm = cc;
    putBr(P_J, t->tgt[1]->id);
  }

  RIVR_NOINLINE void ext(Inst* i, bool sign) {
    u32 bits = (u32)i->imm;
    Inst* a = i->args[0];
    u32 ra = reg(a);
    u32 zb = a->zeroAbove;
    if (!zb && (a->op == ::Op::Load || a->op == ::Op::LoadTrap) && !a->sign && a->size <= 4)
      zb = a->size * 8;
    else if (!zb && a->op == ::Op::ZExt)
      zb = (u32)a->imm;
    if (zb && zb <= (sign ? bits - 1 : bits)) {
      putMv(v(i), ra);
      return;
    }
    u16 op = sign ? (bits == 8 ? MOVSX8R : bits == 16 ? MOVSX16R
                                                      : MOVSXDR)
                  : (bits == 8 ? MOVZX8R : bits == 16 ? MOVZX16R
                                                      : MOV32R);
    putRR(op, v(i), ra);
  }

  // 32-bit operations clear the upper half
  ::Op ext32() override { return m32 ? ::Op::Const : ::Op::ZExt; }
  bool short32() override { return !m32; }
  bool copy32(MInst& m) override {
    if (m.op != P_MV)
      return false;
    m.aux = 1;
    return true;
  }
  bool w32(MInst& m, bool last) override {
    switch (m.op) {
    case ADD:
    case ADDI:
    case OR:
      if (m.aux > 1)
        return false;
      m.aux = 1;
      return true;
    case SUB:
    case AND:
    case XOR:
    case IMUL:
    case SUBI:
    case ANDI:
    case ORI:
    case XORI:
    case ADCI:
    case SBBI:
    case SBBR:
    case CMOVCCM:
      m.aux |= 1;
      return true;
    case CMOVCC:
    case IMUL3:
    case NEG:
    case NOT:
    case LEA:
    case ADDM:
    case SUBM:
    case ANDM:
    case ORM:
    case XORM:
    case IMULM:  // the low 4 bytes of the operand
    case ANDN:
    case BZHI:
    case BLSR:
    case BLSI:
    case BLSMSK:
      m.aux = 1;
      return true;
    // a 32-bit shift takes its count modulo 32
    case SHLI:
      if ((m.imm & 63) >= 32)
        return false;
      m.aux = 1;
      return true;
    case LD8U:
    case LD16U:
    case LD32U:
    case MOVZX8R:
    case MOVZX16R:
    case MOV32R:
      return true;
    case SHLX:
    case SHRX:
    case SARX:
    case SHL:
    case SHR:
    case SAR:
    case RORX:
    case ROL:
    case ROR:
    case SHRI:
    case SARI:
    case ROLI:
    case RORI:
    case BSWAP:
    case POPCNT:
    case TZCNT:
    case LZCNT:
    case SHRDI: return m.aux == 1;
    case P_MV: return !last;
    default: return false;
    }
  }

  // --- vectors: SSE2 to SSE4.1 (two-address), AVX (VEX.128, three
  // operands), AVX2 (VEX.256), MMX and 3DNow! (mm registers) ---
  u32 unit = 0;  // Ext bits of the vector unit, 0 for SSE2
  u32 lane = 0;  // log2 lane bytes of the vector instruction being selected
  bool vfl = false;
  bool avx() const { return unit & EXT_AVX2; }
  bool avx1() const { return M.vec.fpBytes == 32; }
  bool vex() const { return unit & (EXT_AVX | EXT_AVX2); }
  bool v256() const { return avx() || (avx1() && vfl); }
  bool ssse3() const { return unit & EXT_SSSE3; }
  bool sse41() const { return unit & EXT_SSE41; }
  bool evex() const { return unit & EXT_AVX512; }
  bool mmx() const { return unit & (EXT_MMX | EXT_3DNOW); }
  RIVR_NOINLINE u32 vaux() const {
    if (evex())
      return X_EVEX | lane << X_LANE | (lane == 3 ? (u32)X_W : 0u);
    return avx() ? (u32)X_VEX : avx1() && vfl ? (u32)(X_VEX | X_FLT)
                            : vex()           ? X_VEX | X_V128
                            : mmx()           ? (u32)X_MMX
                                              : 0u;
  }
  RIVR_NOINLINE MInst& vm(MInst& m) {
    m.aux |= vaux();
    return m;
  }
  RIVR_NOINLINE MInst& putVmRR(u16 op, VReg d, VReg s) { return vm(putRR(op, d, s)); }
  RIVR_NOINLINE MInst& putVmRRi(u16 op, VReg d, VReg s, i64 imm) { return vm(putI(op, d, s, imm)); }
  RIVR_NOINLINE MInst& putVm2(u16 op, VReg d, VReg b) { return vm(put2(op, d, b)); }
  RIVR_NOINLINE MInst& putVm2i(u16 op, u32 d, i64 imm) { return vm(put2i(op, d, imm)); }
  // vector code ends before calls and returns of functions with vectors:
  // vzeroupper after ymm/zmm (no transition penalty for SSE code); vector
  // values are never live across a call, so none is lost. MMX code ends
  // with emms where X86::placeEmms puts it
  bool vecUsed = false;
  RIVR_NOINLINE void endVec() {
    if (vecUsed && (avx() || evex() || avx1()))
      putP(VZEROUPPER);
  }
  void vcopy(u32 d, u32 s) { putVmRR(MOVDQA, d, s); }
  // the vector of an argument or result
  RIVR_NOINLINE void abiVec(u32 d, u32 s, const ArgLoc& l) {
    putRR(MOVDQA, d, s).aux = vecAux(l);
  }
  RIVR_NOINLINE u32 vecAux(const ArgLoc& l) {
    mf.wideVec |= l.vec > 16;
    if (l.vec <= 16)
      return x128();
    return evex() ? X_EVEX | (l.vec == 32 ? (u32)X_V256 : 0u) : X_VEX | (avx1() ? (u32)X_FLT : 0u);
  }
  // wide vectors in registers: no vzeroupper
  static bool wide(const Vec<ArgLoc>& ls) {
    for (const ArgLoc& l : ls)
      if (l.vec > 16 && !l.stack)
        return true;
    return false;
  }
  RIVR_NOINLINE u32 vshuf2(u16 op, u32 d, u32 a, u32 b, i64 imm, u32 aux) {
    if (evex() || vex()) {
      MInst& m = putRR(op, d, a);
      m.nu = 2;
      m.r[2] = b;
      m.imm = imm;
      m.aux = aux;
    } else {
      vcopy(d, a);
      MInst& m = put2(op, d, b);
      m.imm = imm;
      m.aux = aux;
    }
    return d;
  }
  RIVR_NOINLINE u32 vextract(u16 op, u32 src, i64 imm, u32 aux) {
    u32 hi = newV(RC_VEC);
    MInst& e = putRR(op, hi, src);
    e.imm = imm;
    e.aux = aux;
    return hi;
  }
  // d = a op b
  RIVR_NOINLINE void vbin(u16 op, u32 d, u32 a, u32 b, u32 extra = 0) {
    if (vex() || evex()) {
      vm(putR(op, d, a, b)).aux |= extra;
      return;
    }
    vcopy(d, a);
    putVm2(op, d, b);
  }
  RIVR_NOINLINE void vshift(u16 op, u32 d, u32 a, i64 n) {
    if (vex() || evex()) {
      putVmRRi(op, d, a, n);
      return;
    }
    vcopy(d, a);
    putVm2i(op, d, n);
  }
  // a v32 value whose lanes lie in [0, 32767] (top 17 bits zero)
  RIVR_NOINLINE bool isU15(Inst* x, u32 depth = 0) const {
    if (depth > 4)
      return false;
    switch (x->op) {
    case ::Op::VSplat:
      if (isC(x->args[0])) {
        i32 c = (i32)x->args[0]->imm;
        return c >= 0 && c <= 32767;
      }
      return false;
    case ::Op::VLoad: return !x->sign && x->size == 1;
    case ::Op::And: return isU15(x->args[0], depth + 1) || isU15(x->args[1], depth + 1);
    case ::Op::Or:
    case ::Op::Xor: return isU15(x->args[0], depth + 1) && isU15(x->args[1], depth + 1);
    case ::Op::ShrL: return isC(x->args[1]) && x->args[1]->imm >= 17;
    case ::Op::VPerm: {
      if (x->args.n != 2 || !ctlMem(x->args[1]))
        return false;
      const Global& g = M.globals[x->args[1]->args[0]->imm];
      if (g.sect != Global::RODATA || g.data.n < 16 || (g.data.n & 3))
        return false;
      for (u32 o = 0; o < g.data.n; o += 4)
        if (!((g.data[o + 1] & g.data[o + 2] & g.data[o + 3]) & 0x80))
          return false;
      return true;
    }
    default: return false;
    }
  }
  // a v32 value whose lanes lie in [-32768, 32767] (signed 16-bit)
  RIVR_NOINLINE bool isS16(Inst* x) const {
    if (isU15(x))
      return true;
    switch (x->op) {
    case ::Op::VSplat:
      if (isC(x->args[0])) {
        i32 c = (i32)x->args[0]->imm;
        return c >= -32768 && c <= 32767;
      }
      return false;
    case ::Op::VLoad: return x->sign && x->size <= 2;
    case ::Op::ShrA: return isC(x->args[1]) && x->args[1]->imm >= 16;
    default: return false;
    }
  }
  // 32-bit lane products via pmaddwd (faster than pmulld even with SSE4.1/AVX2)
  // when one operand is in [0, 32767] (high word 0, low word non-negative) and
  // the other in [-32768, 32767]; else pmuludq of even and odd lanes (pre-SSE4.1)
  bool mul16(Inst* i, Inst* a, Inst* b) const {
    return (i->aux & 1) || (isU15(a) && isS16(b)) || (isU15(b) && isS16(a));
  }
  RIVR_NOINLINE void mul32(Inst* i, Inst* a, Inst* b) {
    if (mul16(i, a, b)) {
      bool ma = memLoad(a), mb = !ma && memLoad(b);
      int _h0 = ma ? 0 : reg(a);
      MInst m = mRR(PMADDWD, v(i), _h0);
      m.nu = 2;
      m.r[2] = mb ? 0 : reg(b);
      static const VecForm f = {::Op::Mul, VL_32, VS_BIN, PMADDWD};
      vecPut(m, f, i);
      return;
    }
    // signed halves: one's high half cleared, its product with the other's is 0
    if (isS16(a) && isS16(b)) {
      u32 t = newV(RC_VEC);
      vshift(PSLLD, t, reg(a), 16);
      vshift(PSRLD, t, t, 16);
      u32 _h1 = reg(b);
      vbin(PMADDWD, v(i), t, _h1);
      return;
    }
    mulEvenOdd(i, a, b, 0xe8);
  }
  // the products' low (0xe8) or high (0xed) halves
  RIVR_NOINLINE void mulEvenOdd(Inst* i, Inst* a, Inst* b, u32 half, u16 mul = PMULUDQ) {
    u32 d = v(i), ra = reg(a), rb = reg(b), e = newV(RC_VEC), o = newV(RC_VEC), el = newV(RC_VEC), ol = newV(RC_VEC);
    u32 oa = odd(a, ra), ob = b == a ? oa : odd(b, rb);
    u32 extra = evex() ? (u32)X_W : 0u;
    vbin(mul, e, ra, rb, extra);
    vbin(mul, o, oa, ob, extra);
    putVmRRi(PSHUFD, el, e, half);
    putVmRRi(PSHUFD, ol, o, half);
    vbin(PUNPCKLDQ, d, el, ol);
  }
  // a splat's odd lanes are its even ones
  RIVR_NOINLINE u32 odd(Inst* x, u32 r) {
    if (x->op == ::Op::VSplat)
      return r;
    u32 t = newV(RC_VEC);
    putVmRRi(PSHUFD, t, r, 0xf5);
    return t;
  }
  // d = c; vfmadd231 d, a, b/[b], or d = b; vfmadd213 d, a, [c]
  // (vfmsub, vfnmadd, vfnmsub by X_FMA); aux: X_W for doubles, a vector unit's bits
  u32 fmaNegs(u8 ty) override { return 3; }
  RIVR_NOINLINE void fma(Inst* i, u32 aux) {
    u32 neg = 0;
    Inst *a = fmaArg(i, 0, neg), *b = fmaArg(i, 1, neg), *c = fmaArg(i, 2, neg);
    Inst* ld = memLoad(a) ? a : memLoad(b) ? b
                            : memLoad(c)   ? c
                                           : nullptr;
    Inst* pool = !ld && !isVecTy(i->ty) ? (fpoolOk(c) ? c : fpoolOk(b) ? b
                                                        : fpoolOk(a)   ? a
                                                                       : nullptr)
                                        : nullptr;
    Inst* mem = ld ? ld : pool;
    bool f213 = mem && mem == c;
    if (mem == a)
      std::swap(a, b);
    if (!mem) {
      auto preferDst = [&](Inst* x) -> int {
        for (Inst* u : i->users)
          if (u->op == ::Op::Phi) {
            if (u == x)
              return 2;
            for (Inst* arg : u->args)
              if (arg == x)
                return 2;
          }
        return x->bb == i->bb && realUsers(x) == 1 ? 1 : 0;
      };
      int sa = preferDst(a), sb = preferDst(b), sc = preferDst(c);
      if (std::max(sa, sb) > sc) {
        f213 = true;
        if (sa > sb)
          std::swap(a, b);
      }
    }
    u32 ra = reg(a), rd = reg(f213 ? b : c);
    if (isVecTy(i->ty))
      vcopy(v(i), rd);
    else
      putMov(v(i), rd);
    MInst m = mP(VFMADD);
    m.nd = 1;
    m.nu = pool ? 2 : 3;
    m.r[0] = m.r[1] = v(i);
    m.r[2] = ra;
    m.aux = aux | (neg << X_FMA) | (f213 ? (u32)X_FMA213 : 0u);
    if (ld) {
      m.aux |= X_MEM;
      addrMode(ld->args[0], m, 3, isVecTy(i->ty) ? 16 : ld->size);
    } else if (pool) {
      u32 sz = pool->ty == IT_F16 ? 2u : pool->ty == IT_F32 ? 4u
                                                            : 8u;
      u64 bits = sz == 2 ? (u64)(u16)pool->imm : sz == 4 ? (u64)(u32)pool->imm
                                                         : (u64)pool->imm;
      m.aux |= X_MEM;
      m.flags = MF_DATA;
      m.sym = T->poolEntry(M, bits, sz);
    } else {
      m.r[3] = reg(f213 ? c : b);
    }
    put(m);
  }
  RIVR_NOINLINE static bool vecCommut(::Op op) {
    switch (op) {
    case ::Op::Add:
    case ::Op::Mul:
    case ::Op::MulHU:
    case ::Op::MulHS:
    case ::Op::MulHRS:
    case ::Op::UAvg:
    case ::Op::And:
    case ::Op::Or:
    case ::Op::Xor:
    case ::Op::Eq:
    case ::Op::FAdd:
    case ::Op::FMul:
    case ::Op::UAddSat:
    case ::Op::SMin:
    case ::Op::SMax:
    case ::Op::UMin:
    case ::Op::UMax: return true;
    default: return false;
    }
  }
  bool sse2Legacy() const { return !mmx() && !vex() && !evex() && (!m32 || (T->ext & EXT_SSE2)); }
  RIVR_NOINLINE bool splatZero(Inst* x) const {
    if (x->op != ::Op::VSplat || x->args[0]->op != ::Op::Const)
      return false;
    u32 lb = laneBytes(x->ty);
    u64 val = m32 && x->ty == IT_V64 ? (u64)(u32)x->args[0]->imm : (u64)x->args[0]->imm;
    u64 mask = lowMask(8 * lb);
    return (val & mask) == 0;
  }
  RIVR_NOINLINE bool splatPoolOk(Inst* x, const Block* bb = nullptr) const {
    if (!sse2Legacy() || x->op != ::Op::VSplat || x->args[0]->op != ::Op::Const || splatZero(x))
      return false;
    if (!m32 && (realUsers(x) != 1 || (bb && x->bb != bb)))
      return false;
    return true;
  }
  RIVR_NOINLINE u32 splatPool(Inst* x) {
    u8 d[16];
    u32 lb = laneBytes(x->ty);
    u64 val = m32 && x->ty == IT_V64 ? (u64)(u32)x->args[0]->imm : (u64)x->args[0]->imm;
    for (u32 o = 0; o < 16; o += lb)
      for (u32 j = 0; j < lb; j++)
        d[o + j] = (u8)(val >> (8 * j));
    return T->vecPoolEntry(M, d, 16);
  }
  RIVR_NOINLINE bool onlySplatFold(Inst* x) {
    if (!splatPoolOk(x))
      return false;
    for (Inst* u : x->users) {
      if (u->op == ::Op::DbgValue)
        continue;
      if (!m32 && x->bb != u->bb)
        return false;
      if (u->args.n < 2 || u->args[0] == u->args[1])
        return false;
      if (u->op == ::Op::FDiv && u->aux == 1)  // the RCPPS of vinst() takes the divisor in a register
        return false;
      Inst *a = u->args[0], *b = u->args[1];
      if (memLoad(a) || memLoad(b))
        return false;
      if ((u->op == ::Op::And && (andNot(a) || andNot(b))) || isTernlogFolded(u) || ternlogChildOf(u) ||
          (muxFold.n && muxFold[u->id]))
        return false;
      if (u->op == ::Op::Mul && u->ty == IT_V32 && !evex() && !mmx() && (!sse41() || mul16(u, a, b))) {
        if (!mul16(u, a, b))
          return false;
        if (x == a && splatPoolOk(b, u->bb))
          return false;
        continue;
      }
      const VecForm* f = vecOf(u->op, u->ty);
      if (!f || f->shape != VS_BIN || !X86::vecFold(f->mop))
        return false;
      if (x == a && (!vecCommut(u->op) || splatPoolOk(b, u->bb)))
        return false;
    }
    return true;
  }
  // a splat only counting shifts: they take the word
  static bool countOnly(Inst* s) {
    for (Inst* u : s->users)
      if (u->op != ::Op::DbgValue && !(u->op >= ::Op::Shl && u->op <= ::Op::ShrA && u->args[0] != s))
        return false;
    return true;
  }
  // VMach: a shift of lanes by the low 64 bits of a vector, movd of a constant: its immediate form
  static bool constCount(Inst* n) { return n->op == ::Op::VMach && (n->imm & 0xfff) == 0x56e && isC(n->args[0]); }
  static bool machShift(Inst* i) {
    const u32 op = i->imm & 0xfff;
    return (i->args.n == 2 || (i->imm & XM_EVEX && i->args.n > 2)) && op >= 0x5d1 && op <= 0x5f3 && (op & 15) - 1 < 3 && op != 0x5e3 && constCount(i->args[1]);
  }
  static bool onlyCounts(Inst* n) {
    for (Inst* u : n->users) {
      if (u->op == ::Op::DbgValue)
        continue;
      if (u->op != ::Op::VMach || !machShift(u))
        return false;
      for (u32 k = 0; k < u->args.n; k++)
        if (k != 1 && u->args[k] == n)
          return false;
    }
    return true;
  }
  // AVX-512's instructions (XMach512)
  RIVR_NOINLINE void mach512(Inst* i) {
    u64 x = (u64)i->imm;
    const bool counted = machShift(i);
    if (counted)
      x = (x & ~0xff0ull) | 0x570 | XM_UNARY | XM_GROUP | (x >> 4 & 3) << 26 | XM_IMM | std::min<u64>(i->args[1]->args[0]->imm, 255) << 16;
    u32 n = i->args.n - machConsts(i), at = 0;
    const u32 c = machConsts(i), round = (x & XM_ROUND) != 0;
    auto constant = [&](u32 k) {
      i64 v = 0;
      machConst(i->args[k], v);
      return (u64)v;
    };
    if (round) {
      const u64 k = constant(n + c - 1);
      if (x & XM_SAE ? (k & 8) != 0 : !(k & 4))  // (not the current direction)
        x |= XM_B | (x & XM_SAE ? 0 : (k & 3) << 46);
    }
    if (c > round) {
      const u64 k = constant(n);
      x |= XM_IMM | (x & XM_GROUP ? std::min<u64>(k, 255) : k & 255) << 16;
    }
    MInst m = mP(x & XM_MEM ? VMACHM : VMACHE);
    Inst* tied = nullptr;
    auto use = [&](Inst* a) {
      if (m.nd + m.nu >= MI_OPS)
        fatal("internal: x86 mach512 operand overflow");
      m.r[m.nd + m.nu++] = a == tied && !(x & XM_VSIB) ? m.r[0] : reg(a);
    };
    if (!(x & XM_STORE)) {
      m.nd = 1;
      m.r[0] = v(i);
    }
    if (x & (XM_TIED | XM_MERGE)) {
      tied = i->args[x & XM_TIED ? at++ : n - 2];
      vcopy(m.r[0], reg(tied));
      m.r[m.nu++ + 1] = m.r[0];
    }
    for (; at < n; at++)
      if ((!(x & XM_MERGE) || at != n - 2) && !(counted && at == 1))
        use(i->args[at]);
    m.imm = (i64)(x & ~(3ull << 62));
    put(m);
  }

  void vecShiftBy(MInst& m, Inst* i) override {
    if (i->args[1]->op != ::Op::VSplat) {
      const u32 k = log2u(laneBytes(i->ty)), o = (u32)i->op - (u32)::Op::Shl;
      m.op = (u16)((k == 1 ? VPSLLVW : VPSLLVD) + o);
      m.nu = 2;
      m.r[2] = reg(i->args[1]);
      m.aux |= opSize(i) | (k == 3 || k == 1 ? (u32)X_W : 0u);
      put(vm(m));
      return;
    }
    u32 c = newV(RC_VEC), a = m.r[1];
    MInst& s = putVmRR(MOVQ_XG, c, reg(i->args[1]->args[0]));
    if (vex() || evex())
      s.aux = x128();
    m.aux |= opSize(i);
    if (!vex() && !evex()) {
      vcopy(m.r[0], a);
      m.r[1] = m.r[0];
    }
    m.nu = 2;
    m.r[2] = c;
    put(vm(m));
  }
  void vecPut(MInst& m, const VecForm& f, Inst* i) override {
    m.aux |= opSize(i);
    if (f.shape == VS_BIN && (memLoad(i->args[0]) || memLoad(i->args[1]))) {
      Inst* ld = memLoad(i->args[0]) ? i->args[0] : i->args[1];
      u32 other = ld == i->args[0] ? m.r[2] : m.r[1];
      if (!vex() && !evex()) {
        vcopy(m.r[0], other);
        m.r[1] = m.r[0];
      } else {
        m.r[1] = other;
      }
      m.aux |= X_MEM;
      addrMode(ld->args[0], m, 2, 16);
      put(vm(m));
      return;
    }
    if (f.shape == VS_BIN && sse2Legacy() && X86::vecFold(m.op) && i->args[0] != i->args[1]) {
      Inst* sp = splatPoolOk(i->args[1], i->bb) ? i->args[1] : (vecCommut(i->op) && splatPoolOk(i->args[0], i->bb) ? i->args[0] : nullptr);
      if (sp) {
        u32 other = sp == i->args[0] ? m.r[2] : m.r[1];
        vcopy(m.r[0], other);
        m.r[1] = m.r[0];
        m.aux |= X_MEM;
        m.sym = splatPool(sp);
        m.imm = 0;
        if (pcb) {
          m.flags = MF_PCREL;
          m.r[2] = pcb;
          m.nu = 2;
        } else {
          m.flags = MF_DATA;
          m.nu = 1;
        }
        put(vm(m));
        return;
      }
    }
    if (!vex() && !evex() && f.shape != VS_UN) {
      if (f.shape == VS_BIN && vecCommut(i->op)) {
        Inst *a = i->args[0], *b = i->args[1];
        if (takes(b, a, i)) {
          u32 t = m.r[1];
          m.r[1] = m.r[2];
          m.r[2] = t;
        }
      }
      vcopy(m.r[0], m.r[1]);
      if (f.shape == VS_BIN && m.r[2] == m.r[1])
        m.r[2] = m.r[0];
      m.r[1] = m.r[0];
    }
    put(vm(m));
  }
  // defined before a's last use (Neg), so it is another register
  u32 vecZero() override { return vconst(VZERO); }
  // 3DNow!'s estimates of each lane (AMD 21928, chapter 2: pfrcp and pfrsqrt
  // take the low lane): the high lane by pswapd (3dnowext, AMD 22466) or a
  // shift, punpckldq joins them
  RIVR_NOINLINE u32 estimate(u16 op, u32 b) {
    u32 e = newV(RC_VEC), h = newV(RC_VEC);
    putVmRR(op, e, b);
    if (unit & EXT_3DNOWEXT)
      putVmRR(PSWAPD, h, b);
    else
      vshift(PSRLQ, h, b, 32);
    putVmRR(op, h, h);
    putVm2(PUNPCKLDQ, e, h);
    return e;
  }
  // 1/b and 1/sqrt(b) to 24 bits by one Newton-Raphson step (AMD 21928,
  // chapter 3 "Division and Square Root"): X1 = pfrcpit1(b, X0), pfrcpit2(X1,
  // X0); X1 = pfmul(X0, X0), X2 = pfrsqit1(X1, b), pfrcpit2(X2, X0)
  RIVR_NOINLINE u32 recip(u32 b) {
    u32 x0 = estimate(PFRCP, b), x1 = newV(RC_VEC);
    vcopy(x1, b);
    putVm2(PFRCPIT1, x1, x0);
    putVm2(PFRCPIT2, x1, x0);
    return x1;
  }
  RIVR_NOINLINE u32 rsqrt(u32 b) {
    u32 x0 = estimate(PFRSQRT, b), x1 = newV(RC_VEC);
    vbin(PFMUL, x1, x0, x0);
    putVm2(PFRSQIT1, x1, b);
    putVm2(PFRCPIT2, x1, x0);
    return x1;
  }
  // a vector square root whose only user divides by it: a reciprocal square root
  RIVR_NOINLINE bool rsqrtOf(Inst* x) {
    if (x->op != ::Op::FSqrt || !isVecTy(x->ty) || realUsers(x) != 1)
      return false;
    for (Inst* u : x->users)
      if (u->op == ::Op::FDiv && u->bb == x->bb && u->args[1] == x && u->args[0] != x)
        return true;
    return false;
  }
  // a splat of 1.0f: 3DNow!'s vector divisions (only estimates) need no product
  static bool one(Inst* x) {
    return x->op == ::Op::VSplat && x->args[0]->op == ::Op::Const && (u32)x->args[0]->imm == 0x3f800000u;
  }
  // a splat of 1.0f only 3DNow! divisions take as their dividend
  RIVR_NOINLINE bool unusedOne(Inst* x) {
    if (!mmx() || !one(x))
      return false;
    for (Inst* u : x->users)
      if (u->op != ::Op::DbgValue && !(u->op == ::Op::FDiv && u->args[0] == x && u->args[1] != x))
        return false;
    return true;
  }
  bool loneNot(Inst* x) { return x->op == ::Op::Not && isVecTy(x->ty) && realUsers(x) == 1; }
  // a vector not whose only user is an and in its block: part of a pandn;
  // of an and of two such nots the first, the second is computed; not of an and
  // that a blend takes in (muxFold)
  RIVR_NOINLINE bool andNot(Inst* x) {
    if (!loneNot(x))
      return false;
    for (Inst* u : x->users)
      if (u->op == ::Op::And && u->bb == x->bb && isVecTy(u->ty) && u->args[0] != u->args[1] && (!muxFold.n || muxFold[u->id] != 1))
        return u->args[0] == x || !loneNot(u->args[0]) || u->args[0]->bb != u->bb;
    return false;
  }
  static bool isVecBitOp(const Inst* x) {
    return isVecTy(x->ty) && (x->op == ::Op::And || x->op == ::Op::Or || x->op == ::Op::Xor || x->op == ::Op::Not);
  }
  // AVX-512 vpternlogd/q: O(1) lookup populated by prepare(Block*)
  Inst* ternlogChildOf(Inst* i) const { return ternlogChild.n ? ternlogChild[i->id] : nullptr; }
  bool isTernlogFolded(Inst* x) const {
    if (!ternlogChild.n || !isVecBitOp(x) || realUsers(x) != 1)
      return false;
    Inst* u = realUser(x);
    return u && u->bb == x->bb && ternlogChild[u->id] == x;
  }
  RIVR_NOINLINE static u8 bitOpTT(::Op op, u8 a, u8 b) {
    switch (op) {
    case ::Op::And: return a & b;
    case ::Op::Or: return a | b;
    case ::Op::Xor: return a ^ b;
    case ::Op::Not: return ~a;
    default: return 0;
    }
  }
  RIVR_NOINLINE void emitTernlog(Inst* i, Inst* c) {
    Inst* leaf[3] = {};
    u32 nl = 0;
    auto collect = [&](Inst* x) {
      for (u32 k = 0; k < nl; k++)
        if (leaf[k] == x)
          return;
      leaf[nl++] = x;
    };
    for (Inst* x : c->args)
      collect(x);
    for (Inst* x : i->args)
      if (x != c)
        collect(x);
    if (nl > 1 && !(realUsers(leaf[0]) == 1 && leaf[0]->bb == i->bb)) {
      for (u32 k = 1; k < nl; k++)
        if (realUsers(leaf[k]) == 1 && leaf[k]->bb == i->bb) {
          std::swap(leaf[0], leaf[k]);
          break;
        }
    }
    static const u8 ttVar[3] = {0xF0, 0xCC, 0xAA};
    auto varOf = [&](Inst* x) -> u8 {
      for (u32 k = 0; k < nl; k++)
        if (leaf[k] == x)
          return ttVar[k];
      return 0;
    };
    u8 vc = bitOpTT(c->op, varOf(c->args[0]), c->args.n > 1 ? varOf(c->args[1]) : 0);
    u8 va = i->args[0] == c ? vc : varOf(i->args[0]);
    u8 vb = i->args.n > 1 ? (i->args[1] == c ? vc : varOf(i->args[1])) : 0;
    u8 imm8 = bitOpTT(i->op, va, vb);
    u32 r0 = reg(leaf[0]), r1 = nl > 1 ? reg(leaf[1]) : r0, r2 = nl > 2 ? reg(leaf[2]) : r1;
    vcopy(v(i), r0);
    MInst m = mP(VPTERNLOG);
    m.nd = 1;
    m.nu = 3;
    m.r[0] = m.r[1] = v(i);
    m.r[2] = r1;
    m.r[3] = r2;
    m.aux = vaux() | X_W;
    m.imm = imm8;
    put(m);
  }
  RIVR_NOINLINE u32 vconst(u16 op) {
    u32 t = newV(RC_VEC);
    MInst m = mP(op);
    m.nd = 1;
    m.r[0] = t;
    put(vm(m));
    return t;
  }
  // AVX-512: an integer lane compare that only VAll and VFirst take (also
  // through a not): each compares into k2 again, no vector mask
  static bool tests(Inst* x) { return vecTestsOnly(x); }
  bool fusedMaskAcc(Inst* e) { return evex() && vecFusedMaskAcc(e); }
  // tests of fewer than 8 lanes (kortestb's) keep the compare as a vector
  static bool fewLanes(Inst* e) {
    for (Inst* u : e->users)
      if (u->op == ::Op::Not ? fewLanes(u) : (u->op == ::Op::VAll || u->op == ::Op::VFirst) && u->imm && u->imm < 8)
        return true;
    return false;
  }
  bool fusedEq(Inst* e) { return evex() && (vecFusedMaskAcc(e) || (vecFusedEq(e) && !fewLanes(e))); }
  // kortest's width (q, d, w, b) for n bits
  static u32 kwidth(u32 n) { return n >= 64 ? 0 : n >= 32 ? 1
                                              : n >= 16   ? 2
                                                          : 3; }
  // the compare of fused e into k2..k5 (2 + kr); its lanes' log2 bytes
  RIVR_NOINLINE u32 kcompare(Inst* e, u32 kr = 0) {
    u32 lb = laneBytes(e->ty), lg = lb == 1 ? 0 : lb == 2 ? 1
                                              : lb == 4   ? 2
                                                          : 3;
    bool lt = e->op == ::Op::LtS, ltu = e->op == ::Op::LtU;
    Inst *a = e->args[0], *b = e->args[1];
    Inst* ld = memLoad(a) ? a : memLoad(b) ? b
                                           : nullptr;
    if (ld) {
      bool ltMem = ld == b;
      u16 op = ltu ? (ltMem ? KCMPULT : KCMPUGT) : lt ? (ltMem ? KCMPLT : KCMPGT)
                                                      : KCMPEQ;
      MInst k = mP(op);
      k.nu = 2;
      k.r[0] = reg(ld == a ? b : a);
      k.aux = X_MEM | (lg << X_LANE) | (kr << X_KREG);
      addrMode(ld->args[0], k, 1, 16);
      put(k);
      return lg;
    }
    MInst k = mP(ltu ? KCMPULT : lt ? KCMPGT
                                    : KCMPEQ);
    k.nu = 2;
    k.r[0] = reg(lt ? b : a);
    k.r[1] = reg(lt ? a : b);
    k.imm = lg;
    k.aux = kr << X_KREG;
    put(k);
    return lg;
  }

  // narrower integers in lanes (VC_WIDEN) through 128-bit operations, VEX.128
  // with AVX, EVEX.128 with AVX-512: d = a op b, d = a shifted
  u32 x128() const { return evex() ? X_EVEX | X_V128 : vex() ? X_VEX | X_V128
                                                             : 0u; }
  RIVR_NOINLINE u32 xop(u16 op, u32 a, u32 b, i64 imm = 0, bool full = false) {
    u32 d = newV(RC_VEC);
    if (vex()) {
      MInst& m = putRR(op, d, a);
      m.nu = 2;
      m.r[2] = b;
      m.imm = imm;
      m.aux = full ? (u32)X_VEX : x128();
      return d;
    }
    putRR(MOVDQA, d, a);
    MInst& m = put2(op, d, b == a ? d : b);
    m.imm = imm;
    return d;
  }
  RIVR_NOINLINE u32 xshift(u16 op, u32 a, i64 n, bool full = false) {
    u32 d = newV(RC_VEC);
    if (vex()) {
      MInst& m = putI(op, d, a, n);
      m.aux = full ? (u32)X_VEX : x128();
      return d;
    }
    putRR(MOVDQA, d, a);
    put2i(op, d, n);
    return d;
  }
  RIVR_NOINLINE u32 xsxt(u32 v, u32 L, u32 s, bool full = false) {
    u32 sh = (8u << L) - (8u << s);
    return xshift(L == 1 ? PSRAW : PSRAD, xshift(L == 1 ? PSLLW : PSLLD, v, sh, full), sh, full);
  }
  RIVR_NOINLINE static bool knownByte(Inst* v) {
    if (v->op == ::Op::ShrL && isC(v->args[1])) {
      u32 bits = 8u * laneBytes(v->ty);
      return v->args[1]->imm >= (i64)(bits - 8) && v->args[1]->imm < (i64)bits;
    }
    if (v->op == ::Op::And) {
      for (u32 k = 0; k < 2; k++) {
        Inst* y = v->args[k];
        if (y->op == ::Op::VSplat && isC(y->args[0]) && (u64)y->args[0]->imm <= 0xff)
          return true;
      }
    }
    return false;
  }
  static u32 lgBytes(u32 b) { return b == 1 ? 0 : b == 2 ? 1
                                              : b == 4   ? 2
                                                         : 3; }
  // Scan forward in i->bb for an adjacent vector load/store pair at disp +/- step.
  // kind: 0 = extLoad, 1 = truncStore, 2 = blockLoad
  RIVR_NOINLINE Inst* findMemPair(Inst* i, const Addr& ai, i64 step, u8 kind, u32 lanes, bool& rev) {
    for (u32 p = at[i->id] + 1; p < i->bb->insts.n; p++) {
      Inst* w = i->bb->insts[p];
      if (w->dead || w->op == ::Op::DbgValue)
        continue;
      bool ok = false;
      if (!w->vol && !blkDone[w->id]) {
        if (kind == 0)
          ok = w->op == ::Op::VLoad && w->aux != 4 && w->size == i->size && w->ty == i->ty && w->sign == i->sign &&
               isC(w->args[1]) && (u64)w->args[1]->imm == lanes;
        else if (kind == 1)
          ok = w->op == ::Op::VStore && w->aux != 4 && w->size == i->size && w->args[1]->ty == i->args[1]->ty &&
               isC(w->args[2]) && (u64)w->args[2]->imm == lanes &&
               (w->args[1]->bb != i->bb || at[w->args[1]->id] < at[i->id]);
        else
          ok = w->op == ::Op::VLoad && w->aux == 4 && w->imm == 32;
      }
      if (ok) {
        Addr aw = address(w->args[0], 16);
        if (aw.base == ai.base && aw.slot == ai.slot && aw.index == ai.index && aw.shift == ai.shift &&
            (aw.disp == ai.disp + step || aw.disp == ai.disp - step)) {
          rev = aw.disp < ai.disp;
          return w;
        }
      }
      if ((kind == 1 && (w->op == ::Op::Load || w->op == ::Op::LoadTrap || w->op == ::Op::VLoad)) || w->op == ::Op::Store ||
          w->op == ::Op::StoreTrap || w->op == ::Op::VStore || isMemEffect(w->op) || w->vol)
        break;
    }
    return nullptr;
  }
  // the four words of each load stay packed for the pairs of the VDotB d
  bool rawPair(Inst* d) {
    return d->op == ::Op::VDotB && d->ty == IT_V32 && d->args.n == 3 && rawWords(d->args[0]) && rawWords(d->args[1]);
  }
  bool rawWords(Inst* x) {
    return !avx() && !evex() && !mmx() && x->op == ::Op::VLoad && x->size == 2 && !x->vol && x->aux != 4 && realUsers(x) == 1 &&
           isC(x->args[1]) && x->args[1]->imm == 4;
  }
  // pmovzx/pmovsx (SSE4.1 on), or the low bytes unpacked with zeros, or
  // with themselves and shifted back arithmetically (pcmpgtd's signs for
  // quads)
  RIVR_NOINLINE void extLoad(Inst* i, Inst* a, bool part) {
    if (blkDone[i->id])
      return;
    if (realUsers(i) == 1 && rawPair(realUser(i))) {
      vm(putAddrLd(LDF, v(i), a, 8, 1 | X_FLT));
      return;
    }
    u32 L = lane, s = lgBytes(i->size), d = v(i);
    // SSE2 lacks pmovzxbw; pair two 8-byte loads into one 16-byte movdqu + punpcklbw/hbw.
    // AVX2/AVX-512 have single-uop vpmovzx/sx reg, mem, so splitting into load + extract + 2x pmovx
    // adds permute-pipe pressure and regresses stencil loops (blur/sobel).
    bool pairOk = !avx() && !evex() && !mmx() && !part && !i->vol && L == 1 && s == 0 && !i->sign;
    if (pairOk && isC(i->args[1]) && (u64)i->args[1]->imm == 8) {
      Addr ai = address(a, 16);
      bool rev = false;
      Inst* pair = findMemPair(i, ai, 8, 0, 8, rev);
      if (pair) {
        Addr base = ai;
        if (rev)
          base.disp -= 8;
        if (dispOk(base.disp)) {
          blkDone[pair->id] = 1;
          u32 raw = newV(RC_VEC);
          MInst ld = mLd(MOVDQU_LD, raw, 0, 0);
          ld.aux = x128();
          setAddr(base, ld, 1);
          put(ld);
          u32 d0 = v(rev ? pair : i), d1 = v(rev ? i : pair);
          u32 z = vconst(VZERO);
          vbin(PUNPCKLBW, d0, raw, z);
          vbin(PUNPCKHBW, d1, raw, z);
          return;
        }
      }
    }
    if (sse41() || evex()) {
      MInst& m = putAddrLd(PMOVX, d, a, 16);
      vm(m);
      m.msize = (u8)((i->sign ? 0x20 : 0x30) + (s == 0 ? L - 1 : s == 1 ? L + 1
                                                                        : 5));
      if (part)
        m.aux |= X_MASK;
      return;
    }
    u32 bytes = 16u >> (L - s);
    if (bytes == 2) {
      u32 g = newV();
      putAddrLd(LD16U, g, a, 2);
      putRR(MOVQ_XG, d, g);
    } else
      putAddrLd(LDF, d, a, bytes, (bytes == 8) | X_FLT);
    static const u16 unp[] = {PUNPCKLBW, PUNPCKLWD, PUNPCKLDQ};
    if (!i->sign) {
      u32 z = vconst(VZERO);
      for (u32 w = s; w < L; w++)
        put2(unp[w], d, z);
      return;
    }
    u32 top = L < 2 ? L : 2;
    for (u32 w = s; w < top; w++)
      put2(unp[w], d, d);
    if (top > s)
      put2i(top == 1 ? PSRAW : PSRAD, d, (8u << top) - (8u << s));
    if (L == 3) {
      u32 z = vconst(VZERO);
      put2(PCMPGTD, z, d);
      put2(PUNPCKLDQ, d, z);
    }
  }
  // AVX-512 vpmov; else quads to their low dwords, lanes sign-extended
  // from their low bits and packed with signed saturation (exact then),
  // both halves of AVX2's 256 bits, stored as 2 to 16 bytes
  RIVR_NOINLINE void truncStore(Inst* i, Inst* a, Inst* b, bool part) {
    if (blkDone[i->id])
      return;
    u32 L0 = lane, L = lane, s = lgBytes(i->size);
    if (evex()) {
      Inst* src = b;
      if (b->op == ::Op::UMin && b->bb == i->bb && realUsers(b) == 1) {
        u64 lim = (1ull << (8u << s)) - 1;
        u64 lmask = lowMask(8u << L);
        for (u32 k = 2; k--;) {
          Inst* y = b->args[k];
          if (y->op == ::Op::VSplat && isC(y->args[0]) && ((u64)y->args[0]->imm & lmask) == lim) {
            src = b->args[1 - k];
            break;
          }
        }
      }
      u8 base = src != b ? 0x10 : 0x30;
      MInst& m = putAddrSt(VPMOVT, a, reg(src), 16, X_EVEX | (part ? (u32)X_MASK : 0u));
      m.msize = (u8)(base + (s == 0 ? L - 1 : s == 1 ? L + 1
                                                     : 5));
      return;
    }
    u32 x = reg(b);
    bool packFast = (i->sign && (s == 0 || sse41())) || (s == 0 && knownByte(b));
    bool avxPair = avx() && !evex() && ((L == 1 && s == 0) || (L == 2 && s == 1));
    bool ssePair = !avx() && !evex() && !mmx() && L == 1 && s == 0;
    u32 pairLanes = avxPair ? (32u >> L) : 8u;
    i64 pairBytes = avxPair ? 16 : 8;
    if ((ssePair || avxPair) && !part && !i->vol &&
        isC(i->args[2]) && i->args[2]->imm == pairLanes) {
      Addr ai = address(a, 16);
      bool rev = false;
      Inst* pair = findMemPair(i, ai, pairBytes, 1, pairLanes, rev);
      if (pair && pair->sign == i->sign) {
        Addr base = ai;
        if (rev)
          base.disp -= pairBytes;
        if (dispOk(base.disp)) {
          blkDone[pair->id] = 1;
          Inst *loI = rev ? pair : i, *hiI = rev ? i : pair;
          Inst *loB = loI->args[1], *hiB = hiI->args[1];
          u32 lo = reg(loB), hi = reg(hiB);
          bool fast = (loI->sign || (s == 0 && knownByte(loB))) && (hiI->sign || (s == 0 && knownByte(hiB)));
          if (!fast) {
            lo = loI->noOvf ? lo : xsxt(lo, L, s, avxPair);
            hi = hiI->noOvf ? hi : xsxt(hi, L, s, avxPair);
          }
          u16 packOp = fast ? (s == 0 ? PACKUSWB : PACKUSDW) : (s == 0 ? PACKSSWB : PACKSSDW);
          lo = xop(packOp, lo, hi, 0, avxPair);
          if (avxPair)
            lo = vextract(VPERMQ, lo, 0xD8, X_VEX);
          MInst st = mSt(MOVDQU_ST, 0, lo, 0);
          st.aux = avxPair ? (u32)X_VEX : x128();
          setAddr(base, st, 0);
          put(st);
          return;
        }
      }
    }
    bool preShift = avx() && L < 3 && L > s && !packFast && !i->noOvf;
    if (preShift)
      x = xsxt(x, L, s, true);
    u32 lo = x, hi = avx() ? vextract(VEXTRACTI128, x, 0, X_VEX) : 0;
    if (L == 3) {
      lo = hi ? xop(SHUFPS, lo, hi, 0x88) : vextract(PSHUFD, lo, 0x08, x128());
      hi = 0;
      L = 2;
    }
    if (L > s) {
      if (!packFast && !preShift && !i->noOvf) {
        lo = xsxt(lo, L, s);
        if (hi)
          hi = xsxt(hi, L, s);
      }
      if (L == 2) {
        lo = xop(packFast && s == 1 ? PACKUSDW : PACKSSDW, lo, hi ? hi : lo);
        hi = 0;
      }
      if (s == 0)
        lo = xop(packFast ? PACKUSWB : PACKSSWB, lo, hi ? hi : lo);
    }
    u32 bytes = ((avx() ? 32u : 16u) >> L0) << s;
    if (bytes == 16)
      putAddrSt(MOVDQU_ST, a, lo, 16, x128());
    else if (bytes == 8)
      putAddrSt(MOVQ_ST, a, lo, 8);
    else if (bytes >= 4)
      putAddrSt(STF, a, lo, bytes);
    else {
      u32 g = newV();
      putRR(MOVQ_XF, g, lo).imm = 1;
      putAddrSt(ST16, a, g, 2);
    }
  }

  // a permute control loaded from a global, read by the permutes from memory
  bool ctlMem(Inst* c) const {
    return !evex() && !pcb && c->op == ::Op::VLoad && c->aux == 2 && c->args[0]->op == ::Op::Global &&
           !M.globals[(u32)c->args[0]->imm].tls && !globalViaGot((u32)c->args[0]->imm);
  }
  RIVR_NOINLINE static bool onlyCtl(Inst* c) {
    for (Inst* u : c->users)
      if (u->op != ::Op::DbgValue && (u->op != ::Op::VPerm || u->args[0] == c || (u->args.n > 2 && u->args[2] == c)))
        return false;
    return true;
  }
  // VLoad aux 4: the 128-bit block j from addr + j * imm, AVX2 and AVX-512
  // the first broadcast, the others inserted; AVX-512: a contiguous pair of stride-32
  // loads (at base and base + 16) becomes two full-width loads and shuffles
  u32 blocks() const { return evex() ? 4 : avx() ? 2
                                                 : 1; }
  RIVR_NOINLINE void blockLoad(Inst* i, Inst* a) {
    if (blkDone[i->id])
      return;
    if (evex() && i->imm == 32 && !i->vol) {
      Addr ai = address(a, 16);
      bool rev = false;
      Inst* pair = findMemPair(i, ai, 16, 2, 0, rev);
      if (pair) {
        Addr base = ai;
        if (rev)
          base.disp -= 16;
        if (dispOk(base.disp) && dispOk(base.disp + 64)) {
          blkDone[pair->id] = 1;
          u32 v0 = newV(RC_VEC), v1 = newV(RC_VEC);
          MInst l0 = mLd(MOVDQU_LD, v0, 0, 0), l1 = mLd(MOVDQU_LD, v1, 0, 0);
          vm(l0);
          vm(l1);
          setAddr(base, l0, 1);
          setAddr(base, l1, 1);
          l1.imm += 64;
          put(l0);
          put(l1);
          u32 d0 = v(rev ? pair : i), d1 = v(rev ? i : pair);
          auto sh = [&](u32 d, i64 imm) {
            MInst& s = putRR(VSHUFI32X4, d, v0);
            s.nu = 2;
            s.r[2] = v1;
            s.imm = imm;
            s.aux = X_EVEX;
          };
          sh(d0, 0x88);
          sh(d1, 0xDD);
          return;
        }
      }
    }
    vm(putAddrLd(blocks() > 1 ? VBCASTI128 : MOVDQU_LD, v(i), a, 16));
    for (u32 j = 1; j < blocks(); j++) {
      MInst n = mP(VINSERTI128);
      vm(n);
      n.nd = 1;
      n.nu = 2;
      n.r[0] = n.r[1] = v(i);
      addrMode(a, n, 2, 16);
      n.msize = 16;
      n.imm += (i64)j * i->imm;
      n.aux |= j << X_BLK;
      put(n);
    }
  }
  // VStore aux 4: whole blocks stored or extracted to memory; the first
  // size bytes of each block (SSE, AVX2) by pieces of 8, 4, 2 and 1 bytes
  RIVR_NOINLINE void blockStore(Inst* i, Inst* a, Inst* b) {
    u32 x = reg(b), s = i->size;
    for (u32 j = 0; j < blocks(); j++) {
      if (s == 16) {
        MInst& m = putAddrSt(blocks() > 1 ? VEXTRACTM : MOVDQU_ST, a, x, 16);
        vm(m);
        m.imm += (i64)j * i->imm;
        m.aux |= j << X_BLK;
        continue;
      }
      u32 t = j ? vextract(VEXTRACTI128, x, 0, X_VEX) : x;
      for (u32 o = 0; o < s;) {
        u32 n = s - o >= 8 ? 8 : s - o >= 4 ? 4
                             : s - o >= 2   ? 2
                                            : 1,
            d = o / 4;
        u32 u = d ? newV(RC_VEC) : t;
        if (d) {
          MInst& p = putI(PSHUFD, u, t, d | (d < 3 ? d + 1 : d) << 2);
          p.aux = x128();
        }
        MInst m;
        if (n >= 4) {
          setS(m, STF, 0, u, 0);
          m.aux = n == 8;
        } else {
          u32 g = newV();
          MInst& mv = putRR(MOVQ_XF, g, u);
          mv.imm = 1;
          if (o % 4)
            put2i(SHRI, g, 8 * (o % 4));
          setS(m, n == 2 ? ST16 : ST8, 0, g, 0);
        }
        addrMode(a, m, 0, n);
        m.imm += (i64)j * i->imm + o;
        put(m);
        o += n;
      }
    }
  }

  RIVR_NOINLINE void vpmovm2(u32 dst, u32 kr, u32 lg) {
    MInst& m = putP(VPMOVM2);
    m.nd = 1;
    m.r[0] = dst;
    m.imm = lg;
    m.aux = kr << X_KREG;
  }
  RIVR_NOINLINE void v128add(u16 add, u32 d, u32 x, u32 y) {
    if (evex())
      vshuf2(add, d, x, y, 0, vaux() | X_V128);
    else
      vshuf2(add, d, x, y, 0, x128());
  }
  RIVR_NOINLINE u32 vfold128(u16 add, u32 cur, bool fl) {
    if (evex()) {
      u32 s1 = newV(RC_VEC), s2 = newV(RC_VEC);
      u32 hi256 = vextract(VEXTRACTI64X4, cur, 1, X_EVEX);
      vshuf2(add, s1, cur, hi256, 0, vaux() | X_V256);
      u32 hi128 = vextract(VEXTRACTI128, s1, 1, X_EVEX | X_V256 | (fl ? (u32)X_FLT : 0u));
      v128add(add, s2, s1, hi128);
      return s2;
    }
    if (avx() || (avx1() && fl)) {
      u32 s1 = newV(RC_VEC);
      v128add(add, s1, cur, vextract(VEXTRACTI128, cur, 0, X_VEX | (fl ? (u32)X_FLT : 0u)));
      return s1;
    }
    return cur;
  }
  RIVR_NOINLINE void vmem(Inst* i, Inst* a, Inst* b, u8 t, bool fl) {
    bool st = i->op == ::Op::VStore;
    Inst* cnt = i->args[st ? 2 : 1];
    bool part = !isC(cnt);
    if (fl && t == IT_VF32 && i->size == 2) {
      u32 aux = (vaux() & ~(u32)X_W) | (part ? (u32)X_MASK : 0u);
      MInst& m = st ? putAddrSt(VCVTPS2PH, a, reg(b), 16, aux) : putAddrLd(VCVTPH2PS, v(i), a, 16, aux);
      m.msize = 2;
      return;
    }
    // f32 elements of f64 lanes: cvtps2pd from half a vector of memory,
    // cvtpd2ps and a store of its low half (8 bytes; 16 of ymm, 32 of zmm lanes)
    if (fl && t == IT_VF64 && i->size == 4) {
      u32 n = (!part ? (u32)cnt->imm * 4u : M.vec.width(t) / 2);
      u32 wflag = evex() ? (n == 8 ? (u32)X_V128 : n == 16 ? (u32)X_V256
                                                           : 0u)
                         : (vex() && n == 8 ? (u32)X_V128 : 0u);
      if (!st) {
        MInst& m = vm(putAddrLd(CVTPS2PD, v(i), a, n));
        m.aux = (m.aux & ~(u32)(X_W | X_V128 | X_V256)) | wflag | (part ? (u32)X_MASK : 0u);
        m.msize = 4;
        return;
      }
      u32 c = newV(RC_VEC);
      MInst& cv = vm(putRR(CVTPD2PS, c, reg(b)));
      cv.aux = (cv.aux & ~(u32)(X_V128 | X_V256)) | wflag | opSize(i);
      if (n == 8)
        putAddrSt(MOVQ_ST, a, c, 8);
      else if (n == 16)
        putAddrSt(MOVDQU_ST, a, c, 16, (evex() ? (u32)X_EVEX : (u32)X_VEX) | X_V128 | X_FLT | (2u << X_LANE));
      else
        putAddrSt(MOVDQU_ST, a, c, 32, X_EVEX | X_V256 | X_FLT | (2u << X_LANE) | (part ? (u32)X_MASK : 0u));
      return;
    }
    if (i->aux == 5) {
      // 2x64-bit strided quad load/store: args = {ptr, pitch} (load) or {ptr, val, pitch} (store).
      // Keeps 2x2 quads 100% in XMM registers with zero stack spills.
      u32 rPtr = reg(a);
      u32 rPitch = reg(i->args[st ? 2 : 1]);
      u32 rPtr1 = newV();
      putMov(rPtr1, rPtr);
      put2(ADD, rPtr1, rPitch);
      if (!st) {
        u32 lo = newV(RC_VEC), hi = newV(RC_VEC);
        putLd(LDF, lo, rPtr, 0).aux = fprec(IT_F64);
        putLd(LDF, hi, rPtr1, 0).aux = fprec(IT_F64);
        vshuf2(SHUFPS, v(i), lo, hi, 0x44, x128());
      } else {
        u32 rv = reg(b), hi = newV(RC_VEC);
        putSt(MOVQ_ST, rPtr, rv, 0);
        MInst& sw = putI(PSHUFD, hi, rv, 0x4e);
        sw.aux = x128();
        putSt(MOVQ_ST, rPtr1, hi, 0);
      }
      return;
    }
    if (i->aux == 4) {
      if (st)
        blockStore(i, a, b);
      else
        blockLoad(i, a);
      return;
    }
    if (!st && ctlMem(i) && onlyCtl(i))
      return;
    if (i->size < laneBytes(t)) {
      if (st)
        truncStore(i, a, b, part);
      else
        extLoad(i, a, part);
      return;
    }
    u64 subBytes = !part ? (u64)cnt->imm * laneBytes(t) : 0;
    // MMX's 8 bytes: the low half
    if (subBytes == 8 && !mmx()) {
      const u32 r = st ? reg(b) : v(i);
      if (evex())
        mf.restrict(r, 1);
      st ? (void)putAddrSt(MOVQ_ST, a, r, 8) : (void)putAddrLd(LDF, r, a, 8, X_FLT | fprec(IT_F64));
      return;
    }
    bool sub128 = subBytes == 16 && M.vec.width(t) > 16;
    bool sub256 = subBytes == 32 && evex();
    u32 al = (i->aux & 2 && !part && !evex() && !v256() && !mmx() ? (u32)X_ALIGN : 0u) |
             (fl && !mmx() ? (u32)X_FLT : 0u);
    // AVX1 without AVX2 (Sandy/Ivy Bridge): 128-bit load/store paths stall on
    // unaligned 256-bit cache-line splits; emit two 128-bit ops instead
    if (avx1() && fl && !part && !sub128 && !(i->aux & 2)) {
      Addr ad = address(a, 16);
      if (fits32(ad.disp + 16)) {
        u32 loAux = X_VEX | X_V128 | X_FLT | (lane << X_LANE);
        if (st) {
          MInst m0 = mSt(MOVDQU_ST, 0, reg(b), 0);
          setAddr(ad, m0, 0);
          m0.aux |= loAux;
          MInst m1 = m0;
          m1.op = VEXTRACTM;
          m1.aux = (m0.aux & ~(u32)(X_V128 | (3u << X_LANE))) | (1u << X_BLK);
          m1.imm += 16;
          put(m0);
          put(m1);
        } else {
          u32 d = v(i), lo = newV(RC_VEC);
          MInst m0 = mLd(MOVDQU_LD, lo, 0, 0);
          setAddr(ad, m0, 1);
          m0.aux |= loAux;
          put(m0);
          MInst n = mP(VINSERTI128);
          n.nd = 1;
          n.nu = 2;
          n.r[0] = d;
          n.r[1] = lo;
          setAddr(ad, n, 2);
          n.msize = 16;
          n.imm += 16;
          n.aux |= X_VEX | X_FLT | (1u << X_BLK);
          put(n);
        }
        return;
      }
    }
    MInst& m = st ? putAddrSt(MOVDQU_ST, a, reg(b), 16) : putAddrLd(MOVDQU_LD, v(i), a, 16);
    vm(m);
    m.aux |= al;
    if (sub128)
      m.aux = x128() | (lane << X_LANE) | (fl ? (u32)X_FLT : 0u);
    else if (sub256)
      m.aux = X_EVEX | X_V256 | (lane << X_LANE) | (fl ? (u32)X_FLT : 0u);
    if (part)
      m.aux |= X_MASK;
  }
  RIVR_NOINLINE void vsplat(Inst* i, Inst* a, u32 k, bool fl, bool f64, bool f16 = false) {
    if (countOnly(i))
      return;
    if (a->op == ::Op::Const && splatZero(i)) {
      vm(putU(VZERO, v(i), 0)).aux |= opSize(i);
      return;
    }
    if (sse2Legacy() && a->op == ::Op::Const) {
      if (onlySplatFold(i))
        return;
      u32 sym = splatPool(i);
      MInst& m = putLd(MOVDQU_LD, v(i), pcb, 0);
      vm(m);
      m.aux |= X_ALIGN | X_POOL;
      m.sym = sym;
      if (pcb)
        m.flags = MF_PCREL;
      else {
        m.nu = 0;
        m.flags = MF_DATA;
      }
      return;
    }
    if (fl && mmx() && a->op == ::Op::Const) {
      if (unusedOne(i))
        return;
      if (!(u32)a->imm) {
        vm(putU(VZERO, v(i), 0));
        return;
      }
      u32 g = newV();
      putU(MOVRI, g, (i64)(u32)a->imm);
      putVmRR(MOVQ_XG, v(i), g);
      putVm2(PUNPCKLDQ, v(i), v(i));
      return;
    }
    if (splatted(a)) {
      putI(PSHUFD, v(i), reg(a->args[0]), 0x55 * a->imm);
      return;
    }
    // vbroadcastss, vbroadcastsd and vmovddup for two lanes
    if (memLoad(a)) {
      MInst& m = putMemLoad(VSPLATL, v(i), a, evex() ? X_EVEX | (f64 ? X_W : 0u) : (u32)X_VEX);
      m.aux |= opSize(i);
      m.msize = !f64 ? 0x18 : m.aux & X_V128 ? 0x12
                                             : 0x19;
      return;
    }
    u32 x = reg(a);
    // vbroadcastsd has no form of 16 bytes
    if ((avx() || evex()) && fl && opSize(i) == X_V128) {
      putI(PSHUFD, v(i), x, f64 ? 0x44 : 0).aux = x128();
      return;
    }
    if (evex() && !fl) {
      putVmRR(VPBROADCASTG, v(i), x);
      return;
    }
    if (avx() || evex()) {
      u32 s = x;
      if (!fl) {
        s = newV(RC_VEC);
        MInst& m = putRR(MOVQ_XG, s, x);
        m.aux = k == 3 ? (u32)X_W : 0u;
      }
      putVmRRi(VPBROADCAST, v(i), s, fl ? (f16 ? 2 : f64 ? 17
                                                         : 16)
                                        : 1 << k)
          .aux |= opSize(i);
      return;
    }
    if (fl && !mmx() && m32 && x87(x)) {
      u32 s = newV(RC_VEC), ts = tmpSlot();
      putSlotSt(XST, x, ts, 0, f64 ? XK_F64 : XK_F32);
      putSlotLd(LDF, s, ts, 0, f64);
      x = s;
    }
    if (avx1() && fl) {
      u32 t = newV(RC_VEC);
      vshuf2(SHUFPS, t, x, x, f64 ? 0x44 : 0, X_VEX | X_V128);
      vshuf2(VPERM2I128, v(i), t, t, 0, X_VEX | X_FLT);
      return;
    }
    if (fl && !mmx()) {
      putI(PSHUFD, v(i), x, f64 ? 0x44 : 0);
      return;
    }
    if (fl && m32 && x87(x)) {
      u32 g = newV(), ts = tmpSlot();
      putSlotSt(XST, x, ts, 0, XK_F32);
      putSlotLd(LD32U, g, ts);
      x = g;
    } else if (fl) {
      u32 g = newV();
      putRR(MOVQ_XF, g, x);
      x = g;
    }
    putVmRR(MOVQ_XG, v(i), x).aux |= k == 3 ? (u32)X_W : 0u;
    if (mmx()) {
      if (k == 0)
        putVm2(PUNPCKLBW, v(i), v(i));
      if (k <= 1 && m32)
        putVm2(PUNPCKLWD, v(i), v(i));
      if (k <= 1 && !m32)
        putVmRRi(PSHUFD, v(i), v(i), 0);
      else if (k <= 2 || fl)
        putVm2(PUNPCKLDQ, v(i), v(i));
      return;
    }
    if (k == 0 && ssse3()) {
      putVm2(PSHUFB, v(i), vconst(VZERO));
      return;
    }
    if (k == 0)
      put2(PUNPCKLBW, v(i), v(i));
    if (k <= 1)
      put2(PUNPCKLWD, v(i), v(i));
    if (k <= 2)
      putI(PSHUFD, v(i), v(i), 0);
    else
      put2(PUNPCKLQDQ, v(i), v(i));
  }
  RIVR_NOINLINE void vcmp(Inst* i, Inst* a, Inst* b, u32 k, bool fl, bool f64, bool f16 = false) {
    if (i->op == ::Op::FEq || i->op == ::Op::FLt || i->op == ::Op::FLe) {
      u32 cc = i->op == ::Op::FEq ? 0 : i->op == ::Op::FLt ? 1
                                                           : 2;
      u32 ra = reg(a), rb = reg(b);
      if (evex()) {
        u32 kr = kreg++ & 3;
        MInst& km = putP(KCMPF);
        km.nu = 2;
        km.r[0] = ra;
        km.r[1] = rb;
        km.imm = cc;
        km.aux = (f64 ? (u32)X_W : f16 ? (1u << X_LANE)
                                       : 0u) |
                 (kr << X_KREG);
        vpmovm2(v(i), kr, f16 ? 1 : f64 ? 3
                                        : 2);
        return;
      }
      vshuf2(f64 ? CMPPD : CMPPS, v(i), ra, rb, cc, vaux());
      return;
    }
    if (fusedEq(i) || (!mmx() && isSignZero(i) && vAllOnly(i)))
      return;
    if (evex() && !fl) {
      u32 kr = kreg++ & 3;
      u32 _h0 = kcompare(i, kr);
      vpmovm2(v(i), kr, _h0);
      return;
    }
    if (i->op == ::Op::LtU)
      fatal("internal: x86 unsigned vector compare without AVX-512");
    if (i->op == ::Op::LtS) {
      static const u16 gt[] = {PCMPGTB, PCMPGTW, PCMPGTD, PCMPGTQ};
      u32 rb = reg(b), ra = reg(a);
      vbin(gt[k], v(i), rb, ra);
      return;
    }
    static const u16 eq[] = {PCMPEQB, PCMPEQW, PCMPEQD, PCMPEQQ};
    if (fl || (k == 3 && mmx()))
      fatal("internal: x86 vector compare of this lane type");
    u32 ra = reg(a), rb = reg(b);
    if (k < 3 || sse41()) {
      vbin(eq[k], v(i), ra, rb);
      return;
    }
    u32 e = newV(RC_VEC), s = newV(RC_VEC);
    vbin(PCMPEQD, e, ra, rb);
    putVmRRi(PSHUFD, s, e, 0xb1);
    vbin(PAND, v(i), e, s);
  }
  RIVR_NOINLINE void vfirst(Inst* i, Inst* a) {
    // A folded VAll on the incoming edge already extracted the byte sign bits.
    if ((!evex() || i->imm == 32) && !mmx() && isSignZero(a) && i->bb->preds.n == 1) {
      Inst* t = i->bb->preds[0]->term();
      Inst* c = t->op == ::Op::CondBr ? t->args[0] : nullptr;
      if (c && c->op == ::Op::VAll && c->args[0] == a && c->imm == i->imm && folded[c->id] == F_COND) {
        putRR(BSF, v(i), v(c));
        return;
      }
    }
    u32 g = newV(), lb = laneBytes(a->ty);
    bool nx = a->op == ::Op::Not;
    Inst* y = nx ? a->args[0] : a;
    bool sz = !mmx() && !nx && isSignZero(y);
    if (sz) {
      y = y->args[1];
    } else if (fusedEq(y)) {
      kcompare(y);
      MInst& m = putP(KMOVQG);
      m.nd = 1;
      m.r[0] = g;
      if (!nx)
        putRR(NOT, g, g);
      putRR(BSF, v(i), g);
      return;
    } else if (avx1() && vfl) {
      MInst& pm = putRR(PMOVMSKB, g, reg(y));
      pm.aux = vaux() | (lane << X_LANE);
      if (!nx) {
        MInst& n = putRR(NOT, g, g);
        n.aux = 1;
      }
      putRR(BSF, v(i), g);
      return;
    }
    if (evex()) {
      u32 _h0 = reg(y);
      MInst& km = putP(VPMOVB2M);
      km.nu = 1;
      km.r[0] = _h0;
      MInst& m = putP(KMOVQG);
      m.nd = 1;
      m.r[0] = g;
    } else {
      putVmRR(PMOVMSKB, g, reg(y));
    }
    if (!nx && !sz) {
      MInst& n = putRR(NOT, g, g);
      n.aux = evex() ? 0 : 1;
    }
    putRR(BSF, v(i), g);
    if (lb > 1)
      put2i(SHRI, v(i), lgBytes(lb));
  }
  RIVR_NOINLINE void vred(Inst* i, Inst* a, u32 k, bool fl, bool f64) {
    if ((fl && i->imm != (i64)::Op::FAdd) || (!fl && i->imm != (i64)::Op::Add))
      fatal("internal: x86 vector reduction of this lane type");
    if (!fl) {
      u32 cur = reg(a), ek = k;
      if (k == 0) {
        u32 s = newV(RC_VEC);
        vbin(PSADBW, s, cur, vconst(VZERO));
        cur = s;
        ek = 3;
      } else if (i->aux && (k == 1 || k == 2)) {
        u32 lo = newV(RC_VEC), hi = newV(RC_VEC), s = newV(RC_VEC);
        lane = ek = k + 1;
        u32 sh = k == 1 ? 16 : 32;
        vshift(k == 1 ? PSLLD : PSLLQ, lo, cur, sh);
        vshift(k == 1 ? PSRLD : PSRLQ, lo, lo, sh);
        vshift(k == 1 ? PSRLD : PSRLQ, hi, cur, sh);
        vbin(k == 1 ? PADDD : PADDQ, s, lo, hi);
        cur = s;
      }
      lane = ek;
      u16 add = ek == 1 ? PADDW : ek == 2 ? PADDD
                                          : PADDQ;
      auto shuf = [&](u32 x, i64 imm) {
        u32 t = newV(RC_VEC);
        MInst& m = putI(PSHUFD, t, x, imm);
        m.aux = x128();
        return t;
      };
      u64 rbytes = i->args.n > 1 && isC(i->args[1]) ? (u64)i->args[1]->imm * laneBytes(a->ty) : 0;
      if (rbytes == 32 && evex()) {
        u32 s1 = newV(RC_VEC);
        v128add(add, s1, cur, vextract(VEXTRACTI128, cur, 1, X_EVEX | X_V256));
        cur = s1;
      } else if (rbytes != 16) {
        cur = vfold128(add, cur, false);
      }
      u32 s = newV(RC_VEC);
      v128add(add, s, cur, shuf(cur, 0x0E));
      cur = s;
      if (ek <= 2) {
        s = newV(RC_VEC);
        v128add(add, s, cur, shuf(cur, 0x01));
        cur = s;
      }
      if (ek == 1) {
        u32 hi = newV(RC_VEC);
        if (evex() || vex()) {
          MInst& sh = putI(PSRLD, hi, cur, 16);
          sh.aux = x128();
        } else {
          vcopy(hi, cur);
          put2i(PSRLD, hi, 16);
        }
        s = newV(RC_VEC);
        v128add(add, s, cur, hi);
        cur = s;
      }
      MInst& mv = putRR(MOVQ_XF, v(i), cur);
      mv.imm = ek < 3 ? 1 : 0;
      if (evex())
        mv.aux = X_EVEX | X_V128 | (ek < 3 ? 0u : (u32)X_W);
      return;
    }
    if (unit & EXT_3DNOW) {
      if (f64)
        fatal("internal: x86 vector reduction of this lane type");
      u32 s = newV(RC_VEC), ts = tmpSlot();
      vcopy(s, reg(a));
      putVm2(PFACC, s, s);
      vm(putSlotSt(MOVDQU_ST, s, ts));
      u32 _h0 = x87(v(i)) ? (u32)XK_F32 : fprec(IT_F32);
      u32 _h1 = v(i);
      putSlotLd(x87(v(i)) ? (u16)XLD : (u16)LDF, _h1, ts, 0, _h0);
      return;
    }
    bool f16 = a->ty == IT_VF16;
    u16 add = f16 ? ADDPH : f64 ? ADDPD
                                : ADDPS;
    bool sub128 = isC(i->args[1]) && (u64)i->args[1]->imm * laneBytes(a->ty) == 16;
    u32 cur = sub128 ? reg(a) : vfold128(add, reg(a), !f16);
    u32 fshAux = x128();
    u32 out = x87(v(i)) ? newV(RC_VEC) : v(i);
    if (f16) {
      u32 s1 = newV(RC_VEC), s2 = newV(RC_VEC), sh = newV(RC_VEC);
      v128add(ADDPH, s1, cur, vshuf2(SHUFPS, newV(RC_VEC), cur, cur, 0x0E, fshAux));
      v128add(ADDPH, s2, s1, vshuf2(SHUFPS, newV(RC_VEC), s1, s1, 0x01, fshAux));
      putI(PSRLDQ, sh, s2, 2).aux = fshAux;
      v128add(ADDPH, out, s2, sh);
    } else if (f64) {
      v128add(add, out, cur, vshuf2(SHUFPS, newV(RC_VEC), cur, cur, 0x0E, fshAux));
    } else {
      u32 s1 = newV(RC_VEC);
      v128add(add, s1, cur, vshuf2(SHUFPS, newV(RC_VEC), cur, cur, 0x0E, fshAux));
      v128add(add, out, s1, vshuf2(SHUFPS, newV(RC_VEC), s1, s1, 0x01, fshAux));
    }
    if (x87(v(i))) {
      u32 ts = tmpSlot();
      putSlotSt(STF, out, ts, 0, fprec(i->ty));
      putSlotLd(XLD, v(i), ts, 0, f64 ? XK_F64 : XK_F32);
    }
  }

  RIVR_NOINLINE u32 vpoolConst(const u8* pat16) {
    u32 sz = evex() ? 64u : avx() ? 32u
                                  : 16u;
    u8 buf[64];
    for (u32 o = 0; o < sz; o += 16)
      for (u32 j = 0; j < 16; j++)
        buf[o + j] = pat16[j];
    u32 ctl = newV(RC_VEC);
    MInst& ld = vm(putLd(MOVDQU_LD, ctl, pcb, 0));
    ld.aux |= X_POOL;
    ld.sym = T->vecPoolEntry(M, buf, sz);
    if (pcb)
      ld.flags = MF_PCREL;
    else {
      ld.nu = 0;
      ld.flags = MF_DATA;
    }
    return ctl;
  }
  RIVR_NOINLINE void vpshufb(u32 d, u32 a, u32 mask) {
    if (vex() || evex()) {
      MInst& m = putR(PSHUFB, d, a, mask);
      m.aux = vaux() & ~(u32)X_W;
    } else {
      vcopy(d, a);
      putVm2(PSHUFB, d, mask);
    }
  }
  RIVR_NOINLINE void vbswap(u32 d, u32 src, u32 lb, u32 nb) {
    if (lb == 1) {
      vcopy(d, src);
      return;
    }
    u8 pat[16];
    for (u32 j = 0; j < 16; j++) {
      u32 off = j % lb, base = j - off;
      pat[j] = off < nb ? (u8)(base + (nb - 1 - off)) : (u8)0x80;
    }
    vpshufb(d, src, vpoolConst(pat));
  }
  RIVR_NOINLINE void vpopcnt(u32 d, u32 src, u32 k) {
    if (k == 0) {
      if (unit & EXT_AVX512BITALG) {
        putRR(VPOPCNTB, d, src).aux = X_EVEX;
        return;
      }
      static const u8 lut[16] = {0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4};
      static const u8 m0f[16] = {15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15};
      u32 v0f = vpoolConst(m0f), vlut = vpoolConst(lut);
      u32 lo = newV(RC_VEC), sh = newV(RC_VEC), hi = newV(RC_VEC), p0 = newV(RC_VEC), p1 = newV(RC_VEC);
      vbin(PAND, lo, src, v0f);
      putI(PSRLW, sh, src, 4).aux = X_EVEX;
      vbin(PAND, hi, sh, v0f);
      vpshufb(p0, vlut, lo);
      vpshufb(p1, vlut, hi);
      vbin(PADDB, d, p0, p1);
      return;
    }
    if (k == 1) {
      if (unit & EXT_AVX512BITALG) {
        putRR(VPOPCNTW, d, src).aux = X_EVEX | X_W;
        return;
      }
      u32 bp = newV(RC_VEC), lo = newV(RC_VEC), hi = newV(RC_VEC);
      vpopcnt(bp, src, 0);
      putI(PSRLW, hi, bp, 8).aux = X_EVEX;
      putI(PSLLW, lo, bp, 8).aux = X_EVEX;
      putI(PSRLW, lo, lo, 8).aux = X_EVEX;
      vbin(PADDW, d, lo, hi);
      return;
    }
    if (k == 2) {
      if (unit & EXT_AVX512VPOPCNTDQ) {
        putRR(VPOPCNTD, d, src).aux = X_EVEX;
        return;
      }
      u32 wp = newV(RC_VEC), lo = newV(RC_VEC), hi = newV(RC_VEC);
      putRR(VPOPCNTW, wp, src).aux = X_EVEX | X_W;
      putI(PSRLD, hi, wp, 16).aux = X_EVEX;
      putI(PSLLD, lo, wp, 16).aux = X_EVEX;
      putI(PSRLD, lo, lo, 16).aux = X_EVEX;
      vbin(PADDD, d, lo, hi);
      return;
    }
    if (unit & EXT_AVX512VPOPCNTDQ) {
      putRR(VPOPCNTQ, d, src).aux = X_EVEX | X_W;
      return;
    }
    u32 bp = newV(RC_VEC);
    putRR(VPOPCNTB, bp, src).aux = X_EVEX;
    putR(PSADBW, d, bp, vconst(VZERO)).aux = X_EVEX;
  }
  RIVR_NOINLINE void vclz(u32 d, u32 src, u32 k) {
    if (k == 3) {
      putRR(VPLZCNTQ, d, src).aux = X_EVEX | X_W;
      return;
    }
    if (k == 2) {
      putRR(VPLZCNTD, d, src).aux = X_EVEX;
      return;
    }
    if (k == 1) {
      u32 hi256 = vextract(VEXTRACTI64X4, src, 1, X_EVEX);
      u32 z0 = newV(RC_VEC), z1 = newV(RC_VEC), l0 = newV(RC_VEC), l1 = newV(RC_VEC);
      u32 n0 = newV(RC_VEC), n1 = newV(RC_VEC), comb = newV(RC_VEC);
      putRR(PMOVXR, z0, src).aux = X_EVEX;
      cb->insts.back().msize = 0x33;
      putRR(PMOVXR, z1, hi256).aux = X_EVEX;
      cb->insts.back().msize = 0x33;
      putRR(VPLZCNTD, l0, z0).aux = X_EVEX;
      putRR(VPLZCNTD, l1, z1).aux = X_EVEX;
      putRR(VPMOVDW, n0, l0).aux = X_EVEX;
      putRR(VPMOVDW, n1, l1).aux = X_EVEX;
      vshuf2(VSHUFI32X4, comb, n0, n1, 0x44, X_EVEX);
      u8 c16[16];
      for (u32 j = 0; j < 16; j += 2) {
        c16[j] = 16;
        c16[j + 1] = 0;
      }
      vbin(PSUBW, d, comb, vpoolConst(c16));
      return;
    }
    static const u8 hiLut[16] = {8, 3, 2, 2, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0};
    static const u8 loLut[16] = {8, 7, 6, 6, 5, 5, 5, 5, 4, 4, 4, 4, 4, 4, 4, 4};
    static const u8 m0f[16] = {15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15};
    u32 v0f = vpoolConst(m0f);
    u32 lo = newV(RC_VEC), sh = newV(RC_VEC), hi = newV(RC_VEC), chi = newV(RC_VEC), clo = newV(RC_VEC);
    vbin(PAND, lo, src, v0f);
    putI(PSRLW, sh, src, 4).aux = X_EVEX;
    vbin(PAND, hi, sh, v0f);
    vpshufb(chi, vpoolConst(hiLut), hi);
    vpshufb(clo, vpoolConst(loLut), lo);
    vbin(PMINUB, d, chi, clo);
  }
  RIVR_NOINLINE void vctz(u32 d, u32 src, u32 k) {
    static const u16 addOp[] = {PADDB, PADDW, PADDD, PADDQ};
    u32 xm1 = newV(RC_VEC), mask = newV(RC_VEC);
    vbin(addOp[k], xm1, src, vconst(VONES));
    vbin(PANDN, mask, src, xm1);
    vpopcnt(d, mask, k);
  }
  RIVR_NOINLINE void vbitrev(u32 d, u32 src, u32 k) {
    static const u8 revLo[16] = {0x00, 0x80, 0x40, 0xc0, 0x20, 0xa0, 0x60, 0xe0, 0x10, 0x90, 0x50, 0xd0, 0x30, 0xb0, 0x70, 0xf0};
    static const u8 revHi[16] = {0x00, 0x08, 0x04, 0x0c, 0x02, 0x0a, 0x06, 0x0e, 0x01, 0x09, 0x05, 0x0d, 0x03, 0x0b, 0x07, 0x0f};
    static const u8 m0f[16] = {15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15};
    u32 v0f = vpoolConst(m0f);
    u32 lo = newV(RC_VEC), sh = newV(RC_VEC), hi = newV(RC_VEC), rhi = newV(RC_VEC), rlo = newV(RC_VEC);
    vbin(PAND, lo, src, v0f);
    putI(PSRLW, sh, src, 4).aux = X_EVEX;
    vbin(PAND, hi, sh, v0f);
    vpshufb(rhi, vpoolConst(revLo), lo);
    vpshufb(rlo, vpoolConst(revHi), hi);
    u32 b = k == 0 ? d : newV(RC_VEC);
    vbin(POR, b, rhi, rlo);
    if (k > 0)
      vbswap(d, b, 1u << k, 1u << k);
  }
  RIVR_NOINLINE void vclmul(u32 d, u32 ra, u32 rb, bool hi) {
    u32 p0 = newV(RC_VEC), p1 = newV(RC_VEC);
    u32 ax = vaux() & ~(u32)X_W;
    if (vex() || evex()) {
      MInst& m0 = putR(PCLMULQDQ, p0, ra, rb);
      m0.aux = ax;
      m0.imm = 0x00;
      MInst& m1 = putR(PCLMULQDQ, p1, ra, rb);
      m1.aux = ax;
      m1.imm = 0x11;
    } else {
      vcopy(p0, ra);
      putVm2(PCLMULQDQ, p0, rb).imm = 0x00;
      vcopy(p1, ra);
      putVm2(PCLMULQDQ, p1, rb).imm = 0x11;
    }
    vbin(hi ? PUNPCKHQDQ : PUNPCKLQDQ, d, p0, p1);
  }

  RIVR_NOINLINE void vinst(Inst* i) {
    Inst* a = i->args.n > 0 ? i->args[0] : nullptr;
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    u8 vt = i->op == ::Op::VStore                                                                                                                                                       ? b->ty
            : i->op == ::Op::VAll || i->op == ::Op::VFirst || i->op == ::Op::VRed || i->op == ::Op::VExtract || i->op == ::Op::VMask || i->op == ::Op::VMach || i->op == ::Op::VMachMem ? a->ty
                                                                                                                                                                                        : i->ty;
    u32 k = vt == IT_V8 ? 0 : vt == IT_V16 ? 1
                          : vt == IT_V32   ? 2
                                           : 3;  // integer lane index
    bool fl = isVecFloat(vt), f64 = vt == IT_VF64, f16 = vt == IT_VF16;
    vfl = fl;
    lane = i->op == ::Op::VLen ? 0 : lgBytes(laneBytes(vt));
    if (i->op == ::Op::FDiv && i->aux == 1 && fl && !f64 && !mmx() && one(a)) {
      if (b->op == ::Op::FSqrt) {
        // Fast ~23-bit rsqrtps + 1 Newton-Raphson step: x0 * (1.5 - 0.5 * x * x0 * x0)
        u32 rx = reg(b->args[0]), x0 = newV(RC_VEC), sq = newV(RC_VEC), half = newV(RC_VEC), threeHalf = newV(RC_VEC);
        u32 sHalf = newV(RC_VEC), sThreeHalf = newV(RC_VEC), t1 = newV(RC_VEC), t2 = newV(RC_VEC), t3 = newV(RC_VEC);
        putVmRR(RSQRTPS, x0, rx);
        putPoolLoad(LDF, sHalf, 0x3f000000u, 4);
        putPoolLoad(LDF, sThreeHalf, 0x3fc00000u, 4);
        vshuf2(SHUFPS, half, sHalf, sHalf, 0, vaux());
        vshuf2(SHUFPS, threeHalf, sThreeHalf, sThreeHalf, 0, vaux());
        vbin(MULPS, sq, x0, x0);
        vbin(MULPS, t1, half, rx);
        vbin(MULPS, t2, t1, sq);
        vbin(SUBPS, t1, threeHalf, t2);
        // 0 * inf (x = 0 or inf) and -inf (denormal x) keep x0: MAXPS returns its second operand for a NaN
        vbin(MAXPS, t3, t1, half);
        vbin(MULPS, v(i), x0, t3);
        return;
      }
      // Fast ~23-bit rcpps + 1 Newton-Raphson step: x0 * (2.0 - x * x0)
      u32 rx = reg(b), x0 = newV(RC_VEC), sTwo = newV(RC_VEC), two = newV(RC_VEC), t1 = newV(RC_VEC), t2 = newV(RC_VEC);
      u32 sHalf = newV(RC_VEC), half = newV(RC_VEC), t3 = newV(RC_VEC);
      putVmRR(RCPPS, x0, rx);
      putPoolLoad(LDF, sTwo, 0x40000000u, 4);
      putPoolLoad(LDF, sHalf, 0x3f000000u, 4);
      vshuf2(SHUFPS, two, sTwo, sTwo, 0, vaux());
      vshuf2(SHUFPS, half, sHalf, sHalf, 0, vaux());
      vbin(MULPS, t1, rx, x0);
      vbin(SUBPS, t2, two, t1);
      vbin(MAXPS, t3, t2, half);  // as above: 0 * inf and -inf keep x0
      vbin(MULPS, v(i), x0, t3);
      return;
    }
    if (i->op == ::Op::Bitcast) {
      u32 _h2 = reg(a);
      vcopy(v(i), _h2);
      return;
    }
    if (i->op == ::Op::Select) {
      u32 rmk = reg(a), rtv = reg(b), rev = reg(i->args[2]);
      if (sse41() || vex()) {
        u16 bop = vt == IT_VF32 ? BLENDVPS : vt == IT_VF64 ? BLENDVPD
                                                           : PBLENDVB;
        if (vex()) {
          MInst& bm = putP(bop);
          bm.nd = 1;
          bm.nu = 3;
          bm.r[0] = v(i);
          bm.r[1] = rev;
          bm.r[2] = rtv;
          bm.r[3] = rmk;
          bm.aux = vaux();
        } else {
          vcopy(v(i), rev);
          vcopy(XMM0, rmk);
          put2(bop, v(i), rtv);
        }
      } else {
        u32 t1 = newV(RC_VEC), t2 = newV(RC_VEC);
        vbin(PAND, t1, rtv, rmk);
        vbin(PANDN, t2, rmk, rev);
        vbin(POR, v(i), t1, t2);
      }
      return;
    }
    if (i->op == ::Op::VMask) {
      if (vt == IT_V8) {
        putVmRR(PMOVMSKB, v(i), reg(a));
      } else {
        MInst& pm = putRR(PMOVMSKB, v(i), reg(a));
        pm.aux = vaux() | X_FLT | (lane << X_LANE);
      }
      return;
    }
    if (i->op == ::Op::FNe) {
      u32 ra = reg(a), rb = reg(b);
      if (evex()) {
        u32 kr = kreg++ & 3;
        MInst& km = putP(KCMPF);
        km.nu = 2;
        km.r[0] = ra;
        km.r[1] = rb;
        km.imm = 4;  // NEQ_UQ
        km.aux = (f64 ? (u32)X_W : f16 ? (1u << X_LANE)
                                       : 0u) |
                 (kr << X_KREG);
        vpmovm2(v(i), kr, f16 ? 1 : f64 ? 3
                                        : 2);
      } else {
        vshuf2(f64 ? CMPPD : CMPPS, v(i), ra, rb, 4, vaux());
      }
      return;
    }
    if (i->op == ::Op::Ne) {
      static const u16 eq[] = {PCMPEQB, PCMPEQW, PCMPEQD, PCMPEQQ};
      u32 ra = reg(a), rb = reg(b), eqR = newV(RC_VEC);
      if (k < 3 || sse41()) {
        vbin(eq[k], eqR, ra, rb);
      } else {
        u32 e = newV(RC_VEC), s = newV(RC_VEC);
        vbin(PCMPEQD, e, ra, rb);
        putVmRRi(PSHUFD, s, e, 0xb1);
        vbin(PAND, eqR, e, s);
      }
      u32 _h3 = vconst(VONES);
      vbin(PXOR, v(i), eqR, _h3);
      return;
    }
    if (i->op == ::Op::Mul && k == 2 && !mmx() && (mul16(i, a, b) || (!evex() && !sse41()))) {
      mul32(i, a, b);
      return;
    }
    if ((i->op == ::Op::MulHU || i->op == ::Op::MulHS) && k == 2) {
      mulEvenOdd(i, a, b, 0xed, i->op == ::Op::MulHS ? PMULDQ : PMULUDQ);
      return;
    }
    if (isTernlogFolded(i))
      return;
    if (Inst* tc = ternlogChildOf(i)) {
      emitTernlog(i, tc);
      return;
    }
    {
      BitMux bm;
      if (matchVecBitMux(i, bm)) {
        u16 bop = vt == IT_VF32 ? BLENDVPS : vt == IT_VF64 ? BLENDVPD
                                                           : PBLENDVB;
        u32 rev = reg(bm.ev), rtv = reg(bm.tv), rmk = reg(bm.m);
        if (vex()) {
          u32 _h0 = v(i);
          auto _h1 = vaux();
          MInst& bm = putP(bop);
          bm.nd = 1;
          bm.nu = 3;
          bm.r[0] = _h0;
          bm.r[1] = rev;
          bm.r[2] = rtv;
          bm.r[3] = rmk;
          bm.aux = _h1;
        } else {
          vcopy(v(i), rev);
          vcopy(XMM0, rmk);
          put2(bop, v(i), rtv);
        }
        return;
      }
    }
    if (evex() && !fl && (i->op == ::Op::Sub || i->op == ::Op::Add)) {
      Inst* c = i->op == ::Op::Sub ? (fusedMaskAcc(b) ? b : nullptr)
                                   : (fusedMaskAcc(a) ? a : fusedMaskAcc(b) ? b
                                                                            : nullptr);
      if (c) {
        static const u16 subOp[] = {PSUBB, PSUBW, PSUBD, PSUBQ};
        static const u16 addOp[] = {PADDB, PADDW, PADDD, PADDQ};
        u32 kr = kreg++ & 3;
        u32 ones = vconst(VONES);
        u32 racc = reg(c == a ? b : a);
        kcompare(c, kr);
        vcopy(v(i), racc);
        MInst m = mP(i->op == ::Op::Sub ? subOp[k] : addOp[k]);
        m.nd = 1;
        m.nu = 2;
        m.r[0] = v(i);
        m.r[1] = v(i);
        m.r[2] = ones;
        vm(m);
        m.aux |= X_KMASK | (kr << X_KREG);
        put(m);
        return;
      }
    }
    if (!(i->op == ::Op::And && (andNot(a) || andNot(b))) && vecForm(i))
      return;
    // roundps, roundpd: toward zero, down, up and to even (precision exception suppressed)
    if (i->op == ::Op::FRound) {
      static const u8 rc[] = {3, 1, 2, 0, 0};
      putVmRRi(i->ty == IT_VF64 ? ROUNDPD : ROUNDPS, v(i), reg(a), 8 | rc[i->imm]).aux |= opSize(i);
      return;
    }
    switch (i->op) {
    case ::Op::VLoad:
    case ::Op::VStore: vmem(i, a, b, vt, fl); break;
    // pshufb in each 128-bit block (a constant control read from memory),
    // or'ed with the third operand
    case ::Op::VPerm: {
      u32 d = i->args.n > 2 ? newV(RC_VEC) : v(i), ra = reg(a);
      MInst m = mP(PSHUFBM);
      if (ctlMem(b) && dataAddr(address(b->args[0], 16), m)) {
        if (!vex() && !evex()) {
          vcopy(d, ra);
          ra = d;
        }
        m.nd = m.nu = 1;
        m.r[0] = d;
        m.r[1] = ra;
        put(vm(m));
      } else {
        vbin(PSHUFB, d, ra, reg(b));
      }
      if (i->args.n > 2) {
        u32 _h4 = reg(i->args[2]);
        vbin(POR, v(i), d, _h4);
      }
      break;
    }
    // VAccW: psadbw sums each 8 bytes (or their absolute differences) into a quadword,
    // pmaddwd the products of pairs of halfwords into words
    case ::Op::VAccW: {
      u32 s = newV(RC_VEC);
      if (b->ty == IT_V16) {
        u32 _h5 = reg(i->args[2]);
        vbin(PMADDWD, s, reg(b), _h5);
        u32 _h6 = reg(a);
        vbin(PADDD, v(i), _h6, s);
        break;
      }
      u64 sb = b->op == ::Op::VLoad && isC(b->args[1]) ? (u64)b->args[1]->imm : 0;
      bool s128 = sb == 16 && M.vec.bytes > 16;
      bool s256 = sb == 32 && evex();
      u32 rb = reg(b), rc = i->args.n > 2 ? reg(i->args[2]) : vconst(VZERO);
      if (s128) {
        vshuf2(PSADBW, s, rb, rc, 0, x128());
        u32 _h7 = reg(a);
        v128add(PADDQ, v(i), _h7, s);
      } else if (s256) {
        vshuf2(PSADBW, s, rb, rc, 0, X_EVEX | X_V256);
        u32 _h8 = reg(a);
        vshuf2(PADDQ, v(i), _h8, s, 0, vaux() | X_V256);
      } else {
        vbin(PSADBW, s, rb, rc);
        u32 _h9 = reg(a);
        vbin(PADDQ, v(i), _h9, s);
      }
      break;
    }
    case ::Op::VDotB: {
      if (lane == 2) {
        u32 p = reg(a), c = reg(i->args[i->args.n - 1]);
        if (i->args.n > 2 && rawPair(i)) {
          u32 u = newV(RC_VEC);
          vbin(PUNPCKLWD, u, p, reg(b));
          p = u;
        } else if (i->args.n > 2) {
          u32 u = newV(RC_VEC), h = newV(RC_VEC);
          if ((a->op != ::Op::VLoad && a->op != ::Op::VUnpack) || a->sign || a->size > 2) {
            u32 t = newV(RC_VEC), z = newV(RC_VEC);
            vshift(PSLLD, t, p, 16);
            vshift(PSRLD, z, t, 16);
            p = z;
          }
          vshift(PSLLD, h, reg(b), 16);
          vbin(POR, u, p, h);
          p = u;
        }
        vbin(PMADDWD, v(i), p, c);
        break;
      }
      bool st4 = i->imm == 4;
      bool vnni = st4 && (evex() ? (unit & EXT_AVX512VNNI) : (unit & EXT_AVXVNNI));
      u32 rc = reg(i->args[st4 ? 2 : 1]);
      auto dot = [&](u32 d, u32 rv) {
        u32 u = i->aux ? rc : rv, s = i->aux ? rv : rc;
        if (vnni) {
          vm(putU(VZERO, d, 0));
          vm(putR3(VPDPBUSD, d, d, u, s));
        } else
          vbin(PMADDUBSW, d, u, s);
      };
      if (!st4) {
        u32 _h10 = reg(a);
        dot(v(i), _h10);
        break;
      }
      u32 p0 = newV(RC_VEC), p1 = newV(RC_VEC);
      dot(p0, reg(a));
      dot(p1, reg(b));
      if (evex()) {
        u32 s0 = vnni ? p0 : newV(RC_VEC), s1 = vnni ? p1 : newV(RC_VEC);
        if (!vnni) {
          u32 ones = newV(RC_VEC);
          vshift(PSRLW, ones, vconst(VONES), 15);
          vbin(PMADDWD, s0, p0, ones);
          vbin(PMADDWD, s1, p1, ones);
        }
        // Select the low word of each dword from both halves without saturation.
        u8 indices[64] = {};
        for (u32 j = 0; j < countof(indices); j += 2)
          indices[j] = (u8)j;
        u32 ctl = newV(RC_VEC);
        MInst& ld = vm(putLd(MOVDQU_LD, ctl, 0, 0));
        ld.aux |= X_POOL;
        ld.nu = 0;
        ld.flags = MF_DATA;
        ld.sym = T->vecPoolEntry(M, indices, sizeof indices);
        vcopy(v(i), s0);
        vm(putR3(VPERMT2W, v(i), v(i), ctl, s1)).aux |= X_W;
      } else if (vnni) {
        u32 mask = newV(RC_VEC), m0 = newV(RC_VEC), m1 = newV(RC_VEC);
        vshift(PSRLD, mask, vconst(VONES), 16);
        vbin(PAND, m0, p0, mask);
        vbin(PAND, m1, p1, mask);
        if (avx()) {
          u32 h = newV(RC_VEC);
          vbin(PACKUSDW, h, m0, m1);
          MInst& p = putI(VPERMQ, v(i), h, 0xD8);
          p.aux = X_VEX;
        } else {
          vbin(PACKUSDW, v(i), m0, m1);
        }
      } else if (avx()) {
        u32 h = newV(RC_VEC);
        vbin(PHADDW, h, p0, p1);
        MInst& p = putI(VPERMQ, v(i), h, 0xD8);
        p.aux = X_VEX;
      } else {
        vbin(PHADDW, v(i), p0, p1);
      }
      break;
    }
    case ::Op::VUnpack: {
      if (!evex()) {
        static const u16 unp[][2] = {{PUNPCKLBW, PUNPCKHBW}, {PUNPCKLWD, PUNPCKHWD}, {PUNPCKLDQ, PUNPCKHDQ}};
        u32 src = reg(a);
        vbin(unp[lgBytes(i->size)][i->imm], v(i), src, vconst(VZERO));
        break;
      }
      u32 s = lgBytes(i->size), part = (u32)i->imm, np = 1u << (lane - s), src = reg(a);
      if (np == 2 && part)
        src = vextract(VEXTRACTI64X4, src, 1, X_EVEX);
      else if (np == 4 && part)
        src = vextract(VEXTRACTI128, src, part, X_EVEX);
      else if (np == 8) {
        if (part >> 1)
          src = vextract(VEXTRACTI128, src, part >> 1, X_EVEX);
        if (part & 1)
          src = vextract(PSHUFD, src, 0xEE, X_EVEX | X_V128);
      }
      putVmRR(PMOVXR, v(i), src).msize = (u8)((i->sign ? 0x20 : 0x30) + (s == 0 ? lane - 1 : s == 1 ? lane + 1
                                                                                                    : 5));
      break;
    }
    case ::Op::VNarrow: {
      u32 ra = reg(a), rb = reg(b);
      if (evex()) {
        u16 op = lane == 0 ? VPMOVWB : lane == 1 ? VPMOVDW
                                                 : VPMOVQD;
        u32 n0 = newV(RC_VEC), n1 = newV(RC_VEC);
        putVmRR(op, n0, ra);
        putVmRR(op, n1, rb);
        vshuf2(VSHUFI32X4, v(i), n0, n1, 0x44, X_EVEX);
        break;
      }
      if (lane == 2) {
        vcopy(v(i), ra);
        MInst& m = put2(SHUFPS, v(i), rb);
        m.imm = 0x88;
      } else {
        bool uns = i->aux == 2 && (lane == 0 || sse41());
        if (i->aux != 1 && !uns) {
          u32 sh = 8u << lane;
          u16 sl = lane == 0 ? PSLLW : PSLLD, sr = lane == 0 ? PSRAW : PSRAD;
          ra = xshift(sr, xshift(sl, ra, sh), sh);
          rb = xshift(sr, xshift(sl, rb, sh), sh);
        }
        vcopy(v(i), ra);
        put2(uns ? (lane == 0 ? PACKUSWB : PACKUSDW) : (lane == 0 ? PACKSSWB : PACKSSDW), v(i), rb);
      }
      break;
    }
    case ::Op::VZip: {
      static const u16 halves[4][2] = {{PUNPCKLBW, PUNPCKHBW}, {PUNPCKLWD, PUNPCKHWD}, {PUNPCKLDQ, PUNPCKHDQ}, {PUNPCKLQDQ, PUNPCKHQDQ}};
      bool sel = i->imm >= 2 && lane == 2;
      u32 ra = reg(a), rb = reg(b);
      vshuf2(sel ? (u16)SHUFPS : halves[lane][i->imm & 1], v(i), ra, rb, sel ? i->imm & 1 ? 0xdd : 0x88 : 0, vaux());
      break;
    }
    case ::Op::VPack: {
      auto laneReg = [&](Inst* x) -> u32 {
        if (fl)
          return reg(x);
        u32 t = newV(RC_VEC), rx = reg(x);
        MInst& mv = putRR(MOVQ_FX, t, rx);
        if (evex())
          mv.aux = X_EVEX | X_W | X_V128;
        return t;
      };
      if (i->args.n == 4) {
        u32 r0 = laneReg(i->args[0]), r1 = laneReg(i->args[1]);
        u32 r2 = laneReg(i->args[2]), r3 = laneReg(i->args[3]);
        if (lane == 3 && (v256() || evex())) {
          u32 lo = vshuf2(PUNPCKLQDQ, newV(RC_VEC), r0, r1, 0, x128() | (evex() ? (u32)X_W : 0u));
          u32 hi = vshuf2(PUNPCKLQDQ, newV(RC_VEC), r2, r3, 0, x128() | (evex() ? (u32)X_W : 0u));
          MInst n = mP(VINSERTI128);
          n.nd = 1;
          n.nu = 2;
          n.r[0] = v(i);
          n.r[1] = lo;
          n.r[2] = hi;
          n.aux = (evex() ? (u32)(X_EVEX | X_V256) : (u32)X_VEX) | (fl ? (u32)X_FLT : 0u) | (1u << X_BLK);
          put(n);
        } else {
          u32 lo = vshuf2(PUNPCKLDQ, newV(RC_VEC), r0, r1, 0, x128());
          u32 hi = vshuf2(PUNPCKLDQ, newV(RC_VEC), r2, r3, 0, x128());
          vshuf2(PUNPCKLQDQ, v(i), lo, hi, 0, x128() | (evex() ? (u32)X_W : 0u));
        }
      } else {
        u32 ra = laneReg(a), rb = laneReg(b);
        vshuf2(PUNPCKLQDQ, v(i), ra, rb, 0, x128() | (evex() ? (u32)X_W : 0u));
      }
      break;
    }
    case ::Op::VExtract: {
      if (splatted(i))
        break;
      if (i->size == 2 && !isFloatTy(i->ty)) {
        MInst& m = putI(PEXTRW, v(i), reg(a), i->imm);
        m.aux = x128();
        break;
      }
      u32 src = reg(a), n = 16 / i->size, k = (u32)i->imm % n;
      if (i->imm >= n) {
        if (upperBlock != cb || upperOf != a) {
          upperBlock = cb;
          upperOf = a;
          upper = vextract(VEXTRACTI128, src, 1, evex() ? X_EVEX | X_V256 : X_VEX);
        }
        src = upper;
      }
      if (i->size == 2) {
        if (k)
          putI(PSRLDQ, v(i), src, 2 * k).aux = x128();
        else
          vcopy(v(i), src);
        break;
      }
      if (k) {
        u32 t = newV(RC_VEC);
        MInst& m = putI(PSHUFD, t, src, i->size == 8 ? 0x4e : 0x55 * k);
        m.aux = x128();
        src = t;
      }
      if (isFloatTy(i->ty)) {
        vcopy(v(i), src);
        break;
      }
      MInst& m = putRR(MOVQ_XF, v(i), src);
      m.imm = i->size == 4;
      if (evex())
        m.aux = X_EVEX | X_V128 | (i->size == 8 ? (u32)X_W : 0u);
      break;
    }
    case ::Op::VReverse: {
      u32 src = reg(a);
      if (avx1() && fl) {
        u32 bytes = i->size ? (u32)i->size : M.vec.width(i->ty);
        if (bytes == 32) {
          u32 d = newV(RC_VEC);
          vshuf2(SHUFPS, d, src, src, lane == 3 ? 0x4e : 0x1b, X_VEX);
          vshuf2(VPERM2I128, v(i), d, d, 0x01, X_VEX | X_FLT);
        } else {
          vshuf2(SHUFPS, v(i), src, src, lane == 3 ? 0x4e : 0x1b, X_VEX | X_V128);
        }
        break;
      }
      for (u32 l = lane; l < 2; l++) {
        u32 lo = newV(RC_VEC), hi = newV(RC_VEC);
        vshift(l ? PSLLD : PSLLW, lo, src, 8 << l);
        vshift(l ? PSRLD : PSRLW, hi, src, 8 << l);
        src = newV(RC_VEC);
        vbin(POR, src, lo, hi);
      }
      // the vector's own 16-byte blocks: a narrower one than the unit's is reversed within its bytes
      u32 nb = i->size ? i->size / 16u : blocks();
      u32 d = nb == 1 ? v(i) : newV(RC_VEC);
      MInst& p = putI(PSHUFD, d, src, lane == 3 ? 0x4e : 0x1b);
      p.aux = evex() ? (u32)X_EVEX : vaux();
      if (nb > 1)
        vshuf2(evex() ? VSHUFI32X4 : VPERM2I128, v(i), d, d, nb > 2 ? 0x1b : 0x01,
               evex() ? X_EVEX | (nb > 2 ? 0u : (u32)X_V256) : (u32)X_VEX);
      break;
    }
    case ::Op::VMachMem: mach512(i); break;
    case ::Op::VMach: {
      if (i->imm & XM_EVEX) {
        mach512(i);
        break;
      }
      u32 x = (u32)i->imm;
      if (constCount(i) && onlyCounts(i))
        break;
      if (memLoad(a)) {
        const u32 d = v(i);
        if (evex())
          mf.restrict(d, 1);
        putMemLoad(LDF, d, a, X_FLT | (x & XM_W ? 1u : 0u));
        break;
      }
      if (machShift(i)) {
        const u32 n = (u32)std::min<u64>(b->args[0]->imm, 255);
        x = 0x570 | (x & (XM_256 | 15)) | XM_GROUP | (x >> 4 & 3) << 26 | XM_IMM | n << 16;
        b = nullptr;
      }
      u32 d = v(i), ra = reg(a), rb = b ? reg(b) : 0, rc = i->args.n > 2 ? reg(i->args[2]) : 0;
      // (movq of 8 bytes from memory: they are alone)
      if (!x || ((x & 0xfff) == 0x67e && a->op == ::Op::VLoad && a->size == 8 && isC(a->args[1]) && a->args[1]->imm == 1 && !mmx())) {
        vcopy(d, ra);
        break;
      }
      // (SHA and MMX have no VEX forms: no prefix in the maps 0F38 and 0F3A)
      const bool str = (x & 0xffc) == XM_PCMPSTR, legacy = mmx() || (x & 0xb00) == 0x800;
      const bool two = !str && !(x & XM_UNARY), vexed = (x & XM_VEX) || (!legacy && (vex() || evex()));
      if (two && !vexed) {
        vcopy(d, ra);
        if (rb == ra)
          rb = d;
        ra = d;
      }
      if (str && i->args.n > 3) {
        const u32 rd = reg(i->args[3]);
        putMv(RAX, rc);
        putMv(RDX, rd);
      } else if (rc)
        vcopy(XMM0, rc);
      MInst& m = putP(str || rc ? VMACHX : isVecTy(i->ty) ? VMACH
                                                          : VMACHG);
      m.nd = !str;
      m.nu = b ? 2 : 1;
      m.r[0] = str ? ra : d;
      m.r[1] = str ? rb : ra;
      m.r[2] = str ? 0 : rb;
      m.imm = x;
      m.aux = (vexed ? x & XM_256 ? X_VEX : X_VEX | X_V128 : legacy ? (u32)X_MMX
                                                                    : 0u) |
              (x & XM_W ? (u32)X_W : 0u);
      if (evex())
        for (u32 k = 0; k <= m.nu; k++)
          if (isVreg(m.r[k]) && mf.vregClass(m.r[k]) == RC_VEC)
            mf.restrict(m.r[k], 1);
      if (str)
        x & 1 ? (void)putMv(d, RCX) : vcopy(d, XMM0);
      break;
    }
    case ::Op::VSwap: {
      MInst& m = putI(PSHUFD, v(i), reg(a), 0x4e);
      m.aux = x128();
      break;
    }
    case ::Op::VShuffle: {
      MInst& m = putI(PSHUFD, v(i), reg(a), i->imm & 0xff);
      m.aux = x128();
      break;
    }
    case ::Op::VByteShiftL:
    case ::Op::VByteShiftR: {
      u16 sop = i->op == ::Op::VByteShiftL ? PSLLDQ : PSRLDQ;
      u32 ra = reg(a), d = v(i);
      i64 cnt = i->imm & 0xff;
      if (vex() || evex()) {
        MInst& m = putI(sop, d, ra, cnt);
        m.aux = x128();
      } else {
        vcopy(d, ra);
        putI(sop, d, d, cnt);
      }
      break;
    }
    case ::Op::VInsertLane: {
      u32 sz = i->size ? (u32)i->size : laneBytes(i->ty);
      u32 laneIdx = (u32)i->imm;
      u32 ra = reg(a), rb = reg(b), d = v(i);
      bool isFlt = isFloatTy(b->ty);
      bool has41 = (unit & (EXT_SSE41 | EXT_AVX | EXT_AVX2 | EXT_AVX512)) != 0;
      auto emit3 = [&](u16 op, u32 dst, u32 s1, u32 s2, i64 imm, u32 extra) {
        if (vex() || evex()) {
          MInst& m = putR(op, dst, s1, s2);
          m.imm = imm;
          m.aux = x128() | extra;
        } else {
          vcopy(dst, s1);
          MInst& m = putR(op, dst, dst, s2);
          m.imm = imm;
          m.aux = extra;
        }
      };
      if (sz == 1)
        fatal("x86: VInsertLane with 1-byte lane is not supported");
      if (!isFlt && sz == 2) {
        emit3(PINSRW, d, ra, rb, laneIdx & 7, 0);
      } else if (!isFlt && has41 && (sz == 4 || sz == 8)) {
        emit3(PINSRD, d, ra, rb, laneIdx & (sz == 8 ? 1u : 3u), sz == 8 ? (u32)X_W : 0u);
      } else {
        u32 vb = rb;
        if (!isFlt) {
          vb = newV(RC_VEC);
          MInst& mv = putRR(MOVQ_FX, vb, rb);
          mv.imm = sz == 4 ? 1 : 0;
          if (evex())
            mv.aux = X_EVEX | X_V128 | (sz == 8 ? (u32)X_W : 0u);
        }
        if (sz == 8) {
          if ((laneIdx & 1) == 0)
            emit3(MOVSD_INS, d, ra, vb, 0, evex() ? (u32)X_W : 0u);
          else
            vshuf2(PUNPCKLQDQ, d, ra, vb, 0, x128() | (evex() ? (u32)X_W : 0u));
        } else if ((laneIdx & 3) == 0) {
          emit3(MOVSS_INS, d, ra, vb, 0, 0);
        } else if (has41 && isFlt) {
          emit3(INSERTPS, d, ra, vb, (i64)((laneIdx & 3u) << 4), 0);
        } else {
          static const u8 swapMask[4] = {0xE4, 0xE1, 0xC6, 0x27};
          u8 sm = swapMask[laneIdx & 3u];
          u32 t0 = newV(RC_VEC), t1 = newV(RC_VEC);
          putI(PSHUFD, t0, ra, sm).aux = x128();
          emit3(MOVSS_INS, t1, t0, vb, 0, 0);
          putI(PSHUFD, d, t1, sm).aux = x128();
        }
      }
      break;
    }
    case ::Op::FMA: fma(i, vaux() | (f64 ? (u32)X_W : 0u) | opSize(i)); break;
    // vl = min(rem, lanes), k1 = bzhi(-1, vl) (aux 1: rem < lanes already)
    case ::Op::VLen: {
      u32 rem = reg(a), vl = rem, ones = newV(), m = newV();
      if (!(i->aux & 1)) {
        vl = v(i);
        putU(MOVRI, vl, 64 / i->imm);
        MInst& c = putP(CMP);
        c.nu = 2;
        c.r[0] = rem;
        c.r[1] = vl;
        MInst& cm = put2(CMOVCC, vl, rem);
        cm.imm = CL;
      } else {
        // fewer lanes than the vector has: the count is the remainder
        putMv(v(i), rem);
      }
      putU(MOVRI, ones, -1);
      MInst& bz = putRR(BZHI, m, ones);
      bz.nu = 2;
      bz.r[2] = vl;
      MInst& km = putP(KMOVK1);
      km.nu = 1;
      km.r[0] = m;
      break;
    }
    case ::Op::Bswap: vbswap(v(i), reg(a), laneBytes(vt), i->imm ? (u32)i->imm / 8 : laneBytes(vt)); break;
    case ::Op::Popcnt: vpopcnt(v(i), reg(a), k); break;
    case ::Op::Clz: vclz(v(i), reg(a), k); break;
    case ::Op::Ctz: vctz(v(i), reg(a), k); break;
    case ::Op::BitRev: vbitrev(v(i), reg(a), k); break;
    case ::Op::Clmul:
    case ::Op::ClmulH: vclmul(v(i), reg(a), reg(b), i->op == ::Op::ClmulH); break;
    case ::Op::VSplat: vsplat(i, a, k, fl, f64, f16); break;
    // ~x & y is pandn
    case ::Op::And: {
      Inst *nx = andNot(a) ? a : b, *y = nx == a ? b : a;
      u32 _h11 = reg(y);
      u32 _h12 = reg(nx->args[0]);
      vbin(PANDN, v(i), _h12, _h11);
      break;
    }
    case ::Op::Not:
      if (!andNot(i) && !tests(i) && !fusedEq(a)) {
        u32 _h13 = vconst(VONES);
        u32 _h14 = reg(a);
        vbin(PXOR, v(i), _h14, _h13);
      }
      break;
    case ::Op::LtS:
    case ::Op::LtU:
    case ::Op::Eq:
    case ::Op::FEq:
    case ::Op::FLt:
    case ::Op::FLe: vcmp(i, a, b, k, fl, f64, f16); break;
    case ::Op::VAll:
      if (!folded[i->id]) {
        u8 cc = allLanes(i, newV());
        putMv(v(i), flag(cc));
      }
      break;
    case ::Op::VFirst: vfirst(i, a); break;
    case ::Op::FNeg:
    case ::Op::FAbs: {
      bool neg = i->op == ::Op::FNeg;
      u32 ra = reg(a), sm = newV(RC_VEC);
      if (avx1()) {
        u32 s = newV(RC_VEC), t = newV(RC_VEC);
        u64 bits = f64 ? (neg ? 0x8000000000000000ull : 0x7fffffffffffffffull)
                       : (neg ? 0x80000000u : 0x7fffffffu);
        putPoolLoad(LDF, s, bits, f64 ? 8 : 4);
        vshuf2(SHUFPS, t, s, s, f64 ? 0x44 : 0, X_VEX | X_V128);
        vshuf2(VPERM2I128, sm, t, t, 0, X_VEX | X_FLT);
      } else if (m32 && !mmx() && !(unit & EXT_SSE2)) {
        u32 s = newV(RC_VEC);
        putPoolLoad(LDF, s, neg ? 0x80000000u : 0x7fffffffu, 4);
        putI(PSHUFD, sm, s, 0);
      } else if (f16) {
        vshift(neg ? PSLLW : PSRLW, sm, vconst(VONES), neg ? 15 : 1);
      } else {
        vshift(neg ? (f64 ? PSLLQ : PSLLD) : (f64 ? PSRLQ : PSRLD), sm, vconst(VONES), neg ? (f64 ? 63 : 31) : 1);
      }
      vbin(neg ? PXOR : PAND, v(i), ra, sm);
      break;
    }
    // 3DNow! estimates (-ffast-math): a * 1/b, x * 1/sqrt(x) (0 where x <= 0)
    case ::Op::FDiv:
    case ::Op::FSqrt: {
      if (!fl || f64 || !(unit & EXT_3DNOW))
        fatal("internal: x86 vector '%s' of this lane type", opName(i->op));
      if (rsqrtOf(i))
        break;
      if (i->op == ::Op::FSqrt) {
        u32 rx = reg(a), p = newV(RC_VEC), z = vconst(VZERO);
        vbin(PFMUL, p, rsqrt(rx), rx);
        putVm2(PFCMPGE, z, rx);
        vbin(PANDN, v(i), z, p);
        break;
      }
      u32 r = rsqrtOf(b) ? rsqrt(reg(b->args[0])) : recip(reg(b));
      if (one(a))
        vcopy(v(i), r);
      else {
        u32 _h15 = reg(a);
        vbin(PFMUL, v(i), r, _h15);
      }
      break;
    }
    case ::Op::VRed: vred(i, a, k, fl, f64); break;
    default: fatal("internal: no x86 form of vector '%s'", opName(i->op));
    }
  }

  struct LaEntry {
    u16 op;
    u32 sym, vreg;
  };
  MBlock *laBlock = nullptr, *upperBlock = nullptr;
  Inst* upperOf = nullptr;  // the vector whose upper half is in register upper in upperBlock
  u32 upper = 0;
  Vec<LaEntry> laCache;
  Vec<u8> muxFold, vredFold;

  static bool isVRedByte(Inst* x, Block* bb) {
    return x->op == ::Op::VRed && x->ty == IT_W && x->imm == (i64)::Op::Add && x->args[0]->ty == IT_V8 && x->bb == bb;
  }
  RIVR_NOINLINE static bool collectVRedSum(Inst* x, Inst* parent, Block* bb, Vec<Inst*>& vrs, Vec<Inst*>& adds, Inst*& base) {
    if (parent && !oneRealUse(x, parent)) {
      if (base)
        return false;
      base = x;
      return true;
    }
    if (isVRedByte(x, bb)) {
      vrs.push(x);
      return true;
    }
    if (x->op == ::Op::Add && x->ty == IT_W && x->bb == bb) {
      if (parent)
        adds.push(x);
      return collectVRedSum(x->args[0], x, bb, vrs, adds, base) &&
             collectVRedSum(x->args[1], x, bb, vrs, adds, base);
    }
    if (base)
      return false;
    base = x;
    return true;
  }

  RIVR_NOINLINE static bool oneRealUse(Inst* x, Inst* only) {
    bool found = false;
    for (Inst* u : x->users) {
      if (u->dead || u->op == ::Op::DbgValue)
        continue;
      if (u != only || found)
        return false;
      found = true;
    }
    return found;
  }
  // (e & f) ^ (~e & g) or (e & f) | (~e & g) -> ((f ^ g) & e) ^ g (4 insns, 1 reg)
  RIVR_NOINLINE bool matchScalarBitMux(Inst* i, BitMux& r) const {
    return M.level && !bmi() && i->ty == IT_W && matchBitMux(i, r, 2) && !isC(r.m) && !isC(r.tv) && !isC(r.ev);
  }
  RIVR_NOINLINE static bool isLaneMask(Inst* x, u32 depth = 0) {
    if (depth > 4)
      return false;
    if (isCmp(x->op) || isFCmp(x->op))
      return true;
    if (x->op == ::Op::Not)
      return isLaneMask(x->args[0], depth + 1);
    if (x->op == ::Op::And || x->op == ::Op::Or || x->op == ::Op::Xor)
      return isLaneMask(x->args[0], depth + 1) && isLaneMask(x->args[1], depth + 1);
    if (x->op == ::Op::VSplat && isC(x->args[0])) {
      u64 mask = lowMask(8 * laneBytes(x->ty));
      u64 val = (u64)x->args[0]->imm & mask;
      return val == 0 || val == mask;
    }
    return false;
  }
  RIVR_NOINLINE bool matchVecBitMux(Inst* i, BitMux& r) const {
    if (!M.level || evex() || !sse41() || !isVecTy(i->ty) || !matchBitMux(i, r) || !isLaneMask(r.m))
      return false;
    if (!r.s2 && r.m->op == ::Op::Not && r.m->bb == i->bb && oneRealUse(r.m, r.s0)) {
      r.s2 = r.m;
      r.m = r.m->args[0];
      std::swap(r.tv, r.ev);
    }
    return true;
  }
  RIVR_NOINLINE void initMuxFold() {
    muxFold.assign(f.nextId, 0);
    vredFold.assign(f.nextId, 0);
    for (Block* b : f.blocks)
      for (u32 k = b->insts.n; k-- > 0;) {
        Inst* i = b->insts[k];
        if (i->dead || muxFold[i->id])
          continue;
        BitMux bm;
        if (matchScalarBitMux(i, bm) || matchVecBitMux(i, bm)) {
          muxFold[i->id] = 2;
          muxFold[bm.s0->id] = 1;
          muxFold[bm.s1->id] = 1;
          if (bm.s2)
            muxFold[bm.s2->id] = 1;
        }
      }
  }
  void foldMore(Block* b) override {
    if (!M.level)
      return;
    if (m32 || bmi2())
      pairProducts(b);
    if (mmx())
      return;
    for (u32 k = b->insts.n; k-- > 0;) {
      Inst* i = b->insts[k];
      if (i->dead || muxFold[i->id] || vredFold[i->id] || folded[i->id])
        continue;
      if (i->op != ::Op::Add || i->ty != IT_W || carryUser(i) || takenApart(i) || onlyAddresses(i))
        continue;
      Vec<Inst*> vrs, adds;
      Inst* base = nullptr;
      if (!collectVRedSum(i, nullptr, b, vrs, adds, base) || vrs.n < 2 || vrs.n > 8)
        continue;
      bool bad = base && folded[base->id];
      for (Inst* v_ : vrs)
        bad |= folded[v_->id] != 0;
      for (Inst* a_ : adds)
        bad |= folded[a_->id] != 0;
      if (bad)
        continue;
      vredFold[i->id] = 2;
      for (Inst* v_ : vrs)
        vredFold[v_->id] = 1;
      for (Inst* a_ : adds)
        vredFold[a_->id] = 1;
    }
  }

  void inst(Inst* i) override {
    if ((muxFold.n && muxFold[i->id] == 1) || (vredFold.n && vredFold[i->id] == 1))
      return;
    if ((isVecTy(i->ty) && i->op != ::Op::Arg && i->op != ::Op::CallRes && !isCall(i) && i->op != ::Op::LoadTrap) || i->op == ::Op::VExtract || i->op == ::Op::VMach || i->op == ::Op::VMachMem || i->op == ::Op::VStore || i->op == ::Op::VLen || i->op == ::Op::VAll ||
        i->op == ::Op::VFirst || i->op == ::Op::VRed || i->op == ::Op::VMask) {
      vinst(i);
      return;
    }
    Inst* a = i->args.n > 0 ? i->args[0] : nullptr;
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    switch (i->op) {
    case ::Op::Const:
    case ::Op::Slot:
    case ::Op::Global:
    case ::Op::Func: break;
    case ::Op::CallRes: retCopy(v(i), callSig(i->args[0]).rets[(u32)i->imm], i->ty); break;
    case ::Op::Sp: putMov(v(i), RSP); break;
    case ::Op::EhPtr: putMov(v(i), RAX); break;
    case ::Op::EhSel: putMov(v(i), RDX); break;
    case ::Op::Alloca: {
      u32 out = (mf.outArgs + 15) & ~15u;
      u32 sz = newV();
      putMov(sz, reg(a));
      put2i(ADDI, sz, 15 + (i64)out);
      put2i(ANDI, sz, -16);
      if (tgt->pe) {
        putMov(RAX, sz);
        putP(WINPROBE).flags |= MF_SIDE;
      } else {
        put2(SUB, RSP, sz).flags |= MF_SIDE;
      }
      putMov(v(i), RSP);
      if (out)
        put2i(ADDI, v(i), out);
      break;
    }
    case ::Op::StackSave: putMov(v(i), RSP); break;
    case ::Op::StackRestore: putMov(RSP, reg(a)).flags |= MF_SIDE; break;
    case ::Op::AtomicRmw: {
      if (isFence(i)) {
        putP(MFENCE);
        break;
      }
      bool dead = i->imm != AO_XCHG && !hasRealUser(i);
      u32 ptr = reg(a), val = reg(b);
      putMov(RDI, ptr);
      putMov(RCX, val);
      MInst& m = putP(ATOMIC_RMW);
      m.aux = (u16)(i->size | (dead ? 0x10 : 0));
      m.imm = i->imm;
      if (!dead)
        putMov(v(i), RAX);
      break;
    }
    case ::Op::AtomicCmpXchg: {
      u32 ptr = reg(a), exp = reg(b), des = reg(i->args[2]);
      putMov(RDI, ptr);
      putMov(RAX, exp);
      putMov(RCX, des);
      MInst& m = putP(ATOMIC_CAS);
      m.aux = i->size;
      putMov(v(i), RAX);
      break;
    }
    case ::Op::Arg: {
      const ArgLoc& l = paramLoc(i);
      if (!l.stack) {
        if (l.vec)
          abiVec(v(i), argReg(l), l);
        else
          putMov(v(i), argReg(l));
        break;
      }
      // above the return address
      // (a pointer's upper half is only defined in registers)
      MInst& m = putLd(m32 || (M.ptrBits < 64 && i->size * 8u == M.ptrBits) ? LD32U : LD64, v(i), RSP, inargOff + l.off);
      if (isFloatTy(i->ty)) {
        m.op = LDF;
        m.aux = fprec(i->ty);
      }
      if (x87(m.r[0])) {
        m.op = XLD;
        m.aux = xkind(i->ty);
      }
      if (l.vec) {
        m.op = MOVDQU_LD;
        m.aux = vecAux(l);
      }
      m.flags = MF_INARG;
      break;
    }
    case ::Op::Bitcast:
      // i386: x87 values through memory
      if (m32 && (cls(a) == RC_X87 || cls(i) == RC_X87)) {
        u32 s = reg(a);
        u32 ts = tmpSlot();
        putSlotSt(x87(s) ? (u16)XST : (u16)ST32, s, ts, 0, XK_F32);
        u32 _h1 = v(i);
        putSlotLd(x87(v(i)) ? (u16)XLD : (u16)LD32U, _h1, ts, 0, XK_F32);
        break;
      }
      if (isFloatTy(i->ty)) {
        u32 s = reg(a);
        putRR(MOVQ_FX, v(i), s).aux = i->ty == IT_F16 && avx512fp16() ? FP_F16 : 0u;
      } else {
        u32 s = reg(a);
        if (a->ty == IT_F16 && avx512fp16()) {
          putRR(MOVQ_XF, v(i), s).aux = FP_F16;
          break;
        }
        // f16: the lanes above it hold bits of its conversion
        bool h = a->ty == IT_F16 && (!i->lowBits || i->lowBits > 16);
        u32 d = h ? newV() : v(i);
        MInst& m = putRR(MOVQ_XF, d, s);
        m.imm = a->ty == IT_F32 || a->ty == IT_F16;
        if (h)
          putRR(MOVZX16R, v(i), d);
      }
      break;
    case ::Op::Add: {
      if (vredFold.n && vredFold[i->id] == 2) {
        Vec<Inst*> vrs, adds;
        Inst* base = nullptr;
        collectVRedSum(i, nullptr, i->bb, vrs, adds, base);
        vfl = false;
        lane = 0;
        u32 zero = vconst(VZERO);
        Vec<u32> ts;
        for (Inst* vr : vrs) {
          u32 s = newV(RC_VEC);
          vbin(PSADBW, s, reg(vr->args[0]), zero);
          ts.push(s);
        }
        lane = 3;
        for (u32 w = 1; w < ts.n; w *= 2)
          for (u32 j = 0; j + w < ts.n; j += 2 * w) {
            u32 s = newV(RC_VEC);
            vbin(PADDQ, s, ts[j], ts[j + w]);
            ts[j] = s;
          }
        u32 cur = vfold128(PADDQ, ts[0], false);
        u32 sh = newV(RC_VEC), s = newV(RC_VEC);
        MInst& shuf = putI(PSHUFD, sh, cur, 0x0E);
        shuf.aux = x128();
        v128add(PADDQ, s, cur, sh);
        u32 g = base ? newV() : v(i);
        MInst& mv = putRR(MOVQ_XF, g, s);
        mv.imm = 0;
        if (evex())
          mv.aux = X_EVEX | X_V128 | X_W;
        if (base) {
          putMv(v(i), reg(base));
          put2(ADD, v(i), g);
        }
        break;
      }
      if (carryUser(i)) {
        carry(ADD, ADDI, i, a, b);
        break;
      }
      if (folded[a->id] == F_COND || folded[b->id] == F_COND) {
        bool ca = folded[a->id] == F_COND;
        carryOp(i, ca ? b : a, ca ? a : b, false);
        break;
      }
      if (aluMem(ADDM, i, a, b, true))
        break;
      // three-address sums and scaled indices as lea
      Addr r = address(i, 8, true);
      if (r.index || r.slot >= 0) {
        MInst m = mP(LEA);
        m.nd = 1;
        m.r[0] = v(i);
        if (!dataAddr(r, m)) {
          m.nu = 1;
          setAddr(r, m, 1);
        }
        put(m);
      } else if (cImm(b) || cImm(a)) {
        if (cImm(a))
          std::swap(a, b);
        putI(LEA, v(i), reg(a), b->imm);
      } else {
        alu(ADD, OP_COUNT, i, a, b, true);
      }
      break;
    }
    case ::Op::Sub:
      if (carryUser(i)) {
        carry(SUB, SUBI, i, a, b);
        break;
      }
      if (folded[b->id] == F_COND) {
        carryOp(i, a, b, true);
        break;
      }
      if (aluMem(SUBM, i, a, b, false))
        break;
      if (isC(b) && fits32(-b->imm))
        putI(LEA, v(i), reg(a), -b->imm);
      else
        alu(SUB, OP_COUNT, i, a, b, false);
      break;
    case ::Op::AddC: carry(ADC, ADCI, i, a, b); break;
    case ::Op::SubC: carry(SBB, SBBI, i, a, b); break;
    case ::Op::LtC:
      if (!folded[i->id])
        setFlag(i, wideCmp(i));
      break;
    case ::Op::Mul:
      if (Inst* hi = productMate(i)) {
        wideMul(hi, i);
        break;
      }
      if (aluMem(IMULM, i, a, b, true))
        break;
      if (isC(a))
        std::swap(a, b);
      if (cImm(b) || (isC(b) && !m32 && low32(i)))
        putI(IMUL3, v(i), reg(a), (i32)b->imm);
      else
        alu(IMUL, OP_COUNT, i, a, b, true);
      break;
    case ::Op::DivS: divide(i, true, false); break;
    case ::Op::MulHU:
    case ::Op::MulHS: wideMul(i, productMate(i)); break;
    case ::Op::DivU: divide(i, false, false); break;
    case ::Op::RemS: divide(i, true, true); break;
    case ::Op::RemU: divide(i, false, true); break;
    case ::Op::And:
      if (folded[i->id] == F_TAGM) {
        Inst* hx = nullptr;
        u32 hsh = 0;
        highTagMask(i, hx, hsh);
        putMv(v(i), reg(hx));
        put2i(SHRI, v(i), (i64)hsh);
        break;
      }
      if (folded[i->id])  // by its branch
        break;
      if (const Bit* r = bitAt(i))
        bitOp(i, *r);
      else if (!andn(i) && !bzhi(i) && !aluMem(ANDM, i, a, b, true)) {
        Inst *x = a, *k = b;
        if (isC(x))
          std::swap(x, k);
        if (isC(k) && !isC(x) &&
            (k->imm == 0xff || k->imm == 0xffff || (!m32 && (u64)k->imm == 0xffffffffull))) {
          u32 rx = reg(x);
          u16 op = k->imm == 0xff     ? (rx = byteReg(rx), (u16)MOVZX8R)
                   : k->imm == 0xffff ? (u16)MOVZX16R
                                      : (u16)MOV32R;
          putRR(op, v(i), rx);
        } else if (!m32 && isC(k) && !isC(x) && (u64)k->imm > 0x7fffffffu && (u64)k->imm <= 0xffffffffu) {
          u32 rx = reg(x);
          putMv(v(i), rx);
          put2i(ANDI, v(i), (i32)k->imm).aux = 1;
          flagsSet(i, CNE);
        } else
          alu(AND, ANDI, i, a, b, true);
      }
      break;
    case ::Op::Or: {
      Inst *hi, *lo, *n;
      u32 fk;
      bool f32;
      BitMux bm;
      if (folded[i->id])
        break;
      if (matchFunnelShift(i, hi, lo, fk, f32) &&
          (folded[a->id] == F_PART || folded[b->id] == F_PART)) {
        u32 rlo = reg(lo), rhi = reg(hi), d = v(i);
        putMv(d, rlo);
        MInst& m = put2(SHRDI, d, rhi);
        m.imm = fk;
        m.aux = f32 ? 1 : 0;
      } else if (Inst* o = m32 && folded[a->id] == F_PART ? funnelVar(i, hi, lo, n) : nullptr) {
        u32 rs = reg(lo), rn = reg(count(n)), d = v(i);
        putMv(d, reg(hi));
        putMv(RCX, rn);
        put2(o->op == ::Op::ShrL ? SHLD : SHRD, d, rs);
      } else if (matchScalarBitMux(i, bm)) {
        u32 rf = reg(bm.tv), rg = reg(bm.ev), re = reg(bm.m), d = v(i);
        putMv(d, rf);
        put2(XOR, d, rg);
        put2(AND, d, re);
        put2(XOR, d, rg);
      } else if (const Bit* r = bitAt(i)) {
        bitOp(i, *r);
      } else if (!aluMem(ORM, i, a, b, true))
        alu(OR, ORI, i, a, b, true);
      break;
    }
    case ::Op::Xor: {
      BitMux bm;
      if (matchScalarBitMux(i, bm)) {
        u32 rf = reg(bm.tv), rg = reg(bm.ev), re = reg(bm.m), d = v(i);
        putMv(d, rf);
        put2(XOR, d, rg);
        put2(AND, d, re);
        put2(XOR, d, rg);
      } else if (const Bit* r = bitAt(i))
        bitOp(i, *r);
      else if (a->op == ::Op::Clz && folded[a->id] == F_PART)
        putRR(BSR, v(i), reg(a->args[0])).aux = a->imm == 32;
      else if (!aluMem(XORM, i, a, b, true))
        alu(XOR, XORI, i, a, b, true);
      break;
    }
    case ::Op::Shl:
    case ::Op::ShrL:
    case ::Op::ShrA: {
      int k = (int)i->op - (int)::Op::Shl;
      // of a value of 32 bits, where the low half is read: the 32-bit shift, which needs no extension
      u32 bits = k == 1 ? a->zeroAbove : k == 2 ? a->signBits
                                                : 0;
      bool c32 = (isC(b) && (u64)b->imm < 32) || (b->zeroAbove && b->zeroAbove <= 5);
      bool w32 = !m32 && c32 && (k == 0 || (bits && bits <= 32)) && low32(i);
      if (w32 && k != 0 && (a->op == ::Op::ZExt || a->op == ::Op::SExt) && a->imm == 32 && realUsers(a) == 1 && inReg(a->args[0]))
        a = a->args[0];
      u32 ra = reg(a);
      if (isC(b)) {
        putMv(v(i), ra);
        put2i((u16)(SHLI + k), v(i), b->imm & (M.wordBits - 1)).aux = w32;
      } else if (bmi2()) {
        // BMI2: three operands, the count in any register
        putR((u16)(SHLX + k), v(i), ra, reg(count(b))).aux = w32;
      } else {
        u32 rb = reg(count(b));
        putMv(v(i), ra);
        putMv(RCX, rb);
        putRR((u16)(SHL + k), v(i), v(i)).aux = w32;
      }
      break;
    }
    case ::Op::RotL:
    case ::Op::RotR: {
      // the 32-bit forms clear the upper half, as RotL/RotR define
      int k = (int)i->op - (int)::Op::RotL;
      u32 ra = reg(a);
      // BMI2: rorx, no copy, no flags
      if (isC(b) && bmi2() && (i->imm == 32 || i->imm == 64)) {
        u32 s = (u32)b->imm & (u32)(i->imm - 1);
        putI(RORX, v(i), ra, k ? s : (u32)(i->imm - s) & (u32)(i->imm - 1)).aux = i->imm == 32;
        break;
      }
      putMv(v(i), ra);
      if (isC(b)) {
        put2i((u16)(ROLI + k), v(i), b->imm & (i->imm - 1)).aux = i->imm == 32;
      } else {
        putMv(RCX, reg(b));
        putRR((u16)(ROL + k), v(i), v(i)).aux = i->imm == 32;
      }
      break;
    }
    // whole words (and 32 bits), narrower counts are expand.cc's
    case ::Op::Clz:
    case ::Op::Ctz:
    case ::Op::Popcnt:
    case ::Op::Clmul:
    case ::Op::ClmulH:
    case ::Op::Crc32:
    case ::Op::Bswap:
    case ::Op::UAddSat:
    case ::Op::Abs: bitOp(i, a, b); break;
    case ::Op::Neg:
    case ::Op::Not: {
      if (folded[a->id] == F_COND) {
        carryOp(i, nullptr, a, true);
        break;
      }
      u32 ra = reg(a);
      putMv(v(i), ra);
      putRR(i->op == ::Op::Neg ? NEG : NOT, v(i), v(i));
      if (i->op == ::Op::Neg)
        flagsSet(i, CNE);
      break;
    }
    // d = y, then cmov d = x where the condition holds (the flags of its
    // compare, or of the value tested); operands come first, so no
    // constant's move is between the flags and the cmov
    case ::Op::Select: selectOp(i, a, b); break;
    case ::Op::Eq:
    case ::Op::Ne:
    case ::Op::LtS:
    case ::Op::LeS:
    case ::Op::LtU:
    case ::Op::LeU:
      if (!folded[i->id]) {
        u32 pos = cb->insts.n;
        u8 cc = cmp(i);
        if (cb->insts.n > pos && localUsersOnly(i))
          setFlagZero(v(i), pos, cc);
        else
          setFlag(i, cc);
        flagsSet(i, cc);
      }
      break;
    case ::Op::SExt: ext(i, true); break;
    case ::Op::ZExt: ext(i, false); break;
    case ::Op::Load:
      if (unit & EXT_MOVBE)
        if (Inst* u = realUser(i); u && u->op == ::Op::Bswap && swapLoad(u))
          break;
      load(i);
      break;
    case ::Op::LoadTrap:
      if (isVecTy(i->ty)) {
        MInst m = mLd(MOVDQU_LD, v(i), 0, 0);
        m.aux = x128();
        memAt(m, i, 1);
        m.flags |= MF_TRAP | MF_VOL;
        m.coff = (i32)i->tgt[0]->id;
        put(m);
      } else {
        load(i);
        MInst& m = cb->insts.back();
        m.flags |= MF_TRAP | MF_VOL;
        m.coff = (i32)i->tgt[0]->id;
      }
      break;
    case ::Op::Store:
      if ((unit & EXT_MOVBE) && b->op == ::Op::Bswap && !swapLoad(b) && swapStores(b)) {
        MInst m = mSt(MOVBE_ST, 0, 0, 0);
        m.msize = i->size;
        m.r[1] = reg(b->args[0]);
        memAt(m, i, 0);
        put(m);
        break;
      }
      store(i);
      break;
    case ::Op::StoreTrap:
      if (isVecTy(b->ty)) {
        MInst m = mSt(MOVDQU_ST, 0, reg(b), 0);
        m.aux = x128();
        memAt(m, i, 0);
        m.flags |= MF_TRAP | MF_VOL;
        m.coff = (i32)i->tgt[0]->id;
        put(m);
      } else {
        u32 startN = cb->insts.n;
        store(i);
        for (u32 k = startN; k < cb->insts.n; k++) {
          MInst& m = cb->insts[k];
          if (m.msize || m.op == STI32 || m.op == STF || m.op == XST || m.op == MOVDQU_ST) {
            m.flags |= MF_TRAP | MF_VOL;
            m.coff = (i32)i->tgt[0]->id;
          }
        }
        if (cb->insts.n > startN && !(cb->insts.back().flags & MF_TRAP)) {
          MInst& m = cb->insts.back();
          m.flags |= MF_TRAP | MF_VOL;
          m.coff = (i32)i->tgt[0]->id;
        }
      }
      break;
    case ::Op::Prefetch: {
      MInst m = mSt(PREFETCH, 0, 0, 0);
      m.nu = 1;
      m.aux = unit & EXT_3DNOW ? 8 | (i->imm ? 1 : 0) : 1;
      memAt(m, a, 1, 0);
      put(m);
      break;
    }
    case ::Op::MemCopy: {
      u32 wb = m32 ? 4 : 8;
      Inst* len = i->args[2];
      if (len->op == ::Op::Const && len->imm == 0)
        break;
      u32 rd = reg(i->args[0]), rs = reg(i->args[1]);
      bool wordForm = M.size && len->op == ::Op::Const && ((u64)len->imm % wb) == 0;
      u32 rn = len->op == ::Op::Const ? ~0u : reg(len);
      putMv(RDI, rd);
      putMv(RSI, rs);
      if (len->op == ::Op::Const)
        putU(MOVRI, RCX, wordForm ? (i64)((u64)len->imm / wb) : len->imm);
      else
        putMv(RCX, rn);
      putP(wordForm ? REPMOVSW : REPMOVSB);
      break;
    }
    case ::Op::MemSet: {
      u32 wb = m32 ? 4 : 8;
      Inst *val = i->args[1], *len = i->args[2];
      if (len->op == ::Op::Const && len->imm == 0)
        break;
      u32 rd = reg(i->args[0]);
      bool wordForm = M.size && val->op == ::Op::Const && val->imm == 0 && len->op == ::Op::Const && ((u64)len->imm % wb) == 0;
      u32 rv = val->op == ::Op::Const ? ~0u : reg(val);
      u32 rn = len->op == ::Op::Const ? ~0u : reg(len);
      putMv(RDI, rd);
      if (val->op == ::Op::Const)
        putU(MOVRI, RAX, (u8)val->imm);
      else
        putMv(RAX, rv);
      if (len->op == ::Op::Const)
        putU(MOVRI, RCX, wordForm ? (i64)((u64)len->imm / wb) : len->imm);
      else
        putMv(RCX, rn);
      putP(wordForm ? REPSTOSW : REPSTOSB);
      break;
    }
    case ::Op::Call:
    case ::Op::CallInd: call(i); break;
    case ::Op::Syscall: syscall(i); break;
    case ::Op::Br: {
      MInst& j = putP(P_J);
      j.sym = i->tgt[0]->id;
      break;
    }
    case ::Op::PatchJmp: {
      MInst& j = putP(P_J);
      j.sym = i->tgt[0]->id;
      j.flags |= MF_PATCH;
      j.coff = (i32)i->aux;
      break;
    }
    case ::Op::CondBr: branch(i); break;
    // the table holds the targets' offsets from its start
    case ::Op::JumpTable: {
      // without a PC base: jmp *table(, i, word) of absolute entries
      if (m32 ? !pcb : T->fixedLow) {
        u32 t = table(i->bb);
        for (MInst& m : mf.blocks[t].insts)
          m.imm = 1;
        u32 _h0 = reg(a);
        MInst& j = putP(JMPT);
        j.nu = 1;
        j.r[0] = _h0;
        j.sym = t;
        break;
      }
      stdJumpTable(i, {LEAB, LD32S, ADD, JMPR, 0, 0, 0, JT_IDX | JT_2ADDR_ADD, 0, 0, pcb});
      break;
    }
    case ::Op::Ret: {
      if (!i->args.n || !wide(f.abi.rets))
        endVec();
      MInst r = mP(P_RET);
      for (u32 k = 0; k < i->args.n; k++) {
        const ArgLoc& l = f.abi.rets[k];
        if (m32 && l.fp && sseF(i->args[k]->ty))
          xfer(FP0, reg(i->args[k]), i->args[k]->ty);
        else if (l.vec)
          abiVec(retReg(l, i->args[k]->ty), reg(i->args[k]), l);
        else
          copyTo(retReg(l, i->args[k]->ty), i->args[k]);
        r.aux |= retBit(l, i->args[k]->ty);
      }
      if (m32) {
        r.imm = f.abi.pop;
        ret32();
      }
      put(r);
      break;
    }
    default: fatal("internal: unexpected '%s' for this target", opName(i->op));
    }
  }

  RIVR_NOINLINE u8 condFlags(Inst* a) {
    u8 cc = CNE;
    if (!flagsHold(a, cc)) {
      if (folded[a->id]) {
        cc = cmp(a, true);
      } else {
        u32 _h0 = reg(a);
        MInst& m = putP(TEST);
        m.nu = 1;
        m.r[0] = _h0;
      }
      flagsSet(a, cc);
    }
    return cc;
  }

  RIVR_NOINLINE void bitOp(Inst* i, Inst* a, Inst* b) {
    switch (i->op) {
    // n 32 or 64, narrower counts are expand.cc's
    case ::Op::Clz: {
      u32 n = (u32)i->imm, x = reg(a);
      if (T->ext & EXT_LZCNT) {
        putRR(LZCNT, v(i), x).aux = n == 32;
      } else if (i->sign) {
        putRR(BSR, v(i), x).aux = n == 32;
        put2i(XORI, v(i), n - 1).aux = 1;
      } else {
        clzBsr(v(i), x, n);
      }
      return;
    }
    case ::Op::Ctz: {
      u32 n = (u32)i->imm, x = reg(a);
      if (bmi()) {
        putRR(TZCNT, v(i), x).aux = n == 32;
      } else if (i->sign) {
        putRR(BSF, v(i), x).aux = n == 32;
      } else if (!m32 || (unit & EXT_CMOV)) {
        u32 k = newV();
        putU(MOVRI, k, n);
        putRR(BSF, v(i), x).aux = n == 32;
        put2(CMOVCC, v(i), k).imm = CE;
      } else {  // 0: -1 by an or of -(x == 0), and n + 1 of it added
        u32 k = zeroMask(x);
        putRR(BSF, v(i), x);
        put2(OR, v(i), k);
        put2i(ANDI, k, n + 1);
        put2(ADD, v(i), k);
      }
      return;
    }
    case ::Op::Popcnt: putRR(POPCNT, v(i), reg(a)).aux = i->imm == 32; return;
    case ::Op::Clmul:
    case ::Op::ClmulH: {
      u32 n = (u32)i->imm, ra = reg(a), rb = reg(b);
      u32 xa = newV(RC_FP), xb = newV(RC_FP);
      u32 w = n == 64 ? (u32)X_W : 0u;
      putRR(MOVQ_XG, xa, ra).aux = w;
      putRR(MOVQ_XG, xb, rb).aux = w;
      put2(PCLMULQDQ, xa, xb).imm = 0;
      if (i->op == ::Op::ClmulH && n == 64) {
        u32 hi = newV(RC_FP);
        putI(PSHUFD, hi, xa, 0x4e);
        putRR(MOVQ_XF, v(i), hi);
      } else {
        putRR(MOVQ_XF, v(i), xa).imm = i->op == ::Op::Clmul && n == 32;
        if (i->op == ::Op::ClmulH)
          put2i(SHRI, v(i), 32);
      }
      return;
    }
    case ::Op::Crc32: {
      u32 ra = reg(a);
      putMv(v(i), ra);
      if (memLoad(b)) {
        MInst m = m2(CRC32, v(i), 0);
        m.aux = i->size;
        m.msize = b->size;
        memAt(m, b, 2);
        put(m);
      } else {
        u32 rb = reg(b);
        put2(CRC32, v(i), i->size == 1 ? byteReg(rb) : rb).aux = i->size;
      }
      return;
    }
    case ::Op::Bswap: {
      if (unit & EXT_MOVBE) {
        if (swapLoad(i)) {
          u32 sz = (u32)i->imm / 8;
          bool ext16 = sz == 2 && (!i->lowBits || i->lowBits > 16);
          u32 dst = ext16 ? newV() : v(i);
          MInst m = mLd(MOVBE_LD, dst, 0, 0);
          m.msize = (u8)sz;
          memAt(m, a->args[0], sz, 1);
          put(m);
          if (ext16)
            putRR(MOVZX16R, v(i), dst);
          return;
        }
        if (swapStores(i))
          return;
      }
      putMv(v(i), reg(a));
      putRR(BSWAP, v(i), v(i)).aux = i->imm < 64;
      if (i->imm == 16)
        put2i(SHRI, v(i), 16).aux = 1;
      return;
    }
    case ::Op::UAddSat: {
      u32 wb = (u32)i->imm, t = newV(), d = v(i);
      u32 aux = wb == 8 ? 2 : wb == 16       ? 3
                          : wb == 32 && !m32 ? 1
                                             : 0;
      bool w32 = wb <= 32 && !m32;
      if (m32 && wb == 8) {
        mf.restrict(t, 1);
        mf.restrict(d, 1);
      }
      bool imm = isC(b) && (wb == 8 || wb == 16 || fits32(b->imm));
      u32 ra = reg(a), rb = imm ? 0 : reg(b);
      if (!imm && m32 && wb == 8) {
        u32 tb = newV();
        mf.restrict(tb, 1);
        putMv(tb, rb);
        rb = tb;
      }
      putMv(t, ra);
      (imm ? put2i(ADDI, t, b->imm) : put2(ADD, t, rb)).aux = aux;
      MInst& sb = putRR(SBBR, d, d);
      sb.nu = 0;
      sb.aux = w32;
      put2(OR, d, t).aux = aux;
      if (wb < 32 && (!i->lowBits || i->lowBits > wb))
        putRR(wb == 8 ? MOVZX8R : MOVZX16R, d, d);
      return;
    }
    case ::Op::Abs: {
      u32 ra = reg(a), d = v(i);
      putMv(d, ra);
      putRR(NEG, d, d);
      put2(CMOVCC, d, ra).imm = CS;
      return;
    }
    default: break;
    }
  }

  RIVR_NOINLINE void selectOp(Inst* i, Inst* a, Inst* b) {
    if (isFloatTy(i->ty) && !sseF(i->ty)) {
      u32 x = reg(b), y = reg(i->args[2]);
      xchoose(v(i), x, y, condFlags(a));
      return;
    }
    if (isFloatTy(i->ty)) {
      u32 rx = reg(b), ry = reg(i->args[2]), p = fprec(i->ty);
      u16 bop = (p & 1) ? BLENDVPD : BLENDVPS;
      u32 mask = 0;
      for (const FMask& fm : fmasks)
        if (fm.cond == a && (fm.prec == 2 || fm.prec == p)) {
          mask = fm.reg;
          break;
        }
      if (!mask) {
        if (folded[a->id] && isFCmp(a->op) && a->args[0]->ty == i->ty && i->ty != IT_F16 && (sse41() || evex())) {
          u8 pred = a->op == ::Op::FEq ? 0 : a->op == ::Op::FLt ? 1
                                         : a->op == ::Op::FLe   ? 2
                                                                : 4;
          u32 ra = reg(a->args[0]), rb = reg(a->args[1]);
          mask = newV(RC_FP);
          if (vexScalar()) {
            MInst& cm = putSse(CMPS, mask, rb, p);
            cm.r[1] = ra;
            cm.imm = pred;
          } else {
            putMov(mask, ra);
            putSse(CMPS, mask, rb, p).imm = pred;
          }
          fmasks.push(FMask{a, mask, (u8)p});
        } else {
          u32 c;
          u8 mp = 2;
          u32 cw = a->imm ? (u32)a->imm : (m32 ? 32u : 64u);
          if ((vexScalar() || sse41()) && i->ty != IT_F16 && a->op == ::Op::LtS && !folded[a->args[0]->id] && isC(a->args[1]) &&
              !a->args[1]->imm && cw == (p ? 64u : 32u)) {
            c = reg(a->args[0]);
            mp = (u8)p;
          } else if (folded[a->id] && isFCmp(a->op)) {
            u8 cc = fcmp(a);
            bool eq = a->op == ::Op::FEq, two = eq || a->op == ::Op::FNe;
            if (!m32 || (unit & EXT_CMOV)) {
              c = newV(RC_INT);
              u32 o = newV(RC_INT);
              putU(MOVRI, c, eq ? -1 : 0);
              putU(MOVRI, o, eq ? 0 : -1);
              for (u8 k : {two ? (u8)CNE : cc, two ? (u8)CP : (u8)0xff}) {
                if (k == 0xff)
                  break;
                put2(CMOVCC, c, o).imm = k;
              }
            } else {
              c = flag(cc);
              if (two) {
                u32 p2 = flag(eq ? CNP : CP);
                put2(eq ? AND : OR, c, p2);
              }
              putRR(NEG, c, c);
            }
          } else {
            c = flag(condFlags(a));
            putRR(NEG, c, c);
          }
          mask = newV(RC_FP);
          putRR(MOVQ_FX, mask, c);
          if (m32)
            putI(PSHUFD, mask, mask, 0);
          fmasks.push(FMask{a, mask, mp});
        }
      }
      if (vexScalar()) {
        putR3(bop, v(i), ry, rx, mask).aux = X_VEX | X_V128;
      } else if (sse41()) {
        putMov(v(i), ry);
        putMov(XMM0, mask);
        put2(bop, v(i), rx);
      } else {
        u32 t1 = newV(RC_FP), t2 = newV(RC_FP);
        putRR(P_FMV, t1, mask);
        put2(PAND, t1, rx);
        putRR(P_FMV, t2, mask);
        put2(PANDN, t2, ry);
        putRR(P_FMV, v(i), t1);
        put2(POR, v(i), t2);
      }
      return;
    }
    if (memLoad(b) || memLoad(i->args[2])) {
      bool loadY = memLoad(i->args[2]);
      Inst *ld = loadY ? i->args[2] : b, *other = loadY ? b : i->args[2];
      u32 ro = reg(other);
      MInst cm = m2(CMOVCCM, v(i), 0);
      memAt(cm, ld, 2);
      u8 cc = (folded[a->id] && isFCmp(a->op)) ? (x87Cmp(a) ? xfcmp(a) : fcmp(a)) : condFlags(a);
      if (loadY)
        cc ^= 1;
      cm.aux = (u32)(cc << 1) | (ld->size == 4 && !m32 ? 1u : 0u);
      putMov(v(i), ro);
      put(cm);
      return;
    }
    if (maskSelect(i) || incSelect(i) || decWrapSelect(i))
      return;
    u32 rx = reg(b), ry = reg(i->args[2]);
    // float equality also tests parity: x unless ZF clear or PF set
    if (folded[a->id] && isFCmp(a->op)) {
      u8 cc = x87Cmp(a) ? xfcmp(a) : fcmp(a);
      bool eq = a->op == ::Op::FEq, two = eq || a->op == ::Op::FNe;
      putMov(v(i), eq ? rx : ry);
      for (u8 c : {two ? (u8)CNE : cc, two ? (u8)CP : (u8)0xff}) {
        if (c == 0xff)
          break;
        put2(CMOVCC, v(i), eq ? ry : rx).imm = c;
      }
      return;
    }
    u8 cc = condFlags(a);
    Inst* y = i->args[2];
    if (!isC(b) && (takes(b, y, i) || (isC(y) && diesHere(b, i)))) {
      std::swap(rx, ry);
      cc ^= 1;
    }
    putMov(v(i), ry);
    put2(CMOVCC, v(i), rx).imm = cc;
  }

  void entry() override {
    curCallJit = !m32 && mf.jitCC;
    stdEntry(P_ENTRY);
    // the PC base, placed by placeUses (unused, deadDefs removes it)
    if (m32 && T->pic) {
      MInst& p = putP(PCBASE);
      p.nd = 1;
      p.r[0] = pcb = newV();
    }
    if (m32)
      entry32();
    else {
      // Multi-user / cross-block high-tag mask: mark before any block runs so
      // rotated layouts see F_TAGM before selecting any user block.
      for (Block* bb : f.blocks)
        for (Inst* i : bb->insts) {
          Inst* hx = nullptr;
          u32 hsh = 0;
          if (i->dead || folded[i->id] || !highTagMask(i, hx, hsh))
            continue;
          u64 loMask = ~(~0ull << hsh);
          u32 nu = 0;
          Inst* sole = nullptr;
          bool ok = true;
          for (Inst* u : i->users) {
            if (u->dead || u->op == ::Op::DbgValue)
              continue;
            nu++;
            sole = u;
            if ((u->op != ::Op::Eq && u->op != ::Op::Ne) || u->imm || u->args.n != 2) {
              ok = false;
              break;
            }
            Inst* o = u->args[0] == i ? u->args[1] : u->args[0];
            if (!isC(o) || ((u64)o->imm & loMask)) {
              ok = false;
              break;
            }
          }
          if (ok && (nu > 1 || (nu == 1 && sole->bb != bb)))
            folded[i->id] = F_TAGM;
        }
    }
  }

  // --- i386 floats: the x87 on virtual registers (x87.cc makes stack code)
  // unless SSE or SSE2 hold the type. By default results keep the 80-bit
  // registers' range and precision (C's FLT_EVAL_METHOD 2) and round to
  // their type where stored or converted. With -mieee every result is its
  // type's IEEE result: a function with x87 arithmetic sets the precision control to
  // 53 bits (restored at returns); results go through a store and load in
  // their format (the format's exponent range: overflow, subnormals; f32
  // rounding twice, from 53 bits, is innocuous for +, -, *, /, sqrt as
  // 53 >= 2 * 24 + 2, Figueroa 1995), unless only stores use them. The
  // store would round a subnormal f64 product or quotient twice: those are
  // computed scaled by 2^-15360, where the x87's denormals round at the
  // double's grid (the strictfp scaling of HotSpot's x87 code), and
  // scaled back. Sums of doubles are exact where subnormal, square roots
  // never are. Truncating conversions switch to round toward zero.
  X86* T = nullptr;
  bool ieee = false;  // -mieee
  bool pc = false;    // the function sets 53-bit precision
  bool cw = false;    // the caller's control word is saved (cwSlot)
  u32 cwSlot = 0;
  static u32 cwWord(bool pc, bool trunc) { return (pc ? 0x027F : 0x037F) | (trunc ? 0x0C00 : 0); }
  // position-independent code: m's pool operand from the PC base
  u32 pcb = 0;
  RIVR_NOINLINE void poolBase(MInst& m) {
    m.flags = MF_PCREL;
    m.r[m.nd + m.nu++] = pcb;
  }
  // a load of read-only constant bits of size bytes from the pool
  RIVR_NOINLINE MInst& putPoolLoad(u16 op, u32 d, u64 bits, u32 size, u16 top = 0) {
    MInst& m = putU(op, d, 0);
    m.flags = MF_DATA;
    m.sym = T->poolEntry(M, bits, size, top);
    m.aux = op == XLD ? (size == 4 ? XK_F32 : size == 8 ? XK_F64
                                                        : XK_F80) |
                            XK_POOL
                      : (size == 2 ? FP_F16 : (u32)(size == 8)) | XK_POOL;
    if (m32 && T->pic)
      poolBase(m);
    return m;
  }
  // d = a * 2^e (|e| = 15360) by the 80-bit power of two
  // the factors are values of the function from its entry (fld tbyte is
  // slow, so they stay in registers where loops use them)
  bool scales = false;
  u32 scaleV[2] = {};
  RIVR_NOINLINE void scale(u32 d, u32 a, i32 e) {
    MInst& m = putRR(XOP, d, a);
    m.nu = 2;
    m.r[2] = scaleV[e > 0];
    m.aux = XA_MUL;
  }
  // d = a op b of values, or of registers ra, rb where a, b are null; a
  // folded load is the memory operand, the right one or reversed
  RIVR_NOINLINE void xop(u32 d, Inst* a, u32 ra, Inst* b, u32 rb, u32 op) {
    bool ma = a && memLoad(a), mb = b && memLoad(b);
    if (ma || mb) {
      Inst* l = ma ? a : b;
      MInst m = mRR(XOPM, d, ma ? (b ? reg(b) : rb) : (a ? reg(a) : ra));
      m.nu = 2;
      m.aux = op | (ma ? (u32)XA_REV : 0u) | (l->ty == IT_F32 ? XK_F32 : XK_F64) << 4;
      memAt(m, l, 2);
      put(m);
      return;
    }
    auto poolC = [&](Inst* x) {
      if (!x || !isC(x) || (x->ty != IT_F32 && x->ty != IT_F64))
        return false;
      u64 k = (u64)x->imm, one = x->ty == IT_F32 ? 0x3f800000ull : 0x3ff0000000000000ull;
      return k != 0 && k != one;
    };
    bool pa = poolC(a) && (b || rb), pb = !pa && poolC(b) && (a || ra);
    if (pa || pb) {
      Inst* c = pa ? a : b;
      u32 sz = c->ty == IT_F32 ? 4 : 8;
      MInst m = mRR(XOPM, d, pa ? (b ? reg(b) : rb) : (a ? reg(a) : ra));
      m.flags = MF_DATA;
      m.sym = T->poolEntry(M, (u64)c->imm, sz);
      m.aux = op | (pa ? (u32)XA_REV : 0u) | (sz == 4 ? XK_F32 : XK_F64) << 4;
      if (T->pic)
        poolBase(m);
      put(m);
      return;
    }
    auto _h0 = b ? reg(b) : rb;
    MInst& m = putI(XOP, d, a ? reg(a) : ra);
    m.nu = 2;
    m.r[2] = _h0;
    m.aux = op;
  }
  // only stores of its format read i, which round it themselves
  RIVR_NOINLINE static bool stored(Inst* i) {
    for (Inst* u : i->users)
      if (u->op != ::Op::DbgValue && (u->op != ::Op::Store || u->args[0] == i || u->size != floatBits(i->ty) / 8))
        return false;
    return true;
  }
  // v(i) = t in i's format, through memory (the registers' own as it is)
  RIVR_NOINLINE void round(Inst* i, u32 t) {
    if (i->ty == IT_F128 || stored(i)) {
      putMov(v(i), t);
      return;
    }
    u32 ts = tmpSlot(), k = xkind(i->ty);
    putSlotSt(XST, t, ts, 0, k);
    putSlotLd(XLD, v(i), ts, 0, k);
  }
  // v(i) = t, an arithmetic result: rounded with -mieee
  RIVR_NOINLINE void result(Inst* i, u32 t) {
    if (ieee)
      round(i, t);
    else if (t != v(i))
      putMov(v(i), t);
  }
  // values that hold no more than their type: from memory, constants, conversions
  RIVR_NOINLINE static bool exact(Inst* a) {
    switch (a->op) {
    case ::Op::Const:
    case ::Op::Arg:
    case ::Op::Load:
    case ::Op::FConv:
    case ::Op::Bitcast: return true;
    case ::Op::IToF: return a->args.n == 1 && a->ty != IT_F32;
    default: return false;
    }
  }
  RIVR_NOINLINE void fconst32(u32 d, Inst* c) {
    bool s = c->ty == IT_F32;
    u64 bits = s ? (u64)(u32)c->imm : (u64)c->imm;
    if (!x87(d)) {
      putPoolLoad(LDF, d, bits, s ? 4 : 8);
      return;
    }
    // +0.0 and 1.0 by fldz and fld1
    if (!bits || bits == (s ? 0x3F800000ull : 0x3FF0000000000000ull)) {
      MInst& m = putP(XCONST);
      m.nd = 1;
      m.r[0] = d;
      m.imm = bits != 0;
      return;
    }
    putPoolLoad(XLD, d, bits, s ? 4 : 8);
  }
  RIVR_NOINLINE void ldcw(u32 word) {
    MInst& m = putP(XLDCW);
    m.flags = MF_DATA;
    m.sym = T->poolEntry(M, word, 2);
    if (m32 && T->pic)
      poolBase(m);
  }
  RIVR_NOINLINE void cwAt(u16 op) {
    MInst& m = putP(op);
    m.nu = 1;
    m.r[0] = RSP;
    m.flags = MF_FRAME;
    m.sym = cwSlot;
  }
  RIVR_NOINLINE void entry32() {
    for (u32 k = 0; k < countof(scaleV) && scales; k++) {
      scaleV[k] = newV(RC_X87);
      putPoolLoad(XLD, scaleV[k], 1ull << 63, 10, (u16)(16383 + (k ? 15360 : -15360))).aux &= ~(u32)XK_POOL;
    }
    if (!cw)
      return;
    cwSlot = mf.slots.n;
    mf.slots.push(MSlot{2, 2, 0});
    cwAt(XSTCW);
    if (pc)
      ldcw(cwWord(pc, false));
  }
  void ret32() {
    if (pc)
      cwAt(XLDCW);
  }
  // the integer word r through the slot as an x87 value (unsigned: as the
  // low half of a 64-bit integer)
  RIVR_NOINLINE void ild(u32 d, u32 r, bool sign) {
    u32 ts = tmpSlot();
    putSlotSt(ST32, r, ts);
    if (!sign)
      putSlotSt(STI32, 0, ts, 4).nu = 1;
    putSlotLd(XLD, d, ts, 0, sign ? XK_I32 : XK_I64);
  }
  // the control word back after a switch: the function's or the caller's
  RIVR_NOINLINE void cwRestore() {
    if (pc)
      ldcw(cwWord(pc, false));
    else
      cwAt(XLDCW);
  }
  // d = a op the pool's f32 constant of these bits
  RIVR_NOINLINE void xopPool(u32 d, u32 a, u32 bits, u32 op) {
    MInst m = mRR(XOPM, d, a);
    m.aux = op | XK_F32 << 4;
    m.flags = MF_DATA;
    m.sym = T->poolEntry(M, bits, 4);
    if (m32 && T->pic)
      poolBase(m);
    put(m);
  }
  // the integer of two words (FT_FCVT64) through a slot as an x87 value
  // (fild is exact); unsigned ones get 2^64 added where the top bit is set
  // (the f32 constant by that bit's mask, beside them), exact at 64-bit
  // precision, which f32 and f128 results switch to under -mieee (from 53
  // bits, an f32 sum would round twice); one rounding by the store to the
  // type under -mieee, else where the value is stored or converted
  RIVR_NOINLINE void itof64(Inst* i) {
    bool u = !i->sign, p64 = u && ieee && i->ty != IT_F64;
    u32 t = newV(RC_X87);
    if (memLoad(i->args[0]) && memLoad(i->args[1])) {
      xldMem(t, i->args[0], XK_I64);
      done64(i, t);
      return;
    }
    u32 lo = reg(i->args[0]), hi = reg(i->args[1]), ts = tmpSlot(u ? 16 : 8);
    putSlotSt(ST32, lo, ts, 0);
    putSlotSt(ST32, hi, ts, 4);
    if (u) {
      u32 c = newV();
      putMv(c, hi);
      put2i(SARI, c, 31);
      put2i(ANDI, c, 0x5F800000);
      putSlotSt(ST32, c, ts, 8);
    }
    if (p64)
      ldcw(cwWord(false, false));
    putSlotLd(XLD, t, ts, 0, XK_I64);
    if (u) {
      u32 s = newV(RC_X87);
      MInst& m = putR(XOPM, s, t, RSP);
      m.flags = MF_FRAME;
      m.sym = ts;
      m.imm = 8;
      m.aux = XA_ADD | XK_F32 << 4;
      t = s;
    }
    if (p64)
      cwRestore();
    done64(i, t);
  }
  // i's x87 value t in i's type
  RIVR_NOINLINE void done64(Inst* i, u32 t) {
    if (sseF(i->ty))
      xfer(v(i), t, i->ty);
    else
      result(i, t);
  }
  // d = the x87 value of kind k that the folded load l reads
  RIVR_NOINLINE void xldMem(u32 d, Inst* l, u32 k) {
    MInst m = mLd(XLD, d, 0, 0);
    m.aux = k;
    memAt(m, l, 1);
    put(m);
  }
  // the other half of a pair's conversion in i's block
  RIVR_NOINLINE static Inst* half(Inst* i) {
    Inst* h = nullptr;
    if (i->op != ::Op::FToI || !i->imm)
      return h;
    for (Inst* u : i->args[0]->users)
      if (u != i && !u->dead && u->op == ::Op::FToI && u->imm == 3 - i->imm && u->sign == i->sign && u->bb == i->bb)
        h = u;
    return h;
  }
  // FToI on the x87 through a slot: fisttp (SSE3), else fistp under a
  // control word rounding toward zero. Unsigned words and integers of two
  // words convert as 64-bit integers, unsigned ones from 2^63 on as x - 2^63
  // with the top bit back where the signed conversion gives its indefinite
  // 2^63 (as the SSE sequence); a pair's halves at once
  Vec<u8> cvtDone;
  RIVR_NOINLINE void fist(Inst* i) {
    if (!cvtDone.n)
      cvtDone.assign(f.nextId, 0);
    if (cvtDone[i->id])
      return;
    Inst *a = i->args[0], *sib = half(i);
    if (sib)
      cvtDone[sib->id] = 1;
    u32 x = memLoad(a) ? newV(RC_X87) : reg(a);
    if (memLoad(a))
      xldMem(x, a, a->ty == IT_F32 ? XK_F32 : XK_F64);
    else if (!x87(x)) {
      u32 t = newV(RC_X87);
      xfer(t, x, a->ty);
      x = t;
    }
    bool wide = i->imm || !i->sign, big = i->imm && !i->sign, tt = unit & EXT_SSE3;
    bool p64 = big && ieee && a->ty == IT_F128;
    u32 ts = tmpSlot(big ? 16 : 8), vals[] = {x, 0};
    if (big) {
      vals[1] = newV(RC_X87);
      if (p64)
        ldcw(cwWord(false, false));
      xopPool(vals[1], x, 0x5F000000, XA_SUB);
    }
    if (!tt)
      ldcw(cwWord(pc, true));
    // the difference first, from the top of the stack
    for (u32 k = big ? 2 : 1; k-- > 0;)
      putSlotSt(XST, vals[k], ts, 8 * k, (wide ? XK_I64 : XK_I32) | (tt ? (u32)XK_TRUNC : 0u));
    if (!tt || p64)
      cwRestore();
    u32 m = 0;
    if (big) {
      m = newV();
      putSlotLd(LD32U, m, ts, 4);
      put2i(SARI, m, 31);
    }
    for (Inst* o : {i, sib}) {
      if (!o)
        continue;
      u32 w = o->imm == 2 ? 4 : 0, d = v(o);
      putSlotLd(LD32U, d, ts, w);
      if (big) {
        u32 r = newV();
        putSlotLd(LD32U, r, ts, 8 + w);
        put2(AND, r, m);
        put2(OR, d, r);
      }
    }
  }
  RIVR_NOINLINE void ahop(u32 k, u32 mask) {
    MInst& m = putP(AHOP);
    m.aux = k;
    m.imm = mask;
    m.nu = 1;
    m.r[0] = RAX;
    if (k == 1) {
      m.nd = 1;
      m.nu = 1;
      m.r[1] = RAX;
    }
  }
  // aux: sets the flags, which put() has to see
  RIVR_NOINLINE void xcmp(u32 x, u32 y, u32 aux) {
    MInst c = mP(XCMP);
    c.nu = 2;
    c.r[0] = x;
    c.r[1] = y;
    c.aux = aux;
    put(c);
  }
  RIVR_NOINLINE void xcmp(Inst* x, Inst* y) {
    u32 _h0 = reg(x);
    u32 _h1 = reg(y);
    xcmp(_h0, _h1, !m32 || (unit & EXT_CMOV));
  }
  static u32 xkind(u8 ty) { return ty == IT_F128 ? XK_F80 : ty == IT_F32 ? XK_F32
                                                                         : XK_F64; }

  RIVR_NOINLINE void xchoose(u32 d, u32 x, u32 y, u8 cc) {
    u32 slot = tmpSlot(32), a = newV();
    mf.slots[slot].temp = false;  // address escapes through LEA to XLD
    putSlotSt(XST, x, slot, 0, XK_F80);
    putSlotSt(XST, y, slot, 16, XK_F80);
    if (!m32 || (unit & EXT_CMOV)) {
      u32 b = newV();
      putSlotLd(LEA, a, slot, 16);
      putSlotLd(LEA, b, slot, 0);
      put2(CMOVCC, a, b).imm = cc;
    } else {
      u32 idx = flag(cc ^ 1);
      put2i(SHLI, idx, 4);
      putSlotLd(LEA, a, slot, 0);
      put2(ADD, a, idx);
    }
    putLd(XLD, d, a, 0).aux = XK_F80;
  }

  RIVR_NOINLINE void fop80(Inst* i) {
    Inst* a = i->args[0];
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    u32 x = reg(a), d = v(i);
    switch (i->op) {
    case ::Op::FAdd:
    case ::Op::FSub:
    case ::Op::FMul:
    case ::Op::FDiv: {
      static const u32 ops[] = {XA_ADD, XA_SUB, XA_MUL, XA_DIV};
      xop(d, nullptr, x, nullptr, reg(b), ops[(u32)i->op - (u32)::Op::FAdd]);
      break;
    }
    case ::Op::FMin:
    case ::Op::FMax:
      xcmp(i->op == ::Op::FMin ? b : a, i->op == ::Op::FMin ? a : b);
      xchoose(d, x, reg(b), CA);
      break;
    case ::Op::FNeg:
    case ::Op::FAbs:
    case ::Op::FSqrt:
      putRR(XUN, d, x).aux = i->op == ::Op::FNeg ? XU_CHS : i->op == ::Op::FAbs ? XU_ABS
                                                                                : XU_SQRT;
      break;
    case ::Op::FLt:
    case ::Op::FLe:
    case ::Op::FEq:
    case ::Op::FNe: {
      if (i->op == ::Op::FLt || i->op == ::Op::FLe) {
        xcmp(b, a);
        putMv(d, flag(i->op == ::Op::FLt ? CA : CAE));
      } else {
        xcmp(a, b);
        bool eq = i->op == ::Op::FEq;
        u32 z = flag(eq ? CE : CNE), p = flag(eq ? CNP : CP);
        putMv(d, z);
        put2(eq ? AND : OR, d, p);
      }
      break;
    }
    case ::Op::FConv:
      if (i->ty == a->ty)
        putMov(d, x);
      else
        xfer(d, x, i->ty == IT_F128 ? a->ty : i->ty);
      break;
    case ::Op::IToF: {
      u32 slot = tmpSlot(i->sign ? 8 : 16);
      bool small = a->ty == IT_I32 && i->sign;
      putSlotSt(small ? ST32 : ST64, x, slot);
      if (i->sign) {
        putSlotLd(XLD, d, slot, 0, small ? XK_I32 : XK_I64);
        break;
      }
      u32 n = newV(), sx = newV(RC_X87);
      putMv(n, x);
      put2i(SARI, n, 63);
      put2i(ANDI, n, 0x5f800000);  // 2^64 if the signed load interpreted the sign bit
      putSlotSt(ST32, n, slot, 8);
      putSlotLd(XLD, sx, slot, 0, XK_I64);
      MInst& add = putRR(XOPM, d, sx);
      add.flags = MF_FRAME;
      add.sym = slot;
      add.imm = 8;
      add.aux = XA_ADD | XK_F32 << 4;
      add.nu = 2;
      add.r[2] = RSP;
      break;
    }
    case ::Op::FToI: {
      u32 slot = tmpSlot(16), high = 0;
      if (!i->sign) {
        u32 adjusted = newV(RC_X87), scale = newV(RC_X87), selected = newV(RC_X87);
        putPoolLoad(XLD, scale, 0x5f000000, 4);  // 2^63
        xop(adjusted, nullptr, x, nullptr, scale, XA_SUB);
        xcmp(x, scale, 1);
        xchoose(selected, adjusted, x, CAE);
        high = flag(CAE);
        put2i(SHLI, high, 63);
        x = selected;
      }
      if (unit & EXT_SSE3) {
        putSlotSt(XST, x, slot, 0, XK_I64 | XK_TRUNC);
      } else {
        u32 control = newV();
        MInst& save = putSlotSt(XSTCW, 0, slot, 8);
        save.nu = 1;
        putSlotLd(LD16U, control, slot, 8);
        put2i(ORI, control, 0xc00);  // round toward zero, preserving the other control bits
        putSlotSt(ST16, control, slot, 10);
        putSlotSt(XLDCW, 0, slot, 10).nu = 1;
        putSlotSt(XST, x, slot, 0, XK_I64);
        putSlotSt(XLDCW, 0, slot, 8).nu = 1;
      }
      putSlotLd(i->ty == IT_I32 ? (i->sign ? LD32S : LD32U) : LD64, d, slot);
      if (high)
        put2(OR, d, high);
      break;
    }
    default: fatal("internal: no extended precision form of '%s'", opName(i->op));
    }
  }

  // f128 operations that round to the precision control
  static bool prec64(Inst* i) {
    return i->ty == IT_F128 && (i->op == ::Op::FAdd || i->op == ::Op::FSub || i->op == ::Op::FMul || i->op == ::Op::FDiv || i->op == ::Op::FSqrt);
  }

  // i386 float operations the x87 or memory transfers do; false for those
  // of the SSE registers (fop)
  RIVR_NOINLINE bool fop32(Inst* i) {
    Inst* a = i->args[0];
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    // between the register files through memory, the store rounds
    if (i->op == ::Op::FConv && sseF(i->ty) != sseF(a->ty)) {
      u32 _h0 = reg(a);
      xfer(v(i), _h0, sseF(i->ty) ? i->ty : a->ty);
      return true;
    }
    if (i->op == ::Op::IToF && i->args.n == 2) {
      itof64(i);
      return true;
    }
    // beside vectors: in one of their registers
    if (i->op == ::Op::FRound && !sseF(i->ty)) {
      u32 x = newV(RC_VEC), r = newV(RC_VEC);
      xfer(x, reg(a), i->ty);
      fround(i, r, x, RC_VEC);
      xfer(v(i), r, i->ty);
      return true;
    }
    // an unsigned word from an SSE register by the SSE sequence (fop)
    if (i->op == ::Op::FToI && (i->imm || !sseF(a->ty))) {
      fist(i);
      return true;
    }
    if (i->op == ::Op::IToF && !i->sign && sseF(i->ty)) {
      u32 t = newV(RC_X87);
      ild(t, reg(a), false);
      xfer(v(i), t, i->ty);
      return true;
    }
    if (i->op == ::Op::FConv && i->ty == a->ty && sseF(a->ty)) {
      putMov(v(i), reg(a));
      return true;
    }
    if (sseF(i->op == ::Op::IToF ? i->ty : a->ty))
      return false;
    // -mieee computes at 53 bits, f128 at 64
    bool f32 = i->ty == IT_F32, p64 = ieee && prec64(i);
    if (p64)
      ldcw(cwWord(false, false));
    switch (i->op) {
    case ::Op::FAdd:
    case ::Op::FSub:
    case ::Op::FMul:
    case ::Op::FDiv: {
      static const u32 ops[] = {XA_ADD, XA_SUB, XA_MUL, XA_DIV};
      bool sc = ieee && i->ty == IT_F64 && (i->op == ::Op::FMul || i->op == ::Op::FDiv);
      u32 op = ops[(int)i->op - (int)::Op::FAdd], t = ieee ? newV(RC_X87) : v(i);
      if (!sc)
        xop(t, a, 0, b, 0, op);
      else if (memLoad(a) || memLoad(b)) {
        // the register operand scaled; a quotient's denominator scales up
        bool rev = memLoad(a);
        u32 s = newV(RC_X87);
        scale(s, reg(rev ? b : a), i->op == ::Op::FDiv && rev ? 15360 : -15360);
        xop(t, rev ? a : nullptr, s, rev ? nullptr : b, s, op);
      } else {
        u32 s = newV(RC_X87);
        scale(s, reg(a), -15360);
        xop(t, nullptr, s, b, 0, op);
      }
      if (sc) {
        u32 s = newV(RC_X87);
        scale(s, t, 15360);
        t = s;
      }
      result(i, t);
      break;
    }
    // contraction (FT_MADD): the product at 53 bits in the x87's exponent
    // range, neither scaled nor stored, then the sum rounded as any result;
    // -(x y) + c = c - x y, x y - c, -(x y) - c = -(x y + c)
    case ::Op::FMA: {
      u32 neg = 0;
      Inst *x = fmaArg(i, 0, neg), *y = fmaArg(i, 1, neg), *c = fmaArg(i, 2, neg);
      u32 p = newV(RC_X87), t = newV(RC_X87);
      xop(p, x, 0, y, 0, XA_MUL);
      if (neg == 1)
        xop(t, c, 0, nullptr, p, XA_SUB);
      else
        xop(t, nullptr, p, c, 0, neg == 2 ? XA_SUB : XA_ADD);
      if (neg == 3) {
        u32 n = newV(RC_X87);
        MInst& m = putRR(XUN, n, t);
        m.aux = XU_CHS;
        t = n;
      }
      result(i, t);
      break;
    }
    case ::Op::FMin:
    case ::Op::FMax: {
      u32 rx = reg(a), ry = reg(b);
      xcmp(i->op == ::Op::FMin ? b : a, i->op == ::Op::FMin ? a : b);
      u8 cc = CA;
      if (!(unit & EXT_CMOV)) {
        ahop(0, 0x41);
        cc = CE;
      }
      xchoose(v(i), rx, ry, cc);
      break;
    }
    case ::Op::FNeg:
    case ::Op::FAbs:
    case ::Op::FSqrt: {
      bool sq = ieee && i->op == ::Op::FSqrt && f32;
      u32 ra = reg(a), t = sq ? newV(RC_X87) : v(i);
      MInst& m = putRR(XUN, t, ra);
      m.aux = i->op == ::Op::FNeg ? XU_CHS : i->op == ::Op::FSqrt ? XU_SQRT
                                                                  : XU_ABS;
      if (sq)
        round(i, t);
      break;
    }
    // without fucomi the condition codes in ah: C0 (0x01) is CF's, C2
    // (0x04) PF's, C3 (0x40) ZF's
    case ::Op::FLt:
    case ::Op::FLe:
      xcmp(b, a);
      if (!(unit & EXT_CMOV)) {
        ahop(0, i->op == ::Op::FLt ? 0x41 : 0x01);
        putMv(v(i), flag(CE));
        break;
      }
      putMv(v(i), flag(i->op == ::Op::FLt ? CA : CAE));
      break;
    case ::Op::FEq:
    case ::Op::FNe: {
      if (dies(b, i) && !dies(a, i))
        std::swap(a, b);
      xcmp(a, b);
      bool eq = i->op == ::Op::FEq;
      if (!(unit & EXT_CMOV)) {
        ahop(1, 0x44);
        ahop(2, 0x40);
        putMv(v(i), flag(eq ? CE : CNE));
        break;
      }
      u32 x = flag(eq ? CE : CNE), y = flag(eq ? CNP : CP);
      putMv(v(i), x);
      put2(eq ? AND : OR, v(i), y);
      break;
    }
    // fild is exact, an f32 result has excess bits
    case ::Op::IToF: {
      u32 t = f32 && ieee ? newV(RC_X87) : v(i);
      ild(t, reg(a), i->sign);
      if (f32)
        result(i, t);
      break;
    }
    // a cast rounds to its type (also to the same one) where the value may be wider
    case ::Op::FConv:
      if (i->ty < a->ty || (!ieee && !exact(a)))
        round(i, reg(a));
      else
        putMov(v(i), reg(a));
      break;
    default: fatal("internal: no x87 form of '%s'", opName(i->op));
    }
    if (p64)
      cwRestore();
    return true;
  }
};

// The entry's instruction op moves to the blocks of the least total frequency
// that dominate its uses, the latest of equal ones: bottom up over the
// dominator tree a block or the best places below it; one place unless many
template <class F>
static void placeUses(MFunc& mf, u16 op, bool many, F uses) {
  const DomTree& D = blockDominators(mf);
  const Vec<double>& freq = blockFreqs(mf).freq;
  u32 nb = mf.blocks.n;
  Vec<double> cost;  // of the uses below and in the block, -1: none
  Vec<u32> below;    // children with uses
  Vec<u8> here;
  cost.assign(nb, -1);
  below.assign(nb, 0);
  here.assign(nb, 0);
  for (u32 b = 0; b < nb; b++) {
    for (const MInst& m : mf.blocks[b].insts)
      here[b] |= !(m.flags & MF_DBG) && uses(m);
    if (here[b] && b && !D.has(b))
      return;  // unreachable code: the entry's
  }
  for (u32 k = D.rpo.n; k-- > 0;) {
    u32 b = D.rpo[k];
    here[b] |= below[b] && ((!many && below[b] > 1) || cost[b] > freq[b]);
    if (here[b])
      cost[b] = freq[b];
    if (!b || cost[b] < 0)
      continue;
    u32 p = (u32)D.idom[b];
    cost[p] = (below[p]++ ? cost[p] : 0) + cost[b];
  }
  Vec<MInst>& entry = mf.blocks[0].insts;
  u32 at = 0;
  while (at < entry.n && entry[at].op != op)
    at++;
  if (here[0] || cost[0] < 0 || at == entry.n)
    return;
  MInst p = entry[at];
  entry.erase(at);
  for (u32 b : D.rpo) {
    bool above = b && here[(u32)D.idom[b]];
    if (here[b] && !above)
      mf.blocks[b].insts.insert(0, p);
    here[b] |= above;
  }
}

}  // namespace

void X86::isel(IRModule& m, IRFunc& f, MFunc& mf) {
  // vectors and floats share the xmm registers (ymm with AVX2, zmm with
  // AVX-512, zmm16-31 first unless packed FP math fits VEX.128): vectors from xmm6 up, floats from xmm5
  // down; the spill scratch pair after them (RegInfo::scratchFree). MMX:
  // mm0-mm5 and mm6, mm7. i386: xmm0-xmm5, scalar floats then on the x87
  bool vec = false;
  for (Block* b : f.blocks)
    for (Inst* i : b->insts)
      vec |= isVecTy(i->ty);
  Sel s(m, f, mf);
  s.unit = ext;
  if (vec && (s.evex() || s.avx() || s.avx1())) {
    s.opBytes.assign(f.nextId, 0);
    for (u32 j = f.blocks.n; j-- > 0;)
      s.narrowOps(f.blocks[j]);
  }
  if (vec && (ext & (EXT_MMX | EXT_3DNOW))) {
    for (u32 r = 0; r < 6; r++)
      mf.order[RC_VEC].push(MM0 + r);
  } else if (vec && m32) {
    for (u32 r = 0; r < 6; r++)
      mf.order[RC_VEC].push(XMM0 + r);
  } else if (vec) {
    bool lowFirst = s.maxOpBytes == 16;
    auto high = [&]() {
      if (s.evex())
        for (u32 r = 0; r < 16; r++)
          mf.order[RC_VEC].push(ZMM16 + r);
    };
    if (!lowFirst)
      high();
    auto low = [&](u8 c, u32 r) {
      if (r != ri.scratch[c][0] && r != ri.scratch[c][1])
        mf.order[c].push(r);
    };
    for (u32 r = 0; r < 16; r++)
      low(RC_VEC, XMM0 + (r < 8 ? (r + 6) % 8 : r));  // those without a REX prefix first
    if (lowFirst)
      high();
    for (u32 r = 16; r-- > 0;)
      low(RC_FP, XMM0 + (r + 6) % 16);
  }
  s.m32 = m32;
  s.inargOff = s.m32 ? 4 : 8;
  s.picObject = object && pic && !m32 && !pe && !macho;
  s.scal = vec && !(ext & (EXT_MMX | EXT_3DNOW)) ? 0 : ext;
  s.T = this;
  s.tgt = this;
  s.ieee = ieee;
  // i386: x87 arithmetic rounds at 53 bits (-mieee), conversions truncate
  if (m32) {
    bool conv = false;
    for (Block* b : f.blocks)
      for (Inst* i : b->insts) {
        u8 t = i->op == ::Op::IToF || !i->args.n ? i->ty : i->args[0]->ty;
        if (i->dead || !isFloatTy(t))
          continue;
        // fistp without SSE3; unsigned pairs and f128 at 64 bits under -mieee
        conv |= i->op == ::Op::FToI && (i->imm || !s.sseF(t)) && !(ext & EXT_SSE3);
        conv |= ieee && ((i->op == ::Op::IToF && i->args.n == 2 && !i->sign && t != IT_F64) || (t == IT_F128 && (i->op == ::Op::FToI || s.prec64(i))));
        if (t == IT_F128)
          continue;
        if (s.sseF(t))
          continue;
        switch (i->op) {
        case ::Op::FMul:
        case ::Op::FDiv:
          s.pc |= ieee;
          s.scales |= ieee && t == IT_F64;
          break;
        case ::Op::FAdd:
        case ::Op::FSub:
        case ::Op::FSqrt: s.pc |= ieee; break;
        default: break;
        }
      }
    s.cw = s.pc || conv;
  }
  s.vecUsed = vec;
  bool mm = ext & (EXT_MMX | EXT_3DNOW);
  s.vec = mm ? vecForms : vecForms + N3DNOW;
  s.nvec = mm ? NVEC - NSSEF : NVEC - N3DNOW;
  if (m.level) {
    s.initMuxFold();
    if (f.blocks.n > 1 || (f.blocks.n == 1 && f.blocks[0]->succs.n))
      s.findLoops();
  }
  mf.jitCC = (f.abi.cc ? f.abi.cc : m.cc) == CC_JIT;
  // the frame pointer of alloca, and of the realignment for slots above
  // stackAlign (finalize's condition)
  bool over = false;
  for (Slot& sl : f.slots)
    over |= sl.align > stackAlign;
  if (f.hasAlloca || (over && realign))
    reserveRegs(mf, RC_INT, RBP);
  s.run();
  if (!m32 && mf.jitCC) {
    // When a CC_JIT region makes helper calls, allocate caller-saved regs first
    // for short-lived temporaries so callee-saved RBX/RBP stay free for values
    // live across calls.
    static const u8 jitOrderLeaf[] = {RBX, RBP, RAX, RCX, RDX, RSI, RDI, R8, R9, R14, R15, R13, R12};
    static const u8 jitOrderCall[] = {RAX, RCX, RDX, RSI, RDI, R8, R9, RBX, RBP, R14, R15, R13, R12};
    const u8* ord = mf.hasCalls ? jitOrderCall : jitOrderLeaf;
    for (u32 i = 0; i < countof(jitOrderLeaf); i++)
      mf.order[RC_INT].push(ord[i]);
  }
  if (s.pcb)
    placeUses(mf, PCBASE, false, [&](const MInst& m) {
      bool use = false;
      for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++)
        use |= m.r[j] == s.pcb;
      return use;
    });
  if (s.cw && !s.pc)
    placeUses(mf, XSTCW, true, [&](const MInst& m) { return m.op == XLDCW && !(m.flags & MF_DATA) && m.sym == s.cwSlot; });
  // the instructions on mm registers (x87.cc keeps the x87 empty there)
  if ((m32 || longDouble == RF_X87) && mm && vec)
    for (MBlock& b : mf.blocks)
      for (MInst& x : b.insts) {
        if (x.flags & MF_DBG)
          continue;
        for (u32 j = 0; j < (u32)x.nd + x.nu; j++)
          if (isVreg(x.r[j]) && mf.vregClass(x.r[j]) == RC_VEC)
            x.flags |= MF_TGT;
      }
}

}  // namespace x86
