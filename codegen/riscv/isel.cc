// rivr - RISC-V instruction selection, RV64 and RV32
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "riscv.h"
#include "codegen/isel.h"

namespace riscv {

RIVR_NOINLINE static void liSeq(Vec<MInst>& out, u32 rd, i64 v, bool zbs, bool zba, bool w64 = true) {
  if (fits12(v)) {
    pushI(out, ADDI, rd, ZERO, v);
    return;
  }
  // Zbs: a single bit neither lui nor addi gives
  if (zbs && isPow2((u64)v) && ((u64)v > INT32_MAX || v == 2048)) {
    pushI(out, BSETI, rd, ZERO, log2u((u64)v));
    return;
  }
  if (v >= INT32_MIN && v <= INT32_MAX) {
    i64 hi = (v + 0x800) >> 12, lo = v - hi * 4096;
    pushU(out, LUI, rd, hi & 0xfffff);
    if (lo)
      pushI(out, w64 ? ADDIW : ADDI, rd, rd, lo);
    return;
  }
  // Zba: unsigned 32-bit constant in [0x80000000, 0xffffffff] via lui [+ addiw] + zext.w
  if (zba && (u64)v >= 0x80000000ull && (u64)v <= 0xffffffffull) {
    liSeq(out, rd, (i64)(i32)v, zbs, false);
    pushR(out, ADDUW, rd, rd, ZERO);
    return;
  }
  // upper bits recursively, then shift and add the low 12 bits
  i64 lo = (i64)((u64)v << 52) >> 52;
  i64 hi = (i64)((u64)v - (u64)lo) >> 12;
  u32 sh = 12;
  while (!(hi & 1)) {
    hi >>= 1;
    sh++;
  }
  liSeq(out, rd, hi, zbs, zba);
  pushI(out, SLLI, rd, rd, sh);
  if (lo)
    pushI(out, ADDI, rd, rd, lo);
}

void li(Vec<MInst>& out, u32 rd, i64 v, u32 exts, bool w64) {
  bool zbs = exts & EXT_ZBS, zba = exts & EXT_ZBA;
  if (!w64) {
    liSeq(out, rd, (i32)v, zbs, false, false);
    return;
  }
  u32 from = out.n;
  liSeq(out, rd, v, zbs, zba);
  // Zbs: a 32-bit value (lui, addiw) with the bits
  // above bit 30 set by bseti or cleared by bclri, where that is shorter
  for (u32 clr = 0; zbs && clr < 2 && out.n - from > 2; clr++) {
    u64 lo = clr ? (u64)v | 0xffffffff80000000ull : (u64)v & 0x7fffffff, hi = (u64)v ^ lo;
    Vec<MInst> t;
    if (lo)
      liSeq(t, rd, (i64)lo, zbs, zba);
    if (t.n + __builtin_popcountll(hi) >= out.n - from)
      continue;
    for (; hi; hi &= hi - 1)
      pushI(t, clr ? BCLRI : BSETI, rd, t.n ? rd : ZERO, __builtin_ctzll(hi));
    out.resize(from);
    for (const MInst& m : t)
      out.push(m);
  }
}

// vv forms; a splat operand takes the vx forms of vxForms
static const VecForm vecForms[] = {
    {::Op::Add, VL_INT, VS_BIN, VADD_VV},
    {::Op::UAddSat, VL_INT, VS_BIN, VSADDU_VV},
    {::Op::SMin, VL_INT, VS_BIN, VMIN_VV},
    {::Op::SMax, VL_INT, VS_BIN, VMAX_VV},
    {::Op::UMin, VL_INT, VS_BIN, VMINU_VV},
    {::Op::UMax, VL_INT, VS_BIN, VMAXU_VV},
    {::Op::Sub, VL_INT, VS_BIN, VSUB_VV},
    {::Op::And, VL_INT | VL_FLOAT | VL_F16, VS_BIN, VAND_VV},
    {::Op::Or, VL_INT | VL_FLOAT | VL_F16, VS_BIN, VOR_VV},
    {::Op::Xor, VL_INT | VL_FLOAT | VL_F16, VS_BIN, VXOR_VV},
    {::Op::Mul, VL_INT, VS_BIN, VMUL_VV},
    {::Op::MulHU, VL_INT, VS_BIN, VMULHU_VV},
    {::Op::MulHS, VL_INT, VS_BIN, VMULH_VV},
    {::Op::MulHRS, VL_16, VS_BIN, VSMUL_VV},
    {::Op::UAvg, VL_8 | VL_16, VS_BIN, VAADDU_VV},
    {::Op::Clmul, VL_64, VS_BIN, VCLMUL_VV},
    {::Op::ClmulH, VL_64, VS_BIN, VCLMULH_VV},
    {::Op::Not, VL_INT | VL_FLOAT | VL_F16, VS_IMM, VXOR_VI, -1},
    {::Op::Neg, VL_INT, VS_IMM, VRSUB_VI, 0},
    {::Op::Shl, VL_INT, VS_SHIFT, VSLL_VI},
    {::Op::ShrL, VL_INT, VS_SHIFT, VSRL_VI},
    {::Op::ShrA, VL_INT, VS_SHIFT, VSRA_VI},
    {::Op::RotL, VL_INT, VS_ROTR, VROR_VI},
    {::Op::RotR, VL_INT, VS_ROTR, VROR_VI},
    {::Op::Bswap, VL_16 | VL_32 | VL_64, VS_UN, VREV8_V},
    {::Op::BitRev, VL_8, VS_UN, VBREV8_V},
    {::Op::BitRev, VL_16 | VL_32 | VL_64, VS_UN, VBREV_V},
    {::Op::Clz, VL_INT, VS_UN, VCLZ_V},
    {::Op::Ctz, VL_INT, VS_UN, VCTZ_V},
    {::Op::Popcnt, VL_INT, VS_UN, VCPOP_V},
    {::Op::FAdd, VL_FLOAT | VL_F16, VS_BIN, VFADD_VV},
    {::Op::FSub, VL_FLOAT | VL_F16, VS_BIN, VFSUB_VV},
    {::Op::FMul, VL_FLOAT | VL_F16, VS_BIN, VFMUL_VV},
    {::Op::FDiv, VL_FLOAT | VL_F16, VS_BIN, VFDIV_VV},
    {::Op::FMin, VL_FLOAT | VL_F16, VS_BIN, VFMIN_VV},
    {::Op::FMax, VL_FLOAT | VL_F16, VS_BIN, VFMAX_VV},
    {::Op::FNeg, VL_FLOAT | VL_F16, VS_SELF, VFSGNJN_VV},
    {::Op::FAbs, VL_FLOAT | VL_F16, VS_SELF, VFSGNJX_VV},
    {::Op::FSqrt, VL_FLOAT | VL_F16, VS_UN, VFSQRT_V},
};
// with the scalar of a splat right operand, and of a left one (commutative or reversed)
struct VxForm {
  ::Op op;
  u16 vx, rvx, vi;
  bool commut, fl;
};
static const VxForm vxForms[] = {
    {::Op::Add, VADD_VX, 0, VADD_VI, true, false},
    {::Op::UAddSat, VSADDU_VX, 0, VSADDU_VI, true, false},
    {::Op::SMin, VMIN_VX, 0, 0, true, false},
    {::Op::SMax, VMAX_VX, 0, 0, true, false},
    {::Op::UMin, VMINU_VX, 0, 0, true, false},
    {::Op::UMax, VMAXU_VX, 0, 0, true, false},
    {::Op::Sub, VSUB_VX, VRSUB_VX, 0, false, false},
    {::Op::And, VAND_VX, 0, VAND_VI, true, false},
    {::Op::Or, VOR_VX, 0, VOR_VI, true, false},
    {::Op::Xor, VXOR_VX, 0, VXOR_VI, true, false},
    {::Op::Mul, VMUL_VX, 0, 0, true, false},
    {::Op::MulHU, VMULHU_VX, 0, 0, true, false},
    {::Op::MulHS, VMULH_VX, 0, 0, true, false},
    {::Op::MulHRS, VSMUL_VX, 0, 0, true, false},
    {::Op::UAvg, VAADDU_VX, 0, 0, true, false},
    {::Op::Clmul, VCLMUL_VX, 0, 0, true, false},
    {::Op::ClmulH, VCLMULH_VX, 0, 0, true, false},
    {::Op::Shl, VSLL_VX, 0, 0, false, false},
    {::Op::ShrL, VSRL_VX, 0, 0, false, false},
    {::Op::ShrA, VSRA_VX, 0, 0, false, false},
    {::Op::FAdd, VFADD_VF, 0, 0, true, true},
    {::Op::FSub, VFSUB_VF, VFRSUB_VF, 0, false, true},
    {::Op::FMul, VFMUL_VF, 0, 0, true, true},
    {::Op::FDiv, VFDIV_VF, VFRDIV_VF, 0, false, true},
    {::Op::FMin, VFMIN_VF, 0, 0, true, true},
    {::Op::FMax, VFMAX_VF, 0, 0, true, true},
};

static bool vecNotFused(Inst* n, u32 exts) {
  if (!(exts & EXT_ZVBB) || n->op != ::Op::Not || !isVecTy(n->ty) || irRealUsers(n) != 1)
    return false;
  Inst* u = irSoleUser(n);
  if (!u || u->op != ::Op::And || u->bb != n->bb)
    return false;
  return u->args[1] == n || u->args[0]->op != ::Op::Not;
}

RIVR_NOINLINE static bool splatFolded(Inst* s) {
  auto isSplat = [](Inst* x) { return x->op == ::Op::VSplat; };
  bool sfl = isFloatTy(s->args[0]->ty);
  for (Inst* u : s->users) {
    if (u->op == ::Op::DbgValue)
      continue;
    // one scalar operand: a user reading the splat twice needs its register
    u32 reads = 0;
    for (Inst* a : u->args)
      reads += a == s;
    if (reads > 1)
      return false;
    bool ok = false;
    for (const VxForm& x : vxForms) {
      if (x.op != u->op || x.fl != sfl)
        continue;
      if (u->args[1] == s || (u->args[0] == s && !isSplat(u->args[1]) && (x.commut || x.rvx)))
        ok = true;
      break;
    }
    if (!ok && u->op == ::Op::FMA && isVecTy(u->ty) && sfl)
      ok = u->args[2] != s && (u->args[0] == s || (u->args[1] == s && !isSplat(u->args[0])));
    if (!ok && isVecTy(u->ty) && sfl && (u->op == ::Op::FEq || u->op == ::Op::FNe || u->op == ::Op::FLt || u->op == ::Op::FLe))
      ok = u->args[1] == s || (u->args[0] == s && !isSplat(u->args[1]));
    if (!ok && isVecTy(u->ty) && !isVecFloat(u->ty) && !sfl) {
      if (u->op == ::Op::Eq) {
        ok = u->args[1] == s || (u->args[0] == s && !isSplat(u->args[1]));
      } else if (u->op == ::Op::LtS || u->op == ::Op::LtU) {
        if (u->args[0] == s && !isSplat(u->args[1])) {
          ok = true;
        } else if (u->args[1] == s) {
          // stopMask without Not only folds args[0] (VMSLE_VX), not args[1]
          bool allNot = true, fused = true;
          for (Inst* uu : u->users) {
            if (uu->op == ::Op::DbgValue)
              continue;
            if (uu->op != ::Op::Not)
              allNot = false;
            if (uu->op != ::Op::VAll && uu->op != ::Op::VFirst) {
              if (uu->op != ::Op::Not)
                fused = false;
              else
                for (Inst* nu : uu->users)
                  if (nu->op != ::Op::DbgValue && nu->op != ::Op::VAll && nu->op != ::Op::VFirst)
                    fused = false;
            }
          }
          ok = !fused || allNot;
        }
      }
    }
    if (!ok)
      return false;
  }
  return true;
}

namespace {

static const MemOps memOpTable = {{{LBU, LHU, LWU, LD}, {LB, LH, LW, LD}}, {SB, SH, SW, SD}, {FLH, FLW, FLD}, {FSH, FSW, FSD}};

struct Sel : ISel {
  Sel(IRModule& m, IRFunc& fn, MFunc& out, u32 e, RISCV* t) : ISel(m, fn, out), exts(e), T(t), w64(t->w64), XL(t->w64 ? 64 : 32) {
    memOps = memOpTable;
    if (!w64)
      memOps.ld[0][2] = LW;
    vec = vecForms;
    nvec = rvv() ? countof(vecForms) : 0;
    foldsData = true;
    zeroReg = ZERO;
    spReg = SP;
    slotOp = ADDI;
    laOp = P_LA;
    lafOp = P_LAF;
    tlsOp = P_TLS;
    findLoops();
    hasVec = rvv() && f.nextId && hasVecOps();
    if (hasVec) {
      vmacMul.resize(f.nextId);
      vmulFused.resize(f.nextId);
      vwidenMul.resize(f.nextId);
      vwidenAdd.resize(f.nextId);
      vwidenShl.resize(f.nextId);
      vloadNarrow.resize(f.nextId);
      vnarrowNot.resize(f.nextId);
      slpLanes.resize(f.nextId);
      auto narrowLoad = [](Inst* x, u32 halfBytes) {
        return x->op == ::Op::VLoad && !isVecFloat(x->ty) && x->imm < 2 && x->size == halfBytes &&
               laneBytes(x->ty) == halfBytes * 2;
      };
      auto narrowNot = [&](Inst* x, u32 hb) -> Inst* {
        if (x->op != ::Op::Xor || !isVecTy(x->ty) || isVecFloat(x->ty) || laneBytes(x->ty) != hb * 2)
          return nullptr;
        u64 mask = (1ull << (8 * hb)) - 1;
        for (u32 k = 0; k < 2; k++) {
          Inst *ld = x->args[k], *sp = x->args[1 - k];
          if (narrowLoad(ld, hb) && !ld->sign && splat(sp) && isC(sp->args[0]) && (u64)sp->args[0]->imm == mask)
            return ld;
        }
        return nullptr;
      };
      auto fitsNarrow = [](Inst* x, u32 halfBytes, bool sgn) {
        if (!splat(x) || !isC(x->args[0]))
          return false;
        i64 c = x->args[0]->imm;
        u32 bits = halfBytes * 8;
        if (sgn)
          return c >= -(1ll << (bits - 1)) && c < (1ll << (bits - 1));
        return c >= 0 && (u64)c < (1ull << bits);
      };
      auto canWidenPair = [&](Inst* mul, Block* useBB) -> u8 {
        if (xthead() || mul->op != ::Op::Mul || !isVecTy(mul->ty) || isVecFloat(mul->ty))
          return 0;
        u32 lb = laneBytes(mul->ty);
        if (lb < 2)
          return 0;
        u32 hb = lb / 2;
        Inst *ma = mul->args[0], *mb = mul->args[1];
        auto narrowOp = [&](Inst* x, Inst*& ld, bool& sgn) {
          if (narrowLoad(x, hb) && x->bb == useBB) {
            ld = x;
            sgn = x->sign;
            return true;
          }
          if (Inst* l = narrowNot(x, hb)) {
            if (x->bb == useBB && l->bb == useBB && realUsers(x) == 1) {
              ld = l;
              sgn = false;
              return true;
            }
          }
          return false;
        };
        Inst *lda = nullptr, *ldb = nullptr;
        bool sa = false, sb = false;
        bool la = narrowOp(ma, lda, sa), lb_ = narrowOp(mb, ldb, sb);
        if (!la && !lb_)
          return 0;
        if (la && lb_)
          return sa == sb ? (u8)(sa ? 2 : 1) : 0;
        Inst* ot = la ? mb : ma;
        bool s = la ? sa : sb;
        return fitsNarrow(ot, hb, s) ? (u8)(s ? 2 : 1) : 0;
      };
      Vec<Inst*> mulCands;
      for (Block* b : f.blocks) {
        for (Inst* i : b->insts) {
          if (i->dead || !isVecTy(i->ty) || isVecFloat(i->ty))
            continue;
          if (i->op == ::Op::Add) {
            Inst *a = i->args[0], *b0 = i->args[1];
            auto okMul = [&](Inst* mul, Inst* acc) {
              return mul->op == ::Op::Mul && mul->bb == b && realUsers(mul) == 1 && !vmulFused[mul->id] && !splat(acc);
            };
            Inst* mul = okMul(b0, a) ? b0 : okMul(a, b0) ? a
                                                         : nullptr;
            if (mul) {
              vmacMul[i->id] = mul;
              vmulFused[mul->id] = 1;
              if (u8 w = canWidenPair(mul, b)) {
                vwidenMul[mul->id] = w;
                mulCands.push(mul);
              }
            }
          } else if (i->op == ::Op::Sub) {
            Inst *acc = i->args[0], *mul = i->args[1];
            if (mul->op == ::Op::Mul && mul->bb == b && realUsers(mul) == 1 && !vmulFused[mul->id] && !splat(acc)) {
              vmacMul[i->id] = mul;
              vmulFused[mul->id] = 1;
            }
          }
        }
      }
      for (Block* b : f.blocks) {
        for (Inst* i : b->insts) {
          if (i->dead || i->op != ::Op::Mul || vmulFused[i->id])
            continue;
          if (u8 w = canWidenPair(i, b)) {
            vwidenMul[i->id] = w;
            mulCands.push(i);
          }
        }
      }
      auto okLoad = [&](Inst* x, u32 hb, Block* useBB) {
        Inst* ld = narrowLoad(x, hb) ? x : narrowNot(x, hb);
        if (!ld)
          return true;
        for (Inst* u : ld->users) {
          if (u->dead || u->op == ::Op::DbgValue)
            continue;
          if (u->bb != useBB)
            return false;
          if (vwidenMul[u->id])
            continue;
          if (narrowNot(u, hb) == ld && realUsers(u) == 1) {
            Inst* nu = realUser(u);
            if (nu && nu->bb == useBB && vwidenMul[nu->id])
              continue;
          }
          return false;
        }
        return true;
      };
      for (bool ch = true; ch;) {
        ch = false;
        for (Inst* i : mulCands) {
          if (!vwidenMul[i->id])
            continue;
          u32 hb = laneBytes(i->ty) / 2;
          if (!okLoad(i->args[0], hb, i->bb) || !okLoad(i->args[1], hb, i->bb)) {
            vwidenMul[i->id] = 0;
            ch = true;
          }
        }
      }
      for (Inst* i : mulCands) {
        if (!vwidenMul[i->id])
          continue;
        u32 hb = laneBytes(i->ty) / 2;
        for (u32 k = 0; k < 2; k++) {
          Inst* a = i->args[k];
          if (narrowLoad(a, hb))
            vloadNarrow[a->id] = 1;
          else if (Inst* ld = narrowNot(a, hb)) {
            vnarrowNot[a->id] = 1;
            vloadNarrow[ld->id] = 1;
          }
        }
      }
      // RVV 1.0 widening add/sub: 1/2 (.vv, both narrow), 3/4 (.wv, args[1] narrow), 5/6 (.wv, args[0] narrow)
      if (!xthead()) {
        Vec<Inst*> cands;
        for (Block* b : f.blocks) {
          for (Inst* i : b->insts) {
            if (i->dead || (i->op != ::Op::Add && i->op != ::Op::Sub) || vmacMul[i->id] ||
                !isVecTy(i->ty) || isVecFloat(i->ty) || laneBytes(i->ty) < 2)
              continue;
            u32 hb = laneBytes(i->ty) / 2;
            Inst *la = i->args[0], *lb = i->args[1];
            bool na = narrowLoad(la, hb) && la->bb == b && !vloadNarrow[la->id];
            bool nb = narrowLoad(lb, hb) && lb->bb == b && !vloadNarrow[lb->id];
            if (na && nb) {
              if (la->sign == lb->sign) {
                vwidenAdd[i->id] = la->sign ? 2 : 1;
                cands.push(i);
              }
            } else if (nb && !na && !splat(la)) {
              vwidenAdd[i->id] = lb->sign ? 4 : 3;
              cands.push(i);
            } else if (na && !nb && i->op == ::Op::Add && !splat(lb)) {
              vwidenAdd[i->id] = la->sign ? 6 : 5;
              cands.push(i);
            }
          }
        }
        auto allWiden = [&](Inst* ld) {
          for (Inst* u : ld->users)
            if (u->op != ::Op::DbgValue && (!vwidenAdd[u->id] || u->bb != ld->bb))
              return false;
          return true;
        };
        for (bool ch = true; ch;) {
          ch = false;
          for (Inst* i : cands) {
            u8 k = vwidenAdd[i->id];
            if (!k)
              continue;
            bool ok = k <= 2 ? allWiden(i->args[0]) && allWiden(i->args[1]) : allWiden(i->args[k <= 4 ? 1 : 0]);
            if (!ok) {
              vwidenAdd[i->id] = 0;
              ch = true;
            }
          }
        }
        for (Inst* i : cands) {
          u8 k = vwidenAdd[i->id];
          if (!k)
            continue;
          if (k <= 2 || k >= 5)
            vloadNarrow[i->args[0]->id] = 1;
          if (k <= 4)
            vloadNarrow[i->args[1]->id] = 1;
        }
      }
      // Zvbb widening shift left (vwsll.vi/vx/vv) from narrow unsigned loads
      if (!xthead() && (exts & EXT_ZVBB)) {
        auto shlMaskLoad = [&](Inst* x, u32 hb) -> Inst* {
          if (x->op != ::Op::And || !isVecTy(x->ty) || isVecFloat(x->ty) || laneBytes(x->ty) != hb * 2 ||
              realUsers(x) != 1)
            return nullptr;
          u64 mask = 16u * hb - 1;
          for (u32 k = 0; k < 2; k++) {
            Inst *ld = x->args[k], *sp = x->args[1 - k];
            if (narrowLoad(ld, hb) && ld->bb == x->bb && splat(sp) && isC(sp->args[0]) &&
                ((u64)sp->args[0]->imm & mask) == mask)
              return ld;
          }
          return nullptr;
        };
        Vec<Inst*> scands;
        for (Block* b : f.blocks) {
          for (Inst* i : b->insts) {
            if (i->dead || i->op != ::Op::Shl || !isVecTy(i->ty) || isVecFloat(i->ty) || laneBytes(i->ty) < 2)
              continue;
            u32 hb = laneBytes(i->ty) / 2;
            Inst *la = i->args[0], *lb = i->args[1];
            if (!narrowLoad(la, hb) || la->sign || la->bb != b || vloadNarrow[la->id])
              continue;
            if (isC(lb) || (splat(lb) && !isFloatTy(lb->args[0]->ty))) {
              vwidenShl[i->id] = 1;
              scands.push(i);
            } else if (narrowLoad(lb, hb) && lb->bb == b && !vloadNarrow[lb->id]) {
              vwidenShl[i->id] = 2;
              scands.push(i);
            } else if (Inst* mld = shlMaskLoad(lb, hb)) {
              if (lb->bb == b && !vloadNarrow[mld->id]) {
                vwidenShl[i->id] = 3;
                scands.push(i);
              }
            }
          }
        }
        auto allWidenShl = [&](Inst* ld, u32 hb) {
          for (Inst* u : ld->users) {
            if (u->dead || u->op == ::Op::DbgValue)
              continue;
            if (u->bb != ld->bb)
              return false;
            if (vwidenShl[u->id])
              continue;
            if (shlMaskLoad(u, hb) == ld) {
              Inst* su = realUser(u);
              if (su && su->bb == ld->bb && vwidenShl[su->id] == 3)
                continue;
            }
            return false;
          }
          return true;
        };
        for (bool ch = true; ch;) {
          ch = false;
          for (Inst* i : scands) {
            u8 k = vwidenShl[i->id];
            if (!k)
              continue;
            u32 hb = laneBytes(i->ty) / 2;
            Inst* lb = k == 3 ? shlMaskLoad(i->args[1], hb) : i->args[1];
            bool ok = allWidenShl(i->args[0], hb) && (k == 1 || allWidenShl(lb, hb));
            if (!ok) {
              vwidenShl[i->id] = 0;
              ch = true;
            }
          }
        }
        for (Inst* i : scands) {
          u8 k = vwidenShl[i->id];
          if (!k)
            continue;
          vloadNarrow[i->args[0]->id] = 1;
          if (k == 2)
            vloadNarrow[i->args[1]->id] = 1;
          else if (k == 3) {
            Inst* mld = shlMaskLoad(i->args[1], laneBytes(i->ty) / 2);
            vloadNarrow[mld->id] = 1;
            vmulFused[i->args[1]->id] = 1;
          }
        }
      }
    }
    // RV32D + Zfa: fold single-block f64 <-> (u32, u32) bitcast slots to fmv.x.w / fmvh.x.d / fmvp.d.x
    if (!w64 && (exts & EXT_D) && (exts & EXT_ZFA) && f.slots.n)
      analyzeZfaSlots();
  }

  struct ZfaMove {
    u8 kind = 0;  // 1: fmv.x.w, 2: fmvh.x.d, 3: fmvp.d.x
    Inst *a = nullptr, *b = nullptr;
  };
  struct OrcInfo {
    u8 kind = 0;  // 1/2: orc(&orc) & mask, 3/4: andn mask, orc(&orc), 5/6: (orc(&orc) + 1) ==/!= 0
    Inst *d1 = nullptr, *d2 = nullptr, *c80 = nullptr;
  };
  struct PackInfo {
    u16 op = 0;
    Inst *lo = nullptr, *hi = nullptr;
  };

  bool hasVec = false;
  Vec<Inst*> vmacMul;
  Vec<u8> vmulFused, vwidenMul, vwidenAdd, vwidenShl, vloadNarrow, vnarrowNot;
  Vec<u32> slpLanes;  // an SLP vector's lane count (0: none, a loop's vl)
  Vec<ZfaMove> zfaMove;
  Vec<u8> zfaFold;
  Vec<u32> zfaDeadSlots;
  Vec<OrcInfo> orcInfo;
  Vec<PackInfo> packInfo;

  RIVR_NOINLINE void analyzeZfaSlots() {
    u32 ns = f.slots.n;
    Vec<Block*> sblk;
    Vec<u8> bad;
    sblk.assign(ns, nullptr);
    bad.assign(ns, 0);
    for (u32 s = 0; s < ns; s++)
      if (f.slots[s].size != 8)
        bad[s] = 1;
    Vec<Vec<Inst*>> sInsts;
    sInsts.resize(ns);
    for (Block* b : f.blocks)
      for (Inst* i : b->insts)
        if (!i->dead && i->op == ::Op::Slot && (u32)i->imm < ns) {
          u32 s = (u32)i->imm;
          if (sblk[s] && sblk[s] != b)
            bad[s] = 1;
          sblk[s] = b;
          sInsts[s].push(i);
        }
    for (u32 s = 0; s < ns; s++) {
      if (bad[s] || !sblk[s])
        continue;
      Block* b = sblk[s];
      Vec<Inst*> add4s;
      Vec<Pair<Inst*, u8>> accs;  // inst, offset (0 or 4)
      bool ok = true;
      for (Inst* si : sInsts[s]) {
        for (Inst* u : si->users) {
          if (u->dead || u->op == ::Op::DbgValue || u->op == ::Op::SlotEnd)
            continue;
          if (u->bb != b) {
            ok = false;
            break;
          }
          if ((u->op == ::Op::Load || u->op == ::Op::Store) && !u->vol && u->args[0] == si &&
              (u->op == ::Op::Load || u->args[1] != si)) {
            accs.push(Pair<Inst*, u8>{u, 0});
          } else if (u->op == ::Op::Add &&
                     ((u->args[0] == si && isC(u->args[1]) && u->args[1]->imm == 4) ||
                      (u->args[1] == si && isC(u->args[0]) && u->args[0]->imm == 4))) {
            add4s.push(u);
            for (Inst* v : u->users) {
              if (v->dead || v->op == ::Op::DbgValue)
                continue;
              if (v->bb != b || (v->op != ::Op::Load && v->op != ::Op::Store) || v->vol || v->args[0] != u ||
                  (v->op == ::Op::Store && v->args[1] == u)) {
                ok = false;
                break;
              }
              accs.push(Pair<Inst*, u8>{v, 4});
            }
          } else {
            ok = false;
          }
          if (!ok)
            break;
        }
        if (!ok)
          break;
      }
      if (!ok || accs.n < 2)
        continue;
      // Order accesses by block position and check Pattern 1 (f64 -> u32/u32) or Pattern 2 (u32/u32 -> f64).
      Vec<Pair<Inst*, u8>> ord;
      for (Inst* i : b->insts)
        for (const auto& p : accs)
          if (p.first == i) {
            ord.push(p);
            break;
          }
      if (ord.n != accs.n)
        continue;
      bool pat1 = ord[0].first->op == ::Op::Store && ord[0].second == 0 && ord[0].first->size == 8 &&
                  ord[0].first->args[1]->ty == IT_F64;
      for (u32 k = 1; pat1 && k < ord.n; k++)
        pat1 = ord[k].first->op == ::Op::Load && ord[k].first->size == 4 && ord[k].first->ty == IT_W;
      Inst *stLo = nullptr, *stHi = nullptr;
      bool pat2 = !pat1 && ord.n >= 3;
      if (pat2) {
        for (u32 k = 0; k < 2; k++) {
          Inst* st = ord[k].first;
          if (st->op != ::Op::Store || st->size != 4 || st->args[1]->ty != IT_W)
            pat2 = false;
          else if (ord[k].second == 0)
            stLo = st;
          else
            stHi = st;
        }
        pat2 &= stLo && stHi;
        for (u32 k = 2; pat2 && k < ord.n; k++)
          pat2 = ord[k].first->op == ::Op::Load && ord[k].second == 0 && ord[k].first->size == 8 &&
                 ord[k].first->ty == IT_F64;
      }
      if (!pat1 && !pat2)
        continue;
      if (!zfaMove.n) {
        zfaMove.resize(f.nextId);
        zfaFold.assign(f.nextId, 0);
      }
      for (Inst* a4 : add4s)
        zfaFold[a4->id] = 1;
      if (pat1) {
        zfaFold[ord[0].first->id] = 1;
        Inst* fv = ord[0].first->args[1];
        for (u32 k = 1; k < ord.n; k++)
          zfaMove[ord[k].first->id] = {(u8)(ord[k].second ? 2 : 1), fv, nullptr};
      } else {
        zfaFold[stLo->id] = zfaFold[stHi->id] = 1;
        for (u32 k = 2; k < ord.n; k++)
          zfaMove[ord[k].first->id] = {3, stLo->args[1], stHi->args[1]};
      }
      zfaDeadSlots.push(s);
    }
  }

  u32 exts;  // Ext bits
  RISCV* T;
  u32 fmaNegs(u8 ty) override { return 3; }
  bool w64;
  u32 XL;  // XLEN
  void li(Vec<MInst>& out, u32 rd, i64 v) const { riscv::li(out, rd, v, exts, w64); }
  bool zba() const { return exts & EXT_ZBA; }
  bool zbb() const { return exts & EXT_ZBB; }
  bool zbkb() const { return exts & EXT_ZBKB; }
  bool zbs() const { return exts & EXT_ZBS; }
  bool zfa() const { return exts & EXT_ZFA; }
  bool thba() const { return exts & EXT_THBA; }
  bool thbb() const { return exts & EXT_THBB; }
  bool xthead() const { return exts & EXT_XTHEADVECTOR; }

  static bool cImm(Inst* i) { return isC(i) && !isFloatTy(i->ty) && fits12(i->imm); }
  bool fp(u32 r) { return isVreg(r) ? mf.vregClass(r) == RC_FP : r >= F0 && r < V0; }
  RIVR_NOINLINE MInst& putMov(VReg d, VReg s) {
    u32 rs = s.get(this), rd = d.get(this);
    return putI(fp(rd) ? (u16)P_FMV : (u16)P_MV, rd, rs);
  }

  // Zfa's fli constants (RISC-V Zfa 1.0, tables 25-26): the entry of bits v, or -1
  RIVR_NOINLINE static i32 fliIndex(u8 ty, i64 v) {
    static const double tab[32] = {-1.0, 0, 0x1p-16, 0x1p-15, 0x1p-8, 0x1p-7, 0.0625, 0.125, 0.25, 0.3125, 0.375,
                                   0.4375, 0.5, 0.625, 0.75, 0.875, 1.0, 1.25, 1.5, 1.75, 2.0, 2.5, 3.0, 4.0, 8.0,
                                   16.0, 128.0, 256.0, 0x1p15, 0x1p16};
    bool d = ty == IT_F64, h = ty == IT_F16;
    if (!d && !h && ty != IT_F32)
      return -1;
    u64 want = d ? (u64)v : h ? (u64)v & 0xffffu
                              : (u64)v & 0xffffffffu;
    for (u32 k = 0; k < countof(tab); k++) {
      u64 b;
      if (h) {
        if (k == 1)
          b = 0x0400u;  // 2^-14, smallest normal f16
        else if (k == 2)
          b = 0x0100u;  // 2^-16, subnormal f16
        else if (k == 3)
          b = 0x0200u;  // 2^-15, subnormal f16
        else if (k == 29 || k == 30)
          b = 0x7c00u;  // +inf
        else if (k == 31)
          b = 0x7e00u;  // canonical NaN
        else {
          float f = (float)tab[k];
          u32 w;
          memcpy(&w, &f, sizeof w);
          b = ((w >> 16) & 0x8000u) | ((((w >> 23) & 0xffu) - 112u) << 10) | ((w >> 13) & 0x3ffu);
        }
      } else if (k == 1)
        b = d ? 0x0010000000000000ull : 0x00800000u;  // the smallest normal
      else if (k == 30)
        b = d ? 0x7ff0000000000000ull : 0x7f800000u;
      else if (k == 31)
        b = d ? 0x7ff8000000000000ull : 0x7fc00000u;  // canonical NaN
      else if (d)
        memcpy(&b, &tab[k], sizeof b);
      else {
        float f = (float)tab[k];
        u32 w;
        memcpy(&w, &f, sizeof w);
        b = w;
      }
      if (b == want)
        return (i32)k;
    }
    return -1;
  }

  // float constants: fli, else fmvp.d.x on RV32D+Zfa when a single half loads in 1 insn,
  // else pool load when li() exceeds 2 insns, else through an integer register
  RIVR_NOINLINE void fconst(u32 d, Inst* c) {
    i32 k = exts & EXT_ZFA ? fliIndex(c->ty, c->imm) : -1;
    if (k >= 0) {
      MInst& m = putP(FLI);
      m.nd = 1;
      m.r[0] = d;
      m.imm = fpFmt(c->ty) | k << 8;
      return;
    }
    bool split = !w64 && c->ty == IT_F64;
    if (split && !c->imm) {
      putI(FCVT_FI, d, ZERO, FMT_D);
      return;
    }
    if (split && zfa()) {
      u32 lo = (u32)c->imm, hi = (u32)((u64)c->imm >> 32);
      if (!lo || !hi) {
        u32 from = cb->insts.n, t = newV();
        li(cb->insts, t, (i32)(lo ? lo : hi));
        if (cb->insts.n - from <= 1) {
          putRI(FMVP_D_X, d, lo ? t : (u32)ZERO, hi ? t : (u32)ZERO, FMT_D);
          return;
        }
        cb->insts.resize(from);
      }
    }
    u32 t = ZERO;
    if (c->imm) {
      u32 from = cb->insts.n;
      t = newV();
      li(cb->insts, t, c->imm);
      if (split || (cb->insts.n - from > 2 && (c->ty == IT_F32 || c->ty == IT_F64))) {
        cb->insts.resize(from);
        bool single = c->ty == IT_F32;
        u64 bits = single ? (u64)(u32)c->imm : (u64)c->imm;
        MInst m = mI(single ? FLW : FLD, d, ZERO, 0);
        m.flags = MF_DATA;
        m.sym = T->poolEntry(M, bits, single ? 4 : 8);
        put(m);
        return;
      }
    }
    putI(FMV_FX, d, t, fpFmt(c->ty));
  }

  void selImm(u32 d, i64 v) override { li(cb->insts, d, v); }
  void selFConst(u32 d, Inst* i) override { fconst(d, i); }
  void selMov(u32 d, u32 s, u8 ty) override {
    if (isVecTy(ty) && rvv())
      putI(VMV1R_V, d, s, (1 << lmul) - 1);
    else
      putMov(d, s);
  }

  // aux bits 0-7 for a0-a7, 8-15 for fa0-fa7
  static u32 argBit(u32 r) { return r >= FA0 ? 1u << (8 + r - FA0) : 1u << (r - A0); }
  // arguments and results in a0-a7, fa0-fa7; P_RET aux bits like argBit
  static u32 argReg(const ArgLoc& l) { return l.fp ? FA0 + l.reg : A0 + l.reg; }

  void fop(Inst* i) override {
    Inst* a = i->args[0];
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    u8 fmt = fpFmt(a->ty);
    switch (i->op) {
    case ::Op::FAdd:
    case ::Op::FSub:
    case ::Op::FMul:
    case ::Op::FDiv: {
      static const u16 ops[] = {FADD, FSUB, FMUL, FDIV};
      floatArith(i, ops, fmt);
      break;
    }
    case ::Op::FNeg:
    case ::Op::FAbs: {
      u32 ra = reg(a);
      putRI(i->op == ::Op::FNeg ? FSGNJN : FSGNJX, v(i), ra, ra, fmt);
      break;
    }
    case ::Op::FSqrt: putI(FSQRT, v(i), reg(a), fmt); break;
    // Zfa fround (no inexact) with the static mode: RTZ, RDN, RUP, RMM, RNE
    case ::Op::FRound: {
      static const u8 rm[] = {1, 2, 3, 4, 0};
      putI(FROUND, v(i), reg(a), fmt | rm[i->imm] << 4);
      break;
    }
    case ::Op::FMA: {
      u32 neg = 0, ra = reg(fmaArg(i, 0, neg)), rb = reg(fmaArg(i, 1, neg)), rc = reg(fmaArg(i, 2, neg));
      MInst& m = putR(FMADD, v(i), ra, rb);
      m.nu = 3;
      m.r[3] = rc;
      m.imm = fmt | neg << 4;
      break;
    }
    case ::Op::FEq:
    case ::Op::FNe:
    case ::Op::FLt:
    case ::Op::FLe: {
      u32 ra = reg(a), rb = reg(b);
      u16 op = i->op == ::Op::FLt ? FLT : i->op == ::Op::FLe ? FLE
                                                             : FEQ;
      putRI(op, v(i), ra, rb, fmt);
      if (i->op == ::Op::FNe)
        putI(XORI, v(i), v(i), 1);
      break;
    }
    case ::Op::IToF: putI(FCVT_FI, v(i), reg(a), fpFmt(i->ty) | (i->sign ? 0 : 0x10)); break;
    case ::Op::FToI: putI(FCVT_IF, v(i), reg(a), fmt | (i->sign ? 0 : 0x10)); break;
    case ::Op::FRint: putI(FCVT_IF, v(i), reg(a), fmt | 0x20); break;  // the dynamic mode
    case ::Op::FConv: putI(FCVT_FF, v(i), reg(a), fpFmt(i->ty) | fmt << 4); break;
    case ::Op::FMin:
    case ::Op::FMax: {
      bool isMin = i->op == ::Op::FMin;
      putRI(i->imm == FMM_IEEE ? (isMin ? FMINM : FMAXM) : (isMin ? FMIN : FMAX), v(i), reg(a), reg(b), fmt);
      break;
    }
    default: fatal("internal: bad float operation");
    }
  }

  RIVR_NOINLINE void rri(u16 opr, u16 opi, Inst* d, Inst* a, Inst* b, bool commut) {
    if (cImm(b)) {
      putI(opi, v(d), reg(a), b->imm);
      return;
    }
    if (commut && cImm(a)) {
      putI(opi, v(d), reg(b), a->imm);
      return;
    }
    u32 ra = reg(a), rb = reg(b);
    putR(opr, v(d), ra, rb);
  }

  // ((x & mask) == tag) / != tag where mask = ~((1ULL << k) - 1), k in [33, 63],
  // (tag & ~mask) == 0, and (tag >> k) or ((i64)tag >> k) fits in simm12
  bool highTagShift(Inst* c, Inst*& x, u32& sh, i64& imm, bool& sgn) const {
    if (!w64 || (c->op != ::Op::Eq && c->op != ::Op::Ne) || c->imm == 32)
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
    if (fits12((i64)uhi)) {
      x = ax;
      sh = k;
      imm = (i64)uhi;
      sgn = false;
      return true;
    }
    i64 shi = (i64)tv >> k;
    if (fits12(shi)) {
      x = ax;
      sh = k;
      imm = shi;
      sgn = true;
      return true;
    }
    return false;
  }
  // ordered compare against a 64-bit constant with low s zeros (< / >=) or
  // ones (<= / >) whose high bits fit in simm12 -> srli/srai + slti/sltiu/branch
  bool highImmCmp(Inst* c, bool uns, bool swapped, u64 k, u32& sh, i64& imm, bool& sgn) const {
    if (!w64 || c->imm == 32 || c->op < ::Op::LtS || c->op > ::Op::LeU || fits12((i64)k))
      return false;
    if (!swapped && (c->op == ::Op::LeS || c->op == ::Op::LeU)) {
      bool maxv = uns ? k == UINT64_MAX : (i64)k == INT64_MAX;
      if (!maxv && fits12((i64)(k + 1)))
        return false;
    }
    bool lowZero = (c->op == ::Op::LtS || c->op == ::Op::LtU) != swapped;
    u64 bits = lowZero ? k : ~k;
    if (!bits)
      return false;
    u32 tz = (u32)__builtin_ctzll(bits);
    if (tz < 32)
      return false;
    if (uns) {
      u64 uhi = k >> tz;
      if (fits12((i64)uhi)) {
        sh = tz;
        imm = (i64)uhi;
        sgn = false;
        return true;
      }
    }
    i64 shi = (i64)k >> tz;
    if (fits12(shi)) {
      sh = tz;
      imm = shi;
      sgn = true;
      return true;
    }
    return false;
  }
  u64 mask7f() const { return w64 ? 0x7f7f7f7f7f7f7f7full : 0x7f7f7f7full; }
  u64 mask80() const { return w64 ? 0x8080808080808080ull : 0x80808080ull; }
  bool isWConst(Inst* c, u64 v) const { return isC(c) && !isFloatTy(c->ty) && ((u64)c->imm & lowMask(XL)) == v; }
  // WordLanes::nonzero(d, 8): ((d & 0x7f...) + 0x7f... | d) & M where M is a nonempty subset of 0x80...
  bool matchSwarNz(Inst* i, Inst*& d, Inst*& c80, Inst*& orI, Inst*& addI, Inst*& andI) const {
    if (i->op != ::Op::And || i->ty != IT_W || folded[i->id])
      return false;
    Inst *a = i->args[0], *b = i->args[1];
    if (isC(a))
      std::swap(a, b);
    if (!isC(b) || isFloatTy(b->ty))
      return false;
    u64 mv = (u64)b->imm & lowMask(XL);
    if (!mv || (mv & ~mask80()))
      return false;
    if (a->op != ::Op::Or || a->bb != i->bb || realUsers(a) != 1 || folded[a->id])
      return false;
    for (u32 k = 0; k < 2; k++) {
      Inst *ad = a->args[k], *dx = a->args[1 - k];
      if (ad->op != ::Op::Add || ad->bb != i->bb || realUsers(ad) != 1 || folded[ad->id])
        continue;
      Inst *an = ad->args[0], *k1 = ad->args[1];
      if (isWConst(an, mask7f()))
        std::swap(an, k1);
      if (!isWConst(k1, mask7f()) || an->op != ::Op::And || an->bb != i->bb || realUsers(an) != 1 || folded[an->id])
        continue;
      if ((an->args[0] == dx && isWConst(an->args[1], mask7f())) ||
          (an->args[1] == dx && isWConst(an->args[0], mask7f()))) {
        d = dx;
        c80 = b;
        orI = a;
        addI = ad;
        andI = an;
        return true;
      }
    }
    return false;
  }
  RIVR_NOINLINE u32 emitOrcVal(const OrcInfo& oi) {
    u32 t = newV();
    putI(ORC_B, t, reg(oi.d1), 0);
    if (oi.d2) {
      u32 t2 = newV(), u = newV();
      putI(ORC_B, t2, reg(oi.d2), 0);
      putR(AND, u, t, t2);
      t = u;
    }
    return t;
  }
  RIVR_NOINLINE void prepareOrc(Block* b) {
    for (Inst* i : b->insts) {
      if (i->dead)
        continue;
      Inst *d, *c80, *orI, *addI, *andI;
      if (matchSwarNz(i, d, c80, orI, addI, andI)) {
        if (!orcInfo.n)
          orcInfo.resize(f.nextId);
        folded[orI->id] = folded[addI->id] = folded[andI->id] = F_PART;
        orcInfo[i->id] = {1, d, nullptr, c80};
      }
    }
    if (!orcInfo.n)
      return;
    for (Inst* i : b->insts) {
      if (i->dead || folded[i->id] || orcInfo[i->id].kind)
        continue;
      if (i->op == ::Op::And && i->ty == IT_W) {
        Inst *a = i->args[0], *b0 = i->args[1];
        if (a != b0 && a->bb == b && b0->bb == b && realUsers(a) == 1 && realUsers(b0) == 1 &&
            !folded[a->id] && !folded[b0->id] && orcInfo[a->id].kind == 1 && orcInfo[b0->id].kind == 1 &&
            ((u64)orcInfo[a->id].c80->imm & lowMask(XL)) == ((u64)orcInfo[b0->id].c80->imm & lowMask(XL))) {
          folded[a->id] = folded[b0->id] = F_PART;
          orcInfo[i->id] = {2, orcInfo[a->id].d1, orcInfo[b0->id].d1, orcInfo[a->id].c80};
        }
      } else if (i->op == ::Op::Xor && i->ty == IT_W) {
        Inst *x = i->args[0], *kc = i->args[1];
        if (isC(x))
          std::swap(x, kc);
        if (isC(kc) && !isFloatTy(kc->ty) && x->bb == b && realUsers(x) == 1 && !folded[x->id] &&
            (orcInfo[x->id].kind == 1 || orcInfo[x->id].kind == 2) &&
            ((u64)kc->imm & lowMask(XL)) == ((u64)orcInfo[x->id].c80->imm & lowMask(XL))) {
          folded[x->id] = F_PART;
          orcInfo[i->id] = {(u8)(orcInfo[x->id].kind + 2), orcInfo[x->id].d1, orcInfo[x->id].d2, kc};
        }
      } else if ((i->op == ::Op::Eq || i->op == ::Op::Ne) && (!i->imm || i->imm == XL)) {
        Inst *x = i->args[0], *z = i->args[1];
        if (isK0(x))
          std::swap(x, z);
        if (isK0(z) && x->bb == b && realUsers(x) == 1 && !folded[x->id] &&
            (orcInfo[x->id].kind == 3 || orcInfo[x->id].kind == 4) &&
            ((u64)orcInfo[x->id].c80->imm & lowMask(XL)) == mask80()) {
          folded[x->id] = F_PART;
          orcInfo[i->id] = {(u8)(orcInfo[x->id].kind + 2), orcInfo[x->id].d1, orcInfo[x->id].d2, nullptr};
        }
      }
    }
  }
  RIVR_NOINLINE void preparePack(Block* b) {
    auto peelLow = [&](Inst* x, u32 bits, bool& exact, Inst*& toFold) -> Inst* {
      toFold = nullptr;
      if (x->op == ::Op::ZExt && (u32)x->imm == bits && !folded[x->id]) {
        exact = true;
        if (x->bb == b && realUsers(x) == 1)
          toFold = x;
        return x->args[0];
      }
      if (x->op == ::Op::And && !folded[x->id]) {
        for (u32 k = 0; k < 2; k++)
          if (maskWidthOf(x->args[k]) == bits) {
            exact = true;
            if (x->bb == b && realUsers(x) == 1)
              toFold = x;
            return x->args[1 - k];
          }
      }
      if (x->zeroAbove && x->zeroAbove <= bits) {
        exact = true;
        return x;
      }
      exact = false;
      return nullptr;
    };
    for (Inst* i : b->insts) {
      if (i->dead || (i->op != ::Op::Or && i->op != ::Op::Xor && i->op != ::Op::Add) || i->ty != IT_W || folded[i->id])
        continue;
      if (orcInfo.n && orcInfo[i->id].kind)
        continue;
      for (u32 side = 0; side < 2; side++) {
        Inst *loArg = i->args[side], *hiArg = i->args[1 - side];
        if (folded[loArg->id] || folded[hiArg->id])
          continue;
        Inst *shlI = hiArg, *foldMask = nullptr;
        bool hiMasked = false;
        u32 s = 0;
        if (hiArg->op == ::Op::And && hiArg->bb == b && realUsers(hiArg) == 1) {
          for (u32 k = 0; k < 2; k++) {
            Inst *sh = hiArg->args[k], *mc = hiArg->args[1 - k];
            if (sh->op == ::Op::Shl && sh->bb == b && realUsers(sh) == 1 && !folded[sh->id] && isC(sh->args[1]) &&
                isC(mc) && !isFloatTy(mc->ty)) {
              u32 shv = (u32)sh->args[1]->imm & (XL - 1);
              if ((shv == 8 || shv == 16) && ((u64)mc->imm & lowMask(XL)) == (lowMask(shv) << shv)) {
                shlI = sh;
                foldMask = hiArg;
                hiMasked = true;
                s = shv;
                break;
              }
            }
          }
          if (!foldMask)
            continue;
        } else if (shlI->op == ::Op::Shl && isC(shlI->args[1])) {
          s = (u32)shlI->args[1]->imm & (XL - 1);
        } else {
          continue;
        }
        u16 op = 0;
        Inst* y = shlI->args[0];
        bool yExact = false;
        Inst* foldY = nullptr;
        Inst* ry = peelLow(y, s, yExact, foldY);
        if (!ry)
          ry = y;
        if (s == XL / 2)
          op = PACK;
        else if (s == 8 && (hiMasked || yExact || (i->lowBits && i->lowBits <= 16)))
          op = PACKH;
        else if (s == 16 && w64 && i->lowBits && i->lowBits <= 32)
          op = PACKW;
        if (!op || isC(ry) || folded[ry->id])
          continue;
        bool loExact = false;
        Inst* foldLo = nullptr;
        Inst* rx = peelLow(loArg, s, loExact, foldLo);
        if (!loExact || !rx || isC(rx) || folded[rx->id])
          continue;
        Inst* foldShl = (shlI->bb == b && realUsers(shlI) == 1) ? shlI : nullptr;
        if (!foldShl)
          foldY = nullptr;
        if (rx == foldShl || rx == foldMask || rx == foldY || ry == foldLo)
          continue;
        if (!packInfo.n)
          packInfo.resize(f.nextId);
        if (foldLo)
          folded[foldLo->id] = F_PART;
        if (foldMask)
          folded[foldMask->id] = F_PART;
        if (foldShl)
          folded[foldShl->id] = F_PART;
        if (foldY)
          folded[foldY->id] = F_PART;
        packInfo[i->id] = {op, rx, ry};
        break;
      }
    }
  }
  void prepare(Block* b) override {
    if (zfaFold.n)
      for (Inst* i : b->insts)
        if (!i->dead && zfaFold[i->id])
          folded[i->id] = F_PART;
    if (zbb())
      prepareOrc(b);
    if (zbkb())
      preparePack(b);
    if (!w64)
      return;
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

  RIVR_NOINLINE void setcc(Inst* d, ::Op op, Inst* a, Inst* b) {
    u32 rd = v(d);
    if (orcInfo.n && orcInfo[d->id].kind >= 5) {
      u32 t = emitOrcVal(orcInfo[d->id]), u = newV();
      putI(ADDI, u, t, 1);
      if (op == ::Op::Eq)
        putI(SLTIU, rd, u, 1);
      else
        putR(SLTU, rd, ZERO, u);
      return;
    }
    Inst* hx = nullptr;
    u32 hsh = 0;
    i64 himm = 0;
    bool hsgn = false;
    if (highTagShift(d, hx, hsh, himm, hsgn)) {
      Inst* ha = isC(a) ? b : a;
      if (folded[ha->id] == F_TAG) {
        u32 t = newV(), x = newV();
        putI(hsgn ? SRAI : SRLI, t, reg(hx), hsh);
        putI(XORI, x, t, himm);
        if (op == ::Op::Eq)
          putI(SLTIU, rd, x, 1);
        else
          putR(SLTU, rd, ZERO, x);
        return;
      }
    }
    if (op >= ::Op::LtS && op <= ::Op::LeU && isC(a) != isC(b)) {
      bool swapped = isC(a);
      bool uns = op == ::Op::LtU || op == ::Op::LeU;
      Inst *vx = swapped ? b : a, *kc = swapped ? a : b;
      if (highImmCmp(d, uns, swapped, (u64)kc->imm, hsh, himm, hsgn)) {
        u32 t = newV();
        putI(hsgn ? SRAI : SRLI, t, reg(vx), hsh);
        if (!swapped) {
          if (op == ::Op::LtS || op == ::Op::LtU) {
            putI(uns ? SLTIU : SLTI, rd, t, himm);
            return;
          }
          bool maxv = uns ? (u64)himm == UINT64_MAX : himm == INT64_MAX;
          i64 p1 = (i64)((u64)himm + 1);
          if (!maxv && fits12(p1)) {
            putI(uns ? SLTIU : SLTI, rd, t, p1);
            return;
          }
          u32 rk = newV();
          putI(ADDI, rk, ZERO, himm);
          putR(uns ? SLTU : SLT, rd, rk, t);
          putI(XORI, rd, rd, 1);
          return;
        }
        if (op == ::Op::LtS || op == ::Op::LtU) {
          u32 rk = newV();
          putI(ADDI, rk, ZERO, himm);
          putR(uns ? SLTU : SLT, rd, rk, t);
          return;
        }
        putI(uns ? SLTIU : SLTI, rd, t, himm);
        putI(XORI, rd, rd, 1);
        return;
      }
    }
    switch (op) {
    case ::Op::LtS: rri(SLT, SLTI, d, a, b, false); break;
    case ::Op::LtU: rri(SLTU, SLTIU, d, a, b, false); break;
    case ::Op::LeS:
    case ::Op::LeU: {
      if (isC(b)) {
        bool sgn = op == ::Op::LeS;
        bool maxv = sgn ? b->imm == INT64_MAX : (u64)b->imm == UINT64_MAX;
        i64 p1 = (i64)((u64)b->imm + 1);
        if (!maxv && fits12(p1)) {
          putI(sgn ? SLTI : SLTIU, rd, reg(a), p1);
          break;
        }
      }
      u32 ra = reg(a), rb = reg(b);
      putR(op == ::Op::LeS ? SLT : SLTU, rd, rb, ra);
      putI(XORI, rd, rd, 1);
      break;
    }
    case ::Op::Eq:
    case ::Op::Ne: {
      u32 t;
      bool zero = isC(b) && b->imm == 0;
      if (zero)
        t = reg(a);
      else if (cImm(b)) {
        t = newV();
        putI(XORI, t, reg(a), b->imm);
      } else {
        u32 ra = reg(a), rb = reg(b);
        t = newV();
        putR(XOR, t, ra, rb);
      }
      if (op == ::Op::Eq)
        putI(SLTIU, rd, t, 1);
      else
        putR(SLTU, rd, ZERO, t);
      break;
    }
    default: fatal("internal: bad compare");
    }
  }

  RIVR_NOINLINE Inst* zext32Of(Inst* x) const {
    if (!w64)
      return nullptr;
    if (x->op == ::Op::ZExt && x->imm == 32)
      return x->args[0];
    if (x->op == ::Op::And && maskWidthOf(x->args[1]) == 32)
      return x->args[0];
    return nullptr;
  }
  RIVR_NOINLINE void zext32(u32 rd, u32 ra) {
    if (zba()) {
      putR(ADDUW, rd, ra, ZERO);
      return;
    }
    if (thbb()) {
      putI(TH_EXTU, rd, ra, 31 << 6);
      return;
    }
    u32 t = newV();
    putI(SLLI, t, ra, 32);
    putI(SRLI, rd, t, 32);
  }

  RIVR_NOINLINE void ext(Inst* d, Inst* a, bool sign) {
    u32 bits = (u32)d->imm, rd = v(d);
    if (!sign && bits == 16 && !zbb() && !zbkb() && !thbb() && (a->op == ::Op::ShrL || a->op == ::Op::ShrA) && isC(a->args[1])) {
      u32 s = (u32)a->args[1]->imm & (XL - 1), top = XL - 16;
      if (s && s <= top) {
        u32 rx = reg(a->args[0]);
        if (s == top) {
          putI(SRLI, rd, rx, top);
        } else {
          u32 t = newV();
          putI(SLLI, t, rx, top - s);
          putI(SRLI, rd, t, top);
        }
        return;
      }
    }
    u32 ra = reg(a);
    if (sign && bits == 32) {
      putI(ADDIW, rd, ra, 0);
      return;
    }
    if (!sign && bits == 8) {
      putI(ANDI, rd, ra, 255);
      return;
    }
    if (!sign && bits == 32) {
      zext32(rd, ra);
      return;
    }
    if (!sign && bits == 16 && (zbb() || zbkb())) {
      putI(ZEXTH, rd, ra, 0);
      return;
    }
    if (zbb() && sign) {
      putI(bits == 16 ? SEXTH : SEXTB, rd, ra, 0);
      return;
    }
    if (thbb()) {  // XTheadBb: the field's bits msb..0
      putI(sign ? TH_EXT : TH_EXTU, rd, ra, (bits - 1) << 6);
      return;
    }
    u32 t = newV();
    putI(SLLI, t, ra, XL - bits);
    putI(sign ? SRAI : SRLI, rd, t, XL - bits);
  }

  // XTheadMac: the product a sum or difference in its block takes, its only use
  Inst* fusedProduct(Inst* s) const {
    if (!(exts & EXT_THMAC) || s->ty != IT_W || (s->op != ::Op::Add && s->op != ::Op::Sub) || (s->id < folded.n && folded[s->id]))
      return nullptr;
    for (u32 k = s->op == ::Op::Sub ? 1 : 0; k < 2; k++) {
      Inst *m = s->args[k], *o = s->args[1 - k];
      if (m->op == ::Op::Mul && m->ty == IT_W && m->bb == s->bb && realUsers(m) == 1 && !isC(o) && o->op != ::Op::Slot)
        return m;
    }
    return nullptr;
  }
  bool absorbed(Inst* m) override {
    Inst* u = m->op == ::Op::Mul ? realUser(m) : nullptr;
    return u && fusedProduct(u) == m;
  }
  RIVR_NOINLINE bool mulAdd(Inst* i) {
    Inst* m = fusedProduct(i);
    if (!m)
      return false;
    bool w = i->lowBits && i->lowBits <= 32;
    u32 rx = reg(m->args[0]), ry = reg(m->args[1]);
    putMov(v(i), reg(i->args[m == i->args[0]]));
    putR3((u16)((i->op == ::Op::Sub ? TH_MULS : TH_MULA) + w), v(i), v(i), rx, ry);
    return true;
  }

  // Zbb / Zbkb andn, orn, xnor
  bool logicNot(u16 op, Inst* d, Inst* a, Inst* b) { return (zbb() || zbkb()) && ISel::logicNot(op, d, a, b); }

  // the register of a count; extensions and masks that keep bits 0..lg-1 are left out
  RIVR_NOINLINE u32 count(Inst* n, u32 bits = 0) {
    Inst* orig = n;
    if (!bits)
      bits = XL;
    u32 mask = bits - 1, lg = bits == 32 ? 5 : 6;
    for (;;)
      if ((n->op == ::Op::ZExt || n->op == ::Op::SExt) && (u32)n->imm >= lg)
        n = n->args[0];
      else if (n->op == ::Op::And && isC(n->args[1]) && ((u64)n->args[1]->imm & mask) == mask)
        n = n->args[0];
      else
        return reg(inReg(n) ? n : orig);
  }
  // Zbs, exact for every n: the IR's word shifts take their counts modulo
  // XLEN too; constant bits (all but one for BCLRI) beyond the 12-bit immediates
  bool hasBit() override { return zbs(); }
  bool bitOk(Inst*, const Bit& r) override {
    return r.kind < Bit::LCLR && (r.n || r.kind == Bit::EXT || r.k >= 11) && (!r.ext || r.ext == 32);
  }
  RIVR_NOINLINE void bitOp(Inst* i, const Bit& r) {
    static const u16 rr[] = {BSET, BCLR, BINV, BEXT, BEXT}, ri[] = {BSETI, BCLRI, BINVI, BEXTI, BEXTI};
    u32 rx = reg(r.x), d = r.ext ? newV() : v(i);
    if (r.n)
      putR(rr[r.kind], d, rx, reg(r.n));
    else
      putI(ri[r.kind], d, rx, r.k);
    if (r.ext && r.sgn)
      putI(ADDIW, v(i), d, 0);
    else if (r.ext)
      zext32(v(i), d);
  }

  // base + imm12, or 32-bit displacement split into hi20 + lo12
  bool dispOk(i64 d) override { return d >= INT32_MIN && d <= 0x7ffff7ffLL; }
  bool dataNear(i64 d, u32) override { return fits12(d); }
  // auipc and the access with %pcrel_lo: any offset
  bool dataFold(Inst* g, i64 d, u32) override { return !curInLoop() || dataShort(g, d); }
  bool dataShort(Inst* g, i64 d) override { return nearGp(M.globals[(u32)g->imm], d); }

  struct HiBase {
    u32 base, reg;
    i64 hi;
  };
  MBlock* hiBlk = nullptr;
  Vec<HiBase> hiCache;

  bool fpMem = false;
  u32 indexShifts(u32 size) override { return M.addr.shiftsOf(size, fpMem ? size == 2 ? IT_F16 : IT_F64 : IT_W); }
  RIVR_NOINLINE bool updateForm(MInst& m, Inst* i, bool store) {
    Update up = update(i);
    if (!up.u || (store && (i->args[1] == up.p || i->args[1] == up.u)))
      return false;
    updateRegs(m, up, store);
    m.imm = up.c;
    m.aux = up.pre ? 2 : 1;
    return true;
  }

  RIVR_NOINLINE void addrMode(Inst* a, MInst& m, u32 baseIdx, u32 size, bool fl = false) {
    fpMem = fl;
    Addr r = address(a, size);
    fpMem = false;
    if (r.index) {
      Inst* zx = zext32Of(r.index);
      bool uw = zx && inReg(zx);
      m.r[baseIdx] = reg(r.base);
      u32 x = m.nd + m.nu++;
      m.r[x] = reg(uw ? zx : r.index);
      m.base = (u8)baseIdx;
      m.index = (u8)x;
      m.shift = (u8)(r.shift | (uw ? 8 : 0));
      return;
    }
    if (r.slot >= 0 || fits12(r.disp) || (r.base->op == ::Op::Global && dataFolded(r.base, r.disp, size))) {
      placeAddr(r, m, baseIdx, size, ZERO, true);
      return;
    }
    u32 base = reg(r.base);
    i64 hi = (r.disp + 0x800) & ~0xfffLL, lo = r.disp - hi;
    if (cb != hiBlk) {
      hiBlk = cb;
      hiCache.clear();
    }
    u32 hb = 0;
    for (const HiBase& e : hiCache)
      if (e.base == base && e.hi == hi) {
        hb = e.reg;
        break;
      }
    if (!hb) {
      u32 t = newV();
      putU(LUI, t, (hi >> 12) & 0xfffff);
      if (base == ZERO) {
        hb = t;
      } else {
        hb = newV();
        putR(ADD, hb, base, t);
      }
      hiCache.push(HiBase{base, hb, hi});
    }
    m.r[baseIdx] = hb;
    m.imm = lo;
  }

  void access(MInst& m, Inst* i, u32 bi, bool fl) override {
    if (!updateForm(m, i, !bi))
      addrMode(i->args[0], m, bi, i->size, fl);
  }

  u32 abiArgBit(const ArgLoc& l) override { return argBit(argReg(l)); }
  u32 abiArgReg(const ArgLoc& l) override { return argReg(l); }
  u16 abiStackOp(const ArgLoc&, u8 ty, bool load) override {
    if (!isFloatTy(ty))
      return w64 ? (load ? LD : SD) : (load ? LW : SW);
    return ty == IT_F16 ? (load ? FLH : FSH) : ty == IT_F32 ? (load ? FLW : FSW)
                                                            : (load ? FLD : FSD);
  }
  void call(Inst* i) { stdCall(i, P_CALL, P_CALLR); }

  bool tailOk(Inst* i) override { return true; }
  bool tailStack() override { return true; }
  void tailCall(Inst* i) override { stdTailCall(i, P_TAIL); }
  u32 tailReg() override { return T1; }

  RIVR_NOINLINE void syscall(Inst* i) { stdSyscall(i, ECALL, P_MV, A7, A0, nullptr, 6); }

  bool foldsBranch(Inst* c) override { return isCmp(c->op) || c->op == ::Op::VAll || c->op == ::Op::FNe; }
  bool foldsSelect(Inst* c) override {
    return c->op == ::Op::Eq || c->op == ::Op::Ne || c->op == ::Op::LeS || c->op == ::Op::LeU || c->op == ::Op::FNe;
  }
  RIVR_NOINLINE void branch(Inst* t) {
    Inst* c = t->args[0];
    u32 tb = t->tgt[0]->id, fb = t->tgt[1]->id;
    if (folded[c->id] && c->op == ::Op::VAll) {
      putBr2(BLT, stopLanes(c), ZERO, tb);
    } else if (folded[c->id] && c->op == ::Op::FNe) {
      u32 ra = reg(c->args[0]), rb = reg(c->args[1]), r = newV();
      putRI(FEQ, r, ra, rb, fpFmt(c->args[0]->ty));
      putBr2(BEQ, r, ZERO, tb);
    } else if (folded[c->id]) {
      static const struct {
        u16 op;
        bool swap;
      } brTbl[] = {
          {BEQ, false},
          {BNE, false},
          {BLT, false},
          {BGE, true},
          {BLTU, false},
          {BGEU, true},
      };
      if (c->op < ::Op::Eq || c->op > ::Op::LeU)
        fatal("internal: bad folded compare");
      const auto& br = brTbl[(int)c->op - (int)::Op::Eq];
      Inst *a = c->args[0], *b = c->args[1];
      Inst* hx = nullptr;
      u32 hsh = 0;
      i64 himm = 0;
      bool hsgn = false;
      u32 ra = 0, rb = 0;
      if (orcInfo.n && orcInfo[c->id].kind >= 5) {
        u32 t = emitOrcVal(orcInfo[c->id]);
        ra = newV();
        putI(ADDI, ra, t, 1);
        rb = ZERO;
      } else if (highTagShift(c, hx, hsh, himm, hsgn) && folded[(isC(a) ? b : a)->id] == F_TAG) {
        ra = newV();
        rb = newV();
        putI(hsgn ? SRAI : SRLI, ra, reg(hx), hsh);
        putI(ADDI, rb, ZERO, himm);
      } else if (c->op >= ::Op::LtS && c->op <= ::Op::LeU && isC(a) != isC(b) &&
                 highImmCmp(c, c->op == ::Op::LtU || c->op == ::Op::LeU, isC(a),
                            (u64)(isC(a) ? a : b)->imm, hsh, himm, hsgn)) {
        bool swapped = isC(a);
        u32 rv = newV(), rk = newV();
        putI(hsgn ? SRAI : SRLI, rv, reg(swapped ? b : a), hsh);
        putI(ADDI, rk, ZERO, himm);
        ra = swapped ? rk : rv;
        rb = swapped ? rv : rk;
      } else {
        ra = reg(a);
        rb = reg(b);
      }
      putBr2(br.op, br.swap ? rb : ra, br.swap ? ra : rb, tb);
    } else {
      putBr2(BNE, reg(c), ZERO, tb);
    }
    putBr(P_J, fb);
  }

  // the W forms sign extend their 32-bit result
  ::Op ext32() override { return ::Op::SExt; }
  bool w32(MInst& m, bool last) override {
    switch (m.op) {
    case ADD: m.op = ADDW; return true;
    case SUB: m.op = SUBW; return true;
    case MUL: m.op = MULW; return true;
    case TH_MULA: m.op = TH_MULAW; return true;
    case TH_MULS: m.op = TH_MULSW; return true;
    case ADDI: m.op = ADDIW; return true;
    case SLL: m.op = SLLW; return true;
    case SLLI: m.op = SLLIW; return true;
    case ADDW:
    case SUBW:
    case MULW:
    case ADDIW:
    case SLLW:
    case SLLIW:
    case SRLW:
    case SRLIW:
    case SRAW:
    case SRAIW:
    case ROLW:
    case RORW:
    case RORIW:
    case PACKW:
    case TH_SRRIW:
    case TH_REVW:
    case TH_MULAW:
    case TH_MULSW:
    case DIVW:
    case DIVUW:
    case REMW:
    case REMUW: return true;
    case P_MV: return !last;
    default: return false;
    }
  }

  bool rvv() const { return exts & EXT_V; }

  // --- V: register groups of lmul registers (vtype code), vl from VLen ---
  u32 lmul = 0, vecNeed = 0;
  u32 maskZeroPre = ~0u, maskZeroV = 0;
  MBlock* slpBlk = nullptr;
  i32 slpSew = -1;
  u32 slpVl = 0;
  Inst* curLen = nullptr;  // the last VLen
  void setLen(Inst* len, u32 d) {
    // AVL of at least 2 * VLMAX: rs1 zero, VLMAX (RVV 1.0 6.3)
    Inst* a = len->args[0];
    u32 avl = loadedLen(a) ? u32(v(len)) : a->op == ::Op::Const && a->imm >= 1 << 17 ? ZERO
                                                                                     : u32(reg(a));
    putI(VSETVLI, d, avl, vtype(lg((u32)len->imm), (i32)lmul));
  }
  RIVR_NOINLINE void resetSlp() {
    slpSew = -1;
    slpVl = 0;
    hiCache.clear();
  }
  void selectAsm(Inst* i) override {
    resetSlp();
    ISel::selectAsm(i);
  }
  RIVR_NOINLINE void setSlpVl(u32 L, u32 n) {
    if (cb != slpBlk) {
      slpBlk = cb;
      resetSlp();
    }
    if ((i32)L == slpSew && n == slpVl)
      return;
    u32 avl = newV();
    putI(ADDI, avl, ZERO, (i64)n);
    putI(VSETVLI, T1, avl, vtype(L, (i32)lmul));
    slpSew = (i32)L;
    slpVl = n;
  }
  bool wideSeg = false, usesVxrm = false;
  static u32 lg(u32 bytes) { return bytes == 1 ? 0 : bytes == 2 ? 1
                                                 : bytes == 4   ? 2
                                                                : 3; }
  static bool splat(Inst* x) { return x->op == ::Op::VSplat; }

  // a binary operation of a splat operand in its vi, vx or vf form
  RIVR_NOINLINE bool vxForm(Inst* i) {
    bool fl = isVecFloat(i->ty);
    for (const VxForm& x : vxForms) {
      if (x.op != i->op || x.fl != fl)
        continue;
      Inst *a = i->args[0], *b = i->args[1];
      if (splat(b) && isFloatTy(b->args[0]->ty) == fl) {
        Inst* s = b->args[0];
        if (!fl && isC(s)) {
          if (x.vi && (x.vi == VSADDU_VI ? s->imm >= 0 && s->imm <= 15 : fits5(s->imm))) {
            putI(x.vi, v(i), reg(a), s->imm);
            return true;
          }
          if (x.op == ::Op::Sub && fits5(-s->imm)) {
            putI(VADD_VI, v(i), reg(a), -s->imm);
            return true;
          }
        }
        u32 ra = reg(a), rs = reg(s);
        putR(x.vx, v(i), ra, rs);
        return true;
      }
      if (splat(a) && isFloatTy(a->args[0]->ty) == fl && (x.commut || x.rvx)) {
        Inst* s = a->args[0];
        if (!fl && isC(s)) {
          if (x.commut && x.vi && (x.vi == VSADDU_VI ? s->imm >= 0 && s->imm <= 15 : fits5(s->imm))) {
            putI(x.vi, v(i), reg(b), s->imm);
            return true;
          }
          if (x.op == ::Op::Sub && fits5(s->imm)) {
            putI(VRSUB_VI, v(i), reg(b), s->imm);
            return true;
          }
        }
        u32 rb = reg(b), rs = reg(s);
        putR(x.commut ? x.vx : x.rvx, v(i), rb, rs);
        return true;
      }
      return false;
    }
    return false;
  }
  // (by a splat: vxForms)
  void vecShiftBy(MInst& m, Inst* i) override {
    m.op = (u16)(VSLL_VV + ((u32)i->op - (u32)::Op::Shl));
    m.nu = 2;
    m.r[2] = reg(i->args[1]);
    put(m);
  }
  // counts beyond the 5-bit immediates from a register (vsll.vx)
  void vecPut(MInst& m, const VecForm& f, Inst* i) override {
    if (f.shape == VS_SHIFT && m.imm >= 32) {
      m.op = (u16)(m.op - VSLL_VI + VSLL_VX);
      m.nu = 2;
      m.r[2] = reg(i->args[1]);
      m.imm = 0;
    }
    put(m);
  }

  bool fusedMaskAcc(Inst* e) const {
    if (!vecFusedMaskAcc(e))
      return false;
    Inst* u = realUser(e);
    return !(vmacMul.n && vmacMul[u->id]) && !(vwidenAdd.n && vwidenAdd[u->id]);
  }
  RIVR_NOINLINE void emitCmpMask(Inst* e) {
    Inst *a = e->args[0], *b = e->args[1];
    if (e->op == ::Op::LtS || e->op == ::Op::LtU) {
      bool uns = e->op == ::Op::LtU;
      if (splat(b)) {
        Inst* s = b->args[0];
        if (isC(s) && (uns ? (u64)s->imm >= 1 && (u64)s->imm <= 16 : fits5(s->imm - 1)))
          putI(uns ? VMSLEU_VI : VMSLE_VI, V0, reg(a), s->imm - 1);
        else
          putR(uns ? VMSLTU_VX : VMSLT_VX, V0, reg(a), reg(s));
      } else if (splat(a)) {
        Inst* s = a->args[0];
        if (isC(s) && (uns ? (u64)s->imm <= 15 : fits5(s->imm)))
          putI(uns ? VMSGTU_VI : VMSGT_VI, V0, reg(b), s->imm);
        else
          putR(uns ? VMSGTU_VX : VMSGT_VX, V0, reg(b), reg(s));
      } else
        putR(uns ? VMSLTU_VV : VMSLT_VV, V0, reg(a), reg(b));
    } else if (splat(b) || splat(a)) {
      Inst *x = splat(b) ? a : b, *s = (splat(b) ? b : a)->args[0];
      if (isC(s) && fits5(s->imm))
        putI(VMSEQ_VI, V0, reg(x), s->imm);
      else {
        u32 rx = reg(x), rs = reg(s);
        putR(VMSEQ_VX, V0, rx, rs);
      }
    } else {
      u32 ra = reg(a), rb = reg(b);
      putR(VMSEQ_VV, V0, ra, rb);
    }
  }
  static bool fusedEq(Inst* e) { return vecFusedEq(e); }
  // v0 = the lanes that stop mask x: for a fused compare (or its not) the
  // compare again (eq: ne/eq; lts: le/lt), else the zero lanes of x
  // (nonzero ones of a not's operand)
  RIVR_NOINLINE void stopMask(Inst* x) {
    bool nx = x->op == ::Op::Not;
    Inst* e = nx ? x->args[0] : x;
    if (!fusedEq(e)) {
      putI(nx ? VMSNE_VI : VMSEQ_VI, V0, reg(e), 0);
      return;
    }
    if (nx) {
      emitCmpMask(e);
      return;
    }
    Inst *a = e->args[0], *b = e->args[1];
    if (e->op == ::Op::LtS || e->op == ::Op::LtU) {
      bool uns = e->op == ::Op::LtU;
      Inst* s = splat(a) ? a->args[0] : nullptr;
      if (!s)
        putR(uns ? VMSLEU_VV : VMSLE_VV, V0, reg(b), reg(a));
      else if (isC(s) && (uns ? (u64)s->imm <= 15 : fits5(s->imm)))
        putI(uns ? VMSLEU_VI : VMSLE_VI, V0, reg(b), s->imm);
      else
        putR(uns ? VMSLEU_VX : VMSLE_VX, V0, reg(b), reg(s));
      return;
    }
    if (splat(a))
      std::swap(a, b);
    if (splat(b) && isC(b->args[0]) && fits5(b->args[0]->imm)) {
      putI(VMSNE_VI, V0, reg(a), b->args[0]->imm);
      return;
    }
    u32 ra = reg(a), rb = reg(splat(b) ? b->args[0] : b);
    putR(splat(b) ? VMSNE_VX : VMSNE_VV, V0, ra, rb);
  }
  // VAll(m): index of first lane that stops m (-1 when all pass)
  RIVR_NOINLINE u32 stopLanes(Inst* c) {
    stopMask(c->args[0]);
    u32 n = newV();
    putI(VFIRST_M, n, V0, 0);
    return n;
  }
  // a vector not only VAll tests, which tests its operand instead
  RIVR_NOINLINE static bool notTested(Inst* x) {
    if (x->op != ::Op::Not || !isVecTy(x->ty) || realUsers(x) != 1)
      return false;
    for (Inst* u : x->users)
      if (u->op == ::Op::VAll && u->bb == x->bb)
        return true;
    return false;
  }
  // widening f16 -> f32 (Zvfh) or f32 -> f64 (RVV 1.0 + D) FMA/FMul
  bool isF16Load(Inst* x) {
    return x->op == ::Op::VLoad && x->ty == IT_VF32 && x->size == 2 && x->imm < 2;
  }
  bool isHalfFLoad(Inst* x) {
    return x->op == ::Op::VLoad && x->imm < 2 &&
           ((x->ty == IT_VF32 && x->size == 2 && (exts & EXT_ZVFH)) ||
            (x->ty == IT_VF64 && x->size == 4 && !xthead()));
  }
  // x's users besides debug markers are n uses by u
  static bool onlyBy(Inst* x, Inst* u, u32 n) {
    u32 k = 0;
    for (Inst* y : x->users)
      if (y->op != ::Op::DbgValue) {
        if (y != u)
          return false;
        k++;
      }
    return k == n;
  }
  RIVR_NOINLINE bool widenFma(Inst* fma) {
    if (fma->op != ::Op::FMA || (fma->ty != IT_VF32 && fma->ty != IT_VF64))
      return false;
    u32 neg = 0;
    Inst *fa = fmaArg(fma, 0, neg), *fb = fmaArg(fma, 1, neg);
    return isHalfFLoad(fa) && isHalfFLoad(fb) && fa->ty == fma->ty && fb->ty == fma->ty &&
           fa->bb == fma->bb && fb->bb == fma->bb &&
           (fa == fb ? onlyBy(fa, fma, 2) : realUsers(fa) == 1 && realUsers(fb) == 1);
  }
  RIVR_NOINLINE bool widenFmul(Inst* m) {
    if (m->op != ::Op::FMul || (m->ty != IT_VF32 && m->ty != IT_VF64))
      return false;
    Inst *fa = m->args[0], *fb = m->args[1];
    return isHalfFLoad(fa) && isHalfFLoad(fb) && fa->ty == m->ty && fb->ty == m->ty &&
           fa->bb == m->bb && fb->bb == m->bb &&
           (fa == fb ? onlyBy(fa, m, 2) : realUsers(fa) == 1 && realUsers(fb) == 1);
  }
  // vtype of SEW 8 << sew and LMUL 2^l (RVV 1.0: ta/mu and fractional LMUL; 0.7.1: vsew[4:2] | vlmul[1:0])
  RIVR_NOINLINE i64 vtype(u32 sew, i32 l, bool ta = true) const {
    if (xthead())
      return (i64)(sew << 2 | (u32)l);
    return (i64)((ta ? 0x40u : 0x00u) | sew << 3 | (u32)(l >= 0 ? l : 8 + l));
  }
  // another SEW and LMUL of the same ratio with vl kept: for lanes loaded or
  // stored by i; 0.7.1 takes the length again, zero, zero is its maximum
  RIVR_NOINLINE void revtype(Inst* i, u32 sew, i32 l) {
    putI(VSETVLI, ZERO, xthead() ? reg(i->args[i->op == ::Op::VStore ? 2 : 1]) : (u32)ZERO, vtype(sew, l));
  }
  bool halves = false;  // XTheadVector: f16 elements in f32 lanes
  // VLoaded only taken by a VLen of the same lanes: vl is already that
  static bool loadedLen(Inst* x) {
    Inst* u = realUser(x);
    return x->op == ::Op::VLoaded && realUsers(x) == 1 && u->op == ::Op::VLen && u->imm == x->imm && u->bb == x->bb;
  }

  // interleaved structures of imm fields (VLoad, VStore): a strided access
  // per field (vlse, vsse) of the fields VField takes, extended into the
  // lanes (an EMUL fraction, then vzext/vsext) or narrowed as VStore does
  RIVR_NOINLINE u32 segField(Inst* i, u32 k, u32& stride) {
    if (!stride) {
      stride = newV();
      putI(ADDI, stride, ZERO, (i64)i->imm * i->size);
    }
    u32 a = reg(i->args[0]);
    if (!k)
      return a;
    u32 t = newV();
    putI(ADDI, t, a, (i64)k * i->size);
    return t;
  }
  RIVR_NOINLINE void segLoad(Inst* i) {
    u32 L = lg(laneBytes(i->ty)), s = lg(i->size), bytes = (u32)i->imm * i->size;
    // unit-stride load + shift/mask for power-of-2 interleaved unsigned structures
    // of 2, 4 or 8 bytes when W = lg(bytes) is L or L + 1 (0 vsetvli switches;
    // XTheadVector: as bytes, the C906 traps on misaligned wider elements)
    if (bytes == 2 || bytes == 4 || (bytes == 8 && !xthead())) {
      u32 W = lg(bytes);
      bool allU = true;
      for (Inst* f : i->users)
        if (f->op == ::Op::VField && f->sign)
          allU = false;
      if (allU && (W == L || (W == L + 1 && wideSeg))) {
        u32 vw = newV(RC_VEC), mask = 0;
        if (xthead()) {
          u32 n = newV();
          putI(SLLI, n, reg(i->args[1]), W);
          putI(VSETVLI, ZERO, n, vtype(0, (i32)(lmul + W - L)));
        }
        putI((u16)(xthead() ? (u16)VLE8 : (u16)(VLE8 + W)), vw, reg(i->args[0]), 0);
        if (xthead())
          revtype(i, L, (i32)lmul);
        u32 bits = 8u * i->size, loadBits = 8u << W, half[2] = {}, inHalf[2] = {};
        for (Inst* f : i->users)
          if (f->op == ::Op::VField)
            inHalf[(u32)f->imm * 2 >= (u32)i->imm]++;
        for (Inst* f : i->users) {
          if (f->op != ::Op::VField)
            continue;
          u32 k = (u32)f->imm, sh = k * bits, vd = v(f);
          bool needMask = loadBits - sh > bits;
          u32 src = vw, h = sh >= loadBits / 2;
          if (W == L + 1 && inHalf[h] > 1) {
            // fields of one half: narrowed once
            if (!half[h]) {
              half[h] = newV(RC_VEC);
              u32 from = h * loadBits / 2;
              if (from < 32) {
                putI(VNSRL_WI, half[h], vw, (i64)from);
              } else {
                u32 rs = newV();
                putI(ADDI, rs, ZERO, (i64)from);
                putR(VNSRL_WX, half[h], vw, rs);
              }
            }
            src = half[h];
            sh -= h * loadBits / 2;
            needMask = loadBits / 2 - sh > bits;
            if (sh) {
              putI(VSRL_VI, vd, src, (i64)sh);
              src = vd;
            }
          } else if (W == L + 1) {
            if (sh < 32) {
              putI(VNSRL_WI, vd, vw, (i64)sh);
            } else {
              u32 rs = newV();
              putI(ADDI, rs, ZERO, (i64)sh);
              putR(VNSRL_WX, vd, vw, rs);
            }
            src = vd;
          } else if (sh) {
            if (sh < 32) {
              putI(VSRL_VI, vd, vw, (i64)sh);
            } else {
              u32 rs = newV();
              putI(ADDI, rs, ZERO, (i64)sh);
              putR(VSRL_VX, vd, vw, rs);
            }
            src = vd;
          }
          if (needMask) {
            if (!mask) {
              mask = newV();
              li(cb->insts, mask, (i64)((1ull << bits) - 1));
            }
            putR(VAND_VX, vd, src, mask);
          } else if (src != vd) {
            putI(VMV1R_V, vd, src, (1 << lmul) - 1);
          }
        }
        return;
      }
    }
    u32 stride = 0;
    for (Inst* f : i->users) {
      if (f->op != ::Op::VField)
        continue;
      u32 a = segField(i, (u32)f->imm, stride);
      if (xthead()) {
        MInst& m = putR((u16)(VLSE8 + s), v(f), a, stride);
        if (s < L && f->sign)
          m.imm = 1;
        continue;
      }
      u32 t = s == L ? v(f) : newV(RC_VEC);
      putR((u16)(VLSE8 + s), t, a, stride);
      if (s < L)
        putI((u16)((f->sign ? VSEXT_VF2 : VZEXT_VF2) + L - s - 1), v(f), t, 0);
    }
  }
  // conservative inclusive upper bound on unsigned lane values of vector x
  RIVR_NOINLINE u64 vecMaxVal(Inst* x, u32 depth = 0) const {
    u32 lb = laneBytes(x->ty);
    u64 lmask = lowMask(8 * lb);
    if (depth > 16)
      return lmask;
    switch (x->op) {
    case ::Op::VLoad:
      if (x->imm < 2 && !x->sign)
        return x->size < 8 ? (1ull << (8u * x->size)) - 1 : ~0ull;
      return lmask;
    case ::Op::VField: return !x->sign && x->size < 8 ? (1ull << (8u * x->size)) - 1 : lmask;
    case ::Op::VSplat: return isC(x->args[0]) ? ((u64)x->args[0]->imm & lmask) : lmask;
    case ::Op::And:
    case ::Op::UMin: return std::min(vecMaxVal(x->args[0], depth + 1), vecMaxVal(x->args[1], depth + 1));
    case ::Op::Add: {
      u64 ma = vecMaxVal(x->args[0], depth + 1), mb = vecMaxVal(x->args[1], depth + 1);
      return ma <= lmask - mb ? ma + mb : lmask;
    }
    case ::Op::Mul: {
      u64 ma = vecMaxVal(x->args[0], depth + 1), mb = vecMaxVal(x->args[1], depth + 1);
      if (!ma || !mb)
        return 0;
      return ma <= lmask / mb ? ma * mb : lmask;
    }
    case ::Op::Shl:
      if (isC(x->args[1]) && (u64)x->args[1]->imm < 8u * lb) {
        u64 sh = (u64)x->args[1]->imm, ma = vecMaxVal(x->args[0], depth + 1);
        return ma <= (lmask >> sh) ? (ma << sh) : lmask;
      }
      return lmask;
    case ::Op::ShrL:
      if (isC(x->args[1]) && (u64)x->args[1]->imm < 8u * lb)
        return vecMaxVal(x->args[0], depth + 1) >> (u64)x->args[1]->imm;
      return lmask;
    default: return lmask;
    }
  }
  // single-user rounding bias Add(x, splat(1 << (sh - 1))) feeding a narrowing shift -> vnclipu.wi (vxrm=rnu)
  RIVR_NOINLINE bool fusedNarrowRound(Inst* shr, Inst* st, bool clamped, Inst*& src) const {
    if (xthead() || !st || st->imm >= 2 || st->size >= laneBytes(shr->ty))
      return false;
    Inst* add = shr->args[0];
    if (add->op != ::Op::Add || add->bb != st->bb || realUsers(add) != 1)
      return false;
    u32 lb = laneBytes(add->ty);
    u64 sh = (u64)shr->args[1]->imm, bias = 1ull << (sh - 1);
    u64 lmask = lowMask(8 * lb);
    u64 dstMax = (1ull << (8u * st->size)) - 1;
    auto isBias = [&](Inst* y) { return splat(y) && isC(y->args[0]) && ((u64)y->args[0]->imm & lmask) == bias; };
    Inst* x = isBias(add->args[1]) ? add->args[0] : isBias(add->args[0]) ? add->args[1]
                                                                         : nullptr;
    if (!x)
      return false;
    u64 mv = vecMaxVal(x);
    if (mv > lmask - bias || (!clamped && ((mv + bias) >> sh) > dstMax))
      return false;
    src = x;
    return true;
  }
  // single-user vector ShrL (or ShrA whose low stored bits are below sign bits)
  // by 1..31 feeding a narrowing VStore -> vnsrl.wi shift (or UMin+rounding -> vnclipu.wi)
  RIVR_NOINLINE bool fusedNarrowShr(Inst* x) const {
    if (xthead() || (x->op != ::Op::ShrL && x->op != ::Op::ShrA) || !isVecTy(x->ty) || isVecFloat(x->ty) ||
        !isC(x->args[1]) || x->args[1]->imm < 1 || x->args[1]->imm > 31 ||
        x->args[1]->imm >= (i64)(8 * laneBytes(x->ty)) || realUsers(x) != 1)
      return false;
    Inst* u = realUser(x);
    if (!u || u->bb != x->bb)
      return false;
    if (u->op == ::Op::VStore && u->size < laneBytes(x->ty))
      return x->op == ::Op::ShrL || x->args[1]->imm + (i64)(8 * u->size) <= (i64)(8 * laneBytes(x->ty));
    Inst *csrc = nullptr, *rsrc = nullptr;
    if (x->op == ::Op::ShrL && fusedNarrowClip(u, csrc) && csrc == x)
      return fusedNarrowRound(x, realUser(u), true, rsrc);
    return false;
  }
  RIVR_NOINLINE bool fusedNarrowRoundAdd(Inst* add) const {
    if (xthead() || add->op != ::Op::Add || !isVecTy(add->ty) || isVecFloat(add->ty) || realUsers(add) != 1)
      return false;
    Inst* shr = realUser(add);
    if (!shr || shr->args[0] != add || !fusedNarrowShr(shr))
      return false;
    Inst *u = realUser(shr), *rsrc = nullptr;
    if (u->op == ::Op::VStore)
      return fusedNarrowRound(shr, u, false, rsrc);
    return fusedNarrowRound(shr, realUser(u), true, rsrc);
  }
  // single-user vector UMin(x, splat(max)) feeding a narrowing VStore -> vnclipu.wi
  RIVR_NOINLINE bool fusedNarrowClip(Inst* x, Inst*& src) const {
    if (xthead() || x->op != ::Op::UMin || !isVecTy(x->ty) || isVecFloat(x->ty) || realUsers(x) != 1)
      return false;
    Inst* u = realUser(x);
    if (!u || u->op != ::Op::VStore || u->imm >= 2 || u->bb != x->bb || u->size >= laneBytes(x->ty))
      return false;
    u32 lb = laneBytes(x->ty);
    u64 lim = (1ull << (8u * u->size)) - 1;
    u64 lmask = lowMask(8 * lb);
    auto isLim = [&](Inst* y) { return splat(y) && isC(y->args[0]) && ((u64)y->args[0]->imm & lmask) == lim; };
    if (isLim(x->args[1])) {
      src = x->args[0];
      return true;
    }
    if (isLim(x->args[0])) {
      src = x->args[1];
      return true;
    }
    return false;
  }
  RIVR_NOINLINE void segStore(Inst* i) {
    u32 n = (u32)i->imm, L = lg(laneBytes(i->args[1]->ty)), s = lg(i->size), stride = 0;
    Vec<u32> rv;
    Vec<i64> sh;
    for (u32 k = 0; k < n; k++) {
      Inst* x = i->args[1 + k];
      if (fusedNarrowShr(x)) {
        sh.push(x->args[1]->imm);
        rv.push(reg(x->args[0]));
      } else {
        sh.push(0);
        rv.push(reg(x));
      }
    }
    if (!xthead()) {
      for (u32 w = L; w > s; w--) {
        putI(VSETVLI, ZERO, ZERO, vtype(w - 1, (i32)lmul - (i32)(L - w + 1)));
        for (u32 k = 0; k < n; k++) {
          u32 t = newV(RC_VEC);
          putI(VNSRL_WI, t, rv[k], w == L ? sh[k] : 0);
          rv[k] = t;
        }
      }
    }
    for (u32 k = 0; k < n; k++) {
      u32 a = segField(i, k, stride);
      MInst& m = putS((u16)(VSSE8 + s), a, rv[k], 0);
      m.nu = 3;
      m.r[2] = stride;
    }
    if (!xthead() && L > s)
      putI(VSETVLI, ZERO, ZERO, vtype(L, (i32)lmul));
  }

  // VRed aux 1: the exact sum of lanes of SEW 8 << s by vwredsumu.vs (2 *
  // SEW: at most 2^15 lanes of 16 bits for VLEN 65536); bytes as 16-bit
  // lanes of their pairs' sums, the lanes past vl zero (tail undisturbed);
  // vl and vtype restored after (RVV 1.0 14.2, 3.4.3). 32-bit lanes without
  // 64-bit ones: the sums of their halves, each below 2^32
  RIVR_NOINLINE void exactSum(Inst* i, u32 s) {
    u32 x = reg(i->args[0]);
    if (s == 2 && exts & EXT_ZVE32F) {
      u32 sum[2], m = newV();
      putU(LUI, m, 16);
      putI(ADDI, m, m, -1);
      for (u32 k = 0; k < 2; k++) {
        u32 h = newV(RC_VEC), z = newV(RC_VEC), r = newV(RC_VEC), w = newV();
        if (k)
          putI(VSRL_VI, h, x, 16);
        else
          putR(VAND_VX, h, x, m);
        putI(VMV_S_X, z, ZERO, 0);
        putR(VREDSUM_VS, r, h, z);
        putI(VMV_X_S, w, r, 0);
        sum[k] = newV();
        putI(SLLI, w, w, 32);
        putI(SRLI, sum[k], w, k ? 16 : 32);
      }
      putR(ADD, v(i), sum[0], sum[1]);
      return;
    }
    u32 vl = newV(), zz = newV(RC_VEC);
    putI(CSRR_VL, vl, ZERO, (i64)0xC20 - 4096);
    auto zero = [&](u32 d) {
      MInst& z = putP(VMV_V_I);
      z.nd = 1;
      z.r[0] = d;
    };
    if (!s) {
      u32 p = newV(RC_VEC), h = newV(RC_VEC), m = newV();
      putI(VSETVLI, T1, ZERO, vtype(0, (i32)lmul));
      zero(p);
      putI(VSETVLI, ZERO, vl, vtype(0, (i32)lmul, false));
      putR(VADD_VV, p, p, x);
      putI(VSETVLI, T1, ZERO, vtype(1, (i32)lmul));
      putI(VSRL_VI, h, p, 8);
      putI(ADDI, m, ZERO, 255);
      putR(VAND_VX, p, p, m);
      putR(VADD_VV, p, p, h);
      zero(zz);
      putR(VWREDSUMU_VS, zz, p, zz);
      s = 1;
    } else {
      putI(VSETVLI, T1, ZERO, vtype(s + 1, 0));
      putI(VMV_S_X, zz, ZERO, 0);
      putI(VSETVLI, ZERO, vl, vtype(s, (i32)lmul));
      putR(VWREDSUMU_VS, zz, x, zz);
    }
    putI(VSETVLI, T1, ZERO, vtype(s + 1, 0));
    putI(VMV_X_S, v(i), zz, 0);
    putI(VSETVLI, ZERO, vl, vtype(lg(laneBytes(i->args[0]->ty)), (i32)lmul));
  }

  RIVR_NOINLINE void vinst(Inst* i) {
    Inst* a = i->args.n > 0 ? i->args[0] : nullptr;
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    if (cb != slpBlk) {
      slpBlk = cb;
      resetSlp();
    }
    // SLP vectors carry their lane count; the first operation in a block whose
    // vectors were made elsewhere (hoisted) sets vl and vtype from it
    if (i->id < slpLanes.n) {
      bool own = i->op == ::Op::VPack || i->op == ::Op::VSwap || i->op == ::Op::VSplat || i->op == ::Op::VField ||
                 i->op == ::Op::VLoad;
      u32 n = 0;
      if (i->op == ::Op::VPack)
        n = i->args.n;
      else if (i->op == ::Op::VSwap)
        n = 2;
      else if (i->op == ::Op::VLoad && b && isC(b) && i->imm < 2)
        n = (u32)b->imm;
      Inst* src = nullptr;
      for (u32 k = 0; !n && !own && k < i->args.n; k++)
        if (i->args[k]->id < slpLanes.n && slpLanes[i->args[k]->id]) {
          src = i->args[k];
          n = slpLanes[src->id];
        }
      if (isVecTy(i->ty))
        slpLanes[i->id] = n;
      if (src && slpSew < 0)
        setSlpVl(lg(laneBytes(src->ty)), n);
    }
    if ((i->op == ::Op::Mul || i->op == ::Op::And) && vmulFused.n && vmulFused[i->id])
      return;
    if (i->op == ::Op::Xor && vnarrowNot.n && vnarrowNot[i->id]) {
      u32 L = lg(laneBytes(i->ty));
      u32 ra = reg(a->op == ::Op::VLoad ? a : b);
      putI(VSETVLI, ZERO, ZERO, vtype(L - 1, (i32)lmul - 1));
      putI(VXOR_VI, v(i), ra, -1);
      putI(VSETVLI, ZERO, ZERO, vtype(L, (i32)lmul));
      return;
    }
    if (i->op == ::Op::Mul && vwidenMul.n && vwidenMul[i->id]) {
      bool sgn = vwidenMul[i->id] == 2;
      u32 L = lg(laneBytes(i->ty));
      Inst *ma = a, *mb = b;
      bool vx = splat(mb) || splat(ma);
      if (vx && splat(ma))
        std::swap(ma, mb);
      u32 ra = reg(ma), rb = reg(vx ? mb->args[0] : mb);
      putI(VSETVLI, ZERO, ZERO, vtype(L - 1, (i32)lmul - 1));
      putR(vx ? (sgn ? VWMUL_VX : VWMULU_VX) : (sgn ? VWMUL_VV : VWMULU_VV), v(i), ra, rb);
      putI(VSETVLI, ZERO, ZERO, vtype(L, (i32)lmul));
      return;
    }
    if ((i->op == ::Op::Add || i->op == ::Op::Sub) && vmacMul.n && vmacMul[i->id]) {
      Inst* mul = vmacMul[i->id];
      Inst* acc = a == mul ? b : a;
      Inst *ma = mul->args[0], *mb = mul->args[1];
      bool vx = splat(mb) || splat(ma);
      if (splat(mb))
        std::swap(ma, mb);
      u32 ra = reg(vx ? ma->args[0] : ma), rb = reg(mb), rc = reg(acc);
      putI(VMV1R_V, v(i), rc, (1 << lmul) - 1);
      if (u8 w = vwidenMul[mul->id]) {
        bool sgn = w == 2;
        u32 L = lg(laneBytes(i->ty));
        putI(VSETVLI, ZERO, ZERO, vtype(L - 1, (i32)lmul - 1));
        MInst& m = putR(vx ? (sgn ? VWMACC_VX : VWMACCU_VX) : (sgn ? VWMACC_VV : VWMACCU_VV), v(i), v(i), ra);
        m.nu = 3;
        m.r[3] = rb;
        putI(VSETVLI, ZERO, ZERO, vtype(L, (i32)lmul));
      } else {
        bool sub = i->op == ::Op::Sub;
        MInst& m = putR(sub ? (vx ? VNMSAC_VX : VNMSAC_VV) : (vx ? VMACC_VX : VMACC_VV), v(i), v(i), ra);
        m.nu = 3;
        m.r[3] = rb;
      }
      return;
    }
    if ((i->op == ::Op::Add || i->op == ::Op::Sub) && vwidenAdd.n && vwidenAdd[i->id]) {
      u8 k = vwidenAdd[i->id];
      bool sgn = (k & 1) == 0, wv = k >= 3, sub = i->op == ::Op::Sub;
      Inst *lhs = k >= 5 ? b : a, *rhs = k >= 5 ? a : b;
      u32 L = lg(laneBytes(i->ty)), ra = reg(lhs), rb = reg(rhs);
      putI(VSETVLI, ZERO, ZERO, vtype(L - 1, (i32)lmul - 1));
      u16 op = wv ? (sub ? (sgn ? VWSUB_WV : VWSUBU_WV) : (sgn ? VWADD_WV : VWADDU_WV))
                  : (sub ? (sgn ? VWSUB_VV : VWSUBU_VV) : (sgn ? VWADD_VV : VWADDU_VV));
      putR(op, v(i), ra, rb);
      putI(VSETVLI, ZERO, ZERO, vtype(L, (i32)lmul));
      return;
    }
    if (i->op == ::Op::Shl && vwidenShl.n && vwidenShl[i->id]) {
      u32 L = lg(laneBytes(i->ty)), ra = reg(a);
      putI(VSETVLI, ZERO, ZERO, vtype(L - 1, (i32)lmul - 1));
      if (isC(b) && b->imm >= 0 && b->imm < 32) {
        putI(VWSLL_VI, v(i), ra, b->imm);
      } else if (isC(b)) {
        putR(VWSLL_VX, v(i), ra, reg(b));
      } else if (splat(b)) {
        Inst* s = b->args[0];
        if (isC(s) && s->imm >= 0 && s->imm < 32)
          putI(VWSLL_VI, v(i), ra, s->imm);
        else
          putR(VWSLL_VX, v(i), ra, reg(s));
      } else if (vwidenShl[i->id] == 3) {
        Inst* ld = b->args[0]->op == ::Op::VLoad ? b->args[0] : b->args[1];
        putR(VWSLL_VV, v(i), ra, reg(ld));
      } else {
        putR(VWSLL_VV, v(i), ra, reg(b));
      }
      putI(VSETVLI, ZERO, ZERO, vtype(L, (i32)lmul));
      return;
    }
    if (widenFmul(i)) {
      u32 ra = reg(a), rb = reg(b), s = lg(a->size), L = lg(laneBytes(i->ty));
      revtype(a, s, (i32)lmul - 1);
      putR(VFWMUL_VV, v(i), ra, rb);
      revtype(a, L, (i32)lmul);
      return;
    }
    if (slpSew >= 0 && isVecTy(i->ty) && i->op != ::Op::VLoad && i->op != ::Op::VSplat &&
        i->op != ::Op::VPack && i->op != ::Op::VSwap && i->op != ::Op::VField) {
      u32 L = lg(laneBytes(i->ty));
      if ((i32)L != slpSew) {
        putI(VSETVLI, ZERO, ZERO, vtype(L, (i32)lmul));
        slpSew = (i32)L;
      }
    }
    if ((i->op == ::Op::Sub || i->op == ::Op::Add) && isVecTy(i->ty) && !isVecFloat(i->ty)) {
      Inst* c = i->op == ::Op::Sub ? (fusedMaskAcc(b) ? b : nullptr)
                                   : (fusedMaskAcc(a) ? a : fusedMaskAcc(b) ? b
                                                                            : nullptr);
      if (c) {
        u32 racc = reg(c == a ? b : a);
        putI(VMV1R_V, v(i), racc, (1 << lmul) - 1);
        emitCmpMask(c);
        putI(VADD_VIM, v(i), v(i), i->op == ::Op::Sub ? 1 : -1);
        return;
      }
    }
    // Zvbb: a & ~b -> vandn.vv
    if (i->op == ::Op::And && (vecNotFused(b, exts) || vecNotFused(a, exts))) {
      Inst *n = vecNotFused(b, exts) ? b : a, *x = n == b ? a : b;
      u32 rx = reg(x), ry = reg(n->args[0]);
      putR(VANDN_VV, v(i), rx, ry);
      return;
    }
    if (i->op == ::Op::UAvg || i->op == ::Op::MulHRS)
      usesVxrm = true;
    // a not tested by VAll or compared again by VAll and VFirst, or a shift/clip fused into narrowing VStore
    Inst* clipDummy = nullptr;
    if ((i->op == ::Op::Not && (notTested(i) || fusedEq(a) || vecNotFused(i, exts))) || fusedNarrowShr(i) ||
        fusedNarrowClip(i, clipDummy) || fusedNarrowRoundAdd(i) || vxForm(i) || vecForm(i))
      return;
    u8 vt = i->op == ::Op::VStore ? b->ty : i->op == ::Op::VAll || i->op == ::Op::VFirst || i->op == ::Op::VRed || i->op == ::Op::VExtract ? a->ty
                                                                                                                                           : i->ty;
    auto emitMaskVec = [&](Inst* dst) {
      if (vecNeed < mf.order[RC_VEC].n) {
        Block* bb = dst->bb;
        u32 pre = ~0u;
        bool hasBack = false, ok = true;
        for (Block* p : bb->preds)
          if (p == bb || (p->preds.n == 1 && p->preds[0] == bb && p->insts.n == 1 && p->term() && p->term()->op == ::Op::Br)) {
            hasBack = true;
          } else {
            if (pre != ~0u || p->succs.n != 1 || !mf.blocks[p->id].insts.n)
              ok = false;
            pre = p->id;
          }
        if (ok && hasBack && pre != ~0u) {
          bool sawVLen = false;
          for (Inst* x : bb->insts) {
            if (x->dead)
              continue;
            if (x->op == ::Op::Call || x->op == ::Op::CallInd || x->op == ::Op::Asm) {
              ok = false;
              break;
            }
            if (x->op == ::Op::VLen && !loadedLen(x->args[0]))
              sawVLen = true;
            else if (!sawVLen && (isVecTy(x->ty) || x->op == ::Op::VStore || x->op == ::Op::VAll ||
                                  x->op == ::Op::VFirst || x->op == ::Op::VRed || x->op == ::Op::VExtract || x->op == ::Op::VLen))
              ok = false;
            if (x == dst && !sawVLen)
              ok = false;
          }
          if (ok && sawVLen) {
            if (maskZeroPre != pre) {
              MBlock& pb = mf.blocks[pre];
              u32 at = pb.insts.n;
              while (at && !(pb.insts[at - 1].flags & MF_DBG) && pb.insts[at - 1].op == P_J)
                at--;
              maskZeroV = newV(RC_VEC);
              MInst vs = mI(VSETVLI, T1, ZERO, vtype(0, (i32)lmul));
              MInst zv = mP(VMV_V_I);
              zv.nd = 1;
              zv.r[0] = maskZeroV;
              pb.insts.insert(at, vs);
              pb.insts.insert(at + 1, zv);
              maskZeroPre = pre;
            }
            putI(VMERGE_VIM, v(dst), maskZeroV, -1);
            return;
          }
        }
      }
      MInst z = mP(VMV_V_I);
      z.nd = 1;
      z.r[0] = v(dst);
      put(z);
      putI(VMERGE_VIM, v(dst), v(dst), -1);
    };
    switch (i->op) {
    case ::Op::VLen:
      resetSlp();
      curLen = i;
      if (loadedLen(a)) {
        putI(CSRR_VL, v(i), ZERO, (i64)0xC20 - 4096);
        break;
      }
      {
        // vl only set for loads, stores, VLoaded and VRed (all read the vl CSR): rd t1, a
        // physical def so it stays (0.7.1: segLoad takes it for other lanes)
        bool read = halves;
        for (Inst* u : i->users)
          read |= (u->op != ::Op::VLoad || (xthead() && u->imm >= 2)) && u->op != ::Op::VStore && u->op != ::Op::VLoaded && u->op != ::Op::VRed && u->op != ::Op::VExtract;
        setLen(i, read ? u32(v(i)) : T1);
        break;
      }
    case ::Op::VField: break;  // by its VLoad
    case ::Op::VLoad: {
      if (i->imm >= 2) {
        segLoad(i);
        break;
      }
      if (isC(b))
        setSlpVl(lg(laneBytes(i->ty)), (u32)b->imm);
      // narrower elements (EEW of the load, EMUL a fraction) extended;
      // f16 loads feeding Zvfh vfwmacc.vv stay narrow
      u32 L = lg(laneBytes(i->ty)), s = lg(i->size);
      bool half = xthead() && isF16Load(i);  // under SEW 16, as its loads take SEW
      if (half)
        revtype(i, 1, (i32)lmul - 1);
      if (s == L || (vloadNarrow.n && vloadNarrow[i->id]) ||
          (isHalfFLoad(i) && realUser(i) && (widenFma(realUser(i)) || widenFmul(realUser(i))))) {
        putI((u16)((i->aux == 1 ? VLE8FF : VLE8) + s), v(i), reg(a), 0);
        if (half)
          revtype(i, 2, (i32)lmul);
        break;
      }
      if (xthead() && !half) {
        putI((u16)(VLE8 + s), v(i), reg(a), i->sign ? 1 : 0);
        break;
      }
      u32 t = newV(RC_VEC);
      putI((u16)(VLE8 + s), t, reg(a), 0);
      // half-width float elements: widened under SEW s (f16->f32 Zvfhmin, f32->f64 V)
      if (isVecFloat(i->ty)) {
        revtype(i, s, (i32)lmul - 1);
        putI(VFWCVT_F_F, v(i), t, 0);
        revtype(i, L, (i32)lmul);
        break;
      }
      putI((u16)((i->sign ? VSEXT_VF2 : VZEXT_VF2) + L - s - 1), v(i), t, 0);
      break;
    }
    case ::Op::VLoaded:
      if (!loadedLen(i))
        putI(CSRR_VL, v(i), ZERO, (i64)0xC20 - 4096);
      break;
    // the mask into v0, then all ones lanes where it is set
    // the identity into element 0, the active lanes reduced onto it
    case ::Op::VRed: {
      if (i->aux == 1 && 8 * laneBytes(vt) < XL) {
        exactSum(i, lg(laneBytes(vt)));
        break;
      }
      // float sums: vfredosum.vs onto acc (aux 2, ordered IEEE-754) or vfredusum.vs onto +0.0
      if (isVecFloat(vt)) {
        u32 x = reg(a), z = newV(RC_VEC), r = newV(RC_VEC);
        if (i->imm == (i64)::Op::FMin || i->imm == (i64)::Op::FMax) {
          putR(i->imm == (i64)::Op::FMin ? VFREDMIN_VS : VFREDMAX_VS, r, x, x);
        } else if (i->aux == 2) {
          putI(VFMV_S_F, z, reg(i->args[2]), 0);
          putR(VFREDOSUM_VS, r, x, z);
        } else {
          putI(VMV_S_X, z, ZERO, 0);
          putR(VFREDUSUM_VS, r, x, z);
        }
        putI(VFMV_F_S, v(i), r, 0);
        break;
      }
      bool and_ = i->imm == (i64)::Op::And;
      u16 op = and_ ? VREDAND_VS : i->imm == (i64)::Op::Or ? VREDOR_VS
                               : i->imm == (i64)::Op::Xor  ? VREDXOR_VS
                                                           : VREDSUM_VS;
      // minima and maxima onto the vector's own element 0 (active in every step)
      static const ::Op mm[] = {::Op::UMin, ::Op::SMin, ::Op::UMax, ::Op::SMax};
      bool self = false;
      for (u32 q = 0; q < countof(mm); q++)
        if (i->imm == (i64)mm[q]) {
          op = (u16)(VREDMINU_VS + q);
          self = true;
        }
      u32 x = reg(a), id = ZERO, z = self ? x : newV(RC_VEC), r = newV(RC_VEC);
      if (and_) {
        id = newV();
        putI(ADDI, id, ZERO, -1);
      }
      if (!self)
        putI(VMV_S_X, z, id, 0);
      putR(op, r, x, z);
      putI(VMV_X_S, v(i), r, 0);
      break;
    }
    case ::Op::VExtract: {
      u32 x = reg(a);
      if (i->imm) {
        u32 t = newV(RC_VEC);
        putI(VSLIDEDOWN_VI, t, x, i->imm);
        x = t;
      }
      if (isFloatTy(i->ty)) {
        putI(VFMV_F_S, v(i), x, 0);
        break;
      }
      u32 bits = 8 * i->size;
      bool low = bits == XL || (i->lowBits && i->lowBits <= bits);
      u32 w = low ? v(i) : newV();
      putI(VMV_X_S, w, x, 0);
      if (!low && bits == 32) {
        zext32(v(i), w);
      } else if (!low) {
        u32 s = newV();
        putI(SLLI, s, w, XL - bits);
        putI(SRLI, v(i), s, XL - bits);
      }
      break;
    }
    // the mask into v0, then all ones lanes where it is set
    case ::Op::LtS:
    case ::Op::LtU:
    case ::Op::Eq: {
      if (fusedEq(i) || fusedMaskAcc(i))
        break;  // compared again by VAll, VFirst or masked vadd.vi
      emitCmpMask(i);
      emitMaskVec(i);
      break;
    }
    case ::Op::FEq:
    case ::Op::FNe:
    case ::Op::FLt:
    case ::Op::FLe: {
      static const struct {
        u16 vv, vf, rvf;
      } fcmp[] = {
          {VMFEQ_VV, VMFEQ_VF, VMFEQ_VF},
          {VMFNE_VV, VMFNE_VF, VMFNE_VF},
          {VMFLT_VV, VMFLT_VF, VMFGT_VF},
          {VMFLE_VV, VMFLE_VF, VMFGE_VF},
      };
      const auto& fc = fcmp[(int)i->op - (int)::Op::FEq];
      if (splat(b)) {
        u32 ra = reg(a), rs = reg(b->args[0]);
        putR(fc.vf, V0, ra, rs);
      } else if (splat(a)) {
        u32 rb = reg(b), rs = reg(a->args[0]);
        putR(fc.rvf, V0, rb, rs);
      } else {
        u32 ra = reg(a), rb = reg(b);
        putR(fc.vv, V0, ra, rb);
      }
      emitMaskVec(i);
      break;
    }
    case ::Op::IToF: putI(i->sign ? VFCVT_F_X : VFCVT_F_XU, v(i), reg(a), 0); break;
    case ::Op::FToI: putI(i->sign ? VFCVT_RTZ_X_F : VFCVT_RTZ_XU_F, v(i), reg(a), 0); break;
    case ::Op::VAll:
      if (!folded[i->id]) {
        u32 n = stopLanes(i);
        putI(SLTI, v(i), n, 0);
      }
      break;
    // the index of the first zero lane (defined when there is one)
    case ::Op::VFirst:
      stopMask(a);
      putI(VFIRST_M, v(i), V0, 0);
      break;
    // the whole register group, whatever vl is
    // the addend copied into d: vfmacc d, a, b (or a negated form); a factor
    // that ends here: vfmadd d, a, c
    case ::Op::FMA: {
      u32 neg = 0;
      Inst *fa = fmaArg(i, 0, neg), *fb = fmaArg(i, 1, neg), *fc = fmaArg(i, 2, neg);
      if (widenFma(i)) {
        u32 ra = reg(fa), rb = reg(fb), rc = reg(fc), s = lg(fa->size), L = lg(laneBytes(i->ty));
        putI(VMV1R_V, v(i), rc, (1 << lmul) - 1);
        revtype(fa, s, (i32)lmul - 1);
        MInst& m = putR(VFWMACC_VV, v(i), v(i), ra);
        m.nu = 3;
        m.r[3] = rb;
        m.imm = neg;
        revtype(fa, L, (i32)lmul);
        break;
      }
      bool vf = splat(fa) || splat(fb);
      if (vf && !splat(fa))
        std::swap(fa, fb);
      auto ends = [&](Inst* x) { return x->bb == i->bb && x->op != ::Op::Phi && x->op != ::Op::VSplat && realUsers(x) == 1; };
      bool madd = !ends(fc) && (ends(fb) || (!vf && ends(fa)));
      if (madd && !ends(fb))
        std::swap(fa, fb);
      u32 ra = reg(vf ? fa->args[0] : fa), rb = reg(fb), rc = reg(fc);
      if (madd)
        std::swap(rb, rc);
      putI(VMV1R_V, v(i), rc, (1 << lmul) - 1);
      MInst& m = putR(vf ? VFMACC_VF : VFMACC_VV, v(i), v(i), ra);
      m.nu = 3;
      m.r[3] = rb;
      m.imm = neg;
      m.aux = madd;
      break;
    }
    case ::Op::VStore: {
      if (i->imm >= 2) {
        segStore(i);
        break;
      }
      i64 sh = 0;
      bool clip = false;
      Inst *clipSrc = nullptr, *roundSrc = nullptr;
      if (fusedNarrowShr(b)) {
        sh = b->args[1]->imm;
        if (fusedNarrowRound(b, i, false, roundSrc)) {
          clip = usesVxrm = true;
          b = roundSrc;
        } else {
          b = b->args[0];
        }
      } else if (fusedNarrowClip(b, clipSrc)) {
        clip = true;
        if (fusedNarrowShr(clipSrc) && fusedNarrowRound(clipSrc, i, true, roundSrc)) {
          sh = clipSrc->args[1]->imm;
          usesVxrm = true;
          b = roundSrc;
        } else {
          b = clipSrc;
        }
      }
      u32 ra = reg(a), rv = reg(b), L = lg(laneBytes(b->ty)), s = lg(i->size);
      if (isC(i->args[2]))
        setSlpVl(L, (u32)i->args[2]->imm);
      // narrower elements: RVV 0.7.1 truncates in the store; 1.0 narrows by
      // vnsrl.wi (or vnclipu.wi for unsigned saturation) under half the SEW
      // and LMUL (vsetvli x0, x0 keeps vl)
      bool half = xthead() && isVecFloat(b->ty) && L > s;
      if (!xthead() || half) {
        for (u32 w = L; w > s; w--) {
          revtype(i, w - 1, (i32)lmul - (i32)(L - w + 1));
          u32 t = newV(RC_VEC);
          if (isVecFloat(b->ty))
            putI(VFNCVT_F_F, t, rv, 0);
          else
            putI(clip ? VNCLIPU_WI : VNSRL_WI, t, rv, w == L ? sh : 0);
          rv = t;
        }
      }
      putS((u16)(VSE8 + s), ra, rv, 0);
      if ((!xthead() || half) && L > s)
        revtype(i, L, (i32)lmul);
      break;
    }
    // vid.v under the body's vl and vtype, plus x
    case ::Op::VIota: {
      bool zero = isC(a) && a->imm == 0;
      u32 d = zero ? v(i) : newV(RC_VEC);
      MInst& m = putP(VID_V);
      m.nd = 1;
      m.r[0] = d;
      if (!zero) {
        u32 rs = reg(a);
        putR(VADD_VX, v(i), d, rs);
      }
      break;
    }
    // vl = VLMAX (rs1 zero, rd t1, a physical def so it stays), vtype valid for
    // the lane width; a splat behind its block's VLen gives the length back
    case ::Op::VSplat: {
      if (splatFolded(i))
        break;
      u32 rs = reg(a), L = lg(laneBytes(vt));
      putI(VSETVLI, T1, ZERO, vtype(L, (i32)lmul));
      putI(isVecFloat(vt) ? VFMV_V_F : VMV_V_X, v(i), rs, 0);
      if (curLen && slpSew < 0 && (curLen->bb == i->bb || (ensureDominators(&f), irDominates(&f, curLen->bb, i->bb))))
        setLen(curLen, T1);
      else if (slpSew >= 0) {
        slpSew = (i32)L;
        slpVl = 0;
      }
      break;
    }
    case ::Op::VPack: {
      bool fl = isVecFloat(vt);
      u32 n = i->args.n, L = lg(laneBytes(vt));
      setSlpVl(L, n);
      u32 cur = newV(RC_VEC);
      putI(fl ? VFMV_V_F : VMV_V_X, cur, reg(i->args[n - 1]), 0);
      for (u32 k = n - 1; k-- > 0;) {
        u32 dst = k ? newV(RC_VEC) : v(i);
        putR(fl ? VFSLIDE1UP_VF : VSLIDE1UP_VX, dst, cur, reg(i->args[k]));
        cur = dst;
      }
      break;
    }
    case ::Op::VSwap: {
      u32 L = lg(laneBytes(vt));
      setSlpVl(L, 2);
      u32 d = v(i), ra = reg(a);
      putI(VSLIDEDOWN_VI, d, ra, 1);
      MInst& m = putR(VSLIDEUP_VI, d, d, ra);
      m.imm = 1;
      break;
    }
    default: fatal("internal: no RVV form of vector '%s'", opName(i->op));
    }
  }

  void inst(Inst* i) override {
    if (isVecTy(i->ty) || i->op == ::Op::VLen || i->op == ::Op::VStore || i->op == ::Op::VAll ||
        i->op == ::Op::VFirst || i->op == ::Op::VLoaded || i->op == ::Op::VRed || i->op == ::Op::VExtract) {
      vinst(i);
      return;
    }
    Inst* a = i->args.n > 0 ? i->args[0] : nullptr;
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    Inst* fx;
    u32 lsb, width;
    bool sgn;
    // a field one shift, andi or sext.w does not take
    if (thbb() && bitField(i, 64, fx, lsb, width, sgn) && lsb + width < 64 && (sgn ? lsb || width != 32 : lsb || width > 11)) {
      putI(sgn ? TH_EXT : TH_EXTU, v(i), reg(fx), (lsb + width - 1) << 6 | lsb);
      return;
    }
    switch (i->op) {
    case ::Op::Const:
    case ::Op::Slot:
    case ::Op::Global:
    case ::Op::Func: break;
    case ::Op::CallRes: putMov(v(i), argReg(callSig(i->args[0]).rets[(u32)i->imm])); break;
    case ::Op::Sp: putMov(v(i), SP); break;
    case ::Op::Alloca: {
      u32 out = (mf.outArgs + 15) & ~15u;
      u32 t = newV(), sz = newV();
      putI(ADDI, t, reg(a), 15 + (i64)out);
      putI(ANDI, sz, t, -16);
      putR(SUB, SP, SP, sz).flags |= MF_SIDE;
      if (out)
        putI(ADDI, v(i), SP, out);
      else
        putMov(v(i), SP);
      break;
    }
    case ::Op::StackSave: putMov(v(i), SP); break;
    case ::Op::StackRestore: putMov(SP, reg(a)).flags |= MF_SIDE; break;
    case ::Op::AtomicRmw: stdAtomic(i, {ATOMIC_RMW, ATOMIC_CAS, A0, A0 + 1, A0 + 1, A0 + 2, A0}); break;
    case ::Op::AtomicCmpXchg: stdAtomic(i, {ATOMIC_RMW, ATOMIC_CAS, A0, A0 + 1, A0 + 1, A0 + 2, (exts & EXT_ZACAS) ? (u32)(A0 + 1) : (u32)A0}); break;
    case ::Op::Fp: putMov(v(i), S0); break;
    case ::Op::Arg: stdArg(i); break;
    // fmv.x.w sign extends on RV64: zero extended unless only the low word is read
    case ::Op::Bitcast:
      if (isFloatTy(i->ty)) {
        putI(FMV_FX, v(i), reg(a), fpFmt(i->ty));
        break;
      }
      if (w64 && a->ty == IT_F32 && (!i->lowBits || i->lowBits > 32)) {
        u32 t = newV();
        putI(FMV_XF, t, reg(a), fpFmt(a->ty));
        zext32(v(i), t);
      } else if (a->ty == IT_F16 && (!i->lowBits || i->lowBits > 16)) {
        u32 t = newV(), u = (zbb() || zbkb()) ? t : newV();
        putI(FMV_XF, t, reg(a), FMT_H);
        if (zbb() || zbkb())
          putI(ZEXTH, v(i), t, 0);
        else {
          putI(SLLI, u, t, XL - 16);
          putI(SRLI, v(i), u, XL - 16);
        }
      } else {
        putI(FMV_XF, v(i), reg(a), fpFmt(a->ty));
      }
      break;
    case ::Op::Add: {
      if (packInfo.n && packInfo[i->id].op) {
        u32 ra = reg(packInfo[i->id].lo), rb = reg(packInfo[i->id].hi);
        putR(packInfo[i->id].op, v(i), ra, rb);
        break;
      }
      if (mulAdd(i))
        break;
      if ((a->op == ::Op::Slot && isC(b)) || (b->op == ::Op::Slot && isC(a))) {
        Inst *s = a->op == ::Op::Slot ? a : b, *c = s == a ? b : a;
        if (c->imm >= -(1LL << 30) && c->imm <= (1LL << 30)) {
          MInst& m = putI(ADDI, v(i), SP, c->imm);
          m.flags = MF_FRAME;
          m.sym = (u32)s->imm;
          break;
        }
      }
      // Zba: (x << 1, 2 or 3) + y, .uw forms for zero-extended 32-bit x
      Inst *x = b->op == ::Op::Shl ? b : a, *y = x == b ? a : b;
      if (zba() && x->op == ::Op::Shl && isC(x->args[1]) && x->args[1]->imm >= 1 && x->args[1]->imm <= 3) {
        Inst* zx = zext32Of(x->args[0]);
        u32 rx = reg(zx ? zx : x->args[0]), ry = reg(y);
        putR((u16)((zx ? SH1ADDUW : SH1ADD) + x->args[1]->imm - 1), v(i), rx, ry);
      } else if (thba() && x->op == ::Op::Shl && isC(x->args[1]) && x->args[1]->imm >= 1 && x->args[1]->imm <= 3) {
        u32 rx = reg(x->args[0]), ry = reg(y);
        putR(TH_ADDSL, v(i), ry, rx).imm = x->args[1]->imm;
      } else if (zba() && !cImm(a) && !cImm(b) && (zext32Of(a) || zext32Of(b))) {
        Inst *zx = zext32Of(a) ? zext32Of(a) : zext32Of(b), *o = zext32Of(a) ? b : a;
        u32 rx = reg(zx), ro = reg(o);
        putR(ADDUW, v(i), rx, ro);
      } else {
        rri(ADD, ADDI, i, a, b, true);
      }
      break;
    }
    case ::Op::Sub:
      if (mulAdd(i))
        break;
      if (isC(b) && fits12(-b->imm))
        putI(ADDI, v(i), reg(a), -b->imm);
      else {
        u32 ra = reg(a), rb = reg(b);
        putR(SUB, v(i), ra, rb);
      }
      break;
    case ::Op::Mul:
    case ::Op::DivS:
    case ::Op::DivU:
    case ::Op::RemS:
    case ::Op::RemU: {
      if (absorbed(i))
        break;
      static const u16 ops[] = {MUL, DIV, DIVU, REM, REMU}, ops32[] = {MULW, DIVW, DIVUW, REMW, REMUW};
      u32 ra = reg(a), rb = reg(b), k = (u32)i->op - (u32)::Op::Mul;
      bool w = w64 && (i->op == ::Op::Mul ? i->lowBits && i->lowBits <= 32 : i->imm == 32);
      // the W forms sign extend: an unsigned result read in full is zero extended
      if (w && (i->op == ::Op::DivU || i->op == ::Op::RemU) && !(i->lowBits && i->lowBits <= 32)) {
        u32 t = newV();
        putR(ops32[k], t, ra, rb);
        zext32(v(i), t);
      } else {
        putR(w ? ops32[k] : ops[k], v(i), ra, rb);
      }
      break;
    }
    case ::Op::MulHU:
    case ::Op::MulHS: {
      u32 ra = reg(a), rb = reg(b);
      putR(i->op == ::Op::MulHS ? MULH : MULHU, v(i), ra, rb);
      break;
    }
    // Zicond: a ? b : y as czero.eqz b, a | czero.nez y, a (one of them for a 0 side)
    case ::Op::Select: {
      Inst* y = i->args[2];
      u32 c = 0;
      if (folded[a->id]) {
        Inst *ca = a->args[0], *cb2 = a->args[1];
        Inst* hx = nullptr;
        u32 hsh = 0;
        i64 himm = 0;
        bool hsgn = false;
        if (a->op == ::Op::FNe) {
          u32 ra = reg(ca), rb = reg(cb2);
          c = newV();
          putRI(FEQ, c, ra, rb, fpFmt(ca->ty));
          std::swap(b, y);
        } else if (a->op == ::Op::Eq || a->op == ::Op::Ne) {
          if (orcInfo.n && orcInfo[a->id].kind >= 5) {
            u32 t = emitOrcVal(orcInfo[a->id]);
            c = newV();
            putI(ADDI, c, t, 1);
          } else if (highTagShift(a, hx, hsh, himm, hsgn) && folded[(isC(ca) ? cb2 : ca)->id] == F_TAG) {
            u32 t = newV();
            putI(hsgn ? SRAI : SRLI, t, reg(hx), hsh);
            c = newV();
            putI(XORI, c, t, himm);
          } else if (isK0(cb2) || isK0(ca)) {
            c = reg(isK0(cb2) ? ca : cb2);
          } else {
            c = newV();
            if (isC(cb2) && fits12(cb2->imm))
              putI(XORI, c, reg(ca), cb2->imm);
            else if (isC(ca) && fits12(ca->imm))
              putI(XORI, c, reg(cb2), ca->imm);
            else if (isC(cb2) && fits12(-cb2->imm))
              putI(ADDI, c, reg(ca), -cb2->imm);
            else if (isC(ca) && fits12(-ca->imm))
              putI(ADDI, c, reg(cb2), -ca->imm);
            else {
              u32 ra = reg(ca), rb = reg(cb2);
              putR(XOR, c, ra, rb);
            }
          }
          if (a->op == ::Op::Eq)
            std::swap(b, y);
        } else {
          // LeS / LeU: use slti/sltiu when imm+1 fits, else slt/sltu(b, a) and swap arms
          bool sgn = a->op == ::Op::LeS;
          c = newV();
          if (isC(ca) != isC(cb2) && highImmCmp(a, !sgn, isC(ca), (u64)(isC(ca) ? ca : cb2)->imm, hsh, himm, hsgn)) {
            bool swapped = isC(ca);
            u32 t = newV();
            putI(hsgn ? SRAI : SRLI, t, reg(swapped ? cb2 : ca), hsh);
            if (!swapped) {
              bool maxv = sgn ? himm == INT64_MAX : (u64)himm == UINT64_MAX;
              i64 p1 = (i64)((u64)himm + 1);
              if (!maxv && fits12(p1)) {
                putI(sgn ? SLTI : SLTIU, c, t, p1);
              } else {
                u32 rk = newV();
                putI(ADDI, rk, ZERO, himm);
                putR(sgn ? SLT : SLTU, c, rk, t);
                std::swap(b, y);
              }
            } else {
              putI(sgn ? SLTI : SLTIU, c, t, himm);
              std::swap(b, y);
            }
          } else {
            bool maxv = isC(cb2) && (sgn ? cb2->imm == INT64_MAX : (u64)cb2->imm == UINT64_MAX);
            i64 p1 = isC(cb2) ? (i64)((u64)cb2->imm + 1) : 0;
            if (isC(cb2) && !maxv && fits12(p1)) {
              putI(sgn ? SLTI : SLTIU, c, reg(ca), p1);
            } else {
              u32 ra = reg(ca), rb = reg(cb2);
              putR(sgn ? SLT : SLTU, c, rb, ra);
              std::swap(b, y);
            }
          }
        }
      } else {
        Inst* cond = a;
        if ((a->op == ::Op::Eq || a->op == ::Op::Ne) && (isK0(a->args[1]) || isK0(a->args[0]))) {
          Inst* o = isK0(a->args[1]) ? a->args[0] : a->args[1];
          if (inReg(o)) {
            cond = o;
            if (a->op == ::Op::Eq)
              std::swap(b, y);
          }
        }
        c = reg(cond);
      }
      u32 d = v(i);
      if (exts & EXT_THCONDMOV) {
        bool keepB = isK0(y);
        u32 ra = reg(keepB ? y : b);
        putMov(d, reg(keepB ? b : y));
        putR3(keepB ? TH_MVEQZ : TH_MVNEZ, d, d, ra, c);
      } else if (isK0(y)) {
        putR(CZERO_EQZ, d, reg(b), c);
      } else if (isK0(b)) {
        putR(CZERO_NEZ, d, reg(y), c);
      } else if (isC(b) && isC(y) && (fits12(y->imm) || fits12(b->imm))) {
        bool useY = fits12(y->imm);
        i64 kbase = useY ? y->imm : b->imm;
        i64 diff = (i64)((u64)(useY ? b->imm : y->imm) - (u64)kbase);
        u32 t = newV(), z = newV();
        li(cb->insts, t, diff);
        putR(useY ? CZERO_EQZ : CZERO_NEZ, z, t, c);
        putI(ADDI, d, z, kbase);
      } else {
        auto tryDelta = [&](Inst* arm, Inst* base, u16 cz) {
          if ((arm->op == ::Op::Add || arm->op == ::Op::Or || arm->op == ::Op::Xor) &&
              (arm->args[0] == base || arm->args[1] == base)) {
            u32 rb = reg(base), rk = reg(arm->args[0] == base ? arm->args[1] : arm->args[0]), t = newV();
            putR(cz, t, rk, c);
            putR(arm->op == ::Op::Add ? ADD : arm->op == ::Op::Or ? OR
                                                                  : XOR,
                 d, rb, t);
            return true;
          }
          if (arm->op == ::Op::Sub && arm->args[0] == base) {
            u32 rb = reg(base), rk = reg(arm->args[1]), t = newV();
            putR(cz, t, rk, c);
            putR(SUB, d, rb, t);
            return true;
          }
          return false;
        };
        if (!tryDelta(b, y, CZERO_EQZ) && !tryDelta(y, b, CZERO_NEZ)) {
          u32 t = newV(), u = newV();
          putR(CZERO_EQZ, t, reg(b), c);
          putR(CZERO_NEZ, u, reg(y), c);
          putR(OR, d, t, u);
        }
      }
      break;
    }
    case ::Op::And: {
      if (orcInfo.n && (orcInfo[i->id].kind == 1 || orcInfo[i->id].kind == 2)) {
        u32 t = emitOrcVal(orcInfo[i->id]), m = reg(orcInfo[i->id].c80);
        putR(AND, v(i), t, m);
        break;
      }
      if (const Bit* r = bitAt(i)) {
        bitOp(i, *r);
        break;
      }
      if (logicNot(ANDN, i, a, b))
        break;
      // a low mask beyond andi's immediate: zero extension by zext.h / add.uw / shifts
      u32 lo = maskWidthOf(b);
      if (lo == 16 && (zbb() || zbkb())) {
        putI(ZEXTH, v(i), reg(a), 0);
        break;
      }
      if (lo == 32 && zba()) {
        u32 _h0 = reg(a);
        zext32(v(i), _h0);
        break;
      }
      if (lo > 11 && lo < XL) {
        if ((a->op == ::Op::ShrL || a->op == ::Op::ShrA) && isC(a->args[1]) && inReg(a->args[0])) {
          u32 s = (u32)a->args[1]->imm & (XL - 1);
          if (s && lo + s <= XL) {
            u32 r = reg(a->args[0]);
            if (lo + s < XL) {
              u32 t = newV();
              putI(SLLI, t, r, XL - lo - s);
              r = t;
            }
            putI(SRLI, v(i), r, XL - lo);
            break;
          }
        }
        u32 t = newV();
        putI(SLLI, t, reg(a), XL - lo);
        putI(SRLI, v(i), t, XL - lo);
        break;
      }
      rri(AND, ANDI, i, a, b, true);
      break;
    }
    case ::Op::Or:
    case ::Op::Xor: {
      bool x = i->op == ::Op::Xor;
      if (x && orcInfo.n && (orcInfo[i->id].kind == 3 || orcInfo[i->id].kind == 4)) {
        u32 t = emitOrcVal(orcInfo[i->id]), m = reg(orcInfo[i->id].c80);
        putR(ANDN, v(i), m, t);
        break;
      }
      if (packInfo.n && packInfo[i->id].op) {
        u32 ra = reg(packInfo[i->id].lo), rb = reg(packInfo[i->id].hi);
        putR(packInfo[i->id].op, v(i), ra, rb);
        break;
      }
      if (const Bit* r = bitAt(i))
        bitOp(i, *r);
      else if (!logicNot(x ? XNOR : ORN, i, a, b))
        rri(x ? XOR : OR, x ? XORI : ORI, i, a, b, true);
      break;
    }
    // Zbb and XTheadBb (by constants only), the generic expansion handles the others
    case ::Op::RotL:
    case ::Op::RotR: {
      u32 bits = (u32)i->imm;
      // the W forms sign extend, RotL and RotR zero extend unless only the
      // low 32 bits are read
      bool w = bits < XL, left = i->op == ::Op::RotL, fix = w && !(i->lowBits && i->lowBits <= 32);
      u32 d = fix ? newV() : v(i);
      if (isC(b)) {
        u32 s = (u32)b->imm & (bits - 1);
        if (left)
          s = (bits - s) & (bits - 1);
        putI(thbb() ? (w ? TH_SRRIW : TH_SRRI) : (w ? RORIW : RORI), d, reg(a), s);
      } else if (thbb()) {
        u32 ra = reg(a), rb = count(b, bits), n = newV(), hi = newV(), lo = newV();
        putR(w ? SUBW : SUB, n, ZERO, rb);
        putR(w ? SLLW : SLL, hi, ra, left ? rb : n);
        putR(w ? SRLW : SRL, lo, ra, left ? n : rb);
        putR(OR, d, hi, lo);
      } else {
        u32 ra = reg(a), rb = count(b, bits);
        putR(w ? (left ? ROLW : RORW) : (left ? ROL : ROR), d, ra, rb);
      }
      if (fix)
        zext32(v(i), d);
      break;
    }
    case ::Op::Bswap: {
      if (thbb() && i->imm == 32 && i->lowBits && i->lowBits <= 32) {
        putI(TH_REVW, v(i), reg(a), 0);
        break;
      }
      u32 t = (u32)i->imm == XL ? v(i) : newV();
      putI(thbb() ? TH_REV : REV8, t, reg(a), 0);
      if (i->imm < XL)
        putI(SRLI, v(i), t, XL - i->imm);
      break;
    }
    case ::Op::BitRev: {
      u32 bits = (u32)i->imm, ra = reg(a);
      if (bits == 8) {
        bool clean = (i->lowBits && i->lowBits <= 8) || (a->zeroAbove && a->zeroAbove <= 8);
        u32 t = clean ? v(i) : newV();
        putI(BREV8, t, ra, 0);
        if (!clean)
          putI(ANDI, v(i), t, 255);
      } else {
        u32 t = newV(), u = bits == XL ? v(i) : newV();
        putI(BREV8, t, ra, 0);
        putI(REV8, u, t, 0);
        if (bits < XL)
          putI(SRLI, v(i), u, XL - bits);
      }
      break;
    }
    // n XLEN or with Zbb 32, narrower counts are expand.cc's
    case ::Op::Clz: {
      u16 op = i->imm < XL ? CLZW : thbb() ? TH_FF1
                                           : CLZ;
      putI(op, v(i), reg(a), 0);
      break;
    }
    case ::Op::Ctz: putI(i->imm == XL ? CTZ : CTZW, v(i), reg(a), 0); break;
    case ::Op::Popcnt: putI(i->imm == XL ? CPOP : CPOPW, v(i), reg(a), 0); break;
    case ::Op::Clmul:
    case ::Op::ClmulH: {
      u32 n = (u32)i->imm, ra = reg(a), rb = reg(b);
      if (n == XL) {
        putR(i->op == ::Op::Clmul ? CLMUL : CLMULH, v(i), ra, rb);
      } else {
        u32 za = newV(), zb = newV(), p = newV();
        zext32(za, ra);
        zext32(zb, rb);
        putR(CLMUL, p, za, zb);
        if (i->op == ::Op::Clmul)
          zext32(v(i), p);
        else
          putI(SRLI, v(i), p, 32);
      }
      break;
    }
    case ::Op::Abs: {
      u32 ra = reg(a), t = newV();
      putR(SUB, t, ZERO, ra);
      putR(MAX, v(i), ra, t);
      break;
    }
    case ::Op::SMin:
    case ::Op::SMax:
    case ::Op::UMin:
    case ::Op::UMax: {
      static const u16 ops[] = {MIN, MAX, MINU, MAXU};
      u32 ra = reg(a), rb = reg(b);
      putR(ops[(u32)i->op - (u32)::Op::SMin], v(i), ra, rb);
      break;
    }
    case ::Op::Shl:
    case ::Op::ShrL:
    case ::Op::ShrA: {
      static const u16 rr[] = {SLL, SRL, SRA}, ri[] = {SLLI, SRLI, SRAI};
      int k = (int)i->op - (int)::Op::Shl;
      if (zbs() && i->op == ::Op::Shl && isC(a) && a->imm == 1 && !isC(b)) {
        u32 rn = count(b);
        putR(BSET, v(i), ZERO, rn);
        break;
      }
      // a 32-bit zero/sign extended value shifted right by 1 to 31: srliw/sraiw of the value
      if (i->op == ::Op::ShrL && isC(b) && b->imm >= 1 && b->imm <= 31) {
        if (Inst* x = zext32Of(a)) {
          putI(SRLIW, v(i), reg(x), b->imm);
          break;
        }
      }
      if (i->op == ::Op::ShrA && isC(b) && w64 && b->imm >= 1 && b->imm <= 31 && a->op == ::Op::SExt && a->imm == 32) {
        putI(SRAIW, v(i), reg(a->args[0]), b->imm);
        break;
      }
      if (w64 && !isC(b) && b->zeroAbove && b->zeroAbove <= 5) {
        if (i->op == ::Op::ShrA && a->op == ::Op::SExt && a->imm == 32) {
          u32 rx = reg(a->args[0]), rb = count(b, 32);
          putR(SRAW, v(i), rx, rb);
          break;
        }
        if (i->op == ::Op::ShrL && i->lowBits && i->lowBits <= 32) {
          if (Inst* x = zext32Of(a)) {
            u32 rx = reg(x), rb = count(b, 32);
            putR(SRLW, v(i), rx, rb);
            break;
          }
        }
        if (i->op == ::Op::Shl && i->lowBits && i->lowBits <= 32) {
          u32 ra = reg(a), rb = count(b, 32);
          putR(SLLW, v(i), ra, rb);
          break;
        }
      }
      if (i->op == ::Op::Shl && zba() && isC(b)) {
        if (Inst* zx = zext32Of(a)) {
          putI(SLLIUW, v(i), reg(zx), b->imm & 63);
          break;
        }
      }
      if (isC(b))
        putI(ri[k], v(i), reg(a), b->imm & (XL - 1));
      else {
        u32 ra = reg(a), rb = count(b);
        putR(rr[k], v(i), ra, rb);
      }
      break;
    }
    case ::Op::Neg: putR(SUB, v(i), ZERO, reg(a)); break;
    case ::Op::Not:
      if ((zbb() || zbkb()) && a->op == ::Op::Xor && !bitAt(a)) {
        u32 ra = reg(a->args[0]), rb = reg(a->args[1]);
        putR(XNOR, v(i), ra, rb);
      } else {
        putI(XORI, v(i), reg(a), -1);
      }
      break;
    case ::Op::Eq:
    case ::Op::Ne:
    case ::Op::LtS:
    case ::Op::LeS:
    case ::Op::LtU:
    case ::Op::LeU:
      if (!folded[i->id])
        setcc(i, i->op, a, b);
      break;
    case ::Op::SExt: ext(i, a, true); break;
    case ::Op::ZExt: ext(i, a, false); break;
    case ::Op::Load:
      if (zfaMove.n && zfaMove[i->id].kind) {
        const ZfaMove& zm = zfaMove[i->id];
        if (zm.kind == 1)
          putI(FMV_XF, v(i), reg(zm.a), FMT_S);
        else if (zm.kind == 2)
          putI(FMVH_X_D, v(i), reg(zm.a), FMT_D);
        else {
          u32 rlo = reg(zm.a), rhi = reg(zm.b);
          putRI(FMVP_D_X, v(i), rlo, rhi, FMT_D);
        }
        break;
      }
      // lw has a compressed form, lwu none
      if (w64 && i->ty == IT_W && i->size == 4 && i->lowBits && i->lowBits <= 32)
        i->sign = true;
      stdLoad(i);
      break;
    case ::Op::Store: stdStore(i); break;
    case ::Op::Prefetch: {
      // the offset field holds multiples of 32 only
      Addr r = address(a, 1);
      MInst m = mP(PREFETCH);
      m.nu = 1;
      bool fold = r.slot < 0 && !r.index && fits12(r.disp) && !(r.disp & 31);
      m.r[0] = fold ? reg(r.base) : reg(a);
      m.imm = (fold ? r.disp : 0) | (i->imm ? 3 : 1);
      put(m);
      break;
    }
    case ::Op::Call:
    case ::Op::CallInd:
      resetSlp();
      call(i);
      break;
    case ::Op::Syscall:
      resetSlp();
      syscall(i);
      break;
    case ::Op::Br: {
      putBr(P_J, i->tgt[0]->id);
      break;
    }
    case ::Op::CondBr: branch(i); break;
    // the table holds the targets' offsets from its start
    case ::Op::JumpTable:
      stdJumpTable(i, {P_LAB, LW, ADD, P_JR, zba() || thba() ? (u16)0 : (u16)SLLI,
                       zba() ? (u16)SH2ADD : thba() ? (u16)TH_ADDSL
                                                    : (u16)0,
                       0,
                       thba() ? (u8)JT_SH2_BASE : (u8)0, thba() ? 2 : 0});
      break;
    case ::Op::Ret: stdRet(i, P_RET); break;
    default: fatal("internal: unexpected '%s' for this target", opName(i->op));
    }
  }

  void entry() override { stdEntry(P_ENTRY); }
};

RIVR_NOINLINE static void collectVecDefs(Inst* i, const Vec<i32>& vid, u64* dst) {
  if (i->op == ::Op::VLoad && i->imm >= 2) {
    for (Inst* u : i->users)
      if (u->op == ::Op::VField && vid[u->id] >= 0) {
        u32 k = (u32)vid[u->id];
        dst[k / 64] |= 1ull << (k % 64);
      }
  } else if (i->op != ::Op::VField && vid[i->id] >= 0) {
    u32 k = (u32)vid[i->id];
    dst[k / 64] |= 1ull << (k % 64);
  }
}

RIVR_NOINLINE static void collectVecUses(Inst* i, const Sel& sel, const Vec<i32>& vid, u64* dst, const u64* skip) {
  if (i->op == ::Op::DbgValue || i->op == ::Op::Phi || i->op == ::Op::VField || sel.vmulFused[i->id])
    return;
  if (i->op == ::Op::VSplat && splatFolded(i))
    return;
  if (i->op == ::Op::Not && (Sel::notTested(i) || Sel::fusedEq(i->args[0]) || vecNotFused(i, sel.exts)))
    return;
  if ((i->op == ::Op::Eq || i->op == ::Op::LtS || i->op == ::Op::LtU) && (Sel::fusedEq(i) || sel.fusedMaskAcc(i)))
    return;
  auto addArg = [&](Inst* a) {
    if (vid[a->id] >= 0) {
      u32 k = (u32)vid[a->id];
      if (!skip || !(skip[k / 64] >> (k % 64) & 1))
        dst[k / 64] |= 1ull << (k % 64);
    }
  };
  auto stopUses = [&](Inst* x) {
    bool nx = x->op == ::Op::Not;
    Inst* e = nx ? x->args[0] : x;
    if (Sel::fusedEq(e)) {
      addArg(e->args[0]);
      addArg(e->args[1]);
    } else {
      addArg(e);
    }
  };
  if (i->op == ::Op::VAll || i->op == ::Op::VFirst) {
    stopUses(i->args[0]);
    return;
  }
  if (i->op == ::Op::CondBr && i->args[0]->op == ::Op::VAll) {
    stopUses(i->args[0]->args[0]);
    return;
  }
  if ((i->op == ::Op::Sub || i->op == ::Op::Add) && isVecTy(i->ty) && !isVecFloat(i->ty)) {
    Inst *a = i->args[0], *b = i->args[1];
    Inst* c = i->op == ::Op::Sub ? (sel.fusedMaskAcc(b) ? b : nullptr)
                                 : (sel.fusedMaskAcc(a) ? a : sel.fusedMaskAcc(b) ? b
                                                                                  : nullptr);
    if (c) {
      addArg(c->args[0]);
      addArg(c->args[1]);
    }
  }
  if (i->op == ::Op::And)
    for (Inst* a : i->args)
      if (vecNotFused(a, sel.exts))
        addArg(a->args[0]);
  // A fused multiply has no result register. Its inputs live until
  // the multiply-accumulate, across the copy of the accumulator.
  if (Inst* mul = sel.vmacMul[i->id])
    for (Inst* a : mul->args)
      addArg(a);
  if (i->op == ::Op::Shl && sel.vwidenShl[i->id] == 3)
    for (Inst* a : i->args[1]->args)
      addArg(a);
  for (Inst* a : i->args)
    addArg(a);
}

// maximum simultaneously live RVV register groups across f, accounting for
// folded splats/compares, segment fields, narrowing/widening temps and phis
RIVR_NOINLINE static u32 vecMaxLive(IRFunc& f, const Sel& sel) {
  auto isVecVal = [&](Inst* i) {
    if (!isVecTy(i->ty) || sel.vmulFused[i->id])
      return false;
    if (i->op == ::Op::VLoad && i->imm >= 2)
      return false;
    if (i->op == ::Op::VSplat && splatFolded(i))
      return false;
    if (i->op == ::Op::Not && (Sel::notTested(i) || Sel::fusedEq(i->args[0]) || vecNotFused(i, sel.exts)))
      return false;
    if ((i->op == ::Op::Eq || i->op == ::Op::LtS || i->op == ::Op::LtU) && (Sel::fusedEq(i) || sel.fusedMaskAcc(i)))
      return false;
    return true;
  };
  Vec<i32> vid;
  vid.assign(f.nextId, -1);
  u32 nv = 0;
  for (Block* b : f.blocks)
    for (Inst* i : b->insts)
      if (isVecVal(i))
        vid[i->id] = (i32)nv++;
  if (!nv)
    return 0;

  u32 nb = f.blocks.n, W = (nv + 63) / 64;
  auto setBit = [&](Vec<u64>& v, u32 row, u32 bit) { v[row * W + bit / 64] |= 1ull << (bit % 64); };

  Vec<u64> use, def, phiDef, liveIn, liveOut;
  use.resize(nb * W);
  def.resize(nb * W);
  phiDef.resize(nb * W);
  liveIn.resize(nb * W);
  liveOut.resize(nb * W);
  for (Block* b : f.blocks) {
    u32 bi = b->id;
    for (Inst* i : b->insts) {
      if (i->op == ::Op::Phi) {
        if (vid[i->id] >= 0) {
          setBit(def, bi, (u32)vid[i->id]);
          setBit(phiDef, bi, (u32)vid[i->id]);
        }
        continue;
      }
      collectVecUses(i, sel, vid, &use[bi * W], &def[bi * W]);
      collectVecDefs(i, vid, &def[bi * W]);
    }
  }

  for (bool ch = true; ch;) {
    ch = false;
    for (u32 bi = nb; bi-- > 0;) {
      Block* b = f.blocks[bi];
      for (Block* s : b->succs) {
        u32 si = s->id;
        for (u32 w = 0; w < W; w++) {
          u64 v = liveIn[si * W + w] & ~phiDef[si * W + w];
          if ((liveOut[bi * W + w] | v) != liveOut[bi * W + w]) {
            liveOut[bi * W + w] |= v;
            ch = true;
          }
        }
        for (Inst* p : s->insts) {
          if (p->op != ::Op::Phi)
            break;
          if (vid[p->id] < 0)
            continue;
          for (u32 k = 0; k < s->preds.n && k < p->args.n; k++)
            if (s->preds[k] == b && vid[p->args[k]->id] >= 0) {
              u32 idx = (u32)vid[p->args[k]->id];
              u64 bit = 1ull << (idx % 64);
              if (!(liveOut[bi * W + idx / 64] & bit)) {
                liveOut[bi * W + idx / 64] |= bit;
                ch = true;
              }
            }
        }
      }
      for (u32 w = 0; w < W; w++) {
        u64 v = use[bi * W + w] | (liveOut[bi * W + w] & ~def[bi * W + w]);
        if (v != liveIn[bi * W + w]) {
          liveIn[bi * W + w] = v;
          ch = true;
        }
      }
    }
  }

  auto pop = [&](const Vec<u64>& v) {
    u32 n = 0;
    for (u64 w : v)
      n += (u32)__builtin_popcountll(w);
    return n;
  };
  u32 best = 0;
  Vec<u64> live, dmask, umask, tmp;
  live.resize(W);
  dmask.resize(W);
  umask.resize(W);
  tmp.resize(W);
  for (Block* b : f.blocks) {
    u32 bi = b->id;
    for (u32 w = 0; w < W; w++)
      live[w] = liveOut[bi * W + w];
    u32 phiTmp = 0;
    for (Block* s : b->succs) {
      u32 k = 0;
      for (Inst* p : s->insts) {
        if (p->op != ::Op::Phi)
          break;
        if (vid[p->id] >= 0)
          k++;
      }
      if (k > phiTmp)
        phiTmp = k;
    }
    u32 exitLive = pop(live) + phiTmp;
    if (exitLive > best)
      best = exitLive;
    for (u32 j = b->insts.n; j-- > 0;) {
      Inst* i = b->insts[j];
      if (i->op == ::Op::Phi)
        break;
      dmask.fill(0);
      umask.fill(0);
      collectVecDefs(i, vid, dmask.p);
      collectVecUses(i, sel, vid, umask.p, nullptr);
      u32 extra = 0;
      if (i->op == ::Op::VLoad) {
        if (Sel::lg(laneBytes(i->ty)) > Sel::lg(i->size))
          extra = 1;
      } else if (i->op == ::Op::VStore) {
        u32 L = Sel::lg(laneBytes(i->args[1]->ty)), s = Sel::lg(i->size);
        if (L > s)
          extra = i->imm >= 2 ? (u32)i->imm + (L - s > 1 ? 1u : 0u) : (L - s > 1 ? 2u : 1u);
      } else if (i->op == ::Op::VRed) {
        u32 lb = laneBytes(i->args[0]->ty);
        extra = i->aux != 1 || lb == 8 || (lb == 4 && (sel.exts & EXT_ZVE32F)) ? 2u : (lb == 1 ? 3u : 1u);  // exactSum
      } else if (i->op == ::Op::VFirst) {
        extra = 1;
      } else if (i->op == ::Op::VIota && !(i->args[0]->op == ::Op::Const && i->args[0]->imm == 0)) {
        extra = 1;
      } else if (i->op == ::Op::VPack || i->op == ::Op::VSwap || (i->op == ::Op::VExtract && i->imm)) {
        extra = 1;
      }
      bool overlap = i->op == ::Op::FMA || sel.vmacMul[i->id] || sel.vwidenMul[i->id] || sel.vwidenAdd[i->id] ||
                     sel.vwidenShl[i->id] || (i->op == ::Op::VLoad && i->imm >= 2) ||
                     (i->op == ::Op::FMul && (i->ty == IT_VF32 || i->ty == IT_VF64));
      u32 cur = 0;
      if (overlap) {
        for (u32 w = 0; w < W; w++)
          tmp[w] = live[w] | dmask[w] | umask[w];
        cur = pop(tmp);
      } else {
        for (u32 w = 0; w < W; w++)
          tmp[w] = live[w] | dmask[w];
        u32 after = pop(tmp);
        for (u32 w = 0; w < W; w++)
          tmp[w] = (live[w] & ~dmask[w]) | umask[w];
        u32 before = pop(tmp);
        cur = after > before ? after : before;
      }
      if (cur + extra > best)
        best = cur + extra;
      for (u32 w = 0; w < W; w++)
        live[w] = (live[w] & ~dmask[w]) | umask[w];
    }
  }
  return best;
}

}  // namespace

// forward dataflow elimination of redundant ZERO/ZERO, VLMAX, and constant-AVL vsetvli;
// aux: nothing reads t1 (after allocation it may be a length spilled and computed again)
RIVR_NOINLINE void elimRedundantVsetvli(MFunc& mf, bool preAlloc) {
  u32 nb = mf.blocks.n;
  if (!nb)
    return;
  u32 nv = preAlloc && mf.nvregs > VREG0 ? mf.nvregs - VREG0 : 0;
  Vec<u8> cdef;
  Vec<i64> cval;
  Vec<u32> cuse;
  if (nv) {
    cdef.assign(nv, 0);
    cval.resize(nv);
    cuse.assign(nv, 0);
    for (const MBlock& b : mf.blocks)
      for (const MInst& m : b.insts) {
        if (m.flags & MF_DBG)
          continue;
        for (u32 d = 0; d < m.nd; d++)
          if (m.r[d] >= VREG0) {
            u32 vi = m.r[d] - VREG0;
            if (m.op == ADDI && m.r[1] == ZERO && !(m.flags & (MF_FRAME | MF_INARG | MF_DATA)) && !cdef[vi]) {
              cdef[vi] = 1;
              cval[vi] = m.imm;
            } else {
              cdef[vi] = 2;
            }
          }
        for (u32 u = m.nd; u < (u32)(m.nd + m.nu); u++)
          if (m.r[u] >= VREG0)
            cuse[m.r[u] - VREG0]++;
      }
  }
  struct VlState {
    u8 kind = 0;  // 0 unvisited, 1 VLMAX(vt), 2 unknown, 3 constAVL(vt, avl), 4 vtypeOnly(vt), 5 vsetvli zero, avl, vt changes nothing
    u32 vt = 0;
    i64 avl = 0;
    bool operator==(const VlState& o) const { return kind == o.kind && vt == o.vt && avl == o.avl; }
  };
  auto meet = [](VlState a, VlState b) -> VlState {
    if (!a.kind)
      return b;
    if (!b.kind)
      return a;
    if (a.kind == 2 || b.kind == 2 || a.vt != b.vt)
      return {2, 0, 0};
    if (a.kind == b.kind && ((a.kind != 3 && a.kind != 5) || a.avl == b.avl))
      return a;
    return {4, a.vt, 0};
  };
  auto step = [&](const MInst& m, VlState& st, u32& vlReg, VlState& vlSt) -> bool {
    if (m.flags & MF_DBG)
      return false;
    if (m.op == CSRR_VL) {
      if (st.kind == 1 || st.kind == 3) {
        vlReg = m.r[0];
        vlSt = st;
      } else {
        vlReg = 0;
      }
      return false;
    }
    if (m.op == VSETVLI) {
      u32 rd = m.r[0], rs1 = m.r[1], vt = (u32)m.imm;
      const bool same = vlReg && rs1 == vlReg && (vlSt.kind == 1 || vlSt.kind == 3) && vt == vlSt.vt;
      if (rd == vlReg)
        vlReg = 0;
      if (rs1 == ZERO && rd == ZERO) {
        if (st.kind && st.kind != 2 && st.vt == vt)
          return true;
        st = {4, vt, 0};
        return false;
      }
      if (rs1 == ZERO && rd != ZERO) {
        bool red = rd == T1 && (preAlloc || m.aux) && st.kind == 1 && st.vt == vt;
        st = {1, vt, 0};
        return red;
      }
      if (nv && rs1 >= VREG0 && rs1 - VREG0 < nv && cdef[rs1 - VREG0] == 1) {
        i64 avl = cval[rs1 - VREG0];
        bool red = rd == T1 && st.kind == 3 && st.vt == vt && st.avl == avl;
        st = {3, vt, avl};
        return red;
      }
      if (rd == ZERO && st.kind == 5 && st.vt == vt && st.avl == (i64)rs1)
        return true;
      if (same)
        st = vlSt;
      else
        st = {5, vt, (i64)(rd == ZERO ? rs1 : rd)};
      return false;
    }
    if (m.op >= VLE8FF && m.op <= VLE64FF) {
      if (st.kind && st.kind != 2)
        st = {4, st.vt, 0};
      vlReg = 0;
      return false;
    }
    if (m.op == P_CALL || m.op == P_CALLR || m.op == P_TAIL || m.op == ECALL || m.op == OP_ASM) {
      st = {2, 0, 0};
      vlReg = 0;
      return false;
    }
    for (u32 d = 0; d < m.nd; d++) {
      if (vlReg && m.r[d] == vlReg)
        vlReg = 0;
      if (st.kind == 5 && m.r[d] == (u32)st.avl)
        st = {4, st.vt, 0};
    }
    return false;
  };
  auto end = [&](u32 b, VlState st) {
    VlState vlSt;
    u32 vlReg = 0;
    for (const MInst& m : mf.blocks[b].insts)
      step(m, st, vlReg, vlSt);
    return st;
  };
  Vec<VlState> in;
  solveForward(mf, VlState{2, 0, 0}, in, end, meet);
  for (u32 bi = 0; bi < nb; bi++) {
    if (!in[bi].kind)
      continue;
    MBlock& b = mf.blocks[bi];
    VlState st = in[bi], vlSt;
    u32 vlReg = 0, w = 0;
    for (u32 j = 0; j < b.insts.n; j++) {
      const MInst& m = b.insts[j];
      if (step(m, st, vlReg, vlSt)) {
        if (nv && m.r[1] >= VREG0 && w > 0 && b.insts[w - 1].op == ADDI && b.insts[w - 1].r[0] == m.r[1] &&
            cuse[m.r[1] - VREG0] == 1)
          w--;
        continue;
      }
      b.insts[w] = m;
      if (preAlloc && m.op == VSETVLI && m.r[0] == T1)
        b.insts[w].aux = 1;
      w++;
    }
    b.insts.n = w;
  }
}

void RISCV::isel(IRModule& m, IRFunc& f, MFunc& mf) {
  Sel s(m, f, mf, ext, this);
  s.tgt = this;
  // the largest register groups the function's simultaneous live vector values fit in
  u32 need = s.hasVec ? vecMaxLive(f, s) : 0;
  if (need) {
    static const u32 groups[] = {31, 15, 7, 3};
    u32 l = countof(groups) - 1;
    while (l && groups[l] < need)
      l--;
    // cap LMUL where high register-group width hurts non-renamed RVV pipes:
    // narrow strided loads/stores (m2) and 64-bit float loops (m4)
    u32 cap = l;
    bool wideSeg = false, hasVLen = false, single = true;
    for (Block* b : f.blocks)
      for (Inst* i : b->insts) {
        if (i->dead)
          continue;
        if (i->op == ::Op::VLen) {
          hasVLen = true;
          single &= i->aux == 1;
        }
        if (s.xthead() && i->size == 2 && (s.isF16Load(i) || (i->op == ::Op::VStore && i->args[1]->ty == IT_VF32)))
          s.halves = true;
        if ((i->op == ::Op::VLoad || i->op == ::Op::VStore) && i->imm >= 2) {
          u8 vt = i->op == ::Op::VLoad ? i->ty : i->args[1]->ty;
          if (laneBytes(vt) <= 2 && cap > 1)
            cap = 1;
          if (i->op == ::Op::VLoad) {
            u32 bytes = (u32)i->imm * i->size;
            if ((bytes == 2 || bytes == 4 || (bytes == 8 && !s.xthead())) && Sel::lg(bytes) == Sel::lg(laneBytes(vt)) + 1) {
              bool allU = true;
              for (Inst* u : i->users)
                if (u->op == ::Op::VField && u->sign)
                  allU = false;
              if (allU)
                wideSeg = true;
            }
          }
        }
        if (i->ty == IT_VF64 && cap > 2)
          cap = 2;
      }
    // lengths every register holds need no groups
    if (single)
      cap = 0;
    if (hasVLen && s.halves && !cap)
      cap = 1;
    if (wideSeg && need <= 15) {
      if (cap > 2)
        cap = 2;
      while (cap && groups[cap + 1] < need)
        cap--;
    } else {
      wideSeg = false;
    }
    l = cap;
    s.lmul = l;
    s.vecNeed = need;
    s.wideSeg = wideSeg;
    u32 step = 1u << (l + (wideSeg ? 1u : 0u));
    for (u32 r = step; r < 32; r += step)
      if (r != 16 && r != 24)  // the scratch registers
        mf.order[RC_VEC].push(V0 + r);
  }
  if (f.hasAlloca)
    reserveRegs(mf, RC_INT, S0);
  s.run();
  for (u32 slot : s.zfaDeadSlots) {
    mf.slots[slot].size = 0;
    for (DbgVar& dv : f.dbgVars)
      if (dv.slot == (i32)slot)
        dv.slot = -1;
  }
  if (s.usesVxrm && mf.blocks.n) {
    MInst vx = mI(CSRWI_VXRM, ZERO, ZERO, 0x00A);
    Vec<MInst>& e = mf.blocks[0].insts;
    u32 pos = e.n && e[0].op == P_ENTRY ? 1 : 0;
    e.insert(pos, vx);
    for (MBlock& b : mf.blocks)
      for (u32 j = 0; j < b.insts.n; j++) {
        u16 op = b.insts[j].op;
        if (op == P_CALL || op == P_CALLR || op == ECALL || op == OP_ASM)
          b.insts.insert(++j, vx);
      }
  }
  if (need)
    elimRedundantVsetvli(mf, true);
}

}  // namespace riscv
