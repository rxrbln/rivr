// rivr - AArch64 instruction selection
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "arm.h"
#include "codegen/arm/neon.h"
#include "codegen/isel.h"
#include "comp/simplify.h"

namespace arm {

RIVR_NOINLINE void li(Vec<MInst>& out, u32 rd, i64 v) {
  // a bitmask immediate in one orr from xzr where movz and movk take more
  u32 n = 0;
  liGen((u64)v, [&](u16, u32, u32) { n++; });
  i32 e = n > 1 ? logImm((u64)v, false) : -1;
  if (e >= 0) {
    MInst m;
    m.op = ORRI;
    m.nd = 1;
    m.r[0] = rd;
    m.imm = e;
    out.push(m);
    return;
  }
  liGen((u64)v, [&](u16 op, u32 imm, u32 hw) {
    MInst m;
    m.op = op;
    m.nd = 1;
    m.r[0] = rd;
    m.imm = imm | hw << 16;
    if (op == MOVK) {
      m.nu = 1;
      m.r[1] = rd;
    }
    out.push(m);
  });
}

static bool addImm(i64 v) {
  if (v == INT64_MIN)
    return false;
  u64 a = v < 0 ? 0 - (u64)v : (u64)v;
  return a < 4096 || (!(a & 0xfff) && (a >> 12) < 4096);
}

// lane sizes from vecPut; SVE multiplies and divides under p0 (movprfx)
static const VecForm neonForms[] = {
    {::Op::Add, VL_INT, VS_BIN, VADD},
    {::Op::UAvg, VL_8 | VL_16, VS_BIN, VURHADD},
    {::Op::UAbd, VL_8 | VL_16 | VL_32, VS_BIN, VUABD},
    {::Op::UAddSat, VL_INT, VS_BIN, VUQADD},
    {::Op::MulHRS, VL_16, VS_BIN, VSQRDMULH},
    {::Op::Abs, VL_INT, VS_UN, VABS},
    {::Op::SMin, VL_8 | VL_16 | VL_32, VS_BIN, VSMIN},
    {::Op::SMax, VL_8 | VL_16 | VL_32, VS_BIN, VSMAX},
    {::Op::UMin, VL_8 | VL_16 | VL_32, VS_BIN, VUMIN},
    {::Op::UMax, VL_8 | VL_16 | VL_32, VS_BIN, VUMAX},
    {::Op::Sub, VL_INT, VS_BIN, VSUB},
    {::Op::Mul, VL_8 | VL_16 | VL_32, VS_BIN, VMUL},
    {::Op::And, VL_INT | VL_FLOAT | VL_F16, VS_BIN, VAND},
    {::Op::Or, VL_INT | VL_FLOAT | VL_F16, VS_BIN, VORR},
    {::Op::Xor, VL_INT | VL_FLOAT | VL_F16, VS_BIN, VEOR},
    {::Op::FAdd, VL_FLOAT | VL_F16, VS_BIN, VFADD},
    {::Op::FSub, VL_FLOAT | VL_F16, VS_BIN, VFSUB},
    {::Op::FMul, VL_FLOAT | VL_F16, VS_BIN, VFMUL},
    {::Op::FDiv, VL_FLOAT | VL_F16, VS_BIN, VFDIV},
    {::Op::FMax, VL_FLOAT | VL_F16, VS_BIN, VFMAX},
    {::Op::FMin, VL_FLOAT | VL_F16, VS_BIN, VFMIN},
    {::Op::FEq, VL_FLOAT | VL_F16, VS_BIN, VFCMEQ},
    {::Op::FLt, VL_FLOAT | VL_F16, VS_REV, VFCMGT},
    {::Op::FLe, VL_FLOAT | VL_F16, VS_REV, VFCMGE},
    {::Op::Not, VL_INT | VL_FLOAT | VL_F16, VS_UN, VNOT},
    {::Op::Neg, VL_INT, VS_UN, VNEG},
    {::Op::Clz, VL_8 | VL_16 | VL_32, VS_UN, VCLZ},
    {::Op::FNeg, VL_FLOAT | VL_F16, VS_UN, VFNEG},
    {::Op::FAbs, VL_FLOAT | VL_F16, VS_UN, VFABS},
    {::Op::FSqrt, VL_FLOAT | VL_F16, VS_UN, VFSQRT},
    {::Op::FToI, VL_32, VS_UN, VFCVTZS},
    {::Op::IToF, VL_F32, VS_UN, VSCVTF},
    {::Op::Shl, VL_INT, VS_SHIFT, VSHL},
    {::Op::ShrL, VL_INT, VS_SHIFT, VUSHR},
    {::Op::ShrA, VL_INT, VS_SHIFT, VSSHR},
};
static const VecForm sveForms[] = {
    {::Op::Add, VL_INT, VS_BIN, ZADD},
    {::Op::UAddSat, VL_INT, VS_BIN, ZUQADD},
    {::Op::MulHRS, VL_16, VS_BIN, ZSQRDMULH},
    {::Op::Abs, VL_INT, VS_UN, ZABS},
    {::Op::Sub, VL_INT, VS_BIN, ZSUB},
    {::Op::And, VL_INT | VL_FLOAT | VL_F16, VS_BIN, ZAND},
    {::Op::Or, VL_INT | VL_FLOAT | VL_F16, VS_BIN, ZORR},
    {::Op::Xor, VL_INT | VL_FLOAT | VL_F16, VS_BIN, ZEOR},
    {::Op::FAdd, VL_FLOAT | VL_F16, VS_BIN, ZFADD},
    {::Op::FSub, VL_FLOAT | VL_F16, VS_BIN, ZFSUB},
    {::Op::FMul, VL_FLOAT | VL_F16, VS_BIN, ZFMUL},
    {::Op::FSqrt, VL_FLOAT | VL_F16, VS_UN, ZFSQRT},
    {::Op::FEq, VL_FLOAT | VL_F16, VS_BIN, ZFCMEQ},
    {::Op::FLt, VL_FLOAT | VL_F16, VS_REV, ZFCMGT},
    {::Op::FLe, VL_FLOAT | VL_F16, VS_REV, ZFCMGE},
    {::Op::Not, VL_INT | VL_FLOAT | VL_F16, VS_UN, ZNOT},
    {::Op::Neg, VL_INT, VS_UN, ZNEG},
    {::Op::Clz, VL_INT, VS_UN, ZCLZ},
    {::Op::Popcnt, VL_INT, VS_UN, ZCNT},
    {::Op::BitRev, VL_INT, VS_UN, ZRBIT},
    {::Op::Bswap, VL_16 | VL_32 | VL_64, VS_UN, ZREVB},
    {::Op::FNeg, VL_FLOAT | VL_F16, VS_UN, ZFNEG},
    {::Op::FAbs, VL_FLOAT | VL_F16, VS_UN, ZFABS},
    {::Op::Shl, VL_INT, VS_SHIFT, ZLSL},
    {::Op::ShrL, VL_INT, VS_SHIFT, ZLSR},
    {::Op::ShrA, VL_INT, VS_SHIFT, ZASR},
    // destructive under p0 (imm 1: emit movprfx d, a first in vecPut)
    {::Op::Mul, VL_INT, VS_BIN, ZMUL, 1},
    {::Op::FDiv, VL_FLOAT, VS_BIN, ZFDIV, 1},
    {::Op::SMin, VL_INT, VS_BIN, ZSMIN, 1},
    {::Op::SMax, VL_INT, VS_BIN, ZSMAX, 1},
    {::Op::UMin, VL_INT, VS_BIN, ZUMIN, 1},
    {::Op::UMax, VL_INT, VS_BIN, ZUMAX, 1},
    {::Op::FMin, VL_FLOAT | VL_F16, VS_BIN, ZFMIN, 1},
    {::Op::FMax, VL_FLOAT | VL_F16, VS_BIN, ZFMAX, 1},
    {::Op::UAbd, VL_8 | VL_16 | VL_32, VS_BIN, ZUABD, 1},
    {::Op::UAvg, VL_8 | VL_16, VS_BIN, ZURHADD, 1},
    {::Op::MulHU, VL_16 | VL_32, VS_BIN, ZUMULH, 1},
    {::Op::MulHS, VL_16 | VL_32, VS_BIN, ZSMULH, 1},
};

namespace {

static const MemOps memOpTable = {{{LDRB, LDRH, LDRW, LDRX}, {LDRSB, LDRSH, LDRSW, LDRX}}, {STRB, STRH, STRW, STRX}, {LDRHF, LDRS, LDRD}, {STRHF, STRS, STRD}};

struct Sel : ISel {
  Sel(IRModule& m, IRFunc& fn, MFunc& out, u32 ext, bool abs)
      : ISel(m, fn, out), sve(ext & EXT_SVE), sve2(ext & EXT_SVE2), fhm(ext & EXT_FHM), cssc(ext & EXT_CSSC), sha3(ext & EXT_SHA3), absTables(abs) {
    memOps = memOpTable;
    vec = sve ? sveForms : neonForms;
    nvec = sve ? countof(sveForms) : countof(neonForms);
    foldsData = true;
    zeroReg = XZR;
    spReg = SP;
    slotOp = ADDI;
    laOp = P_LA;
    lafOp = P_LAF;
    tlsOp = P_TLS;
    stLdW = LDRX;
    stStW = STRX;
    stLdF32 = stLdF64 = LDRD;
    stStF32 = stStF64 = STRD;
    findLoops();
  }

  bool sve, sve2, fhm, cssc, sha3;  // SVE instead of NEON, SVE2, FEAT_FHM, FEAT_CSSC, FEAT_SHA3
  bool absTables;                   // jump tables of absolute addresses
  using Shrn = NeonShrn;
  struct StoreGrp {
    Inst* first = nullptr;
    u32 regs[4] = {};
    u32 tmp[4] = {};
  };
  struct Bit3 {
    u16 op = 0;
    u8 imm = 0;
    Inst *a = nullptr, *b = nullptr, *c = nullptr;
  };
  Vec<u8> vnarrow, wmul, wadd, vmulFused, vshrnSkip, vstoreGpos, vstoreGlen, vqSkip, vfhm;
  Vec<Inst*> vmlaMul, vqPair, vshrnBypass;
  Vec<u32> vstoreGid;
  Vec<u8> ordered;  // by id: a load or store that is a load-acquire or store-release
  Vec<StoreGrp> vstoreGrps;
  Vec<Shrn> vshrnInfo;
  Vec<Bit3> vbit3;

  struct XtlEntry {
    u32 src, dst;
    u8 w, sign, q;
  };
  struct ShlSplat {
    u32 dst;
    u8 sz, k;
  };
  MBlock* xtlBlock = nullptr;
  Vec<XtlEntry> xtlCache;
  Vec<ShlSplat> shlSplatCache;

  static bool narrowFit(Inst* x, u32 L, bool sgn) { return neonNarrowFit(x, L, sgn); }
  RIVR_NOINLINE static bool isNarrowSrc(Inst* x) {
    return (x->op == ::Op::VLoad && x->imm < 2 && x->size < laneBytes(x->ty)) ||
           (x->op == ::Op::VField && x->size < laneBytes(x->ty)) ||
           (x->op == ::Op::VUnpack && x->size < laneBytes(x->ty));
  }
  static u32 narrowQ(Inst* x) { return x->op == ::Op::VUnpack ? (u32)x->imm & 1u : 0u; }
  static bool isSplatConst(Inst* x, u32 bits, u64 want) { return neonSplatConst(x, bits, want); }
  static u32 narrowPairSign(Inst* a, Inst* c, u32 L) {
    if (narrowFit(a, L, false) && narrowFit(c, L, false))
      return 1;
    if (narrowFit(a, L, true) && narrowFit(c, L, true))
      return 2;
    return 0;
  }
  RIVR_NOINLINE void analyzeNeonShrn() {
    // 1. shrn / rshrn / uqxtn: right shift or unsigned clamp feeding a truncating vector store
    for (Block* b : f.blocks)
      for (Inst* st : b->insts) {
        if (st->dead || st->op != ::Op::VStore)
          continue;
        u32 n = st->imm >= 2 ? (u32)st->imm : 1;
        for (u32 k = 0; k < n; k++) {
          Inst* val = st->args[1 + k];
          if (isVecFloat(val->ty) || st->size >= laneBytes(val->ty))
            continue;
          u32 L = lg(laneBytes(val->ty)), nb = 4u << L;
          if (Inst* src = neonMatchClamp(val, b, 8 * st->size)) {
            vshrnSkip[val->id] = 1;
            vshrnInfo[val->id] = Shrn{src, 0, 0, 1};
            continue;
          }
          neonMatchShrn(val, b, nb, vshrnSkip, vshrnInfo[val->id], &vshrnBypass);
        }
      }
    // skip splats whose only real users were absorbed into rshrn / uqxtn
    // (the rounding and clamp constants, not a splat that is narrowed itself)
    for (Block* b : f.blocks)
      for (Inst* i : b->insts) {
        if (i->dead || i->op != ::Op::VSplat || !realUsers(i))
          continue;
        bool all = true;
        for (Inst* u : i->users) {
          if (u->op == ::Op::DbgValue)
            continue;
          all &= vshrnSkip[u->id] && vshrnInfo[u->id].src != i && vshrnBypass[u->id] != i;
          for (Inst* w : u->users)
            all &= vshrnInfo[w->id].src != i;
        }
        if (all)
          vshrnSkip[i->id] = 1;
      }
  }
  RIVR_NOINLINE void analyzeNeonWide() {
    // 2. widening multiplies (umull / smull) on v16/v32 and widening add/sub
    // (uaddl/saddl/usubl/ssubl/uaddw/saddw/usubw/ssubw) on v16/v32/v64
    auto shlNarrow = [](Inst* x, Inst* u) -> bool {
      return isNarrowSrc(x) && u->op == ::Op::Shl && u->args[0] == x && u->ty == x->ty && isC(u->args[1]) &&
             u->args[1]->imm > 0 && u->args[1]->imm < (i64)(4u * laneBytes(x->ty));
    };
    for (Block* b : f.blocks)
      for (Inst* i : b->insts) {
        if (i->dead || !isVecTy(i->ty) || isVecFloat(i->ty) || laneBytes(i->ty) < 2)
          continue;
        bool ns = isNarrowSrc(i);
        if ((!ns && !(i->op == ::Op::VSplat && isC(i->args[0]))) || !realUsers(i))
          continue;
        bool ok = true;
        for (Inst* u : i->users) {
          if (u->op == ::Op::DbgValue)
            continue;
          bool mulOk = u->op == ::Op::Mul && u->ty == i->ty && (i->ty == IT_V16 || i->ty == IT_V32);
          bool addOk = ns && (u->op == ::Op::Add || u->op == ::Op::Sub) && u->ty == i->ty && !vshrnSkip[u->id];
          if (!mulOk && !addOk && !shlNarrow(i, u))
            ok = false;
        }
        if (ok)
          vnarrow[i->id] = 1;
      }
    auto pickWadd = [&](Inst* s) -> u8 {
      Inst *a = s->args[0], *c = s->args[1];
      u32 L = lg(laneBytes(s->ty));
      bool na = isNarrowSrc(a) && vnarrow[a->id], nc = isNarrowSrc(c) && vnarrow[c->id];
      if (na && nc && narrowQ(a) == narrowQ(c))
        if (u32 sg = narrowPairSign(a, c, L))
          return (u8)(1 | (sg == 1 ? 4u : 0u) | narrowQ(a) << 3);
      auto pickOne = [&](Inst* x, u32 kind) -> u8 {
        bool uns = narrowFit(x, L, false);
        return (uns || narrowFit(x, L, true)) ? (u8)(kind | (u32)uns << 2 | narrowQ(x) << 3) : 0;
      };
      if (nc && a != c)
        if (u8 r = pickOne(c, 2))
          return r;
      if (na && a != c && s->op == ::Op::Add)
        return pickOne(a, 3);
      return 0;
    };
    // 2b/3. wmul, integer mla/mls (and umlal/smlal/umlsl/smlsl), and wadd in one SSA-order pass
    for (Block* b : f.blocks)
      for (Inst* i : b->insts) {
        if (i->dead || !isVecTy(i->ty) || isVecFloat(i->ty))
          continue;
        if (i->op == ::Op::Mul && (i->ty == IT_V16 || i->ty == IT_V32)) {
          Inst *a = i->args[0], *c = i->args[1];
          if (!vnarrow[a->id] || !vnarrow[c->id] || (!isNarrowSrc(a) && !isNarrowSrc(c)))
            continue;
          if (isNarrowSrc(a) && isNarrowSrc(c) && narrowQ(a) != narrowQ(c))
            continue;
          u32 L = lg(laneBytes(i->ty)), q = isNarrowSrc(a) ? narrowQ(a) : narrowQ(c);
          if (u32 sg = narrowPairSign(a, c, L))
            wmul[i->id] = (u8)(sg | q << 2);
        } else if (!vshrnSkip[i->id] && (i->op == ::Op::Add || i->op == ::Op::Sub)) {
          if (laneBytes(i->ty) <= 4) {
            Inst* pick = nullptr;
            for (u32 k = i->op == ::Op::Sub ? 1 : 0; k < 2; k++) {
              Inst* m = i->args[k];
              if (m->op != ::Op::Mul || m->ty != i->ty || m->bb != b || realUsers(m) != 1 || vmulFused[m->id])
                continue;
              if (!pick || (wmul[m->id] && !wmul[pick->id]))
                pick = m;
            }
            if (!pick && (i->ty == IT_V16 || i->ty == IT_V32))
              for (u32 k = i->op == ::Op::Sub ? 1 : 0; k < 2 && !pick; k++) {
                Inst* m = i->args[k];
                if (m->op == ::Op::Shl && m->ty == i->ty && m->bb == b && realUsers(m) == 1 && !vmulFused[m->id] &&
                    vnarrow[m->args[0]->id] && shlNarrow(m->args[0], m) &&
                    m->args[1]->imm < (i64)(4u * laneBytes(i->ty) - (m->args[0]->sign ? 1u : 0u)))
                  pick = m;
              }
            if (pick) {
              vmulFused[pick->id] = 1;
              vmlaMul[i->id] = pick;
              continue;
            }
          }
          if (laneBytes(i->ty) >= 2)
            wadd[i->id] = pickWadd(i);
        }
      }
    bool chg = true;
    while (chg) {
      chg = false;
      for (Block* b : f.blocks)
        for (Inst* i : b->insts) {
          if (!vnarrow[i->id])
            continue;
          bool ok = true;
          for (Inst* u : i->users) {
            if (u->op == ::Op::DbgValue || wmul[u->id] || shlNarrow(i, u))
              continue;
            u32 kind = wadd[u->id] & 3;
            bool usedNarrow = kind == 1 || (kind == 2 && u->args[1] == i && u->args[0] != i) ||
                              (kind == 3 && u->args[0] == i && u->args[1] != i);
            if (!usedNarrow)
              ok = false;
          }
          if (!ok) {
            vnarrow[i->id] = 0;
            for (Inst* u : i->users) {
              if (u->op == ::Op::DbgValue)
                continue;
              wmul[u->id] = 0;
              if (u->op == ::Op::Shl && vmulFused[u->id]) {
                vmulFused[u->id] = 0;
                if (Inst* p = realUser(u))
                  vmlaMul[p->id] = nullptr;
              }
              if (wadd[u->id])
                wadd[u->id] = pickWadd(u);
            }
            chg = true;
          }
        }
    }
  }
  RIVR_NOINLINE void analyzeNeonFhm() {
    // 2b. FEAT_FHM: widening f16 -> f32 FMA (fmlal / fmlal2 / fmlsl / fmlsl2)
    if (!fhm)
      return;
    auto isF16Src = [](Inst* x) {
      return x->ty == IT_VF32 && x->size == 2 &&
             (x->op == ::Op::VUnpack || (x->op == ::Op::VLoad && x->imm < 2));
    };
    auto fmaMulArg = [&](Inst* fma, u32 k) -> Inst* {
      Inst* x = fma->args[k];
      if (M.level && x->op == ::Op::FNeg && x->bb == fma->bb && realUsers(x) == 1)
        return x->args[0];
      return x;
    };
    for (Block* b : f.blocks)
      for (Inst* i : b->insts) {
        if (i->dead || i->op != ::Op::FMA || i->ty != IT_VF32)
          continue;
        Inst *fa = fmaMulArg(i, 0), *fb = fmaMulArg(i, 1);
        if (!isF16Src(fa) || !isF16Src(fb) || narrowQ(fa) != narrowQ(fb))
          continue;
        vfhm[i->id] = (u8)(1u | narrowQ(fa) << 1);
      }
    auto usedByVfhm = [&](Inst* x) {
      if (!realUsers(x))
        return false;
      for (Inst* u : x->users) {
        if (u->dead || u->op == ::Op::DbgValue)
          continue;
        if (u->op == ::Op::FMA && vfhm[u->id] && (u->args[0] == x || u->args[1] == x) && u->args[2] != x)
          continue;
        if (M.level && u->op == ::Op::FNeg && realUsers(u) == 1) {
          Inst* fma = realUser(u);
          if (fma && fma->op == ::Op::FMA && fma->bb == u->bb && vfhm[fma->id] &&
              (fma->args[0] == u || fma->args[1] == u) && fma->args[2] != u)
            continue;
        }
        return false;
      }
      return true;
    };
    for (bool chg = true; chg;) {
      chg = false;
      for (Block* b : f.blocks)
        for (Inst* i : b->insts) {
          if (i->dead || !vfhm[i->id])
            continue;
          if (!usedByVfhm(fmaMulArg(i, 0)) || !usedByVfhm(fmaMulArg(i, 1))) {
            vfhm[i->id] = 0;
            chg = true;
          }
        }
    }
    for (Block* b : f.blocks)
      for (Inst* i : b->insts)
        if (!i->dead && vfhm[i->id]) {
          vnarrow[fmaMulArg(i, 0)->id] = 1;
          vnarrow[fmaMulArg(i, 1)->id] = 1;
        }
  }
  RIVR_NOINLINE void analyzeNeonMem() {
    // 4. combine adjacent narrowing stores (2-way 8B or 4-way 4B) into 16B str q or st2-4.16b/8h
    groupNarrowVStores(
        vstoreGid, vstoreGpos, vstoreGlen, nullptr,
        [](Inst* a, Inst* b, u32 n, u32 want, void* ctx) -> bool {
          if (want != 4)
            return true;
          const auto& sh = static_cast<Sel*>(ctx)->vshrnInfo;
          for (u32 f0 = 0; f0 < n; f0++)
            if (sh[b->args[1 + f0]->id].sat != sh[a->args[1 + f0]->id].sat)
              return false;
          return true;
        },
        [](Inst* st0, void* ctx) -> u32 {
          auto& gs = static_cast<Sel*>(ctx)->vstoreGrps;
          gs.push(StoreGrp{st0});
          return gs.n;
        },
        this);
    // 5. pair full 16-byte NEON VLoad/VStore from the same base at [off, off+16] into ldp/stp q
    // 6. NEON bsl: Xor(ev, And(Xor(tv, ev), m)) or Or/Xor(And(tv, m), And(ev, Not(m)))
    struct QOpen {
      Inst *base, *inst;
      i64 off;
      bool st, noAlias;
    };
    for (Block* b : f.blocks) {
      Vec<QOpen> qopen;
      for (Inst* i : b->insts) {
        if (i->dead)
          continue;
        bool isLd = i->op == ::Op::VLoad && i->imm < 2 && i->size == laneBytes(i->ty) && realUsers(i) > 0;
        bool isSt = i->op == ::Op::VStore && i->imm < 2 && i->size == laneBytes(i->args[1]->ty);
        if (isLd || isSt) {
          i64 off;
          Inst* base = addrBase(i->args[0], off);
          for (u32 k = qopen.n; k-- > 0;) {
            QOpen& o = qopen[k];
            i64 lo = o.st ? o.off : o.off + 16;
            bool disj = (o.noAlias && i->ptr) || disjSlotGlobal(o.base, base);
            if ((o.st != isSt && (o.base == base ? (off < lo + 16 && off + 16 > lo) : !disj)) ||
                (o.st && isSt && o.base != base && !disj))
              qopen[k] = qopen[--qopen.n];
          }
          if (base->op != ::Op::Slot && base->op != ::Op::Global) {
            bool matched = false;
            for (u32 k = 0; k < qopen.n; k++) {
              QOpen& o = qopen[k];
              if (o.base == base && o.st == isSt) {
                if (off == o.off + 16 && !(o.off & 15) && o.off >= -1024 && o.off <= 1008) {
                  if (isSt) {
                    vqSkip[o.inst->id] = 1;
                    vqPair[i->id] = o.inst;
                  } else {
                    vqPair[o.inst->id] = i;
                    vqSkip[i->id] = 1;
                  }
                  matched = true;
                }
                qopen[k] = qopen[--qopen.n];
                break;
              }
            }
            if (!matched && !(off & 15) && off >= -1024 && off <= 1008)
              qopen.push(QOpen{base, i, off, isSt, i->ptr});
          }
        } else if (i->op == ::Op::VLoad || i->op == ::Op::VStore || touchesMemory(i->op)) {
          qopen.clear();
        }
      }
    }
  }
  // Fuse 2/3-input bitwise trees: NEON bsl/bic (+sha3 eor3/bcax/xar/rax1) and SVE bic (SVE2 bsl*/eor3/bcax)
  RIVR_NOINLINE void analyzeVecBit3(const Vec<u32>* epoch) {
    auto sameEp = [&](Inst* x, Inst* y) { return !epoch || (*epoch)[x->id] == (*epoch)[y->id]; };
    auto canSkip = [&](Inst* x, Block* b, Inst* root) {
      return x->bb == b && realUsers(x) == 1 && !vshrnSkip[x->id] && sameEp(x, root);
    };
    for (Block* b : f.blocks)
      for (u32 k = b->insts.n; k-- > 0;) {
        Inst* i = b->insts[k];
        if (i->dead || !isVecTy(i->ty) || vshrnSkip[i->id] || xarOf(i))
          continue;
        if (sve2 && i->op == ::Op::Not) {
          Inst* x = i->args[0];
          if (canSkip(x, b, i)) {
            BitMux bm;
            if (x->op == ::Op::Select) {
              vbit3[i->id] = Bit3{ZNBSL, 0, x->args[1], x->args[2], x->args[0]};
              vshrnSkip[x->id] = 1;
              continue;
            }
            if (matchBitMux(x, bm) && !vshrnSkip[bm.s0->id] && !vshrnSkip[bm.s1->id] &&
                (!bm.s2 || !vshrnSkip[bm.s2->id]) && sameEp(bm.s0, i) && sameEp(bm.s1, i) &&
                (!bm.s2 || sameEp(bm.s2, i))) {
              vbit3[i->id] = Bit3{ZNBSL, 0, bm.tv, bm.ev, bm.m};
              vshrnSkip[x->id] = vshrnSkip[bm.s0->id] = vshrnSkip[bm.s1->id] = 1;
              if (bm.s2)
                vshrnSkip[bm.s2->id] = 1;
              continue;
            }
          }
        }
        if (sve2 && i->op == ::Op::Select) {
          Inst *mk = i->args[0], *tv = i->args[1], *ev = i->args[2];
          bool n1 = tv->op == ::Op::Not && tv != ev && tv != mk && canSkip(tv, b, i);
          bool n2 = ev->op == ::Op::Not && tv != ev && ev != mk && canSkip(ev, b, i);
          if (n1 || n2) {
            vbit3[i->id] = Bit3{n1 && n2 ? ZNBSL : n1 ? ZBSL1N
                                                      : ZBSL2N,
                                0, n1 ? tv->args[0] : tv, n2 ? ev->args[0] : ev, mk};
            if (n1)
              vshrnSkip[tv->id] = 1;
            if (n2)
              vshrnSkip[ev->id] = 1;
            continue;
          }
        }
        if (!sve || sve2) {
          BitMux bm;
          if (matchBitMux(i, bm) && !vshrnSkip[bm.s0->id] && !vshrnSkip[bm.s1->id] &&
              (!bm.s2 || !vshrnSkip[bm.s2->id]) && sameEp(bm.s0, i) && sameEp(bm.s1, i) &&
              (!bm.s2 || sameEp(bm.s2, i))) {
            vshrnSkip[bm.s0->id] = vshrnSkip[bm.s1->id] = 1;
            if (bm.s2)
              vshrnSkip[bm.s2->id] = 1;
            if (!sve) {
              vbit3[i->id] = Bit3{VBSL, 0, bm.m, bm.tv, bm.ev};
            } else {
              Inst *tv = bm.tv, *ev = bm.ev;
              bool n1 = tv->op == ::Op::Not && tv != ev && tv != bm.m && canSkip(tv, b, i);
              bool n2 = ev->op == ::Op::Not && tv != ev && ev != bm.m && canSkip(ev, b, i);
              vbit3[i->id] = Bit3{n1 && n2 ? ZNBSL : n1 ? ZBSL1N
                                                 : n2   ? ZBSL2N
                                                        : ZBSL,
                                  0, n1 ? tv->args[0] : tv, n2 ? ev->args[0] : ev, bm.m};
              if (n1)
                vshrnSkip[tv->id] = 1;
              if (n2)
                vshrnSkip[ev->id] = 1;
            }
            continue;
          }
        }
        if (!sve && sha3 && (i->op == ::Op::RotL || i->op == ::Op::RotR) && i->ty == IT_V64 && isC(i->args[1])) {
          Inst* x = i->args[0];
          if (x->op == ::Op::Xor && canSkip(x, b, i)) {
            u32 r = (u32)i->args[1]->imm & 63u;
            if (i->op == ::Op::RotL)
              r = (64u - r) & 63u;
            vbit3[i->id] = Bit3{VXAR, (u8)r, x->args[0], x->args[1], nullptr};
            vshrnSkip[x->id] = 1;
            continue;
          }
        }
        if (!sve && sha3 && i->op == ::Op::Xor && i->ty == IT_V64) {
          bool hit = false;
          for (u32 s = 0; s < 2 && !hit; s++) {
            Inst *rot = i->args[s], *o = i->args[1 - s];
            if ((rot->op == ::Op::RotL || rot->op == ::Op::RotR) && rot != o && canSkip(rot, b, i) &&
                isC(rot->args[1]) &&
                ((rot->op == ::Op::RotL && ((u32)rot->args[1]->imm & 63u) == 1) ||
                 (rot->op == ::Op::RotR && ((u32)rot->args[1]->imm & 63u) == 63))) {
              vbit3[i->id] = Bit3{VRAX1, 0, o, rot->args[0], nullptr};
              vshrnSkip[rot->id] = 1;
              hit = true;
            }
          }
          if (hit)
            continue;
        }
        if (((!sve && sha3) || sve2) && i->op == ::Op::Xor) {
          bool hit = false;
          for (u32 s = 0; s < 2 && !hit; s++) {
            Inst *an = i->args[s], *o = i->args[1 - s];
            if (an->op != ::Op::And || an == o || !canSkip(an, b, i))
              continue;
            for (u32 j = 0; j < 2 && !hit; j++) {
              Inst *nt = an->args[j], *m = an->args[1 - j];
              if (nt->op != ::Op::Not || nt == m || nt == o || vshrnSkip[nt->id] ||
                  (sve && nt->bb == b && !sameEp(nt, i)) ||
                  (sve && fusedEq(nt->args[0])) || (!sve && neonNotFused(nt)))
                continue;
              vbit3[i->id] = Bit3{sve ? ZBCAX : VBCAX, 0, o, m, nt->args[0]};
              vshrnSkip[an->id] = 1;
              if (canSkip(nt, b, i))
                vshrnSkip[nt->id] = 1;
              hit = true;
            }
          }
          if (hit)
            continue;
          for (u32 s = 0; s < 2 && !hit; s++) {
            Inst *x = i->args[s], *o = i->args[1 - s];
            if (x->op == ::Op::Xor && x != o && canSkip(x, b, i)) {
              vbit3[i->id] = Bit3{sve ? ZEOR3 : VEOR3, 0, o, x->args[0], x->args[1]};
              vshrnSkip[x->id] = 1;
              hit = true;
            }
          }
          if (hit)
            continue;
        }
        if (i->op == ::Op::And) {
          for (u32 s = 0; s < 2; s++) {
            Inst *nt = i->args[s], *o = i->args[1 - s];
            if (nt->op == ::Op::Not && nt != o && canSkip(nt, b, i) &&
                !(sve && fusedEq(nt->args[0])) && !(!sve && neonNotFused(nt))) {
              vbit3[i->id] = Bit3{sve ? ZBIC : VBIC, 0, o, nt->args[0], nullptr};
              vshrnSkip[nt->id] = 1;
              break;
            }
          }
        }
      }
  }
  RIVR_NOINLINE void analyzeNeon() {
    for (Vec<u8>* a : {&vnarrow, &wmul, &wadd, &vmulFused, &vshrnSkip, &vstoreGpos, &vstoreGlen, &vqSkip, &vfhm})
      a->resize(f.nextId);
    vmlaMul.resize(f.nextId);
    vstoreGid.resize(f.nextId);
    vqPair.resize(f.nextId);
    vshrnBypass.resize(f.nextId);
    vshrnInfo.resize(f.nextId);
    vbit3.resize(f.nextId);
    analyzeNeonShrn();
    analyzeNeonWide();
    analyzeNeonFhm();
    analyzeNeonMem();
    analyzeVecBit3(nullptr);
  }
  RIVR_NOINLINE void analyzeSve() {
    vmulFused.resize(f.nextId);
    vshrnSkip.resize(f.nextId);
    vmlaMul.resize(f.nextId);
    vbit3.resize(f.nextId);
    Vec<u32> epoch;
    epoch.resize(f.nextId);
    for (Block* b : f.blocks) {
      u32 vlenEpoch = 0;
      for (Inst* i : b->insts) {
        if (i->op == ::Op::VLen || i->op == ::Op::Call || i->op == ::Op::CallInd || i->op == ::Op::Syscall ||
            i->op == ::Op::Asm)
          vlenEpoch++;
        epoch[i->id] = vlenEpoch;
      }
      for (Inst* s : b->insts) {
        if (s->dead || (s->op != ::Op::Add && s->op != ::Op::Sub))
          continue;
        if (!isVecTy(s->ty) || isVecFloat(s->ty))
          continue;
        for (u32 k = s->op == ::Op::Sub ? 1 : 0; k < 2; k++) {
          Inst* m = s->args[k];
          if (m->op != ::Op::Mul || m->ty != s->ty || m->bb != b || epoch[m->id] != epoch[s->id] ||
              realUsers(m) != 1 || vmulFused[m->id])
            continue;
          vmulFused[m->id] = 1;
          vmlaMul[s->id] = m;
          break;
        }
      }
    }
    analyzeVecBit3(&epoch);
  }
  // fmsub, fnmadd, fnmsub; NEON fmls, SVE fmls, fnmla, fnmls
  u32 fmaNegs(u8 ty) override { return isVecTy(ty) && !sve ? 1 : 3; }
  bool ffr = false;  // setffr done for the first-faulting loads since the last VLen

  bool fp(u32 r) { return isVreg(r) ? mf.vregClass(r) == RC_FP : r >= V0; }
  RIVR_NOINLINE MInst& putMov(VReg d, VReg s) {
    u32 rs = s.get(this), rd = d.get(this);
    return putI(fp(rd) ? (u16)P_FMV : (u16)P_MV, rd, rs);
  }

  // float constants go through an integer register, or the constant pool for multi-movk f64
  RIVR_NOINLINE void fconst(u32 d, Inst* c) {
    if (u32 k = fpImm8((u64)c->imm, c->ty)) {
      putU(FMOVI, d, (k & 0xff) | ftype(c->ty) << 8);
      return;
    }
    if (c->ty == IT_F64 && c->imm) {
      u32 n = 0;
      liGen((u64)c->imm, [&](u16, u32, u32) { n++; });
      if (n >= 3 && logImm((u64)c->imm, false) < 0) {
        u32 sym = tgt->poolEntry(M, (u64)c->imm, 8), base = newV();
        putSym(P_ADRP, base, sym);
        MInst& m = putI(LDRD, d, base, 0);
        m.flags = MF_DATA;
        m.sym = sym;
        m.aux = 4;
        return;
      }
    }
    u32 t = XZR;
    if (c->imm) {
      t = newV();
      li(cb->insts, t, c->imm);
    }
    putI(FMOV_FX, d, t, ftype(c->ty));
  }

  bool curCallJit = false;
  bool isJitCC(const CallSig& g) const { return (g.cc ? g.cc : M.cc) == CC_JIT; }
  // P_ENTRY and P_CALL aux: bits 0-7 x0-x7, 8-15 v0-v7, 16 x8 (indirect result), 17 x9, 18 x10
  static u32 argBit(u32 r) {
    if (r >= V0)
      return 1u << (8 + r - V0);
    if (r == X8)
      return 1u << 16;
    if (r == X0 + 9)
      return 1u << 17;
    if (r == X0 + 10)
      return 1u << 18;
    return 1u << (r - X0);
  }
  // arguments and results: x0-x7 (x8), CC_JIT: x0-x7, x9, x10; v0-v7; P_RET aux bits 0-1 x, 8-11 v
  u32 argReg(const ArgLoc& l) const {
    if (l.fp)
      return V0 + l.reg;
    if (curCallJit && l.reg >= 8)
      return X0 + l.reg + 1;  // 8 -> x9, 9 -> x10
    return X0 + l.reg;
  }

  void fop(Inst* i) override {
    Inst* a = i->args[0];
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    u32 t = ftype(a->ty);
    switch (i->op) {
    case ::Op::FAdd:
    case ::Op::FSub:
    case ::Op::FMul:
    case ::Op::FDiv: {
      static const u16 ops[] = {FADD, FSUB, FMUL, FDIV};
      floatArith(i, ops, t);
      break;
    }
    case ::Op::FNeg:
    case ::Op::FSqrt:
    case ::Op::FAbs:
      putI(i->op == ::Op::FNeg ? FNEG : i->op == ::Op::FSqrt ? FSQRT
                                                             : FABS,
           v(i), reg(a), t);
      break;
    // frintz, frintm, frintp, frinta, frintn (Arm ARM C7.2)
    case ::Op::FRound: {
      static const u8 op[] = {11, 10, 9, 12, 8};
      putI(FRINT, v(i), reg(a), t | op[i->imm] << 4);
      break;
    }
    // FMM_NUM: fminnm/fmaxnm; FMM_IEEE: fmin/fmax; FMM_ORD: fcmp + fcsel (MI/GT false for unordered)
    case ::Op::FMin:
    case ::Op::FMax: {
      u32 ra = reg(a), rb = reg(b);
      bool isMin = i->op == ::Op::FMin;
      if (i->imm == FMM_NUM) {
        putRI(isMin ? FMINNM : FMAXNM, v(i), ra, rb, t);
      } else if (i->imm == FMM_IEEE) {
        putRI(isMin ? FMIN : FMAX, v(i), ra, rb, t);
      } else {
        putS(FCMP, ra, rb, t);
        putR(FCSEL, v(i), ra, rb).imm = t | (u32)(isMin ? MI : GT) << 4;
      }
      break;
    }
    case ::Op::FMA: {
      u32 neg = 0, ra = reg(fmaArg(i, 0, neg)), rb = reg(fmaArg(i, 1, neg)), rc = reg(fmaArg(i, 2, neg));
      putR3(FMADD, v(i), ra, rb, rc).imm = t | neg << 4;
      break;
    }
    case ::Op::FEq:
    case ::Op::FNe:
    case ::Op::FLt:
    case ::Op::FLe:
      putU(CSET, v(i), fcmp(i));
      break;
    case ::Op::IToF: putI(i->sign ? SCVTF : UCVTF, v(i), reg(a), ftype(i->ty)); break;
    case ::Op::FRint: {  // frinti, fcvtzs
      u32 r = newV(RC_FP);
      putI(FRINT, r, reg(a), t | 15 << 4);
      putI(FCVTZS, v(i), r, t);
      break;
    }
    case ::Op::FToI: putI(i->sign ? FCVTZS : FCVTZU, v(i), reg(a), t); break;
    case ::Op::FConv: putI(FCVT, v(i), reg(a), ftype(i->ty) | t << 4); break;
    default: fatal("internal: bad float operation");
    }
  }

  void selImm(u32 d, i64 v) override { li(cb->insts, d, v); }
  void selFConst(u32 d, Inst* i) override { fconst(d, i); }
  void selMov(u32 d, u32 s, u8 ty) override {
    if (isVecTy(ty))
      vmove(d, s);
    else
      putMov(d, s);
  }

  // operand positions where encoding 31 means SP must not get XZR
  RIVR_NOINLINE u32 regN(Inst* i) {
    u32 r = reg(i);
    if (r != XZR)
      return r;
    u32 t = newV();
    li(cb->insts, t, 0);
    return t;
  }

  // only the low 32 bits of i are read: W forms of multiplications (faster)
  static bool low32(Inst* i) { return i->lowBits && i->lowBits <= 32; }
  // a signed 32-bit division's W form result (zero extended) sign extended
  // where its users read more than the low half
  void sext32(Inst* i) {
    if (i->imm == 32 && i->op == ::Op::DivS && !(i->lowBits && i->lowBits <= 32))
      putI(SBFM, v(i), v(i), 31 << 8);
  }

  // bfi and bfxil (bfm), the W forms clearing the upper half; a field of y
  // elsewhere is extracted first (ubfx), a constant one inserted only where
  // no logical immediate takes it
  bool hasInsert() override { return true; }
  bool insertOk(const Insert& r) override {
    return (r.bits == 64 || r.up0) && (r.y || logImm((u64)r.k << r.lsb, false) < 0);
  }
  RIVR_NOINLINE void insert(Inst* i, const Insert& r) {
    u32 s = r.y ? u32(reg(r.y)) : XZR, off = r.off, n = r.bits;
    if (!r.y && r.k) {
      s = newV();
      li(cb->insts, s, r.k);
    }
    if (off && r.lsb) {
      u32 t = newV();
      putI(UBFM, t, s, off | (off + r.width - 1) << 8);
      s = t;
      off = 0;
    }
    putMov(v(i), reg(r.x));
    MInst& m = putR(BFM, v(i), v(i), s);
    m.imm = off ? off | (off + r.width - 1) << 8 : ((n - r.lsb) & (n - 1)) | (r.width - 1) << 8;
    m.aux = n == 32;
  }

  // W register forms clear the upper half
  ::Op ext32() override { return ::Op::ZExt; }
  bool w32(MInst& m, bool last) override {
    switch (m.op) {
    case ADD:
    case SUB:
    case AND:
    case ORR:
    case EOR:
    case ORN:
    case BIC:
      if (m.imm && !(m.imm & AEXT) && ((m.imm >> 8) || (m.imm & 63) >= 32))
        return false;
      m.aux = 1;
      return true;
    case ADDLSL:
      if (m.imm >= 32)
        return false;
      m.aux = 1;
      return true;
    case MUL:
    case ADDI:
    case SUBI:
    case MADD:
    case MSUB:
    case SDIV:
    case UDIV:
    case LSLV:
    case CSEL:
    case CSINC:
    case CSINV:
    case CSNEG:
      m.aux = 1;
      return true;
    // an element of at most 32 bits (N 0): the low half's pattern
    case ANDI:
    case ORRI:
    case EORI:
      if (m.imm >> 12 & 1)
        return false;
      m.aux = 1;
      return true;
    case UBFM: {
      // lsl #s is ubfm immr = -s mod 64, imms = 63 - s
      u32 s = (64 - (u32)(m.imm & 63)) & 63;
      if ((u32)(m.imm >> 8) != 63 - s || s >= 32)
        return false;
      m.imm = ((32 - s) & 31) | (31 - s) << 8;
      m.aux = 1;
      return true;
    }
    // bfi of a field below bit 32 (immr 64 - lsb), bfxil of one
    case BFM: {
      u32 r = m.imm & 63, s = m.imm >> 8 & 63;
      if (!m.aux && (s < r ? 64 - r + s >= 32 : s >= 32))
        return false;
      if (!m.aux && s < r)
        m.imm = (r - 32) | s << 8;
      m.aux = 1;
      return true;
    }
    case P_MV: return !last;
    default: return false;
    }
  }

  // a product of extended 32-bit values, which a widening form takes as they
  // are: 1 signed, 0 unsigned, -1 none
  RIVR_NOINLINE i32 wideSign(Inst* m) const {
    if (!m || m->op != ::Op::Mul || m->ty != IT_W || low32(m) || m->args[0]->op != m->args[1]->op)
      return -1;
    Inst* a = m->args[0];
    Inst* b = m->args[1];
    if (a->imm != 32 || b->imm != 32)
      return -1;
    return a->op == ::Op::SExt ? 1 : a->op == ::Op::ZExt ? 0
                                                         : -1;
  }

  // the product of a sum, difference or negation that madd or msub takes: a word
  // multiplication only it uses, in its block, not beside an immediate
  RIVR_NOINLINE Inst* fusedProduct(Inst* s) {
    if (s->ty != IT_W)
      return nullptr;
    if (s->op == ::Op::Neg) {
      if (fusedSelOp(s) || (s->id < folded.n && folded[s->id]))
        return nullptr;
      Inst* m = s->args[0];
      return m->op == ::Op::Mul && m->ty == IT_W && m->bb == s->bb && realUsers(m) == 1 ? m : nullptr;
    }
    // (a sum selected as a bit-field insertion reads the product's register)
    if ((s->op != ::Op::Add && s->op != ::Op::Sub) || (s->id < insAt.n && insAt[s->id]))
      return nullptr;
    // a sum takes the product on either side, a difference as its subtrahend
    for (u32 k = s->op == ::Op::Sub ? 1 : 0; k < 2; k++) {
      Inst *m = s->args[k], *o = s->args[1 - k];
      if (m->op != ::Op::Mul || m->ty != IT_W || m->bb != s->bb || realUsers(m) != 1)
        continue;
      if (isC(o) && (addImm(o->imm) || addressed(s)))
        continue;
      return m;
    }
    return nullptr;
  }
  bool fusedMul(Inst* m) {
    Inst* u = realUser(m);
    return m->op == ::Op::Mul && u && fusedProduct(u) == m;
  }
  // a logical op with a single-use Not operand -> bic / orn / eon
  RIVR_NOINLINE Inst* fusedNot(Inst* i) {
    if (i->ty != IT_W || (i->op != ::Op::And && i->op != ::Op::Or && i->op != ::Op::Xor) ||
        (i->id < folded.n && folded[i->id]) || (i->id < insAt.n && insAt[i->id]))
      return nullptr;
    for (u32 k = 0; k < 2; k++) {
      Inst *n = i->args[k], *o = i->args[1 - k];
      if (n->op != ::Op::Not || n->ty != IT_W || n->bb != i->bb || realUsers(n) != 1 ||
          (n->id < folded.n && folded[n->id]) || isC(o))
        continue;
      return n;
    }
    return nullptr;
  }
  bool fusedNotOf(Inst* n) {
    Inst* u = realUser(n);
    return n->op == ::Op::Not && u && fusedNot(u) == n;
  }
  // shift count b without extensions/masks that keep bits 0..lg-1
  RIVR_NOINLINE Inst* shiftCount(Inst* b, u32 bits = 64) {
    Inst* n = bits == 64 ? bitNum(b) : b;
    if (bits == 32) {
      for (;;)
        if ((n->op == ::Op::ZExt || n->op == ::Op::SExt) && (u32)n->imm >= 5)
          n = n->args[0];
        else if (n->op == ::Op::And && isC(n->args[1]) && ((u64)n->args[1]->imm & 31) == 31)
          n = n->args[0];
        else
          break;
    }
    // (what a mask takes as its shifted operand has no register)
    return n == b || (inReg(n) && !absorbed(n)) ? n : b;
  }
  // (lo >> k) | (hi << (64 - k)) -> extr d, hi, lo, #k
  bool funnelShift(Inst* s, Inst*& hi, Inst*& lo, u32& k) {
    bool w32;
    return !(s->id < folded.n && folded[s->id]) && !(s->id < insAt.n && insAt[s->id]) && matchFunnelShift(s, hi, lo, k, w32) && !w32;
  }
  // the length of the chain that computes each value of a block within it, in instructions
  Vec<u32> chain;
  Block* chainBlock = nullptr;
  u32 chainOf(Inst* x, Block* b) {
    if (chainBlock != b) {
      chainBlock = b;
      chain.resize(f.nextId);
      for (Inst* i : b->insts) {
        u32 n = i->op != ::Op::Phi && i->op != ::Op::Const;
        for (Inst* a : i->args)
          if (n && a->bb == b && chain[a->id] >= n)
            n = chain[a->id] + 1;
        chain[i->id] = n;
      }
    }
    return x->bb == b && x->id < chain.n ? chain[x->id] : 0;
  }
  // the shift by a constant of an add, sub, logical, neg or not op (shifted register)
  RIVR_NOINLINE Inst* fusedShift(Inst* s) {
    if (s->ty != IT_W || (s->id < folded.n && folded[s->id]) || (s->id < insAt.n && insAt[s->id]))
      return nullptr;
    if (s->op == ::Op::Neg || s->op == ::Op::Not) {
      if (fusedSelOp(s))
        return nullptr;
      Inst* m = s->args[0];
      bool rot = m->op == ::Op::RotL || m->op == ::Op::RotR;
      if (rot) {
        if (s->op == ::Op::Neg || (m->imm != 64 && !(m->imm == 32 && low32(s))))
          return nullptr;
      } else if (m->op != ::Op::Shl && m->op != ::Op::ShrL && m->op != ::Op::ShrA)
        return nullptr;
      u32 bits = rot ? (u32)m->imm : 64u;
      if (!isC(m->args[1]) || !(m->args[1]->imm & (bits - 1)) || m->bb != s->bb || realUsers(m) != 1 ||
          (m->id < folded.n && folded[m->id]))
        return nullptr;
      return m;
    }
    if (s->op != ::Op::Add && s->op != ::Op::Sub && s->op != ::Op::And && s->op != ::Op::Or && s->op != ::Op::Xor)
      return nullptr;
    if (fusedProduct(s) || fusedNot(s) || fusedSelOp(s))
      return nullptr;
    Inst *fhi, *flo;
    u32 fk;
    if (funnelShift(s, fhi, flo, fk))
      return nullptr;
    Inst* bx;
    u32 blsb, bw;
    bool bsgn;
    if (bitField(s, 64, bx, blsb, bw, bsgn))
      return nullptr;
    for (u32 k = s->op == ::Op::Sub ? 1 : 0; k < 2; k++) {
      Inst *m = s->args[k], *o = s->args[1 - k];
      bool rot = m->op == ::Op::RotL || m->op == ::Op::RotR;
      if (rot) {
        if (s->op == ::Op::Add || s->op == ::Op::Sub ||
            (m->imm != 64 && !(m->imm == 32 && (low32(s) || s->op == ::Op::And || (o->zeroAbove && o->zeroAbove <= 32)))))
          continue;
        // the Oryon takes 2 cycles from either operand (measured), a rotate and
        // the logical op 1 each: not where o is ready after the rotate's operand
        if (chainOf(o, s->bb) > chainOf(m->args[0], s->bb))
          continue;
      } else if (m->op != ::Op::Shl && m->op != ::Op::ShrL && m->op != ::Op::ShrA)
        continue;
      u32 bits = rot ? (u32)m->imm : 64u;
      if (!isC(m->args[1]) || !(m->args[1]->imm & (bits - 1)) || m->bb != s->bb ||
          (realUsers(m) != 1 && (m->op != ::Op::Shl || s->op != ::Op::Add || o == m || condUser(s))) ||
          (m->id < folded.n && folded[m->id]))
        continue;
      if (isC(o)) {
        if (s->op == ::Op::Add) {
          if (addImm(o->imm) || addressed(s))
            continue;
        } else if (s->op != ::Op::Sub &&
                   (logImm((u64)o->imm, false) >= 0 ||
                    ((low32(s) || (s->zeroAbove && s->zeroAbove <= 32)) && logImm((u64)o->imm, true) >= 0)))
          continue;
      }
      return m;
    }
    return nullptr;
  }
  // The extension of 8, 16 or 32 bits, also shifted left by up to 4, that add or sub d can
  // take as its extended register (Arm ARM C6.2.4, C6.2.357): form is the operand's imm,
  // o the other operand. The extension's operand is in a register where d is.
  RIVR_NOINLINE Inst* extOperand(Inst* d, u32& form, Inst*& o) {
    if ((d->op != ::Op::Add && d->op != ::Op::Sub) || d->ty != IT_W || (d->id < folded.n && folded[d->id]) ||
        (d->id < insAt.n && insAt[d->id]) || fusedProduct(d) || fusedSelOp(d))
      return nullptr;
    Inst* fs = fusedShift(d);
    for (u32 k = d->op == ::Op::Sub ? 1 : 0; k < 2; k++) {
      Inst *m = d->args[k], *e = m;
      o = d->args[1 - k];
      u32 sh = 0;
      if (fs) {
        if (m != fs || m->op != ::Op::Shl || (u64)m->args[1]->imm > 4)
          continue;
        e = m->args[0];
        sh = (u32)m->args[1]->imm;
      }
      bool mask = e->op == ::Op::And && isC(e->args[1]);
      u64 bits = mask ? (u64)e->args[1]->imm + 1 : e->op == ::Op::SExt || e->op == ::Op::ZExt ? 1ull << e->imm
                                                                                              : 0;
      u32 opt = bits == 1ull << 8 ? 0 : bits == 1ull << 16 ? 1
                                    : bits == 1ull << 32   ? 2
                                                           : 3;
      Inst* x = e->args.n ? e->args[0] : nullptr;
      if (opt == 3 || o == m || (isC(o) && d->op != ::Op::Sub) || o->op == ::Op::Slot || !inReg(o) || isC(x) || (e->id < insAt.n && insAt[e->id]))
        continue;
      // a value another block reads, or its own block has selected, is in its register
      bool held = x->bb != e->bb || x->op == ::Op::Arg || x->op == ::Op::Phi || x->op == ::Op::Load;
      if (!(e->bb == d->bb ? inReg(x) && !absorbed(x) : held))
        continue;
      // a field from above bit 0 is as short by its ubfx and a plain add
      Inst* bx;
      u32 lsb, bw;
      bool sgn;
      if (bitField(e, 64, bx, lsb, bw, sgn) && lsb)
        continue;
      form = sh | (opt | (e->op == ::Op::SExt ? 4 : 0)) << 8 | AEXT;
      return e;
    }
    return nullptr;
  }
  // d takes extension e's operand where every user of e does: e is left without readers
  RIVR_NOINLINE Inst* fusedExt(Inst* d, u32& form, Inst*& o) {
    Inst* e = extOperand(d, form, o);
    if (!e)
      return nullptr;
    u32 uf;
    Inst* uo;
    auto takes = [&](Inst* u) { return extOperand(u, uf, uo) == e; };
    for (Inst* u : e->users) {
      if (u->dead || u->op == ::Op::DbgValue)
        continue;
      bool all = takes(u);
      if (!all && u->op == ::Op::Shl && u->args[0] == e) {
        all = true;
        for (Inst* w : u->users)
          all &= w->dead || w->op == ::Op::DbgValue || takes(w);
      }
      if (!all)
        return nullptr;
    }
    return e;
  }
  RIVR_NOINLINE Inst* fusedCmpShift(Inst* c) {
    if (!isCmp(c->op) || c->args[0]->ty != IT_W)
      return nullptr;
    if (Inst* t = tested(c); t && t->id < folded.n && folded[t->id] == F_AND)
      return nullptr;
    if ((isC(c->args[0]) && addImm(c->args[0]->imm)) || (isC(c->args[1]) && addImm(c->args[1]->imm)))
      return nullptr;
    for (u32 k = 0; k < 2; k++) {
      Inst* m = c->args[k];
      if ((m->op != ::Op::Shl && m->op != ::Op::ShrL && m->op != ::Op::ShrA) || !isC(m->args[1]) ||
          !(m->args[1]->imm & 63) || m->bb != c->bb || realUsers(m) != 1 || (m->id < folded.n && folded[m->id]))
        continue;
      if (c->imm && !(c->imm == 32 && m->op == ::Op::Shl && (u32)(m->args[1]->imm & 63) < 32))
        continue;
      return m;
    }
    return nullptr;
  }
  RIVR_NOINLINE bool fusedShl(Inst* m) {
    Inst* u = realUser(m);
    Inst *fhi, *flo;
    u32 fk;
    if (u && (m->op == ::Op::Shl || m->op == ::Op::ShrL) && m->bb == u->bb && realUsers(m) == 1 &&
        !(m->id < folded.n && folded[m->id]) && funnelShift(u, fhi, flo, fk))
      return true;
    // A shared index needs no register if every use takes the shifted operand.
    if (m->op == ::Op::Shl && realUsers(m) > 1) {
      for (Inst* user : m->users)
        if (user->op != ::Op::DbgValue && fusedShift(user) != m)
          return false;
      return true;
    }
    return (m->op == ::Op::Shl || m->op == ::Op::ShrL || m->op == ::Op::ShrA ||
            m->op == ::Op::RotL || m->op == ::Op::RotR) &&
           u && (fusedShift(u) == m || fusedCmpShift(u) == m);
  }
  RIVR_NOINLINE bool fusedShrZExt(Inst* z) {
    if (z->op != ::Op::ZExt || z->imm != 32 || realUsers(z) != 1 || (z->id < folded.n && folded[z->id]))
      return false;
    Inst* s = realUser(z);
    if (!s || s->op != ::Op::ShrL || s->args[0] != z || s->bb != z->bb || !isC(s->args[1]) ||
        ((u32)s->args[1]->imm & 63) >= 32)
      return false;
    Inst* u = realUser(s);
    return u && (u->op == ::Op::And || u->op == ::Op::Or || u->op == ::Op::Xor) && low32(u) && fusedShift(u) == s;
  }
  RIVR_NOINLINE static u16 selFoldOp(Inst* op, Inst*& src) {
    if (op->ty != IT_W)
      return 0;
    if (op->op == ::Op::Add) {
      if (isC(op->args[1]) && op->args[1]->imm == 1) {
        src = op->args[0];
        return CSINC;
      }
      if (isC(op->args[0]) && op->args[0]->imm == 1) {
        src = op->args[1];
        return CSINC;
      }
    }
    if (op->op == ::Op::Neg) {
      src = op->args[0];
      return CSNEG;
    }
    if (op->op == ::Op::Not) {
      src = op->args[0];
      return CSINV;
    }
    return 0;
  }
  RIVR_NOINLINE u16 selFolded(Inst* u, Inst*& finst, Inst*& src, Inst*& other, bool& inv) const {
    auto ok = [&](Inst* x) {
      return x->ty == IT_W && x->bb == u->bb && x != u->args[0] && realUsers(x) == 1 &&
             !(x->id < folded.n && folded[x->id]);
    };
    Inst *b = u->args[1], *y = u->args[2];
    if (ok(b))
      if (u16 fop = selFoldOp(b, src); fop && !(src->id < folded.n && folded[src->id])) {
        finst = b;
        other = y;
        inv = true;
        return fop;
      }
    if (ok(y))
      if (u16 fop = selFoldOp(y, src); fop && !(src->id < folded.n && folded[src->id])) {
        finst = y;
        other = b;
        inv = false;
        return fop;
      }
    return 0;
  }
  RIVR_NOINLINE bool fusedSelOp(Inst* x) const {
    if (x->ty != IT_W || (x->op != ::Op::Add && x->op != ::Op::Neg && x->op != ::Op::Not))
      return false;
    if (realUsers(x) != 1 || (x->id < folded.n && folded[x->id]))
      return false;
    Inst* u = realUser(x);
    if (!u || u->op != ::Op::Select || u->bb != x->bb || u->args[0] == x)
      return false;
    Inst *finst = nullptr, *src = nullptr, *other = nullptr;
    bool inv = false;
    return selFolded(u, finst, src, other, inv) && finst == x;
  }
  RIVR_NOINLINE bool minMax32(Inst* i) {
    if (!cssc || i->ty != IT_W || i->op < ::Op::SMin || i->op > ::Op::UMax)
      return false;
    bool sg = i->op == ::Op::SMin || i->op == ::Op::SMax;
    if (sg && !low32(i))
      return false;
    auto ok = [&](Inst* x) {
      if (isC(x))
        return sg ? (x->imm >= INT32_MIN && x->imm <= INT32_MAX) : ((u64)x->imm <= UINT32_MAX);
      return x->op == (sg ? ::Op::SExt : ::Op::ZExt) && x->imm == 32 && x->bb == i->bb &&
             inReg(x->args[0]) && !absorbed(x->args[0]);
    };
    return ok(i->args[0]) && ok(i->args[1]);
  }
  RIVR_NOINLINE bool fusedMinMaxExt(Inst* z) {
    if (!cssc || (z->op != ::Op::SExt && z->op != ::Op::ZExt) || z->imm != 32 ||
        realUsers(z) != 1 || (z->id < folded.n && folded[z->id]))
      return false;
    Inst* u = realUser(z);
    return u && u->bb == z->bb && minMax32(u);
  }
  bool absorbed(Inst* x) override {
    return fusedMul(x) || fusedShl(x) || fusedNotOf(x) || fusedShrZExt(x) || fusedSelOp(x) || fusedMinMaxExt(x);
  }
  RIVR_NOINLINE void addSub(Inst* d, Inst* a, Inst* b, bool sub) {
    // madd / msub: the other operand plus or minus the product
    if (Inst* m = fusedProduct(d)) {
      Inst* o = m == b ? a : b;
      i32 ws = wideSign(m);
      if (ws >= 0) {
        u32 rn = reg(m->args[0]->args[0]), rm = reg(m->args[1]->args[0]), ro = reg(o);
        putR3(sub ? (ws ? SMSUBL : UMSUBL) : (ws ? SMADDL : UMADDL), v(d), rn, rm, ro);
      } else {
        u32 rn = reg(m->args[0]), rm = reg(m->args[1]), ro = reg(o);
        putR3(sub ? MSUB : MADD, v(d), rn, rm, ro).aux = low32(d);
      }
      return;
    }
    u32 form;
    Inst* o;
    if (Inst* e = fusedExt(d, form, o)) {
      u32 rn = regN(o), rm = reg(e->args[0]);  // 31 is sp here
      putR(sub ? SUB : ADD, v(d), rn, rm).imm = form;
      return;
    }
    if (Inst* s = fusedShift(d)) {
      Inst* o = s == b ? a : b;
      u32 rn = reg(o), rm = reg(s->args[0]);
      u32 sh = s->op == ::Op::Shl ? 0u : s->op == ::Op::ShrL ? 1u
                                                             : 2u;
      putR(!sub && !sh ? ADDLSL : sub ? SUB
                                      : ADD,
           v(d), rn, rm)
          .imm = (s->args[1]->imm & 63) | sh << 8;
      return;
    }
    if (isC(b) && addImm(b->imm)) {
      i64 c = sub ? -b->imm : b->imm;
      putI(c < 0 ? SUBI : ADDI, v(d), regN(a), c < 0 ? -c : c);
      return;
    }
    if (!sub && isC(a) && addImm(a->imm)) {
      putI(a->imm < 0 ? SUBI : ADDI, v(d), regN(b), a->imm < 0 ? -a->imm : a->imm);
      return;
    }
    u32 ra = reg(a), rb = reg(b);
    putR(sub ? SUB : ADD, v(d), ra, rb);
  }

  RIVR_NOINLINE void testAnd(Inst* t, bool w) {
    Inst *x = t->args[0], *y = t->args[1];
    if (isC(x) && !isC(y))
      std::swap(x, y);
    MInst m = mP(isC(y) ? TSTI : TST);
    m.nu = 1;
    m.r[0] = reg(x);
    m.aux = w;
    if (isC(y))
      m.imm = logImm((u64)y->imm, w);
    else
      m.r[m.nu++] = reg(y);
    put(m);
  }
  static bool isFZero(Inst* x) {
    return isC(x) && isFloatTy(x->ty) && ((u64)x->imm == 0 || (u64)x->imm == (1ull << (floatBits(x->ty) - 1)));
  }
  RIVR_NOINLINE u8 fcmp(Inst* c) {
    Inst *a = c->args[0], *b = c->args[1];
    bool swap = isFZero(a) && !isFZero(b);
    if (swap)
      std::swap(a, b);
    MInst m = mP(FCMP);
    if (isFZero(b)) {
      m.nu = 1;
      m.r[0] = reg(a);
    } else {
      m.nu = 2;
      m.r[0] = reg(a);
      m.r[1] = reg(b);
    }
    m.imm = ftype(a->ty);
    put(m);
    return cond(c->op, swap);
  }
  // ((x & mask) == tag) / != tag where mask = ~((1ULL << k) - 1), k in [33, 63],
  // (tag & ~mask) == 0, and (tag >> k) or ((i64)tag >> k) fits in CMPI/CMN
  bool highTagShift(Inst* c, Inst*& x, u32& sh, i64& imm, bool& sgn) const {
    if ((c->op != ::Op::Eq && c->op != ::Op::Ne) || c->imm == 32)
      return false;
    Inst *a = c->args[0], *b = c->args[1];
    if (isC(a))
      std::swap(a, b);
    if (!isC(b) || !b->imm || a->op != ::Op::And || a->ty != IT_W || a->bb != c->bb || realUsers(a) != 1)
      return false;
    Inst *ax = a->args[0], *am = a->args[1];
    if (isC(ax))
      std::swap(ax, am);
    if (!isC(am) || isC(ax))
      return false;
    u64 m = (u64)am->imm, tv = (u64)b->imm;
    if (!m || (tv & ~m))
      return false;
    u32 k = (u32)__builtin_ctzll(m);
    if (k < 33 || k > 63 || m != (~0ull << k))
      return false;
    u64 uhi = tv >> k;
    if (addImm((i64)uhi)) {
      x = ax;
      sh = k;
      imm = (i64)uhi;
      sgn = false;
      return true;
    }
    i64 shi = (i64)tv >> k;
    if (addImm(shi)) {
      x = ax;
      sh = k;
      imm = shi;
      sgn = true;
      return true;
    }
    return false;
  }
  // ordered compare against a 64-bit constant with low s zeros (< / >=) or
  // ones (<= / >) whose high bits fit in CMPI/CMN -> lsr/asr + cmp/cmn
  bool highImmCmp(Inst* c, bool swapped, u64 k, u32& sh, i64& imm, bool& sgn) const {
    if (c->imm == 32 || c->op < ::Op::LtS || c->op > ::Op::LeU || addImm((i64)k))
      return false;
    bool uns = c->op == ::Op::LtU || c->op == ::Op::LeU;
    bool lowZero = (c->op == ::Op::LtS || c->op == ::Op::LtU) != swapped;
    u64 bits = lowZero ? k : ~k;
    if (!bits)
      return false;
    u32 tz = (u32)__builtin_ctzll(bits);
    if (tz < 32)
      return false;
    if (uns) {
      u64 uhi = k >> tz;
      if (addImm((i64)uhi)) {
        sh = tz;
        imm = (i64)uhi;
        sgn = false;
        return true;
      }
    }
    i64 shi = (i64)k >> tz;
    if (addImm(shi)) {
      sh = tz;
      imm = shi;
      sgn = true;
      return true;
    }
    return false;
  }
  // the flags of compare c (fcmp for floats), their w registers for imm 32
  // (aux 1); its condition, of the operands swapped when a constant comes
  // first; (x & y) == 0 as tst
  RIVR_NOINLINE u8 cmp(Inst* c) {
    Inst *a = c->args[0], *b = c->args[1];
    bool w = c->imm == 32;
    if (isFCmp(c->op))
      return fcmp(c);
    if (Inst* t = tested(c); t && folded[t->id] == F_AND) {
      testAnd(t, w);
      return cond(c->op, false);
    }
    Inst* hx = nullptr;
    u32 hsh = 0;
    i64 himm = 0;
    bool hsgn = false;
    if (highTagShift(c, hx, hsh, himm, hsgn)) {
      Inst* ha = isC(c->args[0]) ? c->args[1] : c->args[0];
      if (folded[ha->id] == F_TAG) {
        u32 t = newV();
        putI(hsgn ? SBFM : UBFM, t, reg(hx), hsh | 63 << 8);
        MInst& m = putP(CMPI);
        m.nu = 1;
        m.r[0] = t;
        m.imm = himm;
        return cond(c->op, false);
      }
    }
    bool swap = isC(a) && !isC(b);
    if (swap)
      std::swap(a, b);
    if (isC(b) && addImm(b->imm)) {
      u32 ra = regN(a);
      MInst& m = putP(CMPI);
      m.nu = 1;
      m.r[0] = ra;
      m.imm = b->imm;
      m.aux = w;
      return cond(c->op, swap);
    }
    if (Inst* s = fusedCmpShift(c)) {
      if (s == a) {
        std::swap(a, b);
        swap = !swap;
      }
      u32 sh = s->op == ::Op::Shl ? 0u : s->op == ::Op::ShrL ? 1u
                                                             : 2u;
      putS(CMP, reg(a), reg(s->args[0]), (s->args[1]->imm & 63) | sh << 8).aux = w;
      return cond(c->op, swap);
    }
    if (!w && isC(b) && !isC(a) && highImmCmp(c, swap, (u64)b->imm, hsh, himm, hsgn)) {
      u32 t = newV();
      putI(hsgn ? SBFM : UBFM, t, reg(a), hsh | 63 << 8);
      MInst& m = putP(CMPI);
      m.nu = 1;
      m.r[0] = t;
      m.imm = himm;
      return cond(c->op, swap);
    }
    putS(CMP, reg(a), reg(b)).aux = w;
    return cond(c->op, swap);
  }
  // == or != 0 of a value (cbz, cbnz), one bit of a mask tested, or sign bit
  // of a < 0 / >= 0 compare (tbz, tbnz)
  RIVR_NOINLINE bool zeroTest(Inst* c) {
    if ((c->op == ::Op::LtS && isK0(c->args[1]) && !isC(c->args[0])) ||
        (c->op == ::Op::LeS && isK0(c->args[0]) && !isC(c->args[1])))
      return true;
    if (c->op != ::Op::Eq && c->op != ::Op::Ne)
      return false;
    Inst *x = c->args[0], *z = c->args[1];
    if (isC(x))
      std::swap(x, z);
    if (!isC(z) || z->imm || isC(x))
      return false;
    Inst* a = tested(c);
    return !a || folded[a->id] != F_AND;
  }
  // tbz and tbnz: a constant bit that only a branch tests, by the and or
  // its compare with 0
  bool hasBit() override { return true; }
  bool bitOk(Inst* i, const Bit& r) override {
    Inst* u = folded[i->id] == F_AND ? realUser(i) : nullptr;
    if (u && isCmp(u->op))
      u = folded[u->id] && realUsers(u) == 1 ? realUser(u) : nullptr;
    return u && u->op == ::Op::CondBr && u->bb == i->bb && !r.n && (r.kind == Bit::TEST || r.kind == Bit::EXT);
  }
  static bool bitImm(i64 v, bool w) {
    return logImm((u64)v, w) >= 0;
  }

  // the condition of compare op, or of its operands swapped; MI, LS, GT and
  // GE are false for unordered operands, NE is true
  static u8 cond(::Op op, bool swap) {
    static const u8 ints[][2] = {{EQ, EQ}, {NE, NE}, {LT, GT}, {LE, GE}, {LO, HI}, {LS, HS}};
    static const u8 floats[][2] = {{EQ, EQ}, {NE, NE}, {MI, GT}, {LS, GE}};
    return isFCmp(op) ? floats[(u32)op - (u32)::Op::FEq][swap] : ints[(u32)op - (u32)::Op::Eq][swap];
  }

  // adrp and the access with :lo12:, scaled: the address aligned to the size
  // (Mach-O ARM64_RELOC_ADDEND is 24-bit signed; ELF ADRP has ±4 GiB range)
  bool dataFold(Inst* g, i64 d, u32 size) override {
    i64 lim = tgt->macho ? 1ll << 23 : 1ll << 31;
    return !curInLoop() && d >= -lim && d < lim && M.globals[(u32)g->imm].align >= size && !(d & (size - 1));
  }
  bool dataNear(i64 d, u32 size) override { return (d >= 0 && !(d & (size - 1)) && d / size < 4096) || (d >= -256 && d < 256); }

  // x extends 32 bits of a value in a register: the extension (UXTW 2,
  // SXTW 6) an index takes along, else 0
  u32 indexExt(Inst* x) {
    bool mask = x->op == ::Op::And && isC(x->args[1]) && (u64)x->args[1]->imm == 0xffffffffull;
    if (!mask && ((x->op != ::Op::SExt && x->op != ::Op::ZExt) || x->imm != 32))
      return 0;
    return !inReg(x->args[0]) ? 0 : x->op == ::Op::SExt ? 6
                                                        : 2;
  }

  RIVR_NOINLINE void addrMode(Inst* a, MInst& m, u32 baseIdx, u32 size) {
    Addr r = address(a, size);
    // unscaled, either operand is the index
    if (r.index && !r.shift && r.slot < 0 && indexExt(r.base) && !indexExt(r.index))
      std::swap(r.base, r.index);
    if (r.slot >= 0) {
      m.r[baseIdx] = SP;
      m.flags = MF_FRAME;
      m.sym = (u32)r.slot;
    } else if (!r.index && r.base->op == ::Op::Global && dataFolded(r.base, r.disp, size)) {
      MInst h;
      h.op = P_ADRP;
      h.nd = 1;
      h.r[0] = m.r[baseIdx] = newV();
      h.sym = (u32)r.base->imm;
      h.imm = r.disp;
      put(h);
      m.flags = MF_DATA;
      m.sym = (u32)r.base->imm;
    } else {
      m.r[baseIdx] = regN(r.base);
    }
    m.imm = r.disp;
    if (!r.index)
      return;
    u32 opt = indexExt(r.index);
    Inst* idx = opt ? r.index->args[0] : r.index;
    u32 x = m.nd + m.nu++;
    m.r[x] = reg(idx);
    m.base = (u8)baseIdx;
    m.index = (u8)x;
    m.shift = (u8)(r.shift | (opt << 3));
  }

  // post-index [xn], #c (aux 1) and pre-index [xn, #c]! (aux 2)
  RIVR_NOINLINE bool updateForm(MInst& m, Inst* i, bool store) {
    Update up = update(i);
    if (!up.u || (store && (i->args[1] == up.p || i->args[1] == up.u)))
      return false;
    updateRegs(m, up, store);
    m.imm = up.c;
    m.aux = up.pre ? 2 : 1;
    return true;
  }

  void access(MInst& m, Inst* i, u32 bi, bool) override {
    if (!updateForm(m, i, !bi))
      addrMode(i->args[0], m, bi, i->size);
  }
  RIVR_NOINLINE void load(Inst* i) {
    if (!isOrdered(i)) {
      stdLoad(i);
      return;
    }
    putI(LDAR, v(i), reg(i->args[0]), log2u(i->size));
    if (i->sign && i->size < 8)
      putI(SBFM, v(i), v(i), (8 * i->size - 1) << 8);
  }

  RIVR_NOINLINE void store(Inst* i) {
    if (!isOrdered(i)) {
      stdStore(i);
      return;
    }
    u32 val = reg(i->args[1]);
    putS(STLR, reg(i->args[0]), val, log2u(i->size));
  }

  u32 abiArgBit(const ArgLoc& l) override { return argBit(argReg(l)); }
  u32 abiArgReg(const ArgLoc& l) override { return argReg(l); }
  u16 abiStackOp(const ArgLoc& l, u8 ty, bool load) override {
    if (l.vec || ty == IT_F128)
      return l.vec && load ? LDRQ : STRQ;
    return ISel::abiStackOp(l, ty, load);
  }
  // a word in a half of a float register
  void half(u32 d, u32 r, bool high) {
    if (high)
      putIA(VUMOV, d, r, 24, 1);
    else
      putI(FMOV_XF, d, r, 1);
  }
  void abiMoveArg(const ArgLoc& l, u32 val, u8 ty, bool) override {
    u32 d = abiArgReg(l);
    if (l.high)
      put2(VINS, d, val).imm = 24;
    else if (l.fp && ty == IT_W)
      putI(FMOV_FX, d, val, 1);
    else
      selMov(d, val, ty);
  }
  void abiMoveRet(u32 d, const ArgLoc& l, u8 ty) override {
    if (l.fp && ty == IT_W)
      half(d, abiRetReg(l), l.high);
    else
      selMov(d, abiRetReg(l), ty);
  }
  void call(Inst* i) {
    bool prevJit = curCallJit;
    bool calleeJit = isJitCC(callSig(i));
    curCallJit = calleeJit;
    u32 before = cb->insts.n;
    stdCall(i, P_CALL, P_CALLR);
    if (calleeJit)
      for (u32 k = before; k < cb->insts.n; k++)
        if (cb->insts[k].op == P_CALL || cb->insts[k].op == P_CALLR) {
          cb->insts[k].aux |= 1u << 19;
          break;
        }
    curCallJit = prevJit;
  }

  bool tailOk(Inst* i) override { return true; }
  bool tailStack() override { return true; }
  void tailCall(Inst* i) override {
    bool prevJit = curCallJit;
    curCallJit = isJitCC(callSig(i));
    stdTailCall(i, P_TAIL);
    curCallJit = prevJit;
  }
  u32 tailReg() override { return X16; }

  RIVR_NOINLINE void importCall(Inst* i) {
    CallSig g;
    importSig(i, g);
    Vec<u32> av;
    for (Inst* a : i->args)
      av.push(abiReg(a));
    mf.outArgs = std::max(mf.outArgs, g.argStack);
    for (u32 k = 0; k < av.n; k++)
      if (g.locs[k].stack)
        abiStoreArg(g.locs[k], av[k], i->args[k]->ty, false);
    u32 to = newV();
    putSym(P_LAI, to, (u32)i->imm);
    MInst c = mP(P_CALLR);
    c.aux = abiMoveArgs(i, 0, av, g.locs, false);
    abiCallInd(c, to);
    put(c);
    mf.hasCalls = true;
    if (hasRealUser(i))
      abiMoveRet(v(i), g.rets[0], i->ty);
  }
  RIVR_NOINLINE void syscall(Inst* i) {
    if (i->ptr)
      importCall(i);
    else
      stdSyscall(i, SVC, P_MV, tgt->macho ? X16 : X8, X0, nullptr, 6);
  }

  bool foldsBranch(Inst* c) override { return isCmp(c->op) || scalarFCmp(c) || c->op == ::Op::VAll; }
  bool foldsSelect(Inst* c) override { return isCmp(c->op) || scalarFCmp(c); }
  bool scalarFCmp(Inst* c) { return isFCmp(c->op) && !isVecTy(c->args[0]->ty); }
  bool testsAnd(Inst* a, Inst* u) override {
    if (isC(a->args[0]) && isC(a->args[1]))
      return false;
    Inst* k = isC(a->args[1]) ? a->args[1] : isC(a->args[0]) ? a->args[0]
                                                             : nullptr;
    // either compare width: the mask's 64-bit and 32-bit encodings
    return !k || (bitImm(k->imm, false) && (!isCmp(u->op) || bitImm(k->imm, true)));
  }
  // Loads and stores between the fences of their memory order as ldar and stlr,
  // which a later ldar does not pass (Arm ARM B2.3): no barrier either side.
  // Integers only, the accesses' fences are next to them among the memory ops.
  bool isOrdered(Inst* i) { return ordered.n && ordered[i->id]; }
  bool updateOk(Inst* m, Inst* u, i64 c, bool pre) override { return !isOrdered(m) && ISel::updateOk(m, u, c, pre); }
  void orderedAccesses(Block* b) {
    Inst *before = nullptr, *access = nullptr;  // the last two memory operations
    auto mark = [&](Inst* i) {
      if (!ordered.n)
        ordered.resize(f.nextId);
      ordered[i->id] = 1;
    };
    auto isKind = [](Inst* i, Fence k) { return i && isFence(i) && fenceKind(i) == k; };
    for (Inst* i : b->insts) {
      if (i->dead || (i->op != ::Op::Load && isPure(i)) || i->op == ::Op::DbgValue)
        continue;
      if (access && access->vol && access->op == ::Op::Load && isKind(i, FENCE_POST_LOAD) && !isFloatTy(access->ty)) {
        mark(access);
        folded[i->id] = F_EXT32;
        if (isKind(before, FENCE_PRE_LOAD))
          folded[before->id] = F_EXT32;
      } else if (i->op == ::Op::Store && i->vol && !isFloatTy(i->args[1]->ty) &&
                 (isKind(access, FENCE_PRE_STORE) || isKind(access, FENCE_PRE_STORE_SC))) {
        mark(i);
        folded[access->id] = F_EXT32;
      } else if (isKind(i, FENCE_POST_STORE) && access && access->op == ::Op::Store && isOrdered(access)) {
        folded[i->id] = F_EXT32;
      }
      before = access;
      access = i;
    }
  }
  void prepare(Block* b) override {
    orderedAccesses(b);
    for (Inst* i : b->insts) {
      Inst* hx = nullptr;
      u32 hsh = 0;
      i64 himm = 0;
      bool hsgn = false;
      if (!i->dead && highTagShift(i, hx, hsh, himm, hsgn)) {
        Inst* ha = isC(i->args[0]) ? i->args[1] : i->args[0];
        if (!folded[ha->id])
          folded[ha->id] = F_TAG;
      }
    }
  }
  // x + c as cinc (csinc d, x, x, !cc), -c as csetm (csinv d, xzr, xzr, !cc),
  // x - (a <u b) as cmp + sbc (sbc d, x, xzr)
  bool hasFoldsUse() override { return true; }
  bool foldsUse(Inst* c, Inst* u) override {
    if ((!isCmp(c->op) && !scalarFCmp(c)) || u->ty != IT_W)
      return false;
    if (fusedSelOp(u))
      return false;
    if ((u->op == ::Op::Add || u->op == ::Op::Sub) && (fusedProduct(u) || fusedShift(u)))
      return false;
    if (u->op == ::Op::Sub)
      return u->args[1] == c && u->args[0] != c && c->op == ::Op::LtU && (!isC(c->args[0]) || isC(c->args[1]));
    return (u->op == ::Op::Add && u->args[0] != u->args[1]) || u->op == ::Op::Neg;
  }
  void condOp(Inst* d, Inst* x, Inst* c) {
    u32 rx = x ? u32(reg(x)) : XZR;
    u8 cc = cmp(c);
    putRI(x ? CSINC : CSINV, v(d), rx, rx, cc ^ 1);
  }
  void condSub(Inst* d, Inst* x, Inst* c) {
    u32 rx = reg(x);
    // the borrow is the condition as long as cmp did not swap the operands
    // (for a shifted one)
    u8 cc = cmp(c);
    if (cc == LO) {
      putR(SBC, v(d), rx, XZR);
      return;
    }
    u32 t = newV();
    putRI(CSINC, t, XZR, XZR, cc ^ 1);
    putR(SUB, v(d), rx, t);
  }
  // SVE: an integer lane compare that only VAll and VFirst take (also
  // through a not): each compares into p1 again, no vector mask
  static bool tests(Inst* x) { return vecTestsOnly(x); }
  RIVR_NOINLINE static bool invPhi(Inst* p) {
    if (p->op != ::Op::Phi || !p->args.n || !tests(p))
      return false;
    for (Inst* x : p->args)
      if (x->op != ::Op::Not)
        return false;
    return true;
  }
  RIVR_NOINLINE static bool neonNotFused(Inst* x) {
    for (Inst* u : x->users)
      if (u->op != ::Op::DbgValue && u->op != ::Op::VAll && u->op != ::Op::VFirst && !invPhi(u))
        return false;
    return true;
  }
  RIVR_NOINLINE static bool neonSignLts(Inst* x) {
    if (x->op != ::Op::LtS || !isVecTy(x->ty) || isVecFloat(x->ty))
      return false;
    u32 sz = lg(laneBytes(x->ty));
    return sz < 3 && isSplatConst(x->args[0], 8 * laneBytes(x->ty), ~0ull);
  }
  RIVR_NOINLINE static bool signPhi(Inst* p) {
    if (p->op != ::Op::Phi || !p->args.n || !tests(p))
      return false;
    for (Inst* x : p->args) {
      if (!neonSignLts(x))
        return false;
      for (Inst* u : x->users)
        if (u != p && u->op != ::Op::DbgValue && u->op != ::Op::VAll && u->op != ::Op::VFirst)
          return false;
    }
    return true;
  }
  RIVR_NOINLINE static bool neonSignFused(Inst* x) {
    for (Inst* u : x->users)
      if (u->op != ::Op::DbgValue && u->op != ::Op::VAll && u->op != ::Op::VFirst && !signPhi(u))
        return false;
    return true;
  }
  bool fusedEq(Inst* e) { return sve && vecFusedEq(e); }
  // for mask x (a fused compare or its not): the compare of the lanes that
  // stop x (eq: ne/eq; lts: ge/gt; ltu: hs/hi with swapped operands)
  RIVR_NOINLINE MInst stopCompare(u16 op, Inst* x) {
    bool nx = x->op == ::Op::Not;
    Inst* e = nx ? x->args[0] : x;
    MInst m = mP(op);
    m.imm = lg(laneBytes(e->ty));
    u32 ra = reg(e->args[0]), rb = reg(e->args[1]);
    if (e->op == ::Op::LtS || e->op == ::Op::LtU) {
      u32 base = e->op == ::Op::LtU ? 4u : 2u;
      m.aux = (u16)(base + (nx ? 1u : 0u));
      m.r[m.nd] = nx ? rb : ra;
      m.r[m.nd + 1] = nx ? ra : rb;
    } else {
      m.aux = !nx;
      m.r[m.nd] = ra;
      m.r[m.nd + 1] = rb;
    }
    m.nu = 2;
    return m;
  }
  bool fusedMask(Inst* x) { return fusedEq(x->op == ::Op::Not ? x->args[0] : x); }
  RIVR_NOINLINE void branch(Inst* t) {
    Inst* c = t->args[0];
    if (folded[c->id] && c->op == ::Op::VAll && fusedMask(c->args[0])) {
      put(stopCompare(ZTEST, c->args[0]));
      MInst& b = putP(BCC);
      b.imm = EQ;
      b.sym = t->tgt[0]->id;
    } else if (folded[c->id] && c->op == ::Op::VAll) {
      if (sve) {
        u32 _h0 = reg(c->args[0]);
        auto _h1 = lg(laneBytes(c->args[0]->ty));
        MInst& z = putP(ZALL);
        z.nu = 1;
        z.r[0] = _h0;
        z.imm = _h1;
        MInst& b = putP(BCC);
        b.imm = EQ;
        b.sym = t->tgt[0]->id;
      } else {
        Inst* a = c->args[0];
        u32 sz = lg(laneBytes(a->ty)), bits = 8 * laneBytes(a->ty);
        u32 vt = newV(RC_VEC), rt = newV();
        if (neonSignLts(a) || signPhi(a)) {
          putI(VUMAXV, vt, reg(neonSignLts(a) ? a->args[1] : a), sz);
          putI(FMOV_XF, rt, vt, 0);
          MInst& b = putP(TBZ);
          b.nu = 1;
          b.r[0] = rt;
          b.imm = bits - 1;
          b.sym = t->tgt[0]->id;
        } else if (a->op == ::Op::Not || invPhi(a)) {
          putI(VUMAXV, vt, reg(a->op == ::Op::Not ? a->args[0] : a), 0);
          putI(FMOV_XF, rt, vt, 0);
          MInst& b = putP(CBZ);
          b.nu = 1;
          b.aux = 1;
          b.r[0] = rt;
          b.sym = t->tgt[0]->id;
        } else {
          putI(VUMINV, vt, reg(a), 0);
          putI(FMOV_XF, rt, vt, 0);
          MInst& b = putP(CBNZ);
          b.nu = 1;
          b.aux = 1;
          b.r[0] = rt;
          b.sym = t->tgt[0]->id;
        }
      }
    } else if (Inst* a = folded[c->id] == F_AND ? c : folded[c->id] ? tested(c)
                                                                    : nullptr;
               a && bitAt(a)) {
      const Bit& r = *bitAt(a);
      u32 rx = reg(r.x);
      MInst& b = putP(c->op == ::Op::Eq ? TBZ : TBNZ);
      b.nu = 1;
      b.r[0] = rx;
      b.imm = r.k;
      b.sym = t->tgt[0]->id;
    } else if (folded[c->id] && zeroTest(c)) {
      // cbz, cbnz; tbz, tbnz for a sign test
      MInst b = mP(CBZ);
      b.nu = 1;
      b.aux = c->imm == 32;
      Inst* x;
      if (c->op == ::Op::LtS || c->op == ::Op::LeS) {
        bool lt = c->op == ::Op::LtS;
        b.op = lt ? TBNZ : TBZ;
        b.imm = c->imm == 32 ? 31 : 63;
        x = c->args[lt ? 0 : 1];
      } else {
        x = isC(c->args[0]) ? c->args[1] : c->args[0];
        b.op = c->op == ::Op::Ne ? CBNZ : CBZ;
      }
      b.r[0] = reg(x);
      b.sym = t->tgt[0]->id;
      put(b);
    } else if (folded[c->id] == F_AND) {
      testAnd(c, false);
      MInst& b = putP(BCC);
      b.imm = NE;
      b.sym = t->tgt[0]->id;
    } else if (u8 cc; flagsHold(c, cc) || folded[c->id]) {
      auto _h0 = flagsHold(c, cc) ? cc : cmp(c);
      MInst& b = putP(BCC);
      b.imm = _h0;
      b.sym = t->tgt[0]->id;
    } else {
      u32 _h0 = reg(c);
      MInst& b = putP(CBNZ);
      b.nu = 1;
      b.r[0] = _h0;
      b.sym = t->tgt[0]->id;
    }
    putBr(P_J, t->tgt[1]->id);
  }

  // --- vectors: NEON (128 bits) or SVE (scalable, predicate p0) ---
  static u32 lg(u32 bytes) { return bytes == 1 ? 0 : bytes == 2 ? 1
                                                 : bytes == 4   ? 2
                                                                : 3; }
  RIVR_NOINLINE MInst& putVm(u16 op, VReg d, VReg n, VReg m, u32 size) {
    MInst& x = putR(op, d, n, m);
    x.imm = size;
    return x;
  }

  // an SVE access: [xn, xm, lsl #size] when the address has that form, else [xn]
  RIVR_NOINLINE void zmem(MInst& m, Inst* a, u32 bytes, u32 baseIdx) {
    Addr r = address(a, bytes);
    if (r.base && r.index && r.shift == lg(bytes) && !r.disp) {
      m.r[baseIdx] = reg(r.base);
      u32 x = m.nd + m.nu++;
      m.r[x] = reg(r.index);
      m.base = (u8)baseIdx;
      m.index = (u8)x;
      m.shift = (u8)r.shift;
    } else {
      m.r[baseIdx] = reg(a);
    }
  }

  // NEON narrower elements: ldr b, h, s or d, then ushll/sshll #0 a lane
  // width at a time; stores shrn/rshrn or xtn a width at a time, then str
  RIVR_NOINLINE void neonExtLoad(Inst* i, Inst* a, u32 L) {
    u32 s = lg(i->size), bytes = 16u >> (L - s), end = vnarrow.n && vnarrow[i->id] ? L - 1 : L;
    u32 cur = s == end ? v(i) : newV(RC_VEC);
    MInst m = mI(VLDN, cur, 0, 0);
    m.aux = bytes;
    addrMode(a, m, 1, bytes);
    put(m);
    if (isVecFloat(i->ty)) {
      if (s < end)
        putI(VFCVTL, v(i), cur, (i->ty == IT_VF64) << 1);
      return;
    }
    for (u32 w = s; w < end; w++) {
      u32 d = w + 1 == end ? v(i) : newV(RC_VEC);
      putIA(VXTL, d, cur, w, i->sign);
      cur = d;
    }
  }
  RIVR_NOINLINE u32 neonNarrowOne(Inst* val, u32 L, u32 dstFinal, bool hi) {
    bool f = isVecFloat(val->ty);
    Shrn sh = vshrnInfo.n ? vshrnInfo[val->id] : Shrn{};
    u32 rv = (sh.shift || sh.sat) ? reg(sh.src) : reg(val);
    u32 d = dstFinal ? dstFinal : newV(RC_VEC);
    if (sh.shift) {
      MInst& x = hi ? putR(VSHRN, d, d, rv) : putI(VSHRN, d, rv, sh.shift);
      x.imm = sh.shift;
      x.aux = (4u << L) | (u32)sh.round << 6;
    } else {
      u16 op = f ? VFCVTN : sh.sat ? VUQXTN
                                   : VXTN;
      MInst& x = hi ? putR(op, d, d, rv) : putI(op, d, rv, f ? 0 : (i64)(L - 1));
      x.imm = f ? (i64)(val->ty == IT_VF64) : (i64)(L - 1);
    }
    return d;
  }
  RIVR_NOINLINE u32 neonNarrow(Inst* val, u32 L, u32 s, u32 dstFinal, bool hi = false) {
    bool f = isVecFloat(val->ty);
    Shrn sh = vshrnInfo.n ? vshrnInfo[val->id] : Shrn{};
    u32 rv = (sh.shift || sh.sat) ? reg(sh.src) : reg(val);
    for (u32 w = L; w > s; w--) {
      u32 d = w - 1 == s && dstFinal ? dstFinal : newV(RC_VEC);
      bool q = hi && w - 1 == s;
      if (w == L && sh.shift) {
        MInst& x = q ? putR(VSHRN, d, d, rv) : putI(VSHRN, d, rv, sh.shift);
        x.imm = sh.shift;
        x.aux = (4u << L) | (u32)sh.round << 6;
      } else {
        u16 op = f ? VFCVTN : sh.sat ? VUQXTN
                                     : VXTN;
        MInst& x = q ? putR(op, d, d, rv) : putI(op, d, rv, f ? 0 : (i64)(w - 1));
        x.imm = f ? (i64)(val->ty == IT_VF64) : (i64)(w - 1);
      }
      rv = d;
    }
    return rv;
  }
  RIVR_NOINLINE void neonNarrowGrp(Inst* i) {
    u32 gid = vstoreGid[i->id] - 1, pos = vstoreGpos[i->id], len = vstoreGlen[i->id];
    StoreGrp& g = vstoreGrps[gid];
    u32 n = i->imm >= 2 ? (u32)i->imm : 1;
    u32 L = lg(laneBytes(i->args[1]->ty)), s = lg(i->size);
    for (u32 k = 0; k < n; k++) {
      Inst* val = i->args[1 + k];
      if (len == 2) {
        if (pos == 0)
          g.regs[k] = neonNarrow(val, L, s, 0);
        else
          neonNarrow(val, L, s, g.regs[k], true);
      } else {
        bool hi1 = (pos & 1) != 0, hi2 = (pos >> 1) != 0;
        if (!hi1) {
          g.tmp[k] = neonNarrowOne(val, L, 0, false);
        } else {
          neonNarrowOne(val, L, g.tmp[k], true);
          u8 sat = vshrnInfo.n ? vshrnInfo[val->id].sat : 0;
          u16 op = sat ? VUQXTN : VXTN;
          if (!hi2) {
            g.regs[k] = newV(RC_VEC);
            putI(op, g.regs[k], g.tmp[k], (i64)s);
          } else {
            putRI(op, g.regs[k], g.regs[k], g.tmp[k], (i64)s);
          }
        }
      }
    }
    if (pos + 1 < len)
      return;
    if (n == 1) {
      MInst m = mS(STRQ, 0, g.regs[0], 0);
      addrMode(g.first->args[0], m, 0, 16);
      put(m);
    } else {
      for (u32 k = 0; k < n; k++)
        vmove(V0 + 28 + k, g.regs[k]);
      u32 _h0 = reg(g.first->args[0]);
      MInst& m = putP(VSTSEG);
      m.nu = 1;
      m.r[0] = _h0;
      m.imm = n;
      m.aux = s | 4u;
    }
  }
  RIVR_NOINLINE void neonTruncStore(Inst* i, Inst* a, Inst* val, u32 L) {
    u32 s = lg(i->size), bytes = 16u >> (L - s);
    if (vstoreGid.n && vstoreGid[i->id]) {
      neonNarrowGrp(i);
      return;
    }
    u32 rv = neonNarrow(val, L, s, 0);
    MInst m = mS(VSTN, 0, rv, 0);
    m.aux = bytes;
    addrMode(a, m, 0, bytes);
    put(m);
  }
  // interleaved structures of imm fields (VLoad, VStore) in v28.. (z28..):
  // ld2-4 and st2-4 of whole vectors, NEON vectors of fields under 8 bytes
  // structure by structure; SVE fields narrower than the lanes governed by
  // p1 of the same count. Each field is extended (ushll, uunpklo) into the
  // lanes of the VField that takes it, or narrowed (xtn, uzp1) from them.
  RIVR_NOINLINE u32 segPred(Inst* vl, u32 s, u32 L) {
    if (s == L)
      return 0;
    u32 _h0 = reg(vl);
    MInst& w = putP(WHILELT);
    w.nu = 1;
    w.r[0] = _h0;
    w.imm = s;
    w.aux = 1;
    return 1;
  }
  RIVR_NOINLINE void segAccess(Inst* i, bool st, u32 n, u32 s, u32 L) {
    Inst* a = i->args[0];
    if (sve) {
      u32 pg = segPred(i->args[st ? n + 1 : 1], s, L);
      MInst m = mP(st ? ZSTSEG : ZLDSEG);
      m.nu = 1;
      m.imm = n;
      m.aux = s | pg << 2;
      zmem(m, a, i->size, 0);
      put(m);
      return;
    }
    u32 bytes = 16u >> (L - s);
    if (bytes >= 8) {
      u32 _h0 = reg(a);
      auto _h1 = s | (bytes == 16 ? 4u : 0u);
      MInst& m = putP(st ? VSTSEG : VLDSEG);
      m.nu = 1;
      m.r[0] = _h0;
      m.imm = n;
      m.aux = _h1;
      return;
    }
    u32 t = newV();
    putI(P_MV, t, reg(a));
    for (u32 k = 0; k < bytes >> s; k++)
      putIA(st ? VSTSEGL : VLDSEGL, t, t, n, s | k << 2);
  }
  RIVR_NOINLINE void segLoad(Inst* i) {
    u32 n = (u32)i->imm, s = lg(i->size), L = lg(laneBytes(i->ty));
    segAccess(i, false, n, s, L);
    for (Inst* f : i->users) {
      if (f->op != ::Op::VField)
        continue;
      u32 cur = V0 + 28 + (u32)f->imm, end = !sve && vnarrow.n && vnarrow[f->id] ? L - 1 : L;
      if (s == end) {
        vmove(v(f), cur);
        continue;
      }
      for (u32 w = s; w < end; w++) {
        u32 d = w + 1 == end ? v(f) : newV(RC_VEC);
        MInst x = sve ? mI(ZUNPK, d, cur, w + 1) : mI(VXTL, d, cur, w);
        x.aux = f->sign;
        put(x);
        cur = d;
      }
    }
  }
  RIVR_NOINLINE void segStore(Inst* i) {
    if (!sve && vstoreGid.n && vstoreGid[i->id]) {
      neonNarrowGrp(i);
      return;
    }
    u32 n = (u32)i->imm, s = lg(i->size), L = lg(laneBytes(i->args[1]->ty));
    for (u32 k = 0; k < n; k++) {
      Inst* val = i->args[1 + k];
      if (s == L) {
        vmove(V0 + 28 + k, reg(val));
        continue;
      }
      if (!sve) {
        neonNarrow(val, L, s, V0 + 28 + k);
        continue;
      }
      u32 cur = reg(val);
      for (u32 w = L; w > s; w--) {
        u32 d = w - 1 == s ? V0 + 28 + k : newV(RC_VEC);
        putVm(ZUZP1, d, cur, cur, w - 1);
        cur = d;
      }
    }
    segAccess(i, true, n, s, L);
  }
  // VLoaded only taken by a VLen of the same lanes: p0 from FFR there
  static bool loadedLen(Inst* x) {
    Inst* u = realUser(x);
    return x->op == ::Op::VLoaded && realUsers(x) == 1 && u->op == ::Op::VLen && u->imm == x->imm && u->bb == x->bb;
  }
  // an SVE2 vector xor whose only user rotates it: one xar
  RIVR_NOINLINE bool xarOf(Inst* x) {
    if (!sve2 || x->op != ::Op::Xor || !isVecTy(x->ty) || realUsers(x) != 1)
      return false;
    Inst* u = realUser(x);
    return (u->op == ::Op::RotL || u->op == ::Op::RotR) && u->args[0] == x && u->bb == x->bb;
  }
  // a vector register copy: orr of the source with itself
  // a splat of a float only multiplied with: by the element of its scalar
  RIVR_NOINLINE bool byElement(Inst* s) const {
    if (sve || s->op != ::Op::VSplat || (s->ty != IT_VF32 && s->ty != IT_VF64) || s->args[0]->op == ::Op::Const)
      return false;
    for (Inst* u : s->users) {
      if (u->op == ::Op::DbgValue)
        continue;
      bool one = (u->args[0] == s) != (u->args[1] == s);
      if (u->ty != s->ty || !one || (u->op != ::Op::FMul && (u->op != ::Op::FMA || u->args[2] == s || (vfhm.n && vfhm[u->id]))))
        return false;
      // of two splats one is a vector
      Inst* o = u->args[u->args[0] == s];
      if (o->op == ::Op::VSplat)
        return false;
    }
    return true;
  }
  // the register and lane of the element that the splat s takes
  RIVR_NOINLINE u32 elementOf(Inst* s, i64& lane) {
    Inst* a = s->args[0];
    if (!splatted(a))
      return reg(a);
    lane = a->imm;
    return reg(a->args[0]);
  }
  RIVR_NOINLINE void vmove(VReg d, VReg s) {
    u32 rs = s.get(this);
    putVm(sve ? ZORR : VORR, d, rs, rs, 0);
  }
  RIVR_NOINLINE void bindVec(Inst* i, u32 r) {
    if (!vr[i->id])
      vr[i->id] = r;
    else if (vr[i->id] != r)
      vmove(vr[i->id], r);
  }
  RIVR_NOINLINE Inst* shlUnpack(Inst* u) const {
    if (sve || u->op != ::Op::VUnpack || isVecFloat(u->ty) || (vnarrow.n && vnarrow[u->id]))
      return nullptr;
    Inst* sh = nullptr;
    for (Inst* x : u->users) {
      if (x->op == ::Op::DbgValue)
        continue;
      if (sh || x->op != ::Op::Shl || x->args[0] != u || x->bb != u->bb || !isC(x->args[1]))
        return nullptr;
      sh = x;
    }
    if (!sh)
      return nullptr;
    u32 s = lg(u->size), L = lg(laneBytes(u->ty));
    i64 k = sh->args[1]->imm;
    return s + 1 == L && k > 0 && k < (i64)(8u << s) ? sh : nullptr;
  }
  RIVR_NOINLINE void emitPairQ(bool store, Inst* i, Inst* a, Inst* b) {
    Inst* p = vqPair[i->id];
    i64 off = 0;
    Inst* base = store ? p->args[0] : a;
    while (base->op == ::Op::Add && isC(base->args[1])) {
      off += base->args[1]->imm;
      base = base->args[0];
    }
    u32 r0, r1, r2;
    if (store) {
      r0 = regN(base);
      r1 = reg(p->args[1]);
      r2 = reg(b);
    } else {
      r0 = v(i);
      r1 = v(p);
      r2 = regN(base);
    }
    MInst& m = putP(store ? STPQ : LDPQ);
    m.nd = store ? 0 : 2;
    m.nu = store ? 3 : 1;
    m.r[0] = r0;
    m.r[1] = r1;
    m.r[2] = r2;
    m.imm = off;
  }
  void vecShiftBy(MInst& m, Inst* i) override {
    u32 k = (u32)i->op - (u32)::Op::Shl, sz = lg(laneBytes(i->ty)), c = reg(i->args[1]);
    m.imm = sz;
    m.nu = 2;
    if (sve) {
      m.op = (u16)(ZLSLR + k);
      putI(MOVPRFX, m.r[0], m.r[1], 0);
      m.r[1] = m.r[0];
    } else {
      m.op = k == 2 ? VSSHL : VUSHL;
      if (k) {
        u32 n = newV(RC_VEC);
        putI(VNEG, n, c, sz);
        c = n;
      }
    }
    m.r[2] = c;
    put(m);
  }
  // the lane size in imm (NEON floats: 0 S, 1 D), lane bits of shifts in aux;
  // f.imm != 0: destructive SVE op preceded by movprfx
  void vecPut(MInst& m, const VecForm& f, Inst* i) override {
    if (f.imm) {
      putI(MOVPRFX, m.r[0], m.r[1], 0);
      m.r[1] = m.r[0];
    }
    u32 sz = lg(laneBytes(i->ty));
    if (f.shape == VS_SHIFT)
      m.aux = 8 * laneBytes(i->ty);
    else
      m.imm = isVecFloat(i->ty) && !sve ? (sz == 1 ? 3 : sz - 2) : sz;
    put(m);
  }
  RIVR_NOINLINE void vinst(Inst* i) {
    Inst* a = i->args.n > 0 ? i->args[0] : nullptr;
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    // in the rotate's xar, compared again by VAll and VFirst, or fused in NEON
    if (xarOf(i) || (i->op == ::Op::Not && fusedEq(a)))
      return;
    if (i->op == ::Op::VMach || (!sve && i->op == ::Op::Not && neonNotFused(i))) {  // (a cast)
      bindVec(i, reg(a));
      return;
    }
    for (u32 k = 0; k < 2 && i->op == ::Op::FMul; k++)
      if (byElement(i->args[k])) {
        i64 lane = 0;
        u32 rn = reg(i->args[1 - k]), rm = elementOf(i->args[k], lane);
        putVm(VFMULE, v(i), rn, rm, (i->ty == IT_VF64) | lane << 8);
        return;
      }
    if (!sve && i->op == ::Op::FDiv && i->aux == 1 && i->ty == IT_VF32 && a->op == ::Op::VSplat && a->args[0]->op == ::Op::Const &&
        (u32)a->args[0]->imm == 0x3f800000u) {
      if (b->op == ::Op::FSqrt) {
        // Fast ~23-bit NEON frsqrte + 1 Newton-Raphson step: x0 * frsqrts(x, x0 * x0)
        u32 rx = reg(b->args[0]), x0 = newV(RC_VEC), sq = newV(RC_VEC), step = newV(RC_VEC);
        putI(VFRSQRTE, x0, rx, 0);
        putVm(VFMUL, sq, x0, x0, 0);
        putR(VFRSQRTS, step, rx, sq);
        putVm(VFMUL, v(i), x0, step, 0);
        return;
      }
      // Fast ~23-bit NEON frecpe + 1 Newton-Raphson step: x0 * frecps(x, x0)
      u32 rx = reg(b), x0 = newV(RC_VEC), step = newV(RC_VEC);
      putI(VFRECPE, x0, rx, 0);
      putR(VFRECPS, step, rx, x0);
      putVm(VFMUL, v(i), x0, step, 0);
      return;
    }
    if (!sve && i->op == ::Op::VLoad && i->aux == 5) {
      u32 rPtr = reg(a), rPitch = reg(i->args[1]), rPtr1 = newV();
      putR(ADD, rPtr1, rPtr, rPitch);
      u32 lo = newV(RC_VEC), hi = newV(RC_VEC);
      putI(LDRD, lo, rPtr, 0);
      putI(LDRD, hi, rPtr1, 0);
      putVm(VZIP1, v(i), lo, hi, 3);
      return;
    }
    if (!sve && i->op == ::Op::VStore && i->aux == 5) {
      u32 rPtr = reg(a), rv = reg(b), rPitch = reg(i->args[2]), rPtr1 = newV(), hi = newV(RC_VEC);
      putR(ADD, rPtr1, rPtr, rPitch);
      putS(STRD, rv, rPtr, 0);
      putVm(VEXT, hi, rv, rv, 8);
      putS(STRD, hi, rPtr1, 0);
      return;
    }
    if (!sve && neonSignLts(i) && neonSignFused(i)) {
      bindVec(i, reg(b));
      return;
    }
    if (!sve && vshrnBypass.n && vshrnBypass[i->id]) {
      bindVec(i, reg(vshrnBypass[i->id]));
      return;
    }
    if ((vshrnSkip.n && vshrnSkip[i->id]) || (vmulFused.n && vmulFused[i->id]))
      return;
    if (!sve)
      if (Inst* sh = neonSra(i, vshrnSkip)) {
        if (sh != i) {
          vmove(v(i), reg(sh->args[0]));
          putRI(VUSRA, v(i), v(i), v(i), sh->args[1]->imm).aux = 8 * laneBytes(i->ty);
        }
        return;
      }
    if (vbit3.n && vbit3[i->id].op) {
      const Bit3& b3 = vbit3[i->id];
      u32 ra = reg(b3.a), rb = reg(b3.b);
      if (!b3.c) {
        if (b3.op == VXAR)
          putRI(VXAR, v(i), ra, rb, b3.imm);
        else
          putR(b3.op, v(i), ra, rb);
      } else {
        u32 rc = reg(b3.c);
        if (b3.op == VEOR3 || b3.op == VBCAX) {
          putR3(b3.op, v(i), ra, rb, rc);
        } else if (b3.op == VBSL) {
          vmove(v(i), ra);
          putR3(VBSL, v(i), v(i), rb, rc);
        } else {
          vmove(v(i), ra);
          putR3(b3.op, v(i), v(i), rc, rb);
        }
      }
      return;
    }
    if (!sve && wmul.n && i->op == ::Op::Mul && wmul[i->id]) {
      u32 sz = lg(laneBytes(i->ty)), uns = (wmul[i->id] & 3) == 1 ? 1u : 0u, q = wmul[i->id] >> 2 & 1;
      putVm(VMULL, v(i), reg(a), reg(b), (sz - 1) | uns << 2 | q << 3);
      return;
    }
    if (vmlaMul.n && vmlaMul[i->id]) {
      Inst* m = vmlaMul[i->id];
      Inst* o = m == b ? a : b;
      u32 sz = lg(laneBytes(i->ty));
      bool sub = i->op == ::Op::Sub;
      vmove(v(i), reg(o));
      if (sve) {
        putR3(ZMLA, v(i), v(i), reg(m->args[0]), reg(m->args[1])).imm = sz | (u32)sub << 4;
      } else if (m->op == ::Op::Shl) {
        u8 dsz = (u8)(sz - 1), sk = (u8)m->args[1]->imm;
        if (xtlBlock != cb) {
          xtlBlock = cb;
          xtlCache.clear();
          shlSplatCache.clear();
        }
        u32 vk = 0;
        for (const ShlSplat& e : shlSplatCache)
          if (e.sz == dsz && e.k == sk) {
            vk = e.dst;
            break;
          }
        if (!vk) {
          u32 rk = newV(RC_INT);
          vk = newV(RC_VEC);
          li(cb->insts, rk, 1ll << sk);
          putI(VDUPR, vk, rk, dsz);
          shlSplatCache.push(ShlSplat{vk, dsz, sk});
        }
        Inst* ns = m->args[0];
        putR3(VMLAL, v(i), v(i), reg(ns), vk).imm =
            dsz | ((u32)!ns->sign << 2) | ((u32)sub << 3) | (narrowQ(ns) << 4);
      } else {
        u32 wm = wmul[m->id], uns = (wm & 3) == 1 ? 1u : 0u, q = wm >> 2 & 1;
        putR3(wm ? VMLAL : VMLA, v(i), v(i), reg(m->args[0]), reg(m->args[1])).imm =
            wm ? ((sz - 1) | uns << 2 | (u32)sub << 3 | q << 4) : (sz | (u32)sub << 4);
      }
      return;
    }
    if (!sve && wadd.n && wadd[i->id]) {
      u8 wa = wadd[i->id];
      u32 sz = lg(laneBytes(i->ty)), kind = wa & 3, uns = wa >> 2 & 1, q = wa >> 3 & 1;
      u32 sub = i->op == ::Op::Sub ? 1u : 0u;
      u32 rn = reg(kind == 3 ? b : a), rm = reg(kind == 3 ? a : b);
      putVm(kind == 1 ? VADDL : VADDW, v(i), rn, rm, (sz - 1) | uns << 2 | sub << 3 | q << 4);
      return;
    }
    if (!sve && i->op == ::Op::Shl && a->ty == i->ty && vnarrow.n && vnarrow[a->id] && isC(b)) {
      u32 s = lg(laneBytes(i->ty)) - 1, q = narrowQ(a), k = (u32)b->imm;
      putIA(VXTL, v(i), reg(a), s | q << 2 | k << 3, a->sign);
      return;
    }
    if (i->op == ::Op::Shl && shlUnpack(a) == i) {
      u32 s = lg(a->size), q = (u32)a->imm & 1u, k = (u32)b->imm;
      putIA(VXTL, v(i), reg(a->args[0]), s | q << 2 | k << 3, a->sign);
      return;
    }
    // frintz, frintm, frintp, frinta, frintn of the lanes (SVE: under p0)
    if (i->op == ::Op::FRound) {
      static const u16 fr[] = {VFRINTZ, VFRINTM, VFRINTP, VFRINTA, VFRINTN}, zr[] = {ZFRINTZ, ZFRINTM, ZFRINTP, ZFRINTA, ZFRINTN};
      putI(sve ? zr[i->imm] : fr[i->imm], v(i), reg(a), sve ? lg(laneBytes(i->ty)) : i->ty == IT_VF64);
      return;
    }
    // NEON high halves of 16-bit products: umull, umull2, the odd halves by uzp2
    if (!sve && (i->op == ::Op::MulHU || i->op == ::Op::MulHS)) {
      u32 sz = lg(laneBytes(i->ty)), uns = i->op == ::Op::MulHU ? 4 : 0;
      u32 ra = reg(a), rb = reg(b), lo = newV(RC_VEC), hi = newV(RC_VEC);
      putVm(VMULL, lo, ra, rb, sz | uns);
      putVm(VMULL, hi, ra, rb, sz | uns | 8);
      putVm(VUZP2, v(i), lo, hi, sz);
      return;
    }
    // SVE conversions between integer and float lanes of a width; unsigned
    // words in 32-bit lanes fit the signed ones (the vectorizer checks them)
    if (sve && (i->op == ::Op::IToF || i->op == ::Op::FToI)) {
      bool d = laneBytes(i->ty) == 8;
      u16 op = d ? ZFCVTZSD : ZFCVTZSS;
      if (i->op == ::Op::IToF)
        op = d ? (i->sign ? ZSCVTFD : ZUCVTFD) : ZSCVTFS;
      putI(op, v(i), reg(a), 0);
      return;
    }
    if (vecForm(i))
      return;
    u8 vt = i->op == ::Op::VStore ? b->ty : i->op == ::Op::VAll || i->op == ::Op::VFirst || i->op == ::Op::VRed || i->op == ::Op::VMask ? a->ty
                                                                                                                                        : i->ty;
    u32 sz = lg(laneBytes(vt)), bits = 8 * laneBytes(vt);
    bool fl = isVecFloat(vt);
    // NEON float size: 0 S, 1 D; SVE: the lane size
    u32 fsz = sve ? sz : sz == 1 ? 3
                                 : sz - 2;  // NEON 3: H (FP16)
    switch (i->op) {
    case ::Op::VLen: {
      // lanes of imm bytes; of the lanes first-faulting loads read: those of FFR
      sz = lg((u32)i->imm);
      ffr = false;
      // at least the 256 lanes of the largest SVE vector: all of them
      if (loadedLen(a)) {
        putP(ZRDFFR);
      } else if (a->op == ::Op::Const && a->imm >= 256) {
        MInst& p = putP(PTRUE);
        p.imm = sz;
      } else {
        u32 _h0 = reg(a);
        MInst& w = putP(WHILELT);
        w.nu = 1;
        w.r[0] = _h0;
        w.imm = sz;
      }
      MInst& c = putP(CNTP);
      c.nd = 1;
      c.r[0] = v(i);
      c.imm = sz;
      break;
    }
    // VAccW: halfwords plus pairs of bytes (uadalp) or their absolute
    // differences (uabal, uabal2)
    case ::Op::VAccW: {
      u32 d = v(i);
      vmove(d, reg(a));
      // SVE: words plus groups of four bytes (or uabd's), udot by ones
      if (sve) {
        u32 x = reg(b), t = newV(), one = newV(RC_VEC);
        if (i->args.n > 2) {
          x = newV(RC_VEC);
          putI(MOVPRFX, x, reg(b), 0);
          putR(ZUABD, x, x, reg(i->args[2])).imm = 0;
        }
        li(cb->insts, t, 1);
        putI(ZDUPR, one, t, 0);
        putR3(ZUDOT, d, d, x, one);
        break;
      }
      if (i->args.n > 2) {
        putR3(VUABAL, d, d, reg(b), reg(i->args[2]));
        putR3(VUABAL2, d, d, reg(b), reg(i->args[2]));
      } else {
        putR(VUADALP, d, d, reg(b));
      }
      break;
    }
    case ::Op::VDotB: {
      // UZP1 keeps the low half of each word in pixel order.
      // aux == 2: u8*u8 (udot); aux == 0: u8*i8 (usdot x, coeff); aux == 1: i8*u8 (usdot coeff, x)
      u32 coeff = reg(i->args[2]);
      u16 dop = i->aux == 2 ? (sve ? ZUDOT : VUDOT) : (sve ? ZUSDOT : VUSDOT);
      auto dot = [&](Inst* x) {
        u32 d = newV(RC_VEC), rx = reg(x);
        if (sve)
          putU(ZDUPZ, d, 2);
        else
          putI(VDUPR, d, XZR, 2);
        putR3(dop, d, d, i->aux == 1 ? coeff : rx, i->aux == 1 ? rx : coeff);
        return d;
      };
      u32 lo = dot(a), hi = dot(b);
      putVm(sve ? ZUZP1 : VUZP1, v(i), lo, hi, 1);
      break;
    }
    case ::Op::VField: break;  // by its VLoad
    case ::Op::VUnpack: {
      if (shlUnpack(i))
        break;  // fused into its Shl as ushll/sshll #k
      if (isVecFloat(i->ty)) {
        if (vnarrow.n && vnarrow[i->id]) {
          bindVec(i, reg(a));
          break;
        }
        putI(VFCVTL, v(i), reg(a), (i->imm & 1) | (i->ty == IT_VF64) << 1);
        break;
      }
      u32 s = lg(i->size), end = vnarrow.n && vnarrow[i->id] ? sz - 1 : sz, part = (u32)i->imm;
      u32 cur = reg(a);
      if (xtlBlock != cb) {
        xtlBlock = cb;
        xtlCache.clear();
        shlSplatCache.clear();
      }
      for (u32 w = s; w < end; w++) {
        u32 q = (part >> (sz - 1 - w)) & 1u, hit = 0;
        for (const XtlEntry& e : xtlCache)
          if (e.src == cur && e.w == w && e.sign == i->sign && e.q == q) {
            hit = e.dst;
            break;
          }
        if (hit) {
          cur = hit;
          continue;
        }
        u32 d = w + 1 == end && !vr[i->id] ? v(i) : newV(RC_VEC);
        putIA(VXTL, d, cur, w | q << 2, i->sign);
        xtlCache.push(XtlEntry{cur, d, (u8)w, i->sign, (u8)q});
        cur = d;
      }
      bindVec(i, cur);
      break;
    }
    case ::Op::VLoad:
      if (i->imm >= 2) {
        segLoad(i);
      } else if (sve) {
        bool ff = i->aux == 1;
        if (ff) {
          if (!ffr)
            putP(SETFFR);
          ffr = true;
        }
        bool narrow = i->size < laneBytes(vt), cvt = narrow && isVecFloat(vt);
        // narrower floats: loaded into the low part of the lanes, converted
        u32 d = cvt ? newV(RC_VEC) : v(i);
        MInst m = mI(ff ? ZLDFF1 : ZLD1, d, 0, ff ? lg(i->size) : lg(i->size) | sz << 2 | (narrow && i->sign ? 16u : 0u));
        zmem(m, a, i->size, 1);
        put(m);
        if (cvt)
          putI(vt == IT_VF64 ? ZFCVTSD : ZFCVTHS, v(i), d, 0);
      } else if (i->size < laneBytes(vt)) {
        neonExtLoad(i, a, sz);
      } else if (vqSkip.n && vqSkip[i->id]) {
        break;
      } else if (vqPair.n && vqPair[i->id]) {
        emitPairQ(false, i, a, nullptr);
      } else {
        MInst m = mI(LDRQ, v(i), 0, 0);
        addrMode(a, m, 1, 16);
        put(m);
      }
      break;
    case ::Op::VStore: {
      if (i->imm >= 2) {
        segStore(i);
        break;
      }
      if (!sve && i->size < laneBytes(vt)) {
        neonTruncStore(i, a, b, sz);
        break;
      }
      if (!sve && vqSkip.n && vqSkip[i->id])
        break;
      if (!sve && vqPair.n && vqPair[i->id]) {
        emitPairQ(true, i, a, b);
        break;
      }
      u32 rv = reg(b);
      if (sve) {
        // narrower floats: converted into the low part of the lanes, stored truncated
        if (i->size < laneBytes(vt) && isVecFloat(vt)) {
          u32 c = newV(RC_VEC);
          putI(vt == IT_VF64 ? ZFCVTDS : ZFCVTSH, c, rv, 0);
          rv = c;
        }
        MInst m = mS(ZST1, 0, rv, lg(i->size) | sz << 2);
        zmem(m, a, i->size, 0);
        put(m);
      } else {
        MInst m = mS(STRQ, 0, rv, 0);
        addrMode(a, m, 0, 16);
        put(m);
      }
      break;
    }
    case ::Op::VSplat: {
      if (byElement(i))
        break;
      if (splatted(a)) {
        putI(VDUPE, v(i), reg(a->args[0]), (2 * a->imm + 1) * a->size);
        break;
      }
      u32 dsz = !sve && !fl && vnarrow.n && vnarrow[i->id] ? sz - 1 : sz;
      // SVE dup takes SP for encoding 31
      putI(fl ? (sve ? ZDUPE : VDUPE) : (sve ? ZDUPR : VDUPR), v(i), sve && !fl ? regN(a) : reg(a), fl ? fsz : dsz);
      break;
    }
    case ::Op::VPack: {
      auto laneReg = [&](Inst* x) -> u32 {
        if (fl)
          return reg(x);
        u32 tv = newV(RC_VEC);
        putI(FMOV_FX, tv, reg(x), sz == 3 ? 1 : 0);
        return tv;
      };
      if (i->args.n == 4) {
        u32 r0 = laneReg(i->args[0]), r1 = laneReg(i->args[1]);
        u32 r2 = laneReg(i->args[2]), r3 = laneReg(i->args[3]);
        u32 lo = newV(RC_VEC), hi = newV(RC_VEC);
        putVm(VZIP1, lo, r0, r1, 2);
        putVm(VZIP1, hi, r2, r3, 2);
        putVm(VZIP1, v(i), lo, hi, 3);
      } else {
        u32 _h2 = laneReg(b);
        putVm(VZIP1, v(i), laneReg(a), _h2, 3);
      }
      break;
    }
    case ::Op::VExtract: {
      if (splatted(i))
        break;
      if (isFloatTy(i->ty)) {
        putI(VDUPS, v(i), reg(a), (2 * i->imm + 1) * i->size);
        break;
      }
      MInst& m = putI(VUMOV, v(i), reg(a), (2 * i->imm + 1) * i->size);
      m.aux = i->size == 8;
      break;
    }
    case ::Op::Bswap:
      putI(i->imm == 16 ? VREV16 : i->imm == 32 ? VREV32
                                                : VREV64,
           v(i), reg(a), 0);
      break;
    case ::Op::Popcnt: {
      u32 cur = sz == 0 ? v(i) : newV(RC_VEC);
      putI(VCNTQ, cur, reg(a), 0);
      for (u32 k = 0; k < sz; k++) {
        u32 d = k + 1 == sz ? v(i) : newV(RC_VEC);
        putI(VUADDLP, d, cur, k);
        cur = d;
      }
      break;
    }
    case ::Op::BitRev: {
      static const u16 rev[] = {0, VREV16, VREV32, VREV64};
      if (!sz) {
        putI(VRBIT, v(i), reg(a), 0);
      } else {
        u32 t = newV(RC_VEC);
        putI(VRBIT, t, reg(a), 0);
        putI(rev[sz], v(i), t, 0);
      }
      break;
    }
    case ::Op::Clz: {
      // 64-bit NEON clz: clz.4s gives (clz32(hi) << 32) | clz32(lo); bit 5 of clz32(hi) is 1 iff hi == 0
      u32 c = newV(RC_VEC), hi = newV(RC_VEC), m1 = newV(RC_VEC), m2 = newV(RC_VEC), m3 = newV(RC_VEC), lo = newV(RC_VEC);
      putI(VCLZ, c, reg(a), 2);
      putI(VUSHR, hi, c, 32).aux = 64;
      putI(VSHL, m1, c, 26).aux = 64;
      putI(VSSHR, m2, m1, 63).aux = 64;
      putI(VUSHR, m3, m2, 32).aux = 64;
      putR(VAND, lo, c, m3);
      putVm(VADD, v(i), hi, lo, 3);
      break;
    }
    case ::Op::Ctz: {
      u32 ra = reg(a);
      if (sve) {
        u32 t = newV(RC_VEC);
        putI(ZRBIT, t, ra, sz);
        putI(ZCLZ, v(i), t, sz);
        break;
      }
      if (sz == 3) {
        // ctz64(x) = popcnt64((x - 1) & ~x)
        u32 m1 = newV(RC_VEC), xm1 = newV(RC_VEC), mask = newV(RC_VEC), c1 = newV(RC_VEC), c2 = newV(RC_VEC), c3 = newV(RC_VEC);
        putVm(VCMEQ, m1, ra, ra, 3);
        putVm(VADD, xm1, ra, m1, 3);
        putR(VBIC, mask, xm1, ra);
        putI(VCNTQ, c1, mask, 0);
        putI(VUADDLP, c2, c1, 0);
        putI(VUADDLP, c3, c2, 1);
        putI(VUADDLP, v(i), c3, 2);
        break;
      }
      u32 r = newV(RC_VEC);
      putI(VRBIT, r, ra, 0);
      if (sz) {
        u32 s = newV(RC_VEC);
        putI(sz == 1 ? VREV16 : VREV32, s, r, 0);
        r = s;
      }
      putI(VCLZ, v(i), r, sz);
      break;
    }
    case ::Op::Clmul:
    case ::Op::ClmulH: {
      u32 ra = reg(a), rb = reg(b), lo = newV(RC_VEC), hi = newV(RC_VEC);
      bool high = i->op == ::Op::ClmulH;
      if (sve) {
        putR(ZPMULLB, lo, ra, rb);
        putR(ZPMULLT, hi, ra, rb);
        putVm(high ? ZTRN2 : ZTRN1, v(i), lo, hi, 3);
      } else {
        putR(VPMULL, lo, ra, rb);
        putR(VPMULL2, hi, ra, rb);
        putVm(high ? VUZP2 : VUZP1, v(i), lo, hi, 3);
      }
      break;
    }
    case ::Op::VReverse:
    case ::Op::VSwap: {
      u32 ra = reg(a);
      if (sz < 3 && i->op == ::Op::VReverse) {
        u32 t = newV(RC_VEC);
        putI(VREV64, t, ra, sz);
        ra = t;
      }
      putVm(VEXT, v(i), ra, ra, 8);
      break;
    }
    case ::Op::VIota: putI(ZINDEX, v(i), reg(a), sz); break;
    case ::Op::VLanes:
    case ::Op::VLoaded: {
      bool loaded = i->op == ::Op::VLoaded;
      if (loaded && loadedLen(i))
        break;
      u32 _h0 = v(i);
      auto _h1 = lg((u32)i->imm);
      MInst& m = putP(loaded ? ZLOADED : CNTV);
      m.nd = 1;
      m.r[0] = _h0;
      m.imm = _h1;
      if (loaded)
        ffr = false;
      break;
    }
    case ::Op::Eq:
    case ::Op::LtS:
    case ::Op::LtU: {
      if (fusedEq(i))
        break;  // compared again by VAll and VFirst
      u32 ra = reg(a), rb = reg(b);
      bool eq = i->op == ::Op::Eq, lts = i->op == ::Op::LtS;
      u16 op = eq ? (sve ? ZCMPEQ : VCMEQ) : lts ? (sve ? ZCMPGT : VCMGT)
                                                 : (sve ? ZCMPHI : VCMHI);
      putVm(op, v(i), eq ? ra : rb, eq ? rb : ra, sz);
      break;
    }
    case ::Op::Bitcast:
      vmove(v(i), reg(a));
      break;
    case ::Op::Ne: {
      u32 eq = newV(RC_VEC);
      putVm(sve ? ZCMPEQ : VCMEQ, eq, reg(a), reg(b), sz);
      putI(sve ? ZNOT : VNOT, v(i), eq, 0);
      break;
    }
    case ::Op::Select: {
      u32 rm = reg(a), rtv = reg(b), rev = reg(i->args[2]);
      if (!sve) {
        vmove(v(i), rm);
        putR3(VBSL, v(i), v(i), rtv, rev);
      } else if (sve2) {
        vmove(v(i), rtv);
        putR3(ZBSL, v(i), v(i), rm, rev);
      } else {
        u32 t1 = newV(RC_VEC), t2 = newV(RC_VEC);
        putR(ZAND, t1, rtv, rm);
        putR(ZBIC, t2, rev, rm);
        putR(ZORR, v(i), t1, t2);
      }
      break;
    }
    case ::Op::VMask: {
      // the bits of neighbours brought together until both halves have theirs at the bottom
      u32 s = newV(RC_VEC), lo = newV(), hi = newV(), n = 1;
      putI(VUSHR, s, reg(a), bits - 1).aux = bits;
      for (u32 w = bits; w < 64; w *= 2, n *= 2) {
        MInst& m = putR(VUSRA, s, s, s);
        m.imm = w - n;
        m.aux = 2 * w;
      }
      putI(VUMOV, lo, s, 1);
      putI(VUMOV, hi, s, 17);
      putR(ORR, v(i), lo, hi).imm = n;
      break;
    }
    case ::Op::VZip: {
      static const u16 ops4[] = {VZIP1, VZIP2, VUZP1, VUZP2};
      putVm(ops4[i->imm], v(i), reg(a), reg(b), sz);
      break;
    }
    case ::Op::VPerm: {
      const u32 d = i->args.n > 2 ? newV(RC_VEC) : v(i);
      putVm(VTBL, d, reg(a), reg(b), 0);
      if (i->args.n > 2)
        putVm(VORR, v(i), d, reg(i->args[2]), 0);
      break;
    }
    case ::Op::VShuffle: {
      static const struct {
        u8 lanes;
        u16 op;
        u8 imm;
      } one[] = {{0x50, VZIP1, 2}, {0xfa, VZIP2, 2}, {0x88, VUZP1, 2}, {0xdd, VUZP2, 2}, {0xa0, VTRN1, 2}, {0xf5, VTRN2, 2}, {0x44, VZIP1, 3}, {0xee, VZIP2, 3}, {0x39, VEXT, 4}, {0x4e, VEXT, 8}, {0x93, VEXT, 12}};
      const u32 m = (u32)i->imm & 0xff, ra = reg(a), d = v(i);
      u32 k = 0;
      while (k < countof(one) && one[k].lanes != m)
        k++;
      if (k < countof(one)) {
        putVm(one[k].op, d, ra, ra, one[k].imm);
      } else if (m == (m & 3) * 0x55) {
        putI(VDUPE, d, ra, 8 * (m & 3) + 4);
      } else if (m == 0xb1) {
        putI(VREV64, d, ra, 2);
      } else {
        vmove(d, ra);
        for (u32 l = 0; l < 4; l++)
          if (u32 from = m >> 2 * l & 3; from != l)
            putR(VINSE, d, d, ra).imm = (8 * l + 4) | 4 * from << 5;
      }
      break;
    }
    case ::Op::VByteShiftL:
    case ::Op::VByteShiftR: {
      const u32 c = (u32)i->imm & 0xff, ra = reg(a), d = v(i), z = c ? newV(RC_VEC) : 0;
      if (!c) {
        vmove(d, ra);
        break;
      }
      putI(VDUPR, z, XZR, 2);
      if (c > 15)
        vmove(d, z);
      else if (i->op == ::Op::VByteShiftL)
        putVm(VEXT, d, z, ra, 16 - c);
      else
        putVm(VEXT, d, ra, z, c);
      break;
    }
    case ::Op::VInsertLane: {
      const u32 lb = i->size ? i->size : laneBytes(vt), to = (2 * (u32)i->imm + 1) * lb, ra = reg(a), rb = reg(b);
      vmove(v(i), ra);
      putR(isFloatTy(b->ty) ? VINSE : VINS, v(i), v(i), rb).imm = to;
      break;
    }
    case ::Op::FNe: {
      u32 ra = reg(a), rb = reg(b), eq = newV(RC_VEC);
      putVm(sve ? ZFCMEQ : VFCMEQ, eq, ra, rb, fsz);
      putI(sve ? ZNOT : VNOT, v(i), eq, sve ? sz : 0);
      break;
    }
    // SVE: the active lanes reduced into a SIMD register, then moved;
    // NEON: pairwise faddp for floats, addv/uaddlv/addp for integer sums
    case ::Op::VRed: {
      if (!sve) {
        if (isVecFloat(vt)) {
          u32 cur = reg(a), steps = vt == IT_VF64 ? 1 : vt == IT_VF32 ? 2
                                                                      : 3;
          for (u32 k = 0; k < steps; k++) {
            u32 d = k + 1 == steps ? v(i) : newV(RC_VEC);
            putVm(VFADDP, d, cur, cur, fsz);
            cur = d;
          }
          break;
        }
        if (i->imm != (i64)::Op::Add)
          fatal("internal: NEON vector reduction of this operation");
        u32 t2 = newV(RC_VEC);
        if (sz == 3)
          putI(VADDP, t2, reg(a), 0);
        else if (i->aux)
          putI(VUADDLV, t2, reg(a), sz);
        else
          putI(VADDV, t2, reg(a), sz | 4);
        putI(FMOV_XF, v(i), t2, sz == 3 || (sz == 2 && i->aux) ? 1 : 0);
        break;
      }
      if (isVecFloat(vt)) {
        u16 op = i->imm == (i64)::Op::FMax ? ZFMAXV : ZFADDV;
        if (i->imm == (i64)::Op::FMin)
          op = ZFMINV;
        putI(op, v(i), reg(a), sz);
        break;
      }
      // uaddv, eorv, orv, andv, smaxv, sminv, umaxv, uminv
      static const ::Op zops[] = {::Op::Add, ::Op::Xor, ::Op::Or, ::Op::And, ::Op::SMax, ::Op::SMin, ::Op::UMax, ::Op::UMin};
      u32 t2 = newV(RC_VEC), z = reg(a), zi = 0;
      while (zi + 1 < countof(zops) && zops[zi] != (::Op)i->imm)
        zi++;
      putI(ZRED, t2, z, sz).aux = zi;
      putI(FMOV_XF, v(i), t2, 1);
      break;
    }
    // SVE: no zero lane among the active ones; NEON: the smallest byte, 0xff or 0
    case ::Op::VAll: {
      if (folded[i->id])
        break;
      if (fusedMask(a)) {
        put(stopCompare(ZTEST, a));
        MInst& c = putP(CSET);
        c.nd = 1;
        c.r[0] = v(i);
        c.imm = EQ;
        break;
      }
      if (sve) {
        putI(ZALL, v(i), reg(a), sz);
        break;
      }
      u32 t = newV(RC_VEC);
      bool sign = neonSignLts(a) || signPhi(a);
      if (sign || a->op == ::Op::Not || invPhi(a)) {
        u32 rt = newV();
        Inst* src = sign ? (neonSignLts(a) ? a->args[1] : a) : (a->op == ::Op::Not ? a->args[0] : a);
        putI(VUMAXV, t, reg(src), sign ? sz : 0);
        putI(FMOV_XF, rt, t, 0);
        if (sign)
          putIA(UBFM, rt, rt, (8 * laneBytes(a->ty) - 1) | 31 << 8, 1);
        MInst& cm = putP(CMPI);
        cm.nu = 1;
        cm.r[0] = rt;
        cm.aux = 1;
        MInst& c = putP(CSET);
        c.nd = 1;
        c.r[0] = v(i);
        c.imm = EQ;
        break;
      }
      putI(VUMINV, t, reg(a), 0);
      putI(FMOV_XF, v(i), t, 0);
      putIA(UBFM, v(i), v(i), 7 | 31 << 8, 1);
      break;
    }
    // NEON: 4 bits per byte of the mask, the lowest clear ones counted
    case ::Op::VFirst: {
      if (fusedMask(a)) {
        MInst m = stopCompare(ZFIRSTC, a);
        m.nd = 1;
        m.r[2] = m.r[1];
        m.r[1] = m.r[0];
        m.r[0] = v(i);
        put(m);
        break;
      }
      if (sve) {
        putI(ZFIRST, v(i), reg(a), sz);
        break;
      }
      bool inv = a->op == ::Op::Not || invPhi(a);
      bool sign = (neonSignLts(a) && neonSignFused(a)) || signPhi(a);
      u32 ra = reg(a->op == ::Op::Not ? a->args[0] : sign && neonSignLts(a) ? a->args[1]
                                                                            : a);
      if (sign) {
        u32 m1 = newV(), vm1 = newV(RC_VEC), mc = newV(RC_VEC);
        li(cb->insts, m1, -1);
        putI(VDUPR, vm1, m1, sz);
        putVm(VCMGT, mc, ra, vm1, sz);
        ra = mc;
      }
      u32 t = newV(RC_VEC), d = v(i);
      putI(VSHRN, t, ra, 4).aux = 8;
      putI(FMOV_XF, d, t, 1);
      if (!inv)
        putR(ORN, d, XZR, d);
      putI(RBIT, d, d, 0);
      putI(CLZ, d, d, 0);
      u32 sh = 2 + sz;
      putI(UBFM, d, d, sh | 63 << 8);
      break;
    }
    // the addend copied into d (coalesced where it dies): fmla d, n, m (SVE under p0)
    case ::Op::FMA: {
      for (u32 k = 0; k < 2; k++)
        if (byElement(i->args[k])) {
          i64 lane = 0;
          u32 neg = 0, rn = reg(fmaArg(i, 1 - k, neg)), rm = elementOf(i->args[k], lane), rc = reg(fmaArg(i, 2, neg));
          vmove(v(i), rc);
          putR3(VFMLAE, v(i), v(i), rn, rm).imm = fsz | neg << 4 | lane << 8;
          return;
        }
      u32 neg = 0, ra = reg(fmaArg(i, 0, neg)), rb = reg(fmaArg(i, 1, neg)), rc = reg(fmaArg(i, 2, neg));
      vmove(v(i), rc);
      bool fmlal = !sve && vfhm.n && vfhm[i->id];
      putR3(fmlal ? VFMLAL : sve ? ZFMLA
                                 : VFMLA,
            v(i), v(i), ra, rb)
          .imm = fmlal ? ((u32)(vfhm[i->id] >> 1) | neg << 4) : (fsz | neg << 4);
      break;
    }
    case ::Op::RotL:
    case ::Op::RotR: {
      // NEON and SVE2: shl, then shift right and insert the high bits;
      // SVE2 rotates an xor with xar
      u32 l = (u32)b->imm & (bits - 1);
      if (i->op == ::Op::RotR)
        l = (bits - l) & (bits - 1);
      if (sve && xarOf(a)) {
        u32 x0 = reg(a->args[0]), x1 = reg(a->args[1]);
        putI(MOVPRFX, v(i), x0, 0);
        MInst& x = putR(ZXAR, v(i), v(i), x1);
        x.imm = bits - l;  // 1..bits
        x.aux = bits;
        break;
      }
      u32 ra = reg(a);
      putI(sve ? ZLSL : VSHL, v(i), ra, l).aux = bits;
      MInst& r = putR(sve ? ZSRI : VSRI, v(i), v(i), ra);
      r.imm = bits - l;
      r.aux = bits;
      break;
    }
    default: fatal("internal: no %s form of vector '%s'", sve ? "SVE" : "NEON", opName(i->op));
    }
  }

  void emitMinMax(u32 d, Inst* x, Inst* y, u32 k, bool w32) {
    static const u16 rr[] = {SMIN, SMAX, UMIN, UMAX};
    static const u16 ri[] = {SMINI, SMAXI, UMINI, UMAXI};
    bool uns = k >= 2;
    if (isC(x) && !isC(y))
      std::swap(x, y);
    if (isC(y)) {
      bool fit = uns ? (w32 ? (u32)y->imm <= 255 : (u64)y->imm <= 255)
                     : (w32 ? (i32)y->imm >= -128 && (i32)y->imm <= 127 : y->imm >= -128 && y->imm <= 127);
      if (fit) {
        putIA(ri[k], d, reg(x), y->imm, w32);
        return;
      }
    }
    u32 rx = reg(x), ry = reg(y);
    putR(rr[k], d, rx, ry).aux = w32;
  }

  RIVR_NOINLINE void emitShifted(u16 op, u32 d, u32 rn, Inst* s, bool z32 = false) {
    bool rot = s->op == ::Op::RotL || s->op == ::Op::RotR;
    u32 bits = rot ? (u32)s->imm : 64u;
    u32 amt = (u32)s->args[1]->imm & (bits - 1);
    u32 rm = reg(z32 ? s->args[0]->args[0] : s->args[0]);
    if (s->op == ::Op::RotL)
      amt = (bits - amt) & (bits - 1);
    u32 sh = rot ? 3u : (u32)s->op - (u32)::Op::Shl;
    MInst& x = putR(op, d, rn, rm);
    x.imm = amt | sh << 8;
    x.aux = (rot && bits == 32) || z32;
  }

  void inst(Inst* i) override {
    if ((isVecTy(i->ty) && i->op != ::Op::Arg && i->op != ::Op::CallRes && !isCall(i) && i->op != ::Op::LoadTrap) || i->op == ::Op::VExtract || i->op == ::Op::VLen || i->op == ::Op::VStore || i->op == ::Op::VAll ||
        i->op == ::Op::VFirst || i->op == ::Op::VLoaded || i->op == ::Op::VLanes || i->op == ::Op::VRed || i->op == ::Op::VMask) {
      vinst(i);
      return;
    }
    Inst *a = i->args.n > 0 ? i->args[0] : nullptr, *x;
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    u32 lsb, w;
    bool sgn;
    // ubfx and sbfx: ubfm and sbfm of immr lsb, imms lsb + width - 1
    if (bitField(i, 64, x, lsb, w, sgn)) {
      putI(sgn ? SBFM : UBFM, v(i), reg(x), lsb | (lsb + w - 1) << 8);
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
    case ::Op::CallRes: abiMoveRet(v(i), callSig(i->args[0]).rets[(u32)i->imm], i->ty); break;
    case ::Op::Sp: putI(ADDI, v(i), SP, 0); break;
    case ::Op::Alloca: {
      u32 out = (mf.outArgs + 15) & ~15u;
      u32 t = newV(), sz = newV(), sp = newV();
      putI(ADDI, t, reg(a), 15 + (i64)out);
      putI(ANDI, sz, t, logImm(~15ull, false));
      putI(ADDI, sp, SP, 0);
      putR(SUB, sp, sp, sz);
      putI(ADDI, SP, sp, 0).flags |= MF_SIDE;
      if (out)
        putI(ADDI, v(i), sp, out);
      else
        putMov(v(i), sp);
      break;
    }
    case ::Op::StackSave: putI(ADDI, v(i), SP, 0); break;
    case ::Op::StackRestore: putI(ADDI, SP, reg(a), 0).flags |= MF_SIDE; break;
    case ::Op::AtomicRmw:
    case ::Op::AtomicCmpXchg: stdAtomic(i, {ATOMIC_RMW, ATOMIC_CAS, X0, X0 + 1, X0 + 1, X0 + 2, X0}); break;
    case ::Op::Arg:
      if (const ArgLoc& l = paramLoc(i); l.fp && !l.stack && i->ty == IT_W)
        half(v(i), abiArgReg(l), l.high);
      else
        stdArg(i);
      break;
    case ::Op::Bitcast:
      if (isFloatTy(i->ty))
        putI(FMOV_FX, v(i), reg(a), ftype(i->ty));
      else if (a->ty == IT_F16 && (!i->lowBits || i->lowBits > 16)) {
        // the register's bits above an f16 are those a bit move put there
        u32 t = newV();
        putI(FMOV_XF, t, reg(a), ftype(a->ty));
        putI(UBFM, v(i), t, 15 << 8);
      } else
        putI(FMOV_XF, v(i), reg(a), ftype(a->ty));
      break;
    case ::Op::Add:
      if (fusedSelOp(i))
        break;
      if (folded[a->id] == F_COND || folded[b->id] == F_COND)
        condOp(i, folded[a->id] == F_COND ? b : a, folded[a->id] == F_COND ? a : b);
      else if ((a->op == ::Op::Slot && isC(b)) || (b->op == ::Op::Slot && isC(a))) {
        Inst *s = a->op == ::Op::Slot ? a : b, *c = s == a ? b : a;
        if (c->imm >= -(1LL << 30) && c->imm <= (1LL << 30)) {
          MInst& m = putI(ADDI, v(i), SP, c->imm);
          m.flags = MF_FRAME;
          m.sym = (u32)s->imm;
        } else {
          addSub(i, a, b, false);
        }
      } else
        addSub(i, a, b, false);
      break;
    case ::Op::Sub:
      if (folded[b->id] == F_COND)
        condSub(i, a, b);
      else
        addSub(i, a, b, true);
      break;
    case ::Op::Mul:
    case ::Op::DivS:
    case ::Op::DivU:
    case ::Op::And:
    case ::Op::Or:
    case ::Op::Xor: {
      if (fusedMul(i))
        break;  // in the sum's madd or msub
      if (i->op == ::Op::Mul) {
        i32 ws = wideSign(i);
        if (ws >= 0) {
          putR3(ws ? SMULL : UMULL, v(i), reg(a->args[0]), reg(b->args[0]), XZR);
          break;
        }
      }
      u16 op = i->op == ::Op::Mul ? MUL : i->op == ::Op::DivS ? SDIV
                                      : i->op == ::Op::DivU   ? UDIV
                                      : i->op == ::Op::And    ? AND
                                      : i->op == ::Op::Or     ? ORR
                                                              : EOR;
      // a logical immediate, of the 32-bit form (zero extending) where the
      // low half is read or the value fits it
      if (op == AND || op == ORR || op == EOR) {
        Inst *fhi, *flo;
        u32 fk;
        if (op == ORR && funnelShift(i, fhi, flo, fk)) {
          u32 rhi = reg(fhi), rlo = reg(flo);
          putRI(EXTR, v(i), rhi, rlo, fk);
          break;
        }
        if (Inst* n = fusedNot(i)) {
          Inst* o = n == b ? a : b;
          u16 nop = op == AND ? BIC : op == ORR ? ORN
                                                : EON;
          if (Inst* s = fusedShift(n)) {
            u32 _h1 = reg(o);
            emitShifted(nop, v(i), _h1, s);
            break;
          }
          u32 rn = reg(o), rm = reg(n->args[0]);
          putR(nop, v(i), rn, rm);
          break;
        }
        // x & ((1 << n) - 1) -> x & ~(-1 << n)
        if (op == AND) {
          Inst *mx = nullptr, *mn = nullptr;
          for (u32 k = 0; k < 2; k++) {
            Inst *m = i->args[k], *o = i->args[1 - k];
            if (m->ty != IT_W || realUsers(m) != 1 || (m->id < folded.n && folded[m->id]))
              continue;
            bool sub1 = (m->op == ::Op::Add && isC(m->args[1]) && m->args[1]->imm == -1) ||
                        (m->op == ::Op::Sub && isC(m->args[1]) && m->args[1]->imm == 1);
            if (!sub1)
              continue;
            Inst* sh = m->args[0];
            if (sh->op == ::Op::Shl && sh->ty == IT_W && realUsers(sh) == 1 && !(sh->id < folded.n && folded[sh->id]) &&
                isC(sh->args[0]) && sh->args[0]->imm == 1 && !isC(sh->args[1])) {
              mx = o;
              mn = sh->args[1];
              break;
            }
          }
          if (mx) {
            u32 rx = reg(mx), rn = reg(shiftCount(mn)), m1 = newV(), sh = newV();
            li(cb->insts, m1, -1);
            putR(LSLV, sh, m1, rn);
            putR(BIC, v(i), rx, sh);
            break;
          }
        }
        if (Inst* s = fusedShift(i)) {
          Inst* o = s == b ? a : b;
          bool z32 = s->op == ::Op::ShrL && ((u32)s->args[1]->imm & 63u) < 32 && low32(i) && fusedShrZExt(s->args[0]);
          u32 _h2 = reg(o);
          emitShifted(op, v(i), _h2, s, z32);
          break;
        }
        if (isC(a))
          std::swap(a, b);
        i32 e = isC(b) ? logImm((u64)b->imm, false) : -1;
        bool w = e < 0 && isC(b) && (low32(i) || (i->zeroAbove && i->zeroAbove <= 32));
        if (w)
          e = logImm((u64)b->imm, true);
        if (e >= 0) {
          putIA((u16)(ANDI + (op - AND)), v(i), reg(a), e, w);
          break;
        }
      }
      u32 ra = reg(a), rb = reg(b);
      auto _h0 = (i->imm == 32 && (i->op == ::Op::DivS || i->op == ::Op::DivU)) || (i->op == ::Op::Mul && low32(i));
      MInst& m = putR(op, v(i), ra, rb);
      m.aux = _h0;
      sext32(i);
      break;
    }
    case ::Op::MulHU:
    case ::Op::MulHS: {
      u32 ra = reg(a), rb = reg(b);
      putR(i->op == ::Op::MulHS ? SMULH : UMULH, v(i), ra, rb);
      break;
    }
    case ::Op::Shl:
    case ::Op::ShrL:
    case ::Op::ShrA: {
      if (fusedShl(i))
        break;  // in the sum's add (shifted register)
      if (isC(b)) {
        u32 s = (u32)(b->imm & 63);
        if (i->op == ::Op::Shl)
          putI(UBFM, v(i), reg(a), ((64 - s) & 63) | (63 - s) << 8);
        else
          putI(i->op == ::Op::ShrL ? UBFM : SBFM, v(i), reg(a), s | 63 << 8);
      } else {
        static const u16 vsh[] = {LSLV, LSRV, ASRV};
        u32 ra = reg(a), rb = reg(shiftCount(b));
        putR(vsh[(int)i->op - (int)::Op::Shl], v(i), ra, rb);
      }
      break;
    }
    case ::Op::RotL:
    case ::Op::RotR: {
      if (fusedShl(i))
        break;
      // only rotate right exists: a left rotate by s is a right one by -s
      u32 bits = (u32)i->imm, w32 = bits == 32;
      if (isC(b)) {
        u32 s = (u32)b->imm & (bits - 1);
        if (i->op == ::Op::RotL)
          s = (bits - s) & (bits - 1);
        putI(EXTR, v(i), reg(a), s | w32 << 8);
      } else {
        u32 ra = reg(a), rb = reg(shiftCount(b, bits));
        if (i->op == ::Op::RotL) {
          u32 t = newV();
          putR(SUB, t, XZR, rb);
          rb = t;
        }
        putR(w32 ? RORVW : RORV, v(i), ra, rb);
      }
      break;
    }
    // the W forms clear the upper 32 bits; rev16 swaps both halfwords: mask to 16 bits unless the upper one is zero
    case ::Op::Bswap:
      if (i->imm == 16 && ((a->op == ::Op::Load && !a->sign && a->size <= 2) || (regZeroBits(a) >> 16 & 0xffff) == 0xffff)) {
        putI(REV16W, v(i), reg(a), 0);
      } else if (i->imm == 16) {
        u32 t = newV();
        putI(REV16W, t, reg(a), 0);
        putIA(UBFM, v(i), t, 15 << 8, 1);
      } else {
        putI(i->imm == 64 ? REV : REVW, v(i), reg(a), 0);
      }
      break;
    case ::Op::BitRev: {
      u32 bits = (u32)i->imm, ra = reg(a);
      if (bits == 64 || bits == 32) {
        putIA(RBIT, v(i), ra, 0, bits == 32);
      } else {
        u32 t = newV();
        putIA(RBIT, t, ra, 0, 1);
        putIA(UBFM, v(i), t, (32 - bits) | 31 << 8, 1);
      }
      break;
    }
    // n 32 or 64, narrower counts are expand.cc's
    case ::Op::Clz: putIA(CLZ, v(i), reg(a), 0, i->imm == 32); break;
    case ::Op::Ctz: {
      u32 t = newV(), w32 = i->imm == 32;
      putIA(RBIT, t, reg(a), 0, w32);
      putIA(CLZ, v(i), t, 0, w32);
      break;
    }
    // a 32-bit fmov clears the upper half; FEAT_CSSC cnt runs in GPRs
    case ::Op::Popcnt: {
      if (cssc) {
        putIA(CNT, v(i), reg(a), 0, i->imm == 32);
        break;
      }
      u32 vt = newV(RC_FP), vc = newV(RC_FP), vs = newV(RC_FP);
      putI(FMOV_FX, vt, reg(a), i->imm == 64);
      putI(VCNT, vc, vt, 0);
      putI(VADDV, vs, vc, 0);
      putI(VUMOV, v(i), vs, 1);
      break;
    }
    case ::Op::Clmul:
    case ::Op::ClmulH: {
      u32 bits = (u32)i->imm, ra = reg(a), rb = reg(b);
      u32 va = newV(RC_FP), vb = newV(RC_FP), vp = newV(RC_VEC);
      u32 ft = bits == 64 ? 1 : 0;
      putI(FMOV_FX, va, ra, ft);
      putI(FMOV_FX, vb, rb, ft);
      putR(VPMULL, vp, va, vb);
      if (i->op == ::Op::Clmul) {
        putI(FMOV_XF, v(i), vp, ft);
      } else if (bits == 64) {
        putIA(VUMOV, v(i), vp, 24, 1);
      } else {
        // umov wd, vp.s[1] (bits 63:32 of the 64-bit product, zero-extended)
        putI(VUMOV, v(i), vp, 12);
      }
      break;
    }
    case ::Op::Crc32: {
      MInst& m = putR(CRC32, v(i), reg(a), reg(b));
      m.aux = (i->size == 8 ? 3u : i->size == 4 ? 2u
                               : i->size == 2   ? 1u
                                                : 0u) |
              (i->aux ? 4u : 0u);
      break;
    }
    case ::Op::Neg:
      if (fusedSelOp(i))
        break;
      if (Inst* m = fusedProduct(i)) {
        u32 rn = reg(m->args[0]), rm = reg(m->args[1]);
        auto _h0 = low32(i);
        MInst& x = putR(MSUB, v(i), rn, rm);
        x.nu = 3;
        x.aux = _h0;
        x.r[3] = XZR;
        break;
      }
      if (Inst* s = fusedShift(i)) {
        u32 sh = s->op == ::Op::Shl ? 0u : s->op == ::Op::ShrL ? 1u
                                                               : 2u;
        putRI(SUB, v(i), XZR, reg(s->args[0]), (s->args[1]->imm & 63) | sh << 8);
        break;
      }
      if (folded[a->id] == F_COND)
        condOp(i, nullptr, a);
      else
        putR(SUB, v(i), XZR, reg(a));
      break;
    case ::Op::Abs: {
      if (cssc) {
        putI(ABS, v(i), reg(a), 0);
        break;
      }
      u32 ra = regN(a);
      MInst& c = putP(CMPI);
      c.nu = 1;
      c.r[0] = ra;
      putRI(CSNEG, v(i), ra, ra, GE);
      break;
    }
    case ::Op::SMin:
    case ::Op::SMax:
    case ::Op::UMin:
    case ::Op::UMax: {
      bool w = minMax32(i);
      Inst* x0 = w && !isC(a) ? a->args[0] : a;
      Inst* x1 = w && !isC(b) ? b->args[0] : b;
      emitMinMax(v(i), x0, x1, (u32)i->op - (u32)::Op::SMin, w);
      break;
    }
    case ::Op::Not:
      if (!fusedNotOf(i) && !fusedSelOp(i)) {
        if (Inst* s = fusedShift(i))
          emitShifted(ORN, v(i), XZR, s);
        else
          putR(ORN, v(i), XZR, reg(a));
      }
      break;
    case ::Op::Eq:
    case ::Op::Ne:
    case ::Op::LtS:
    case ::Op::LeS:
    case ::Op::LtU:
    case ::Op::LeU:
      if (!folded[i->id]) {
        u8 cc = cmp(i);
        flagsSet(i, cc);
        MInst& m = putP(CSET);
        m.nd = 1;
        m.r[0] = v(i);
        m.imm = cc;
      }
      break;
    // csel d, x, y on the condition's compare, or on the value against 0
    case ::Op::Select: {
      if (isFloatTy(i->ty)) {
        u32 rx = reg(b), ry = reg(i->args[2]);
        u8 cc = NE;
        if (!flagsHold(a, cc)) {
          if (folded[a->id] == F_AND) {
            testAnd(a, false);
          } else if (folded[a->id]) {
            cc = cmp(a);
          } else {
            auto _h0 = regN(a);
            MInst& m = putP(CMPI);
            m.nu = 1;
            m.r[0] = _h0;
          }
          flagsSet(a, cc);
        }
        putRI(FCSEL, v(i), rx, ry, (i->ty == IT_F64) | (u32)cc << 4);
        break;
      }
      // a mask of the condition: csetm (csinv of xzr), or csinc/csneg/csinv
      Inst* y = i->args[2];
      if (cssc && a->imm == 32 && low32(i) && a->op >= ::Op::LtS && a->op <= ::Op::LeU) {
        bool sg = a->op == ::Op::LtS || a->op == ::Op::LeS;
        if (sg && isK0(a->args[1]) && y == a->args[0] && b->op == ::Op::Neg && b->args[0] == a->args[0]) {
          putIA(ABS, v(i), reg(a->args[0]), 0, 1);
          break;
        }
        if (sg && isK0(a->args[0]) && b == a->args[1] && y->op == ::Op::Neg && y->args[0] == a->args[1]) {
          putIA(ABS, v(i), reg(a->args[1]), 0, 1);
          break;
        }
        if (b == a->args[0] && y == a->args[1]) {
          emitMinMax(v(i), b, y, sg ? 0u : 2u, true);
          break;
        }
        if (b == a->args[1] && y == a->args[0]) {
          emitMinMax(v(i), b, y, sg ? 1u : 3u, true);
          break;
        }
      }
      u64 low = i->lowBits && i->lowBits < 64 ? (1ull << i->lowBits) - 1 : ~0ull;
      auto all = [&](Inst* k) { return isC(k) && ((u64)k->imm & low) == low; };
      u16 op = CSEL;
      u32 rx = 0, ry = 0;
      bool inv = false;
      Inst *finst = nullptr, *src = nullptr, *other = nullptr;
      if (u16 fop = selFolded(i, finst, src, other, inv)) {
        op = fop;
        rx = isK0(other) ? XZR : u32(reg(other));
        ry = isK0(src) ? XZR : u32(reg(src));
      } else if (all(b)) {
        op = CSINV;
        rx = isK0(y) ? XZR : u32(reg(y));
        ry = XZR;
        inv = true;
      } else if (all(y)) {
        op = CSINV;
        rx = isK0(b) ? XZR : u32(reg(b));
        ry = XZR;
      } else if (isC(b) && b->imm == 1) {
        op = CSINC;
        rx = isK0(y) ? XZR : u32(reg(y));
        ry = XZR;
        inv = true;
      } else if (isC(y) && y->imm == 1) {
        op = CSINC;
        rx = isK0(b) ? XZR : u32(reg(b));
        ry = XZR;
      } else {
        rx = isK0(b) ? XZR : u32(reg(b));
        ry = isK0(y) ? XZR : u32(reg(y));
      }
      u8 cc = NE;
      // the flags of an earlier select's or cset's compare of a serve again
      if (!flagsHold(a, cc)) {
        if (folded[a->id] == F_AND) {
          testAnd(a, false);
        } else if (folded[a->id]) {
          cc = cmp(a);
        } else {
          auto _h0 = regN(a);
          MInst& m = putP(CMPI);
          m.nu = 1;
          m.r[0] = _h0;
        }
        flagsSet(a, cc);
      }
      putRI(op, v(i), rx, ry, inv ? cc ^ 1 : cc);
      break;
    }
    case ::Op::SExt:
      if (!fusedMinMaxExt(i))
        putI(SBFM, v(i), reg(a), (i->imm - 1) << 8);
      break;
    case ::Op::ZExt:
      if (!fusedShrZExt(i) && !fusedMinMaxExt(i))
        putI(UBFM, v(i), reg(a), (i->imm - 1) << 8);
      break;
    case ::Op::Load: load(i); break;
    case ::Op::LoadTrap: {
      if (isVecTy(i->ty)) {
        MInst m = mI(LDRQ, v(i), 0, 0);
        addrMode(i->args[0], m, 1, 16);
        m.flags |= MF_TRAP | MF_VOL;
        m.coff = (i32)i->tgt[0]->id;
        put(m);
      } else {
        stdLoad(i);
        MInst& m = cb->insts.back();
        m.flags |= MF_TRAP | MF_VOL;
        m.coff = (i32)i->tgt[0]->id;
      }
      break;
    }
    case ::Op::Store: store(i); break;
    case ::Op::StoreTrap: {
      if (isVecTy(i->args[1]->ty)) {
        MInst m = mS(STRQ, 0, reg(i->args[1]), 0);
        addrMode(i->args[0], m, 0, 16);
        m.flags |= MF_TRAP | MF_VOL;
        m.coff = (i32)i->tgt[0]->id;
        put(m);
      } else {
        stdStore(i);
        MInst& m = cb->insts.back();
        m.flags |= MF_TRAP | MF_VOL;
        m.coff = (i32)i->tgt[0]->id;
      }
      break;
    }
    case ::Op::MemCopy: {
      u32 rd = reg(i->args[0]), rs = reg(i->args[1]), rn = reg(i->args[2]);
      putI(P_MV, X0 + 9, rd);
      putI(P_MV, X0 + 10, rs);
      putI(P_MV, X0 + 11, rn);
      putP(MOPSCOPY);
      break;
    }
    case ::Op::MemSet: {
      u32 rd = reg(i->args[0]), rv = reg(i->args[1]), rn = reg(i->args[2]);
      putI(P_MV, X0 + 9, rd);
      putI(P_MV, X0 + 10, rv);
      putI(P_MV, X0 + 11, rn);
      putP(MOPSSET);
      break;
    }
    case ::Op::Prefetch: {
      MInst m = mS(PRFM, 0, 0, 0);
      m.nu = 1;
      addrMode(a, m, 0, 8);
      m.aux = i->imm ? 16 : 0;
      put(m);
      break;
    }
    case ::Op::Call:
    case ::Op::CallInd: call(i); break;
    case ::Op::Syscall: syscall(i); break;
    case ::Op::Br: {
      putBr(P_J, i->tgt[0]->id);
      break;
    }
    case ::Op::PatchJmp: {
      MInst& j = putBr(P_J, i->tgt[0]->id);
      j.flags |= MF_PATCH;
      j.coff = (i32)i->aux;
      break;
    }
    case ::Op::CondBr: branch(i); break;
    // the table holds the targets' offsets from its start, in code at a fixed address the targets
    case ::Op::JumpTable:
      stdJumpTable(i, {ADRB, absTables ? (u16)LDRW : (u16)LDRSW, ADD, BRR, 0, 0, 0, (u8)(absTables ? JT_IDX | JT_ABS : JT_IDX)});
      break;
    case ::Op::Ret: {
      if (!i->args.n || !f.abi.rets[0].fp || i->args[0]->ty != IT_W) {
        stdRet(i, P_RET);
        break;
      }
      Vec<u32> vals;
      for (Inst* x : i->args)
        vals.push(reg(x));
      u32 aux = 0;
      for (u32 k = 0; k < vals.n; k++) {
        abiMoveArg(f.abi.rets[k], vals[k], IT_W, false);
        aux |= abiRetBit(f.abi.rets[k]);
      }
      putP(P_RET).aux = aux;
      break;
    }
    default: fatal("internal: unexpected '%s' for this target", opName(i->op));
    }
  }

  void entry() override {
    curCallJit = mf.jitCC;
    stdEntry(P_ENTRY);
  }
};

}  // namespace

void ARM::isel(IRModule& m, IRFunc& f, MFunc& mf) {
  // vectors and floats share the v/z registers: vectors from v16/z16 up,
  // then v0-v7 and v8-v15 (not across calls, RegInfo::vecClobbered), floats
  // from v7 down
  bool vec = false;
  for (Block* b : f.blocks)
    for (Inst* i : b->insts)
      vec |= isVecTy(i->ty);
  if (vec) {
    for (u32 r = 0; r < 30; r++)
      mf.order[RC_VEC].push(V0 + (r + 16) % 30);
    for (u32 r = 8; r-- > 0;)
      mf.order[RC_FP].push(V0 + r);
    for (u32 r = 30; r-- > 16;)
      mf.order[RC_FP].push(V0 + r);
    for (u32 r = 8; r < 16; r++)
      mf.order[RC_FP].push(V0 + r);
  }
  if (f.hasAlloca)
    reserveRegs(mf, RC_INT, X29);
  Sel s(m, f, mf, ext, fixedLow);
  s.tgt = this;
  if (vec) {
    if (ext & EXT_SVE)
      s.analyzeSve();
    else
      s.analyzeNeon();
  }
  s.run();
}

}  // namespace arm
