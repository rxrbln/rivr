// rivr - 32-bit ARM instruction selection
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "arm32.h"
#include "codegen/arm/neon.h"
#include "codegen/isel.h"

namespace arm32 {

static u32 fprec(u8 ty) { return ty == IT_F64 ? 1 : ty == IT_F16 ? 2
                                                                 : 0; }

// the 8-bit VFP immediate of a float (prec: 0 f32, 1 f64, 2 f16), or -1: +-(16..31) / 16 * 2^(-3..4)
static i32 vfpImm(u64 bits, u32 prec) {
  u32 sbit = prec == 1 ? 63 : prec == 2 ? 15
                                        : 31;
  u32 ebits = prec == 1 ? 11 : prec == 2 ? 5
                                         : 8;
  u32 fbits = prec == 1 ? 52 : prec == 2 ? 10
                                         : 23;
  u32 sign = (u32)(bits >> sbit) & 1;
  u64 frac = bits & ((1ull << fbits) - 1);
  u32 e = (u32)(bits >> fbits) & ((1u << ebits) - 1);
  if (frac & ((1ull << (fbits - 4)) - 1))
    return -1;
  // exponent bits: NOT(b), then b repeated ebits - 3 times, then cd
  u32 b = e >> (ebits - 2) & 1, rep = (e >> 2) & ((1u << (ebits - 3)) - 1);
  if ((e >> (ebits - 1) & 1) == b || rep != (b ? (1u << (ebits - 3)) - 1 : 0))
    return -1;
  return (i32)(sign << 7 | b << 6 | (e & 3) << 4 | (u32)(frac >> (fbits - 4)));
}

// NEON, lane sizes from vecPut (ARM DDI 0406C, A8.8); no 64-bit integer
// lanes on 32-bit words, no vmul.i64 or vneg.s64 in ARMv7
const u8 VL_W = VL_8 | VL_16 | VL_32;
static const VecForm neonForms[] = {
    {::Op::Add, VL_W, VS_BIN, NADD},
    {::Op::UAvg, VL_8 | VL_16, VS_BIN, NRHADDU},
    {::Op::UAbd, VL_8 | VL_16 | VL_32, VS_BIN, NABDU},
    {::Op::Sub, VL_W, VS_BIN, NSUB},
    {::Op::Mul, VL_W, VS_BIN, NMUL},
    {::Op::And, VL_INT | VL_FLOAT | VL_F16, VS_BIN, NAND},
    {::Op::Or, VL_INT | VL_FLOAT | VL_F16, VS_BIN, NORR},
    {::Op::Xor, VL_INT | VL_FLOAT | VL_F16, VS_BIN, NEOR},
    {::Op::UAddSat, VL_W, VS_BIN, NQADDU},
    {::Op::MulHRS, VL_16, VS_BIN, NQRDMULH},
    {::Op::Eq, VL_W, VS_BIN, NCEQ},
    {::Op::LtU, VL_W, VS_REV, NCGTU},
    {::Op::Not, VL_INT | VL_FLOAT | VL_F16, VS_UN, NMVN},
    {::Op::Neg, VL_W, VS_UN, NNEG},
    {::Op::Bswap, VL_16 | VL_32 | VL_64, VS_UN, NREVB},
    {::Op::Abs, VL_W, VS_UN, NABS},
    {::Op::SMin, VL_W, VS_BIN, NMIN},
    {::Op::SMax, VL_W, VS_BIN, NMAX},
    {::Op::UMin, VL_W, VS_BIN, NMINU},
    {::Op::UMax, VL_W, VS_BIN, NMAXU},
    {::Op::Shl, VL_W, VS_SHIFT, NSHL},
    {::Op::ShrL, VL_W, VS_SHIFT, NSHRU},
    {::Op::ShrA, VL_W, VS_SHIFT, NSHRS},
    {::Op::FAdd, VL_F32 | VL_F16, VS_BIN, NFADD},
    {::Op::FSub, VL_F32 | VL_F16, VS_BIN, NFSUB},
    {::Op::FMul, VL_F32 | VL_F16, VS_BIN, NFMUL},
    {::Op::FNeg, VL_F32 | VL_F16, VS_UN, NFNEG},
    {::Op::FAbs, VL_F32 | VL_F16, VS_UN, NFABS},
    {::Op::FEq, VL_F32 | VL_F16, VS_BIN, NFCEQ},
    {::Op::FLt, VL_F32 | VL_F16, VS_REV, NFCGT},
    {::Op::FLe, VL_F32 | VL_F16, VS_REV, NFCGE},
    {::Op::FMin, VL_F32 | VL_F16, VS_BIN, NFMIN},
    {::Op::FMax, VL_F32 | VL_F16, VS_BIN, NFMAX},
    {::Op::IToF, VL_F32, VS_UN, NCVTFS},
    {::Op::FToI, VL_32, VS_UN, NCVTSF},
};

using Shrn = NeonShrn;

// upper bound on |x| and non-negativity for sound vqmovun folding
RIVR_NOINLINE static i64 neonAbsBound(Inst* x, u32 d = 0) {
  const i64 UNK = 1ll << 40;
  if (d > 10)
    return UNK;
  if (((x->op == ::Op::VLoad && x->imm < 2) || x->op == ::Op::VField) && x->size <= 2)
    return x->sign ? (1ll << (8 * x->size - 1)) : (1ll << (8 * x->size)) - 1;
  if (x->op == ::Op::Abs)
    return neonAbsBound(x->args[0], d + 1);
  if (x->op == ::Op::Shl && ISel::isC(x->args[1]) && x->args[1]->imm >= 0 && x->args[1]->imm <= 4) {
    i64 b0 = neonAbsBound(x->args[0], d + 1);
    return b0 >= UNK ? UNK : b0 << x->args[1]->imm;
  }
  if (x->op == ::Op::Add || x->op == ::Op::Sub) {
    i64 b0 = neonAbsBound(x->args[0], d + 1), b1 = neonAbsBound(x->args[1], d + 1);
    return b0 >= UNK || b1 >= UNK ? UNK : b0 + b1;
  }
  return UNK;
}

static bool neonNonNeg(Inst* x, i64 lim) {
  if (((x->op == ::Op::VLoad && x->imm < 2) || x->op == ::Op::VField) && !x->sign && x->size < laneBytes(x->ty))
    return neonAbsBound(x) <= lim;
  if (x->op == ::Op::Abs)
    return neonAbsBound(x->args[0]) <= lim;
  if (x->op == ::Op::Add)
    return neonNonNeg(x->args[0], lim) && neonNonNeg(x->args[1], lim) &&
           neonAbsBound(x->args[0]) + neonAbsBound(x->args[1]) <= lim;
  return false;
}

namespace {

struct Sel : ISel {
  struct NPost {
    Inst *base = nullptr, *step = nullptr;
    u32 gid = 0;
    u8 post = 0;
  };
  ARM32& T;
  Vec<Shrn> vshrn;
  Vec<u8> vskip, vnarrow, wmul, wadd, wshl, invMask;
  Vec<NPost> npost;
  Vec<u32> npostReg;
  Sel(IRModule& m, IRFunc& fn, MFunc& out, ARM32& t) : ISel(m, fn, out), T(t) {
    tgt = &t;
    spReg = SP;
    slotOp = ADDI;
    laOp = P_LA;
    tlsOp = P_TLS;
    lafOp = P_LAF;
    stLdW = LDR;
    stStW = STR;
    stLdF32 = VLDRS;
    stStF32 = VSTRS;
    stLdF64 = VLDRD;
    stStF64 = VSTRD;
    vec = neonForms;
    nvec = countof(neonForms);
    if (T.ext & EXT_NEON)
      analyzeNeon();
  }

  RIVR_NOINLINE void analyzeNeon() {
    bool any = false;
    for (Block* b : f.blocks)
      for (Inst* i : b->insts)
        if (!i->dead && (isVecTy(i->ty) || i->op == ::Op::VStore))
          any = true;
    if (!any)
      return;
    vshrn.resize(f.nextId);
    vskip.resize(f.nextId);
    vnarrow.resize(f.nextId);
    wmul.resize(f.nextId);
    wadd.resize(f.nextId);
    wshl.resize(f.nextId);
    invMask.resize(f.nextId);
    auto splatConst = [](Inst* x, u32 bytes, u64 val) { return neonSplatConst(x, 8 * bytes, val); };
    // 1. narrowing shifts (vshrn / vrshrn) and saturating narrow (vqmovun) absorbed into narrowing stores
    for (Block* b : f.blocks)
      for (Inst* i : b->insts) {
        if (i->dead || i->op != ::Op::VStore)
          continue;
        u32 n = i->imm >= 2 ? (u32)i->imm : 1;
        for (u32 k = 0; k < n; k++) {
          Inst* val = i->args[1 + k];
          if (!isVecTy(val->ty) || isVecFloat(val->ty) || i->size >= laneBytes(val->ty))
            continue;
          u32 nb = laneBytes(val->ty) / 2;
          if (Inst* src = neonMatchClamp(val, b, 8 * nb, true)) {
            i64 lim = (1ll << (16 * nb - 1)) - 1;
            if (neonNonNeg(src, lim)) {
              vskip[val->id] = 1;
              vshrn[val->id] = Shrn{src, 0, 0, 1};
              continue;
            }
          }
          neonMatchShrn(val, b, 8 * nb, vskip, vshrn[val->id]);
        }
      }
    // 2. widening mul/add/sub (vmull/vmlal/vmlsl, vaddl/vaddw/vsubl/vsubw) and u8/u16 255-a -> vmvn
    auto narrowLoad = [](Inst* x) {
      return ((x->op == ::Op::VLoad && x->imm < 2) || x->op == ::Op::VField) && x->size < laneBytes(x->ty);
    };
    auto narrowNot = [&](Inst* x) {
      if (x->op != ::Op::Sub || (x->ty != IT_V16 && x->ty != IT_V32) || vskip[x->id])
        return false;
      Inst* v = x->args[1];
      u32 nb = laneBytes(x->ty) / 2;
      return ((v->op == ::Op::VLoad && v->imm < 2) || v->op == ::Op::VField) && !v->sign && v->size == nb &&
             splatConst(x->args[0], 2 * nb, (1ull << (8 * nb)) - 1);
    };
    auto narrowFit = [&](Inst* x, u32 L, bool sgn) {
      return vnarrow[x->id] == 2 ? !sgn : neonNarrowFit(x, L, sgn);
    };
    for (Block* b : f.blocks)
      for (Inst* i : b->insts) {
        if (i->dead || (i->ty != IT_V16 && i->ty != IT_V32) || !realUsers(i))
          continue;
        if (narrowNot(i))
          vnarrow[i->id] = 2;
        else if (narrowLoad(i) || (i->op == ::Op::VSplat && isC(i->args[0])))
          vnarrow[i->id] = 1;
      }
    auto isMulAcc = [&](Inst* s) { return vecFused(s, s->args[1]) || vecFused(s, s->args[0]); };
    for (bool chg = true; chg;) {
      chg = false;
      wmul.fill(0);
      wadd.fill(0);
      wshl.fill(0);
      for (Block* b : f.blocks)
        for (Inst* u : b->insts) {
          if (u->dead || (u->ty != IT_V16 && u->ty != IT_V32) || vskip[u->id] || vnarrow[u->id] == 2)
            continue;
          u32 L = lanes(u->ty);
          if (u->op == ::Op::Mul) {
            Inst *a = u->args[0], *c = u->args[1];
            if (!vnarrow[a->id] || !vnarrow[c->id] || (a->op == ::Op::VSplat && c->op == ::Op::VSplat))
              continue;
            if (narrowFit(a, L, false) && narrowFit(c, L, false))
              wmul[u->id] = 1;
            else if (narrowFit(a, L, true) && narrowFit(c, L, true))
              wmul[u->id] = 2;
          } else if ((u->op == ::Op::Add || u->op == ::Op::Sub) && !isMulAcc(u)) {
            Inst *a = u->args[0], *c = u->args[1];
            bool na = vnarrow[a->id] && a->op != ::Op::VSplat, nc = vnarrow[c->id] && c->op != ::Op::VSplat;
            if (na && nc) {
              if (narrowFit(a, L, false) && narrowFit(c, L, false))
                wadd[u->id] = 1;
              else if (narrowFit(a, L, true) && narrowFit(c, L, true))
                wadd[u->id] = 2;
            } else if (nc || (na && u->op == ::Op::Add)) {
              Inst* x = nc ? c : a;
              if (narrowFit(x, L, false))
                wadd[u->id] = 3;
              else if (narrowFit(x, L, true))
                wadd[u->id] = 4;
            }
          } else if (u->op == ::Op::Shl && isC(u->args[1]) && vnarrow[u->args[0]->id] && u->args[0]->op != ::Op::VSplat) {
            u32 nb = 8u << (L - 1);
            if (u->args[1]->imm >= 1 && u->args[1]->imm < (i64)nb) {
              if (narrowFit(u->args[0], L, false))
                wshl[u->id] = 1;
              else if (narrowFit(u->args[0], L, true))
                wshl[u->id] = 2;
            }
          }
        }
      for (Block* b : f.blocks)
        for (Inst* i : b->insts) {
          if (!vnarrow[i->id])
            continue;
          bool ok = vnarrow[i->id] != 2 || vnarrow[i->args[1]->id] == 1;
          for (Inst* u : i->users) {
            if (u->op == ::Op::DbgValue)
              continue;
            bool used = wmul[u->id] || wshl[u->id] || (vnarrow[u->id] == 2 && u->args[1] == i) ||
                        (wadd[u->id] && i->op != ::Op::VSplat &&
                         (wadd[u->id] <= 2 || u->op == ::Op::Add || u->args[1] == i));
            if (!used)
              ok = false;
          }
          if (!ok) {
            vnarrow[i->id] = 0;
            chg = true;
          }
        }
    }
    // 3. -1 < x (x >= 0) only feeding VAll/VFirst (directly or through Phis):
    // store the inverted mask x < 0 directly via vclt #0, skipping vdup -1 and vceq #0
    for (Block* b : f.blocks)
      for (Inst* i : b->insts)
        if (!i->dead && i->op == ::Op::LtS && isVecTy(i->ty) && !isVecFloat(i->ty) && realUsers(i) &&
            splatConst(i->args[0], laneBytes(i->ty), (1ull << (8 * laneBytes(i->ty))) - 1))
          invMask[i->id] = 1;
    for (bool c = true; c;) {
      c = false;
      for (Block* b : f.blocks)
        for (Inst* i : b->insts)
          if (!i->dead && (i->op == ::Op::Phi || i->op == ::Op::And) && isVecTy(i->ty) && !invMask[i->id] && realUsers(i)) {
            bool all = true;
            for (Inst* a : i->args)
              if (!invMask[a->id])
                all = false;
            if (all) {
              invMask[i->id] = 1;
              c = true;
            }
          }
    }
    for (bool c = true; c;) {
      c = false;
      for (Block* b : f.blocks)
        for (Inst* i : b->insts)
          if (invMask[i->id]) {
            bool ok = true;
            for (Inst* u : i->users)
              if (u->op != ::Op::DbgValue && u->op != ::Op::VAll && u->op != ::Op::VFirst &&
                  !((u->op == ::Op::Phi || u->op == ::Op::And) && invMask[u->id]))
                ok = false;
            if (!ok) {
              invMask[i->id] = 0;
              c = true;
            }
          }
    }
    // defer vclt #0 past And trees: (a < 0) | (b < 0) == (a | b) < 0
    for (Block* b : f.blocks)
      for (Inst* i : b->insts)
        if (invMask[i->id] == 1 && (i->op == ::Op::LtS || i->op == ::Op::And))
          invMask[i->id] = 2;
    for (bool c = true; c;) {
      c = false;
      for (Block* b : f.blocks)
        for (Inst* i : b->insts)
          if (invMask[i->id] == 2) {
            bool ok = i->op != ::Op::And || (invMask[i->args[0]->id] == 2 && invMask[i->args[1]->id] == 2);
            for (Inst* u : i->users)
              if (u->op == ::Op::Phi || (u->op == ::Op::And && invMask[u->id] != 2))
                ok = false;
            if (!ok) {
              invMask[i->id] = 1;
              c = true;
            }
          }
    }
    Vec<u8> vkept;
    vkept.resize(f.nextId);
    for (Block* b : f.blocks)
      for (Inst* i : b->insts) {
        if (i->dead)
          continue;
        if (vshrn[i->id].src)
          vkept[vshrn[i->id].src->id] = 1;
        if (invMask[i->id] && i->op == ::Op::LtS)
          vkept[i->args[1]->id] = 1;
      }
    for (Block* b : f.blocks)
      for (Inst* i : b->insts) {
        if (i->dead || i->op != ::Op::VSplat || !realUsers(i) || vkept[i->id])
          continue;
        bool all = true;
        for (Inst* u : i->users)
          if (u->op != ::Op::DbgValue && !vskip[u->id] && !invMask[u->id] &&
              !(vnarrow[u->id] == 2 && u->args[0] == i))
            all = false;
        if (all)
          vskip[i->id] = 1;
      }
    if (M.level)
      analyzeNeonPost();
  }
  RIVR_NOINLINE void analyzeNeonPost() {
    npost.resize(f.nextId);
    Vec<u32> pos;
    pos.resize(f.nextId);
    auto neonBytes = [&](Inst* i) -> u32 {
      if (i->dead || (i->op != ::Op::VLoad && i->op != ::Op::VStore) || i->imm >= 2)
        return 0;
      u8 t = i->op == ::Op::VStore ? i->args[1]->ty : i->ty;
      u32 bytes = 16u >> (lanes(t) - (u32)__builtin_ctz(i->size));
      return bytes == 4 || bytes == 8 || bytes == 16 ? bytes : 0;
    };
    struct Chain {
      Inst* base;
      u32 bytes, cnt;
      Inst* acc[8];
    };
    for (Block* b : f.blocks) {
      Vec<Chain> chains;
      for (u32 k = 0; k < b->insts.n; k++) {
        Inst* i = b->insts[k];
        pos[i->id] = k;
        u32 bytes = neonBytes(i);
        if (!bytes)
          continue;
        Inst* a = i->args[0];
        Inst* base = a;
        i64 off = 0;
        if (a->op == ::Op::Add && a->bb == b && isC(a->args[1]) && a->args[1]->imm > 0 && realUsers(a) == 1) {
          base = a->args[0];
          off = a->args[1]->imm;
        }
        if (base->op == ::Op::Slot || base->op == ::Op::Global || base->op == ::Op::Const || base->op == ::Op::Func ||
            base->op == ::Op::Sp)
          continue;
        bool found = false;
        for (Chain& c : chains) {
          if (c.base != base)
            continue;
          found = true;
          if (c.bytes == bytes && off == (i64)c.cnt * (i64)bytes && c.cnt < countof(c.acc))
            c.acc[c.cnt++] = i;
          break;
        }
        if (!found && !off) {
          Chain c{base, bytes, 1, {i}};
          chains.push(c);
        }
      }
      for (Chain& c : chains) {
        bool scalarMem = false;
        Inst* step = nullptr;
        u32 lastPos = pos[c.acc[c.cnt - 1]->id];
        for (Inst* u : c.base->users) {
          if (u->dead || u->op == ::Op::DbgValue)
            continue;
          if (u->bb == b && (u->op == ::Op::Load || u->op == ::Op::Store) && u->args[0] == c.base)
            scalarMem = true;
          if (!step && u->bb == b && u->op == ::Op::Add && u->args[0] == c.base && isC(u->args[1]) &&
              u->args[1]->imm == (i64)(c.cnt * c.bytes) && !vskip[u->id]) {
            bool ok = true;
            for (Inst* w : u->users)
              if (!w->dead && w->op != ::Op::DbgValue && w->op != ::Op::Phi && w->bb == b && pos[w->id] <= lastPos)
                ok = false;
            if (ok)
              step = u;
          }
        }
        if (scalarMem)
          step = nullptr;
        if (step) {
          u32 gid = npostReg.n + 1;
          npostReg.push(0);
          vskip[step->id] = 1;
          for (u32 j = 0; j < c.cnt; j++) {
            if (j)
              vskip[c.acc[j]->args[0]->id] = 1;
            npost[c.acc[j]->id] = NPost{j ? nullptr : c.base, step, gid, 1};
          }
        } else if (c.cnt >= 2) {
          bool deadBase = true;
          for (Inst* u : c.base->users) {
            if (u->dead || u->op == ::Op::DbgValue)
              continue;
            bool inChain = u == c.acc[0];
            for (u32 j = 1; j < c.cnt && !inChain; j++)
              inChain = u == c.acc[j]->args[0];
            if (!inChain)
              deadBase = false;
          }
          if (deadBase || c.cnt >= 3) {
            u32 gid = npostReg.n + 1;
            npostReg.push(0);
            for (u32 j = 0; j < c.cnt; j++) {
              if (j)
                vskip[c.acc[j]->args[0]->id] = 1;
              npost[c.acc[j]->id] = NPost{j ? nullptr : c.base, nullptr, gid, (u8)(j + 1 < c.cnt)};
            }
          }
        }
      }
    }
  }

  bool fp(u32 r) { return isVreg(r) ? mf.vregClass(r) == RC_FP : !isQ(r) && dOf(r) >= D0; }
  RIVR_NOINLINE MInst& putMov(VReg d, VReg s, bool single) {
    u32 rs = s.get(this), rd = d.get(this);
    return putI(fp(rd) ? (u16)P_FMV : (u16)P_MV, rd, rs, fp(rd) ? (i64)single : 0);
  }
  RIVR_NOINLINE void li(u32 d, i64 v) {
    MInst& m = putI(P_LI, d, 0, (i32)(u32)v);
    m.nu = 0;
  }

  RIVR_NOINLINE void fconst(u32 d, Inst* c) {
    u32 prec = fprec(c->ty);
    bool dbl = prec == 1;
    u64 bits = dbl ? (u64)c->imm : (u32)c->imm;
    i32 e = (T.ext & EXT_V6) || (prec == 2 && !(T.ext & EXT_FP16)) ? -1 : vfpImm(bits, prec);
    if (e >= 0) {
      MInst& m = putI(VMOVI, d, 0, e | (prec << 8));
      m.nu = 0;
      return;
    }
    u32 lo = newV();
    li(lo, (i64)(u32)bits);
    if (!dbl) {
      putI(VMOVSR, d, lo, 0);
      return;
    }
    u32 hi = lo;
    if ((u32)(bits >> 32) != (u32)bits) {
      hi = newV();
      li(hi, (i64)(u32)(bits >> 32));
    }
    putR(VMOVDRR, d, lo, hi);
  }

  void selImm(u32 d, i64 v) override { li(d, v); }
  void selFConst(u32 d, Inst* i) override {
    if (!isVreg(d))
      putMov(d, reg(i), i->ty != IT_F64);
    else
      fconst(d, i);
  }
  void selMov(u32 d, u32 s, u8 ty) override { putMov(d, s, ty != IT_F64); }

  // the product of a sum or difference that mla or mls takes: a
  // multiplication only it uses, in its block, not beside an immediate
  // (a sum selected as a bit-field insertion reads the product's register)
  RIVR_NOINLINE Inst* fusedProduct(Inst* s) {
    if ((T.ext & EXT_V6) && s->op == ::Op::Sub)
      return nullptr;
    if (s->ty != IT_W || (s->op != ::Op::Add && s->op != ::Op::Sub) || carryUser(s) || (s->id < insAt.n && insAt[s->id]))
      return nullptr;
    for (u32 k = s->op == ::Op::Sub ? 1 : 0; k < 2; k++) {
      Inst *m = s->args[k], *o = s->args[1 - k];
      if (m->op != ::Op::Mul || m->ty != IT_W || m->bb != s->bb || realUsers(m) != 1)
        continue;
      if (isC(o) && (armImm((u32)o->imm) >= 0 || armImm((u32)-o->imm) >= 0))
        continue;
      return m;
    }
    return nullptr;
  }
  bool fusedMul(Inst* m) {
    Inst* u = realUser(m);
    return m->op == ::Op::Mul && u && fusedProduct(u) == m;
  }
  u32 fmaNegs(u8 ty) override { return isVecTy(ty) ? 1u : 3u; }

  // the product of a float sum or difference that vmla, vmls or vnmls takes
  // (VFPv3 rounds their product: the bits of vmul and vadd, ARM DDI 0406C
  // A8.8.337): a multiplication of its type only it uses, in its block
  RIVR_NOINLINE static Inst* floatProduct(Inst* s) {
    if ((s->ty != IT_F16 && s->ty != IT_F32 && s->ty != IT_F64) || (s->op != ::Op::FAdd && s->op != ::Op::FSub))
      return nullptr;
    for (u32 k = 2; k-- > 0;) {
      Inst* m = s->args[k];
      if (m->op == ::Op::FMul && m->ty == s->ty && m->bb == s->bb && realUsers(m) == 1)
        return m;
    }
    return nullptr;
  }
  bool floatMul(Inst* m) {
    Inst* u = realUser(m);
    return m->op == ::Op::FMul && u && floatProduct(u) == m;
  }
  // NEON's vmla and vmls (integer lanes, f32/f16 with the product rounded): a
  // vector product only the sum or difference (its subtrahend) uses
  RIVR_NOINLINE bool vecFused(Inst* s, Inst* m) {
    bool f = s->ty == IT_VF32 || s->ty == IT_VF16;
    return !(vskip.n && vskip[s->id]) && (f || s->ty == IT_V8 || s->ty == IT_V16 || s->ty == IT_V32) &&
           (f ? s->op == ::Op::FAdd || s->op == ::Op::FSub : s->op == ::Op::Add || s->op == ::Op::Sub) &&
           m->op == (f ? ::Op::FMul : ::Op::Mul) && m->ty == s->ty && m->bb == s->bb && realUsers(m) == 1 &&
           (m == s->args[1] || (m == s->args[0] && (s->op == ::Op::Add || s->op == ::Op::FAdd)));
  }
  RIVR_NOINLINE bool vecAbdFused(Inst* s, Inst* a) {
    return !(vskip.n && vskip[s->id]) && !(wadd.n && wadd[s->id]) &&
           (s->ty == IT_V8 || s->ty == IT_V16 || s->ty == IT_V32) && s->op == ::Op::Add &&
           a->op == ::Op::UAbd && a->ty == s->ty && a->bb == s->bb && realUsers(a) == 1;
  }
  RIVR_NOINLINE bool vecMulAcc(Inst* i) {
    Inst* u = realUser(i);
    if ((i->op == ::Op::Mul || i->op == ::Op::FMul) && u && (vecFused(u, u->args[1]) ? u->args[1] : vecFused(u, u->args[0]) ? u->args[0]
                                                                                                                            : nullptr) == i)
      return true;
    if (i->op == ::Op::UAbd && u && (vecAbdFused(u, u->args[1]) ? u->args[1] : vecAbdFused(u, u->args[0]) ? u->args[0]
                                                                                                          : nullptr) == i)
      return true;
    Inst* m = vecFused(i, i->args[1]) ? i->args[1] : vecFused(i, i->args[0]) ? i->args[0]
                                                                             : nullptr;
    if (m) {
      bool f = i->ty == IT_VF32 || i->ty == IT_VF16, add = i->op == ::Op::Add || i->op == ::Op::FAdd;
      u32 ra = v(m->args[0]), rb = v(m->args[1]), rx = v(i->args[m == i->args[0] ? 1 : 0]);
      u8 wm = wmul.n ? wmul[m->id] : 0;
      putMov(v(i), rx, false);
      MInst x = mR(f ? (add ? NFMLA : NFMLS) : wm ? (add ? NMLAL : NMLSL)
                                           : add  ? NMLA
                                                  : NMLS,
                   v(i), ra, rb);
      x.nu = 3;
      x.r[3] = v(i);
      x.imm = wm ? (lanes(i->ty) - 1) | (wm == 1) << 2 : lanes(i->ty);
      put(x);
      return true;
    }
    Inst* abd = vecAbdFused(i, i->args[1]) ? i->args[1] : vecAbdFused(i, i->args[0]) ? i->args[0]
                                                                                     : nullptr;
    if (!abd)
      return false;
    u32 ra = reg(abd->args[0]), rb = reg(abd->args[1]), rx = reg(i->args[abd == i->args[0] ? 1 : 0]);
    putMov(v(i), rx, false);
    putR3(NABAU, v(i), ra, rb, v(i)).imm = lanes(i->ty);
    return true;
  }
  bool absorbed(Inst* x) override { return fusedMul(x) || floatMul(x); }
  // d = x + a * b, x - a * b, a * b - x accumulating into d
  RIVR_NOINLINE bool mulAcc(Inst* d) {
    Inst* m = floatProduct(d);
    if (!m)
      return false;
    u32 prec = fprec(d->ty);
    bool first = m == d->args[0];
    Inst* x = d->args[first ? 1 : 0];
    u32 ra = reg(m->args[0]), rb = reg(m->args[1]);
    putMov(v(d), reg(x), prec != 1);
    MInst a = mR(d->op == ::Op::FAdd ? VMLA : first ? VNMLS
                                                    : VMLS,
                 v(d), ra, rb);
    a.nu = 3;
    a.r[3] = v(d);
    a.imm = prec;
    put(a);
    return true;
  }
  RIVR_NOINLINE bool mulAdd(Inst* d) {
    Inst* m = fusedProduct(d);
    if (!m)
      return false;
    Inst* o = m == d->args[1] ? d->args[0] : d->args[1];
    u32 rn = reg(m->args[0]), rm = reg(m->args[1]), ro = reg(o);
    MInst& x = putR(d->op == ::Op::Sub ? MLS : MLA, v(d), rn, rm);
    x.nu = 3;
    x.r[3] = ro;
    return true;
  }

  // a shift or rotate by a constant only x uses: x takes it as its shifted
  // register operand (the shift's own instruction is then dead)
  RIVR_NOINLINE bool shifted(Inst* b, Inst* x) {
    if (b->op != ::Op::Shl && b->op != ::Op::ShrL && b->op != ::Op::ShrA &&
        b->op != ::Op::RotL && b->op != ::Op::RotR)
      return false;
    return isC(b->args[1]) && ((u32)b->args[1]->imm & 31) && realUsers(b) == 1 && realUser(b) == x && b->bb == x->bb;
  }
  // the register and shift of operand b of x
  RIVR_NOINLINE u32 operand(Inst* b, Inst* x, i64& sh) {
    if (!shifted(b, x)) {
      sh = 0;
      return reg(b);
    }
    u32 amt = (u32)b->args[1]->imm & 31;
    if (b->op == ::Op::RotL)
      amt = 32 - amt;
    sh = (b->op == ::Op::Shl ? LSL : b->op == ::Op::ShrL ? LSR
                                 : b->op == ::Op::ShrA   ? ASR
                                                         : ROR) |
         amt << 2;
    return reg(b->args[0]);
  }
  // d = a op b, b an immediate, a shifted or a plain register
  RIVR_NOINLINE void alu(u16 rop, u16 iop, Inst* i, Inst* a, Inst* b) {
    if (isC(b) && armImm((u32)b->imm) >= 0) {
      putI(iop, v(i), reg(a), (u32)b->imm);
      return;
    }
    u32 ra = reg(a);
    MInst m = mR(rop, v(i), ra, 0);
    m.r[2] = operand(b, i, m.imm);
    put(m);
  }
  // adds and subs setting the carry of the AddC or SubC after them (kept
  // though nothing else reads them), adc and sbc: a + k + c is a - ~k - !c
  RIVR_NOINLINE void carry(u16 rop, u16 iop, Inst* i, Inst* a, Inst* b) {
    if (isC(a) && (rop == ADDSR || rop == ADCR))
      std::swap(a, b);
    i64 k = isC(b) ? (i64)(u32)b->imm : 0;
    if (isC(b) && armImm((u32)k) < 0 && (rop == ADCR || rop == SBCR) && armImm(~(u32)k) >= 0) {
      iop = rop == ADCR ? SBCI : ADCI;
      k = ~(u32)k;
    }
    u32 ra = reg(a);
    bool imm = isC(b) && armImm((u32)k) >= 0;
    u32 rb = imm ? 0u : reg(b);
    MInst m = imm ? mI(iop, v(i), ra, k) : mR(rop, v(i), ra, rb);
    if (rop == ADDSR || rop == SUBSR)
      m.flags |= MF_VOL;
    put(m);
  }
  // commutative: a constant or a shifted operand second
  RIVR_NOINLINE void comm(u16 rop, u16 iop, Inst* i, Inst* a, Inst* b) {
    if (isC(a) || (!isC(b) && !shifted(b, i) && shifted(a, i)))
      std::swap(a, b);
    alu(rop, iop, i, a, b);
  }

  RIVR_NOINLINE static Cond cond(::Op op, bool swapped) {
    switch (op) {
    case ::Op::Eq: return EQ;
    case ::Op::Ne: return NE;
    case ::Op::LtS: return swapped ? GT : LT;
    case ::Op::LeS: return swapped ? GE : LE;
    case ::Op::LtU: return swapped ? HI : LO;
    case ::Op::LeU: return swapped ? HS : LS;
    // vcmp: unordered sets C and V, so LS and MI are false then, NE true
    case ::Op::FEq: return EQ;
    case ::Op::FNe: return NE;
    case ::Op::FLt: return MI;
    case ::Op::FLe: return LS;
    default: fatal("internal: bad compare");
    }
  }
  // LtC: the flags of a - b by cmp of the low and sbcs of the high words
  RIVR_NOINLINE Cond wideCmp(Inst* c) {
    Inst *bl = c->args[1], *bh = c->args[3];
    bool il = isC(bl) && armImm((u32)bl->imm) >= 0, ih = isC(bh) && armImm((u32)bh->imm) >= 0;
    u32 t = newV(), ral = reg(c->args[0]), rah = reg(c->args[2]);
    u32 rbl = il ? 0 : reg(bl);
    u32 rbh = ih ? 0 : reg(bh);
    MInst m = mP(il ? CMPI : CMPR);
    m.nu = il ? 1 : 2;
    m.r[0] = ral;
    m.r[1] = rbl;
    m.imm = il ? (u32)bl->imm : 0;
    put(m);
    MInst s = ih ? mI(SBCSI, t, rah, (u32)bh->imm) : mR(SBCSR, t, rah, rbh);
    s.flags |= MF_VOL;
    put(s);
    Cond res = c->imm ? (c->sign ? GE : HS) : (c->sign ? LT : LO);
    flagsSet(c, res);
    return res;
  }
  // the compare c into the flags, the condition for c to hold
  RIVR_NOINLINE Cond cmp(Inst* c) {
    u8 cc;
    if (flagsHold(c, cc))
      return (Cond)cc;
    if (c->op == ::Op::LtC)
      return wideCmp(c);
    Inst *a = c->args[0], *b = c->args[1];
    if (isFCmp(c->op)) {
      u32 _h0 = reg(a);
      u32 _h1 = reg(b);
      MInst& m = putP(VCMP);
      m.nu = 2;
      m.r[0] = _h0;
      m.r[1] = _h1;
      m.imm = fprec(a->ty);
      Cond res = cond(c->op, false);
      flagsSet(c, res);
      return res;
    }
    bool sw = isC(a) && !isC(b);
    if (sw)
      std::swap(a, b);
    MInst m = mP(CMPR);
    m.nu = 2;
    m.r[0] = reg(a);
    if (isC(b) && armImm((u32)b->imm) >= 0) {
      m.op = CMPI;
      m.nu = 1;
      m.imm = (u32)b->imm;
    } else if (isC(b) && armImm((u32)-b->imm) >= 0) {
      m.op = CMNI;
      m.nu = 1;
      m.imm = (u32)-b->imm;
    } else
      m.r[1] = operand(b, c, m.imm);
    put(m);
    Cond res = cond(c->op, sw);
    flagsSet(c, res);
    return res;
  }
  RIVR_NOINLINE Cond test(Inst* c) {
    u8 cc;
    if (flagsHold(c, cc))
      return (Cond)cc;
    if (folded[c->id])
      return c->op == ::Op::VAll ? allLanes(c) : cmp(c);
    u32 _h0 = reg(c);
    MInst& m = putP(CMPI);
    m.nu = 1;
    m.r[0] = _h0;
    return NE;
  }
  bool foldsBranch(Inst* c) override { return isCmp(c->op) || isFCmp(c->op) || c->op == ::Op::VAll || c->op == ::Op::LtC; }
  bool foldsSelect(Inst* c) override { return isCmp(c->op) || isFCmp(c->op) || c->op == ::Op::LtC; }
  bool hasFoldsUse() override { return true; }
  bool foldsUse(Inst* c, Inst* u) override {
    if ((!isCmp(c->op) && !isFCmp(c->op)) || c->ty != IT_W || u->ty != IT_W || carryUser(u) || fusedProduct(u))
      return false;
    return (u->op == ::Op::Add && u->args[0] != u->args[1]) ||
           (u->op == ::Op::Sub && u->args[1] == c && u->args[0] != c);
  }
  RIVR_NOINLINE void condAcc(Inst* i, Inst* acc, Inst* c, bool sub) {
    u32 d = v(i), ra = reg(acc);
    putI(P_MV, d, ra, 0);
    Cond cc = cmp(c);
    MInst& m = putI(sub ? SUBI : ADDI, d, d, 1);
    m.pred = (u8)(cc + 1);
  }

  // a 32-bit count, unless the shift amount is known to be below 32
  RIVR_NOINLINE u32 count(Inst* b) {
    u32 rb = reg(b);
    if ((b->zeroAbove && b->zeroAbove <= 5) || (b->op == ::Op::And && isC(b->args[1]) && (u64)b->args[1]->imm < 32))
      return rb;
    u32 t = newV();
    putI(ANDI, t, rb, 31);
    return t;
  }

  // load and store forms: W ldr/ldrb/str/strb (12-bit offsets, shifted
  // index), H ldrh/ldrsh/ldrsb/strh (8-bit offsets, plain index), V vldr/vstr
  enum Form { FW,
              FH,
              FV };
  bool dispOk(i64 d) override { return d >= -4095 && d <= 4095; }
  RIVR_NOINLINE void addrMode(Inst* a, MInst& m, u32 bi, u32 size, Form form) {
    Addr r = address(a, form == FV ? 8 : size);
    if (r.slot >= 0) {
      m.r[bi] = SP;
      m.flags = MF_FRAME;
      m.sym = (u32)r.slot;
      m.imm = r.disp;
      return;
    }
    u32 base = reg(r.base), x = 0, sh = r.shift;
    if (r.index) {
      x = reg(r.index);
      // the halfword forms take no shift
      if (form == FH && sh) {
        u32 t = newV();
        putRI(ADDR, t, base, x, LSL | sh << 2);
        base = t;
        x = 0;
      }
    } else {
      i64 d = r.disp;
      i64 lim = form == FW ? 4095 : form == FH ? 255
                                               : 1020;
      m.imm = d;
      if (d >= -lim && d <= lim && (form != FV || !(d & 3))) {
        m.r[bi] = base;
        return;
      }
      m.imm = 0;
      x = newV();
      li(x, d);
      sh = 0;
      if (form == FV) {
        u32 t = newV();
        putR(ADDR, t, base, x);
        base = t;
        x = 0;
      }
    }
    m.r[bi] = base;
    if (!x)
      return;
    u32 k = m.nd + m.nu++;
    m.r[k] = x;
    m.base = (u8)bi;
    m.index = (u8)k;
    m.shift = (u8)sh;
  }

  RIVR_NOINLINE bool updateForm(MInst& m, Inst* i, bool store) {
    Update up = update(i);
    if (!up.u || (store && (i->args[1] == up.p || i->args[1] == up.u)))
      return false;
    updateRegs(m, up, store);
    m.imm = up.c;
    m.aux |= (up.pre ? AUX_PRE : AUX_POST) | (up.s ? AUX_UREG : 0);
    return true;
  }

  RIVR_NOINLINE void load(Inst* i) {
    bool half = i->ty == IT_F16;
    MInst m = mI(LDR, half ? newV() : v(i), 0, 0);
    Form form = FW;
    if (!half && isFloatTy(i->ty)) {
      m.op = i->size == 4 ? VLDRS : VLDRD;
      form = FV;
    } else if (i->size == 1) {
      m.op = i->sign ? LDRSB : LDRB;
      form = i->sign ? FH : FW;
    } else if (i->size == 2) {
      m.op = i->sign ? LDRSH : LDRH;
      form = FH;
    }
    if (!updateForm(m, i, false))
      addrMode(i->args[0], m, 1, i->size, form);
    put(m);
    if (half)
      putI(VMOVSR, v(i), m.r[0], 0);
  }
  RIVR_NOINLINE void store(Inst* i) {
    Inst* x = i->args[1];
    u32 val = reg(x);
    if (x->ty == IT_F16) {
      u32 t = newV();
      putI(VMOVRS, t, val, 0);
      val = t;
    }
    MInst m = mS(STR, 0, val, 0);
    Form form = FW;
    if (isFloatTy(x->ty) && x->ty != IT_F16) {
      m.op = i->size == 4 ? VSTRS : VSTRD;
      form = FV;
    } else if (i->size == 1)
      m.op = STRB;
    else if (i->size == 2) {
      m.op = STRH;
      form = FH;
    }
    if (!updateForm(m, i, true))
      addrMode(i->args[0], m, 0, i->size, form);
    put(m);
  }

  // P_ENTRY, P_CALL and P_RET aux: bits 0-3 r0-r3, 4-19 s0-s15
  static u32 argBit(const ArgLoc& l) { return l.fp ? 1u << (4 + l.reg) : 1u << l.reg; }
  RIVR_NOINLINE static u32 argReg(const ArgLoc& l) {
    if (!l.fp)
      return R0 + l.reg;
    return l.single && (l.reg & 1) ? S0 + l.reg : D0 + l.reg / 2;
  }
  u32 abiArgBit(const ArgLoc& l) override { return argBit(l); }
  u32 abiArgReg(const ArgLoc& l) override { return argReg(l); }
  bool extendAdd(Inst* i, Inst* a, Inst* b) {
    if (b->op != ::Op::SExt && b->op != ::Op::ZExt)
      std::swap(a, b);
    if ((b->op != ::Op::SExt && b->op != ::Op::ZExt) || realUsers(b) != 1 || (b->imm != 8 && b->imm != 16))
      return false;
    u16 op = b->op == ::Op::SExt ? (b->imm == 8 ? SXTAB : SXTAH) : (b->imm == 8 ? UXTAB : UXTAH);
    putR(op, v(i), reg(a), reg(b->args[0]));
    return true;
  }
  void call(Inst* i) { stdCall(i, P_CALL, P_CALLR); }

  bool tailOk(Inst* i) override { return true; }
  bool tailStack() override { return true; }
  u32 tailReg() override { return R12; }
  void tailCall(Inst* i) override { stdTailCall(i, P_TAIL); }

  // the number in r7, arguments in r0-r5
  RIVR_NOINLINE void syscall(Inst* i) { stdSyscall(i, SVC, P_MV, R7, R0, nullptr, 6); }

  // fold condbr of And/Or trees of integer compares (including 64-bit
  // legalized Or(c1, And(c2, c3))) into sequential cmp + b.cc
  bool isIntCmp(Inst* c, Block* b) {
    return isCmp(c->op) && c->bb == b && !isVecTy(c->args[0]->ty) && realUsers(c) == 1 && !folded[c->id];
  }
  RIVR_NOINLINE bool canFoldBool(Inst* c, Block* b, u32 depth = 0) {
    if (isIntCmp(c, b))
      return true;
    if (depth >= 2 || (c->op != ::Op::And && c->op != ::Op::Or) || c->bb != b || isVecTy(c->ty) || realUsers(c) != 1 || folded[c->id])
      return false;
    Inst *c1 = c->args[0], *c2 = c->args[1];
    if (c1 == c2)
      return false;
    return (isIntCmp(c1, b) && canFoldBool(c2, b, depth + 1)) ||
           (isIntCmp(c2, b) && canFoldBool(c1, b, depth + 1));
  }
  RIVR_NOINLINE void markFoldBool(Inst* c) {
    folded[c->id] = F_COND;
    if (c->op == ::Op::And || c->op == ::Op::Or) {
      markFoldBool(c->args[0]);
      markFoldBool(c->args[1]);
    }
  }
  void prepare(Block* b) override {
    Inst* t = b->term();
    if (t && t->op == ::Op::CondBr) {
      Inst* c = t->args[0];
      if ((c->op == ::Op::And || c->op == ::Op::Or) && canFoldBool(c, b))
        markFoldBool(c);
    }
  }

  RIVR_NOINLINE static bool sameCmp(Inst* x, Inst* y) {
    if (!x || isFCmp(x->op) || isFCmp(y->op))
      return false;
    Inst *xa = x->args[0], *xb = x->args[1], *ya = y->args[0], *yb = y->args[1];
    if (isC(xa) && !isC(xb))
      std::swap(xa, xb);
    if (isC(ya) && !isC(yb))
      std::swap(ya, yb);
    return xa == ya && (xb == yb || (isC(xb) && isC(yb) && (u32)xb->imm == (u32)yb->imm));
  }
  Cond emitCmp(Inst* c, Inst*& last) {
    if (sameCmp(last, c))
      return cond(c->op, isC(c->args[0]) && !isC(c->args[1]));
    last = c;
    return cmp(c);
  }
  RIVR_NOINLINE void branch(Inst* t) {
    Inst* c = t->args[0];
    u32 tBlk = t->tgt[0]->id, fBlk = t->tgt[1]->id;
    if (folded[c->id] && (c->op == ::Op::And || c->op == ::Op::Or)) {
      Inst* last = nullptr;
      while (c->op == ::Op::And || c->op == ::Op::Or) {
        bool isOr = c->op == ::Op::Or;
        Inst *c1 = c->args[0], *c2 = c->args[1];
        if (!isCmp(c1->op))
          std::swap(c1, c2);
        Cond cc = emitCmp(c1, last);
        MInst& b1 = putP(BCC);
        b1.imm = isOr ? cc : (Cond)(cc ^ 1);
        b1.sym = isOr ? tBlk : fBlk;
        c = c2;
      }
      auto _h0 = emitCmp(c, last);
      MInst& b = putP(BCC);
      b.imm = _h0;
      b.sym = tBlk;
    } else {
      auto _h0 = test(c);
      MInst& b = putP(BCC);
      b.imm = _h0;
      b.sym = tBlk;
    }
    putBr(P_J, fBlk);
  }

  // the table holds the targets' offsets from its start
  void fop(Inst* i) override {
    Inst* a = i->args[0];
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    u32 prec = fprec(a->ty);
    if (floatMul(i) || mulAcc(i))
      return;
    switch (i->op) {
    case ::Op::FAdd:
    case ::Op::FSub:
    case ::Op::FMul:
    case ::Op::FDiv: {
      static const u16 ops[] = {VADD, VSUB, VMUL, VDIV};
      floatArith(i, ops, prec);
      break;
    }
    case ::Op::FNeg: putI(VNEG, v(i), reg(a), prec); break;
    case ::Op::FAbs: putI(VABS, v(i), reg(a), prec); break;
    case ::Op::FSqrt: putI(VSQRT, v(i), reg(a), prec); break;
    case ::Op::FRound: putI(VRINT, v(i), reg(a), prec | (u32)i->imm << 2); break;
    // vfma/vfms/vfnms/vfnma accumulate into their destination
    case ::Op::FMA: {
      static const u16 ops[] = {VFMA, VFMS, VFNMS, VFNMA};
      u32 neg = 0, ra = reg(fmaArg(i, 0, neg)), rb = reg(fmaArg(i, 1, neg)), rc = reg(fmaArg(i, 2, neg));
      putMov(v(i), rc, prec != 1);
      putR3(ops[neg], v(i), ra, rb, v(i)).imm = prec;
      break;
    }
    // a < b ? a : b and a > b ? a : b: MI and GT are false when unordered
    case ::Op::FMin:
    case ::Op::FMax: {
      u32 ra = reg(a), rb = reg(b);
      MInst& c = putP(VCMP);
      c.nu = 2;
      c.r[0] = ra;
      c.r[1] = rb;
      c.imm = prec;
      putRI(FSEL, v(i), ra, rb, (i->op == ::Op::FMin ? MI : GT) | (prec == 1 ? 16 : 0));
      break;
    }
    case ::Op::FEq:
    case ::Op::FNe:
    case ::Op::FLt:
    case ::Op::FLe:
      if (!folded[i->id]) {
        Cond cc = cmp(i);
        MInst& s = putP(SETCC);
        s.nd = 1;
        s.r[0] = v(i);
        s.imm = cc;
      }
      break;
    // through a single: the integer moves in, the conversion works there
    case ::Op::IToF: {
      u32 t = newV(RC_FP);
      putI(VMOVSR, t, reg(a), 0);
      putI(VCVTFI, v(i), t, fprec(i->ty) | (i->sign ? 0 : 4));
      break;
    }
    case ::Op::FToI: {
      u32 t = newV(RC_FP);
      putI(VCVTIF, t, reg(a), prec | (i->sign ? 0 : 4));
      putI(VMOVRS, v(i), t, 0);
      break;
    }
    case ::Op::FConv:
      if (i->ty == a->ty)
        putMov(v(i), reg(a), prec != 1);
      else if (a->ty == IT_F16) {
        if (i->ty == IT_F64 && (T.ext & (EXT_FPV8 | EXT_FP16)))
          putI(VCVTSH, v(i), reg(a), 1);
        else {
          u32 t = i->ty == IT_F64 ? newV(RC_FP) : v(i);
          putI(VCVTSH, t, reg(a), 0);
          if (i->ty == IT_F64)
            putI(VCVTDS, v(i), t, 0);
        }
      } else if (i->ty == IT_F16)
        putI(VCVTHS, v(i), reg(a), a->ty == IT_F64);
      else
        putI(i->ty == IT_F64 ? VCVTDS : VCVTSD, v(i), reg(a), 0);
      break;
    default: fatal("internal: bad float operation");
    }
  }

  // --- NEON ---
  static u32 lanes(u8 ty) { return (u32)__builtin_ctz(laneBytes(ty)); }
  void vecShiftBy(MInst& m, Inst* i) override {
    u32 c = reg(i->args[1]);
    m.imm = lanes(i->ty);
    if (i->op != ::Op::Shl) {
      u32 n = newV(RC_VEC);
      putI(NNEG, n, c, m.imm);
      c = n;
    }
    m.op = i->op == ::Op::ShrA ? NSHLS : NSHLU;
    m.nu = 2;
    m.r[2] = m.r[1];
    m.r[1] = c;
    put(m);
  }
  // the lane size in imm; shifts: lane bits in aux, a right shift by 0 as vshl #0
  void vecPut(MInst& m, const VecForm& f, Inst* i) override {
    if (f.shape != VS_SHIFT)
      m.imm = lanes(i->ty);
    else {
      m.aux = 8 * laneBytes(i->ty);
      if (!m.imm)
        m.op = NSHL;
    }
    put(m);
  }
  // the core register pair of q register x's low half
  RIVR_NOINLINE void movrrd(u32 lo, u32 hi, u32 x) {
    MInst& m = putP(VMOVRRD);
    m.nd = 2;
    m.nu = 1;
    m.r[0] = lo;
    m.r[1] = hi;
    m.r[2] = x;
  }
  // a not of a lane mask that only VAll or VFirst takes: its zero lanes are
  // the mask's set ones
  bool notMask(Inst* x) {
    if (x->op != ::Op::Not || !isVecTy(x->ty) || x->args[0]->op != ::Op::Eq || realUsers(x) != 1)
      return false;
    Inst* u = realUser(x);
    return (u->op == ::Op::VAll || u->op == ::Op::VFirst) && u->bb == x->bb;
  }
  u32 invReg(Inst* x) { return invMask.n && invMask[x->id] == 2 && x->op == ::Op::LtS ? reg(x->args[1]) : reg(x); }
  // the lane masks of x's zero lanes
  RIVR_NOINLINE u32 zeroLanes(Inst* x) {
    if (notMask(x))
      return reg(x->args[0]);
    if (invMask.n && invMask[x->id]) {
      if (invMask[x->id] == 1)
        return reg(x);
      u32 z = newV(RC_VEC);
      putI(NCLTZ, z, invReg(x), lanes(x->ty));
      return z;
    }
    u32 z = newV(RC_VEC);
    putI(NCEQZ, z, reg(x), lanes(x->ty));
    return z;
  }
  // VAll: no zero lane, EQ when the words of the zero lanes' masks or to 0
  Cond allLanes(Inst* c) {
    u32 z = zeroLanes(c->args[0]), h = newV(RC_VEC), lo = newV(), hi = newV(), o = newV();
    putI(NFOLD, h, z, 0);
    movrrd(lo, hi, h);
    putR(ORRR, o, lo, hi);
    MInst& m = putP(CMPI);
    m.nu = 1;
    m.r[0] = o;
    return EQ;
  }
  RIVR_NOINLINE void vinst(Inst* i) {
    if (vskip.n && vskip[i->id])
      return;
    if (Inst* sh = neonSra(i, vskip)) {
      if (sh != i) {
        putMov(v(i), reg(sh->args[0]), false);
        putRI(NSRAU, v(i), v(i), v(i), sh->args[1]->imm).aux = 8 * laneBytes(i->ty);
      }
      return;
    }
    if (vecMulAcc(i) || notMask(i))
      return;
    // high halves of 16-bit products: vmull.u16 of the low and the high d
    // registers, vshrn.i32 #16 of each into the low and the high d register
    if (i->op == ::Op::MulHU || i->op == ::Op::MulHS) {
      u32 bits = 8 * laneBytes(i->ty), sz = bits / 16 | (i->op == ::Op::MulHU ? 4 : 0);
      u32 ra = reg(i->args[0]), rb = reg(i->args[1]), lo = newV(RC_VEC), hi = newV(RC_VEC);
      putR(NMULL, lo, ra, rb).imm = sz;
      putR(NMULL, hi, ra, rb).imm = sz | 8;
      MInst& n = putI(NSHRN, v(i), lo, bits);
      n.aux = (u8)bits;
      u32 _h1 = v(i);
      MInst x = mR(NSHRN, v(i), hi, _h1);
      x.imm = bits;
      x.aux = (u8)(bits | 128);
      put(x);
      return;
    }
    if (vnarrow.n && vnarrow[i->id] == 2) {
      putI(NMVN, v(i), reg(i->args[1]), 0);
      return;
    }
    if (wmul.n && i->op == ::Op::Mul && wmul[i->id]) {
      auto _h0 = (lanes(i->ty) - 1) | (wmul[i->id] == 1) << 2;
      MInst& x = putR(NMULL, v(i), reg(i->args[0]), reg(i->args[1]));
      x.imm = _h0;
      return;
    }
    if (wadd.n && wadd[i->id]) {
      u8 w = wadd[i->id];
      bool wide = w > 2, uns = w & 1, sub = i->op == ::Op::Sub;
      Inst *la = i->args[0], *lb = i->args[1];
      if (wide && !sub && vnarrow[la->id])
        std::swap(la, lb);
      auto _h0 = (lanes(i->ty) - 1) | uns << 2;
      MInst& x = putR(sub ? (wide ? NSUBW : NSUBL) : (wide ? NADDW : NADDL), v(i), reg(la), reg(lb));
      x.imm = _h0;
      return;
    }
    if (wshl.n && wshl[i->id]) {
      putIA(NMOVL, v(i), reg(i->args[0]), lanes(i->ty) - 1, (wshl[i->id] == 2 ? 1u : 0u) | (u32)i->args[1]->imm << 1);
      return;
    }
    if (invMask.n && invMask[i->id] && i->op == ::Op::And) {
      u32 _h2 = invReg(i->args[1]);
      putR(NORR, v(i), invReg(i->args[0]), _h2);
      return;
    }
    if (vecForm(i))
      return;
    Inst* a = i->args[0];
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    u8 t = i->op == ::Op::VStore ? b->ty : i->op == ::Op::VAll || i->op == ::Op::VFirst || i->op == ::Op::VRed ? a->ty
                                                                                                               : i->ty;
    auto neonAddr = [&](Inst* m, bool& post) -> u32 {
      if (npost.n && npost[m->id].gid) {
        const NPost& np = npost[m->id];
        u32& r = npostReg[np.gid - 1];
        if (np.base) {
          r = np.step ? v(np.step) : newV();
          copyTo(r, np.base);
        }
        post = np.post != 0;
        return r;
      }
      post = false;
      return reg(m->args[0]);
    };
    auto segAccess = [&](Inst* m, bool st, u32 n, u32 s, u32 L) {
      u32 bytes = 16u >> (L - s);
      if (bytes >= 8) {
        bool wide = bytes == 16;
        if (wide && n >= 3) {
          u32 tmp = newV();
          putI(P_MV, tmp, reg(m->args[0]), 0);
          MInst& x = putIA(st ? NSTSEG : NLDSEG, tmp, tmp, n, s | 4u);
          if (st)
            x.flags |= MF_SIDE;
        } else {
          u32 ra = reg(m->args[0]);
          MInst& x = putP(st ? NSTSEG : NLDSEG);
          x.nu = 1;
          x.r[0] = ra;
          x.imm = n;
          x.aux = s | (wide ? 4u : 0u);
          if (st)
            x.flags |= MF_SIDE;
        }
        return;
      }
      u32 tmp = newV();
      putI(P_MV, tmp, reg(m->args[0]), 0);
      for (u32 k = 0; k < bytes >> s; k++) {
        MInst& x = putIA(st ? NSTSEGL : NLDSEGL, tmp, tmp, n, s | k << 2);
        if (st)
          x.flags |= MF_SIDE;
      }
    };
    auto neonPopcnt = [&](u32 dst, u32 src, u32 L) {
      u32 cur = L ? newV(RC_VEC) : dst;
      putI(NCNT, cur, src, 0);
      for (u32 w = 0; w < L; w++) {
        u32 nxt = w + 1 == L ? dst : newV(RC_VEC);
        putI(NPADDLU, nxt, cur, w);
        cur = nxt;
      }
    };
    auto neonBitRev8 = [&](u32 dst, u32 src) {
      u32 n4 = newV(RC_VEC), k33 = newV(RC_VEC), m1 = newV(RC_VEC), u1 = newV(RC_VEC), v1 = newV(RC_VEC);
      u32 k55 = newV(RC_VEC), u2 = newV(RC_VEC), v2 = newV(RC_VEC);
      putIA(NSHL, n4, src, 4, 8);
      MInst& r = putR(NSRI, n4, n4, src);
      r.imm = 4;
      r.aux = 8;
      putI(NMOVI8, k33, 0, 0x33).nu = 0;
      putMov(m1, k33, false);
      putIA(NSHRU, u1, n4, 2, 8);
      putIA(NSHL, v1, n4, 2, 8);
      putR3(NBSL, m1, u1, v1, m1);
      putI(NMOVI8, k55, 0, 0x55).nu = 0;
      putMov(dst, k55, false);
      putIA(NSHRU, u2, m1, 1, 8);
      putIA(NSHL, v2, m1, 1, 8);
      putR3(NBSL, dst, u2, v2, dst);
    };
    switch (i->op) {
    case ::Op::VField: break;  // by its VLoad
    case ::Op::VLoad: {
      if (i->imm >= 2) {
        u32 n = (u32)i->imm, s = (u32)__builtin_ctz(i->size), L = lanes(t), bytes = 16u >> (L - s);
        segAccess(i, false, n, s, L);
        for (Inst* fld : i->users) {
          if (fld->dead || fld->op != ::Op::VField)
            continue;
          u32 k = (u32)fld->imm;
          u32 cur = bytes < 8 ? Q0 + 10 + (k >> 1) : Q0 + 10 + k;
          u32 hi = bytes < 8 ? (k & 1) : 0;
          u32 end = vnarrow.n && vnarrow[fld->id] ? L - 1 : L;
          if (s == end) {
            putMov(v(fld), cur, false);
            continue;
          }
          if (isVecFloat(fld->ty) && s < L) {
            putI(NCVTSH, v(fld), cur, 0);
            continue;
          }
          for (u32 w = s; w < end; w++) {
            u32 d = w + 1 == end ? v(fld) : newV(RC_VEC);
            putIA(NMOVL, d, cur, w, fld->sign | (hi << 7));
            cur = d;
            hi = 0;
          }
        }
        break;
      }
      u32 s = (u32)__builtin_ctz(i->size), L = lanes(t), end = vnarrow.n && vnarrow[i->id] ? L - 1 : L;
      u32 cur = s < end ? newV(RC_VEC) : v(i), bytes = 16u >> (L - s);
      bool post = false;
      u32 ra = neonAddr(i, post);
      if (post) {
        MInst m = mI(NLD1, cur, ra, 0);
        m.nd = 2;
        m.nu = 1;
        m.r[1] = m.r[2] = ra;
        m.aux = bytes | AUX_POST;
        put(m);
      } else {
        putIA(NLD1, cur, ra, 0, bytes);
      }
      if (isVecFloat(t) && s < L)
        putI(NCVTSH, v(i), cur, 0);
      else
        for (u32 w = s; w < end; w++) {
          u32 d = w + 1 == end ? v(i) : newV(RC_VEC);
          putIA(NMOVL, d, cur, w, i->sign);
          cur = d;
        }
      break;
    }
    // narrower elements: vqmovun, vshrn/vrshrn, vcvt.f16.f32, or vmovn a lane width at a time
    case ::Op::VStore: {
      if (i->imm >= 2) {
        u32 n = (u32)i->imm, s = (u32)__builtin_ctz(i->size), L = lanes(t), bytes = 16u >> (L - s);
        for (u32 k = 0; k < n; k++) {
          Inst* val = i->args[1 + k];
          u32 dst = bytes < 8 ? Q0 + 10 + (k >> 1) : Q0 + 10 + k;
          u32 hi = bytes < 8 ? (k & 1) : 0;
          if (s == L) {
            putMov(dst, reg(val), false);
            continue;
          }
          Shrn sh = vshrn.n ? vshrn[val->id] : Shrn{};
          u32 rv = sh.src ? reg(sh.src) : reg(val);
          if (isVecFloat(val->ty) && s < L) {
            putI(NCVTHS, dst, rv, 0);
            continue;
          }
          for (u32 w = L; w > s; w--) {
            bool last = w - 1 == s;
            u32 d = last ? dst : newV(RC_VEC);
            u32 tie = last && hi;
            if (w == L && sh.sat) {
              MInst& m = tie ? putR(NQMOVUN, d, rv, d) : putI(NQMOVUN, d, rv, 0);
              m.imm = w - 1;
              m.aux = tie;
            } else if (w == L && sh.shift) {
              MInst& m = tie ? putR(NSHRN, d, rv, d) : putI(NSHRN, d, rv, 0);
              m.imm = sh.shift;
              m.aux = (4u << L) | (u32)sh.round << 6 | (tie << 7);
            } else {
              MInst& m = tie ? putR(NMOVN, d, rv, d) : putI(NMOVN, d, rv, 0);
              m.imm = w - 1;
              m.aux = tie;
            }
            rv = d;
          }
        }
        segAccess(i, true, n, s, L);
        break;
      }
      Shrn sh = vshrn.n ? vshrn[b->id] : Shrn{};
      u32 rv = sh.src ? reg(sh.src) : reg(b);
      u32 s = (u32)__builtin_ctz(i->size), L = lanes(t), bytes = 16u >> (L - s);
      if (isVecFloat(t) && s < L) {
        u32 d = newV(RC_VEC);
        putI(NCVTHS, d, rv, 0);
        rv = d;
      } else
        for (u32 w = L; w > s; w--) {
          u32 d = newV(RC_VEC);
          if (w == L && sh.sat)
            putI(NQMOVUN, d, rv, w - 1);
          else if (w == L && sh.shift)
            putIA(NSHRN, d, rv, sh.shift, (4u << L) | (u32)sh.round << 6);
          else
            putI(NMOVN, d, rv, w - 1);
          rv = d;
        }
      bool post = false;
      u32 ra = neonAddr(i, post);
      if (post) {
        MInst m = mS(NST1, ra, rv, 0);
        m.nd = 1;
        m.nu = 2;
        m.r[0] = m.r[1] = ra;
        m.r[2] = rv;
        m.aux = bytes | AUX_POST;
        m.flags |= MF_SIDE;
        put(m);
      } else {
        putSA(NST1, ra, rv, 0, bytes);
      }
      break;
    }
    // -1 < b (inverted for VAll/VFirst) or a < 0 as vclt #0; a < b as b > a
    case ::Op::LtS: {
      if (invMask.n && invMask[i->id]) {
        if (invMask[i->id] == 1)
          putI(NCLTZ, v(i), reg(b), lanes(t));
        break;
      }
      if (b->op == ::Op::VSplat && isC(b->args[0]) && !b->args[0]->imm) {
        putI(NCLTZ, v(i), reg(a), lanes(t));
        break;
      }
      auto _h0 = lanes(t);
      MInst& m = putR(NCGT, v(i), reg(b), reg(a));
      m.imm = _h0;
      break;
    }
    // VAccW: halfwords plus pairs of bytes (vpadal.u8) or the absolute
    // differences of the low and high halves' bytes (vabal.u8 twice)
    case ::Op::VAccW: {
      u32 d = v(i);
      putMov(d, reg(a), false);
      for (u32 h = 0; h < (i->args.n > 2 ? 2u : 1u); h++) {
        u32 acc = i->args.n > 2 ? reg(i->args[2]) : d;
        MInst x = i->args.n > 2 ? mR(NABAL, d, reg(i->args[1]), acc) : mR(NPADAL, d, reg(i->args[1]), d);
        x.nu = i->args.n > 2 ? 3 : 2;
        x.r[3] = d;
        x.imm = i->args.n > 2 ? 4 | h << 3 : 0;
        put(x);
      }
      break;
    }
    // VDotB: four byte products per word (vudot.u8 / vusdot.s8), narrowed into i16 lanes
    case ::Op::VDotB: {
      u32 coeff = reg(i->args[2]);
      u16 op = i->aux == 2 ? NUDOT : NUSDOT;
      auto dot = [&](Inst* x) {
        u32 d = newV(RC_VEC), rx = reg(x);
        MInst& z = putI(NMOVI0, d, 0, 0);
        z.nu = 0;
        putR3(op, d, i->aux == 1 ? coeff : rx, i->aux == 1 ? rx : coeff, d);
        return d;
      };
      u32 lo = dot(a), hi = dot(b);
      putI(NMOVN, v(i), lo, 1);
      MInst& h = putR(NMOVN, v(i), hi, v(i));
      h.imm = 1;
      h.aux = 1;
      break;
    }
    case ::Op::Popcnt:
      neonPopcnt(v(i), reg(a), lanes(t));
      break;
    case ::Op::Clz: {
      u32 L = lanes(t), ra = reg(a);
      if (L < 3) {
        putI(NCLZ, v(i), ra, L);
      } else {
        u32 c = newV(RC_VEC), z = newV(RC_VEC), hz = newV(RC_VEC), lm = newV(RC_VEC), hc = newV(RC_VEC);
        putI(NCLZ, c, ra, 2);
        putI(NCEQZ, z, ra, 2);
        putIA(NSHRU, hz, z, 32, 64);
        putR(NAND, lm, c, hz);
        putIA(NSHRU, hc, c, 32, 64);
        putR(NADD, v(i), hc, lm).imm = 2;
      }
      break;
    }
    case ::Op::BitRev: {
      u32 L = lanes(t), ra = reg(a);
      if (!L)
        neonBitRev8(v(i), ra);
      else {
        u32 rev = newV(RC_VEC);
        neonBitRev8(rev, ra);
        putI(NREVB, v(i), rev, L);
      }
      break;
    }
    case ::Op::Ctz: {
      u32 L = lanes(t), ra = reg(a), ones = newV(RC_VEC), sub = newV(RC_VEC), tz = newV(RC_VEC);
      putI(NMVNI0, ones, 0, 0).nu = 0;
      putR(NADD, sub, ra, ones).imm = L;
      putR(NBIC, tz, sub, ra);
      neonPopcnt(v(i), tz, L);
      break;
    }
    case ::Op::Clmul:
    case ::Op::ClmulH: {
      u32 ra = reg(a), rb = reg(b), p0 = newV(RC_VEC), p1 = newV(RC_VEC);
      u32 hi = i->op == ::Op::ClmulH ? 1u : 0u;
      putR(NPMULL, p0, ra, rb).imm = 0;
      putR(NPMULL, p1, ra, rb).imm = 1;
      putI(NMOVD, v(i), p0, hi);
      putR(NMOVD, v(i), p1, v(i)).imm = 2 | hi;
      break;
    }
    case ::Op::VRed: {
      if (!isVecFloat(t) || i->imm != (i64)::Op::FAdd)
        fatal("internal: NEON vector reduction of this operation");
      u32 d = v(i), s = lanes(t);
      putI(NFADDF, d, reg(a), s);
      putI(NFPADD, d, d, s);
      if (t == IT_VF16)
        putI(NFPADD, d, d, s);
      break;
    }
    case ::Op::FMA: {
      u32 neg = 0, ra = reg(fmaArg(i, 0, neg)), rb = reg(fmaArg(i, 1, neg)), rc = reg(fmaArg(i, 2, neg));
      putMov(v(i), rc, false);
      putR3(neg ? NFFMS : NFFMA, v(i), ra, rb, v(i)).imm = lanes(t);
      break;
    }
    case ::Op::Bitcast: putMov(v(i), reg(a), false); break;
    // the lanes of each half reversed, then the halves exchanged
    case ::Op::VReverse: {
      u32 r = reg(a);
      if (lanes(t) < 3)
        putI(NREV, r = newV(RC_VEC), reg(a), lanes(t));
      putR(NEXT8, v(i), r, r);
      break;
    }
    // a float from the low lane of its d register
    case ::Op::VSplat:
      if (isC(a) && !a->imm) {
        MInst& m = putI(NMOVI0, v(i), 0, 0);
        m.nu = 0;
        break;
      }
      putI(isVecFloat(t) ? NDUPS : NDUP, v(i), reg(a), vnarrow.n && vnarrow[i->id] ? lanes(t) - 1 : lanes(t));
      break;
    case ::Op::VAll:
      if (!folded[i->id]) {
        Cond cc = allLanes(i);
        MInst& s = putP(SETCC);
        s.nd = 1;
        s.r[0] = v(i);
        s.imm = cc;
      }
      break;
    // the zero lanes' masks narrowed to 4 bits per byte, their lowest set
    // bit (rbit, clz of each word) over 4 bits per lane byte
    case ::Op::VFirst: {
      u32 z = zeroLanes(a), n = newV(RC_VEC), lo = newV(), hi = newV(), rl = newV(), cl = newV(), rh = newV(), ch = newV();
      u32 c = newV(), s = newV();
      putIA(NSHRN, n, z, 4, 8);
      movrrd(lo, hi, n);
      putI(RBIT, rl, lo, 0);
      putI(CLZ, cl, rl, 0);
      putI(RBIT, rh, hi, 0);
      putI(CLZ, ch, rh, 0);
      putI(ADDI, c, ch, 32);
      MInst& m = putP(CMPI);
      m.nu = 1;
      m.r[0] = lo;
      putRI(SEL, s, c, cl, EQ);
      putI(LSRI, v(i), s, 2 + lanes(t));
      break;
    }
    // vshl, then shift right and insert the high bits
    case ::Op::RotL:
    case ::Op::RotR: {
      u32 bits = 8 * laneBytes(t), l = (u32)b->imm & (bits - 1);
      if (i->op == ::Op::RotR)
        l = (bits - l) & (bits - 1);
      u32 ra = reg(a);
      putIA(NSHL, v(i), ra, l, bits);
      MInst& r = putR(NSRI, v(i), v(i), ra);
      r.imm = bits - l;
      r.aux = bits;
      break;
    }
    default: fatal("internal: no NEON form of vector '%s'", opName(i->op));
    }
  }

  // bfi of y's low bits, a field of y elsewhere extracted first (ubfx); a
  // constant one only where orr takes no immediate of it
  bool hasInsert() override { return !(T.ext & EXT_V6); }
  bool insertOk(const Insert& r) override { return !(T.ext & EXT_V6) && (r.y || armImm((u32)r.k << r.lsb) < 0); }
  RIVR_NOINLINE void insert(Inst* i, const Insert& r) {
    u32 s = r.y ? reg(r.y) : newV();
    if (!r.y)
      li(s, r.k);
    if (r.off) {
      u32 t = newV();
      putI(UBFX, t, s, r.width | r.off << 8);
      s = t;
    }
    putMov(v(i), reg(r.x), false);
    putR(BFI, v(i), v(i), s);
    cb->insts.back().imm = r.width | r.lsb << 8;
  }

  void foldMore(Block* b) override {
    if (M.level)
      pairProducts(b);
  }

  void inst(Inst* i) override {
    if (vskip.n && vskip[i->id])
      return;
    if (isVecTy(i->ty) || i->op == ::Op::VStore || i->op == ::Op::VAll || i->op == ::Op::VFirst || i->op == ::Op::VRed) {
      vinst(i);
      return;
    }
    Inst *a = i->args.n > 0 ? i->args[0] : nullptr, *x;
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    u32 lsb, w;
    bool sgn;
    if (Inst* p = productMate(i)) {
      bool low = i->op == ::Op::Mul;
      u32 ra = reg(a), rb = reg(b);
      MInst& m = putP(UMULL);
      m.nd = m.nu = 2;
      m.r[0] = v(low ? i : p);
      m.r[1] = v(low ? p : i);
      m.r[2] = ra;
      m.r[3] = rb;
      return;
    }
    if (!(T.ext & EXT_V6) && bitField(i, 32, x, lsb, w, sgn)) {
      putI(sgn ? SBFX : UBFX, v(i), reg(x), w | lsb << 8);
      return;
    }
    if (const Insert* r = insertAt(i)) {
      insert(i, *r);
      return;
    }
    switch (i->op) {
    case ::Op::Const:
    case ::Op::Slot:
    case ::Op::Global:
    case ::Op::Func: break;
    case ::Op::Arg: stdArg(i); break;
    case ::Op::CallRes: putMov(v(i), argReg(callSig(i->args[0]).rets[(u32)i->imm]), i->ty != IT_F64); break;
    case ::Op::Sp: putMov(v(i), SP, false); break;
    case ::Op::Bitcast:
      if (isFloatTy(i->ty))
        putI(VMOVSR, v(i), reg(a), 0);
      else if (a->ty == IT_F16) {
        u32 t = newV();
        putI(VMOVRS, t, reg(a), 0);
        putI(UXTH, v(i), t, 0);
      } else
        putI(VMOVRS, v(i), reg(a), 0);
      break;
    case ::Op::Add:
      if (carryUser(i)) {
        carry(ADDSR, ADDSI, i, a, b);
        break;
      }
      if (mulAdd(i))
        break;
      if (extendAdd(i, a, b))
        break;
      if (folded[a->id] == F_COND || folded[b->id] == F_COND) {
        bool ca = folded[a->id] == F_COND;
        condAcc(i, ca ? b : a, ca ? a : b, false);
        break;
      }
      if (isC(a))
        std::swap(a, b);
      if (isC(b) && armImm((u32)b->imm) < 0 && armImm((u32)-b->imm) >= 0)
        putI(SUBI, v(i), reg(a), (u32)-b->imm);
      else
        comm(ADDR, ADDI, i, a, b);
      break;
    case ::Op::Sub:
      if (carryUser(i)) {
        carry(SUBSR, SUBSI, i, a, b);
        break;
      }
      if (mulAdd(i))
        break;
      if (folded[b->id] == F_COND) {
        condAcc(i, a, b, true);
        break;
      }
      if (isC(b) && armImm((u32)b->imm) < 0 && armImm((u32)-b->imm) >= 0)
        putI(ADDI, v(i), reg(a), (u32)-b->imm);
      else if ((isC(a) && armImm((u32)a->imm) >= 0) || (!isC(b) && !shifted(b, i) && shifted(a, i)))
        alu(RSBR, RSBI, i, b, a);
      else
        alu(SUBR, SUBI, i, a, b);
      break;
    case ::Op::AddC: carry(ADCR, ADCI, i, a, b); break;
    case ::Op::SubC: carry(SBCR, SBCI, i, a, b); break;
    case ::Op::Mul: {
      if (fusedMul(i))
        break;  // in the sum's mla or mls
      if (isC(a))
        std::swap(a, b);
      u32 c = isC(b) ? (u32)b->imm : 0;
      // 2^k, 2^k + 1, 2^k - 1: a shift, or a sum with the shifted operand
      if (c > 1 && !(c & (c - 1))) {
        u32 s = 0;
        while ((1u << s) != c)
          s++;
        putI(LSLI, v(i), reg(a), s);
        break;
      }
      if (c > 2 && !((c - 1) & (c - 2))) {
        u32 s = 0, ra = reg(a);
        while ((1u << s) != c - 1)
          s++;
        putRI(ADDR, v(i), ra, ra, LSL | s << 2);
        break;
      }
      if (c == ~0u) {
        putI(RSBI, v(i), reg(a), 0);
        break;
      }
      if (c > 2 && !((c + 1) & c)) {
        u32 s = 0, ra = reg(a);
        while ((1u << s) != c + 1)
          s++;
        putRI(RSBR, v(i), ra, ra, LSL | s << 2);
        break;
      }
      u32 ra = reg(a), rb = reg(b);
      putR(MUL, v(i), ra, rb);
      break;
    }
    case ::Op::MulHU:
    case ::Op::MulHS: {
      u32 ra = reg(a), rb = reg(b);
      putR(i->op == ::Op::MulHS ? SMULL : MULHU, v(i), ra, rb);
      break;
    }
    case ::Op::DivS:
    case ::Op::DivU: {
      u32 ra = reg(a), rb = reg(b);
      putR(i->op == ::Op::DivS ? SDIV : UDIV, v(i), ra, rb);
      break;
    }
    case ::Op::And: {
      if (folded[i->id])
        break;
      if (isC(a))
        std::swap(a, b);
      u32 c = isC(b) ? (u32)b->imm : 0;
      if (isC(b) && armImm(c) < 0 && armImm(~c) >= 0) {
        putI(BICI, v(i), reg(a), ~c);
        break;
      }
      if (isC(b) && c == 0xff) {
        putI(UXTB, v(i), reg(a), 0);
        break;
      }
      if (isC(b) && c == 0xffff) {
        putI(UXTH, v(i), reg(a), 0);
        break;
      }
      if (!(T.ext & EXT_V6) && isC(b) && armImm(c) < 0 && c && !(c & (c + 1))) {
        u32 w = 0;
        while (w < 32 && (c >> w & 1))
          w++;
        putI(UBFX, v(i), reg(a), w);
        break;
      }
      // a field of zeros no immediate takes: bfc
      if (u32 f = ~c, l = f ? __builtin_ctz(f) : 0; !(T.ext & EXT_V6) && isC(b) && armImm(c) < 0 && f && !((f >> l) & ((f >> l) + 1))) {
        putMov(v(i), reg(a), false);
        putI(BFC, v(i), v(i), (32 - __builtin_clz(f) - l) | l << 8);
        break;
      }
      // a & ~b: bic
      Inst* n = nullptr;
      if (b->op == ::Op::Not && realUsers(b) == 1)
        n = b;
      else if (a->op == ::Op::Not && realUsers(a) == 1) {
        n = a;
        a = b;
      }
      if (n) {
        u32 ra = reg(a), rn = reg(n->args[0]);
        putR(BICR, v(i), ra, rn);
        break;
      }
      comm(ANDR, ANDI, i, a, b);
      break;
    }
    case ::Op::Or:
      if (!folded[i->id])
        comm(ORRR, ORRI, i, a, b);
      break;
    case ::Op::Xor: comm(EORR, EORI, i, a, b); break;
    case ::Op::Shl:
    case ::Op::ShrL:
    case ::Op::ShrA: {
      int k = (int)i->op - (int)::Op::Shl;
      if (isC(b)) {
        u32 s = (u32)b->imm & 31;
        if (!s)
          putI(P_MV, v(i), reg(a), 0);
        else
          putI((u16)(LSLI + k), v(i), reg(a), s);
      } else {
        u32 ra = reg(a), rb = count(b);
        putR((u16)(LSLR + k), v(i), ra, rb);
      }
      break;
    }
    // ror by the low byte of a count rotates by it modulo 32; a left
    // rotate is a right one by the negated count
    case ::Op::RotL:
    case ::Op::RotR: {
      if (isC(b)) {
        u32 s = (u32)b->imm & 31;
        if (i->op == ::Op::RotL)
          s = (32 - s) & 31;
        if (!s)
          putI(P_MV, v(i), reg(a), 0);
        else
          putI(RORI, v(i), reg(a), s);
      } else {
        u32 ra = reg(a), rb = reg(b);
        if (i->op == ::Op::RotL) {
          u32 t = newV();
          putI(RSBI, t, rb, 0);
          rb = t;
        }
        putR(RORR, v(i), ra, rb);
      }
      break;
    }
    case ::Op::Neg: putI(RSBI, v(i), reg(a), 0); break;
    case ::Op::Abs: {
      u32 ra = reg(a), t = newV();
      MInst& c = putP(CMPI);
      c.nu = 1;
      c.r[0] = ra;
      putI(RSBI, t, ra, 0);
      putRI(SEL, v(i), t, ra, MI);
      break;
    }
    case ::Op::Not: putI(MVNR, v(i), reg(a), 0); break;
    // Ctz of 32 bits (narrower ones expand.cc's), BitRev of n bits
    case ::Op::BitRev:
    case ::Op::Ctz: {
      bool count = i->op == ::Op::Ctz;
      u32 n = (u32)i->imm, rev = count || n < 32 ? newV() : v(i);
      putI(RBIT, rev, reg(a));
      if (count)
        putI(CLZ, v(i), rev);
      else if (n < 32)
        putI(LSRI, v(i), rev, 32 - n);
      break;
    }
    case ::Op::Clz: putI(CLZ, v(i), reg(a), 0); break;
    case ::Op::Crc32: {
      MInst& m = putR(CRC32, v(i), reg(a), reg(b));
      m.aux = (i->size == 4 ? 2u : i->size == 2 ? 1u
                                                : 0u) |
              (i->aux ? 4u : 0u);
      break;
    }
    case ::Op::Clmul:
    case ::Op::ClmulH: {
      u32 bits = (u32)i->imm, ra = reg(a), rb = reg(b);
      auto zext = [&](u32 src) -> u32 {
        if (bits >= 32)
          return src;
        u32 t = newV();
        if (bits == 8)
          putI(UXTB, t, src, 0);
        else if (bits == 16)
          putI(UXTH, t, src, 0);
        else
          putI(UBFX, t, src, bits);
        return t;
      };
      ra = zext(ra);
      rb = zext(rb);
      if (bits == 32) {
        putR(PMULL32, v(i), ra, rb).imm = i->op == ::Op::ClmulH ? 1 : 0;
      } else {
        u32 lo = newV();
        putR(PMULL32, lo, ra, rb).imm = 0;
        if (i->op == ::Op::ClmulH)
          putI(LSRI, v(i), lo, bits);
        else if (bits == 8)
          putI(UXTB, v(i), lo, 0);
        else if (bits == 16)
          putI(UXTH, v(i), lo, 0);
        else
          putI(UBFX, v(i), lo, bits);
      }
      break;
    }
    case ::Op::Bswap:
      if (i->imm == 16) {
        u32 t = newV();
        putI(REV, t, reg(a), 0);
        putI(LSRI, v(i), t, 16);
      } else
        putI(REV, v(i), reg(a), 0);
      break;
    case ::Op::Eq:
    case ::Op::Ne:
    case ::Op::LtS:
    case ::Op::LeS:
    case ::Op::LtU:
    case ::Op::LeU:
    case ::Op::LtC:
      if (!folded[i->id]) {
        Cond cc = cmp(i);
        MInst& s = putP(SETCC);
        s.nd = 1;
        s.r[0] = v(i);
        s.imm = cc;
      }
      break;
    // conditional moves after the condition's compare
    case ::Op::Select: {
      u32 rx = reg(b), ry = reg(i->args[2]);
      Cond cc = test(a);
      if (isFloatTy(i->ty))
        putRI(FSEL, v(i), rx, ry, cc | (i->ty == IT_F64 ? 16 : 0));
      else
        putRI(SEL, v(i), rx, ry, cc);
      break;
    }
    case ::Op::SExt:
    case ::Op::ZExt: {
      bool s = i->op == ::Op::SExt;
      u32 w = (u32)i->imm;
      if (w >= 32)
        putI(P_MV, v(i), reg(a), 0);
      else if (w == 8)
        putI(s ? SXTB : UXTB, v(i), reg(a), 0);
      else if (w == 16)
        putI(s ? SXTH : UXTH, v(i), reg(a), 0);
      else if (T.ext & EXT_V6) {
        u32 t = newV();
        putI(LSLI, t, reg(a), 32 - w);
        putI(s ? ASRI : LSRI, v(i), t, 32 - w);
      } else
        putI(s ? SBFX : UBFX, v(i), reg(a), w);
      break;
    }
    case ::Op::Load: load(i); break;
    case ::Op::Store: store(i); break;
    case ::Op::Call:
    case ::Op::CallInd: call(i); break;
    case ::Op::Syscall: syscall(i); break;
    case ::Op::AtomicRmw:
    case ::Op::AtomicCmpXchg: stdAtomic(i, {ATOMIC_RMW, ATOMIC_CAS, R0, R0 + 1, R0 + 1, R0 + 2, R0}); break;
    case ::Op::Br: {
      putBr(P_J, i->tgt[0]->id);
      break;
    }
    case ::Op::CondBr: branch(i); break;
    case ::Op::JumpTable:
      stdJumpTable(i, {P_LAB, LDR, ADDR, P_JR, 0, 0, 0, T.fixedLow ? (u8)(JT_IDX | JT_ABS) : (u8)JT_IDX});
      break;
    case ::Op::Ret: stdRet(i, P_RET); break;
    default: fatal("internal: unexpected '%s' for this target", opName(i->op));
    }
  }

  void selRetAddr(u32 d) override { putMov(d, LR, false); }
  void entry() override { stdEntry(P_ENTRY); }
};

}  // namespace

void ARM32::isel(IRModule& m, IRFunc& f, MFunc& mf) {
  Sel s(m, f, mf, *this);
  s.run();
}

}  // namespace arm32
