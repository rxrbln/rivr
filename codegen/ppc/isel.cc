// rivr - PowerPC 64 instruction selection
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "ppc.h"
#include "codegen/isel.h"

namespace ppc {

RIVR_NOINLINE void li(Vec<MInst>& out, u32 rd, i64 v, bool isa31) {
  auto orImm = [&](u16 op, u32 imm) {
    pushI(out, op, rd, rd, imm);
  };
  if (fits16(v)) {
    MInst& m = pushI(out, LI, rd, 0, v);
    m.nu = 0;
    return;
  }
  if (v >= INT32_MIN && v <= INT32_MAX && !(v & 0xffff)) {
    MInst& m = pushI(out, LIS, rd, 0, (i16)(v >> 16));
    m.nu = 0;
    return;
  }
  if (isa31 && fits34(v)) {
    MInst& m = pushI(out, PADDI, rd, 0, v);
    m.nu = 0;
    return;
  }
  if (v >= INT32_MIN && v <= INT32_MAX) {
    MInst& m = pushI(out, LIS, rd, 0, (i16)(v >> 16));
    m.nu = 0;
    orImm(ORI, (u32)(v & 0xffff));
    return;
  }
  if ((u64)v >= 0xffff8000ull && (u64)v <= 0xffffffffull) {
    MInst& m = pushI(out, LI, rd, 0, (i16)v);
    m.nu = 0;
    pushI(out, CLRLDI, rd, rd, 32);
    return;
  }
  li(out, rd, (i32)(v >> 32), isa31);
  if (v >> 32)
    pushI(out, SLDI, rd, rd, 32);
  if ((v >> 16) & 0xffff)
    orImm(ORIS, (u32)((v >> 16) & 0xffff));
  if (v & 0xffff)
    orImm(ORI, (u32)(v & 0xffff));
}

// VSX's floats and 32-bit products, the integer and conversion rows, AltiVec's floats:
// POWER8 takes the first two parts, AltiVec (32-bit) the last two
static constexpr VecForm vecForms[] = {
    {::Op::Mul, VL_32, VS_BIN, VMULUWM},
    {::Op::FAdd, VL_F32, VS_BIN, XVADDSP},
    {::Op::FAdd, VL_F64, VS_BIN, XVADDDP},
    {::Op::FSub, VL_F32, VS_BIN, XVSUBSP},
    {::Op::FSub, VL_F64, VS_BIN, XVSUBDP},
    {::Op::FMul, VL_F32, VS_BIN, XVMULSP},
    {::Op::FMul, VL_F64, VS_BIN, XVMULDP},
    {::Op::FDiv, VL_F32, VS_BIN, XVDIVSP},
    {::Op::FDiv, VL_F64, VS_BIN, XVDIVDP},
    {::Op::FNeg, VL_F32, VS_UN, XVNEGSP},
    {::Op::FNeg, VL_F64, VS_UN, XVNEGDP},
    {::Op::FAbs, VL_F32, VS_UN, XVABSSP},
    {::Op::FAbs, VL_F64, VS_UN, XVABSDP},
    {::Op::FSqrt, VL_F32, VS_UN, XVSQRTSP},
    {::Op::FSqrt, VL_F64, VS_UN, XVSQRTDP},
    {::Op::FEq, VL_F32, VS_BIN, XVCMPEQSP},
    {::Op::FLt, VL_F32, VS_REV, XVCMPGTSP},
    {::Op::FLe, VL_F32, VS_REV, XVCMPGESP},
    {::Op::FEq, VL_F64, VS_BIN, XVCMPEQDP},
    {::Op::FLt, VL_F64, VS_REV, XVCMPGTDP},
    {::Op::FLe, VL_F64, VS_REV, XVCMPGEDP},
    {::Op::FMin, VL_F32, VS_BIN, XVMINSP},
    {::Op::FMax, VL_F32, VS_BIN, XVMAXSP},
    {::Op::FMin, VL_F64, VS_BIN, XVMINDP},
    {::Op::FMax, VL_F64, VS_BIN, XVMAXDP},
    // integer rows with imm 1 are indexed by lg(laneBytes) in vecPut
    {::Op::Add, VL_INT, VS_BIN, VADDUBM, 1},
    {::Op::UAddSat, VL_8 | VL_16 | VL_32, VS_BIN, VADDUBS, 1},
    {::Op::UAvg, VL_8 | VL_16, VS_BIN, VAVGUB, 1},
    {::Op::UAbd, VL_8 | VL_16 | VL_32, VS_BIN, VABSDUB, 1},
    {::Op::SMin, VL_INT, VS_BIN, VMINSB, 1},
    {::Op::SMax, VL_INT, VS_BIN, VMAXSB, 1},
    {::Op::UMin, VL_INT, VS_BIN, VMINUB, 1},
    {::Op::UMax, VL_INT, VS_BIN, VMAXUB, 1},
    {::Op::Sub, VL_INT, VS_BIN, VSUBUBM, 1},
    {::Op::Neg, VL_INT, VS_NEG, VSUBUBM, 1},
    {::Op::Shl, VL_INT, VS_SHIFT, VSLB},
    {::Op::ShrL, VL_INT, VS_SHIFT, VSRB},
    {::Op::ShrA, VL_INT, VS_SHIFT, VSRAB},
    {::Op::RotL, VL_INT, VS_ROTL, VRLB},
    {::Op::RotR, VL_INT, VS_ROTL, VRLB},
    {::Op::And, VL_INT | VL_FLOAT, VS_BIN, VAND},
    {::Op::Or, VL_INT | VL_FLOAT, VS_BIN, VOR},
    {::Op::Xor, VL_INT | VL_FLOAT, VS_BIN, VXOR},
    {::Op::Not, VL_INT | VL_FLOAT, VS_SELF, VNOR},
    {::Op::IToF, VL_F32, VS_UN, VCFSX},
    {::Op::FToI, VL_32, VS_UN, VCTSXS},
    {::Op::FEq, VL_F32, VS_BIN, VCMPEQFP},
    {::Op::FLt, VL_F32, VS_REV, VCMPGTFP},
    {::Op::FLe, VL_F32, VS_REV, VCMPGEFP},
    {::Op::FMin, VL_F32, VS_BIN, VMINFP},
    {::Op::FMax, VL_F32, VS_BIN, VMAXFP},
    {::Op::FAdd, VL_F32, VS_BIN, VADDFP},
    {::Op::FSub, VL_F32, VS_BIN, VSUBFP},
};
static constexpr u32 rowOf(u16 mop) {
  u32 k = 0;
  while (vecForms[k].mop != mop)
    k++;
  return k;
}
// the VSX part ends at the first integer row, AltiVec's floats follow the last
constexpr u32 NVEC = countof(vecForms), NVSXF = rowOf(VADDUBM), NVMXF = NVEC - rowOf(VCMPEQFP);

namespace {

static const MemOps memOpTable = {{{LBZ, LHZ, LWZ, LD}, {LBZ, LHA, LWA, LD}}, {STB, STH, STW, STD}, {LXSIHZX, LFS, LFD}, {STXSIHX, STFS, STFD}};

struct Sel : ISel {
  bool w32, be, pic;
  u32 ext;
  PPC& T;
  bool sx, sr;  // Target::slowSextLoad, slowRecord
  Sel(IRModule& m, IRFunc& fn, MFunc& out, PPC& t, bool p)
      : ISel(m, fn, out), w32(t.w32), be(t.bigEndian), pic(p), ext(t.ext), T(t), sx(t.slowSextLoad), sr(t.slowRecord) {
    memOps = memOpTable;
    if (w32)
      memOps.ld[1][2] = LWZ;
    tgt = &t;
    spReg = R1;
    slotOp = ADDI;
    vec = vsx() ? vecForms : vecForms + NVSXF;
    nvec = vsx() ? NVEC - NVMXF : NVEC - NVSXF;
    foldsData = true;
    // combine adjacent VSX truncating stores (2x 8B or 4x 4B) into a single
    // 16-byte vector pack + store, and keep POWER8 LE doubleword-unswapped when
    // only VUnpack and paired packs are used
    if (vsx() && hasVecOps()) {
      vstoreGid.resize(f.nextId);
      vstoreGpos.resize(f.nextId);
      vstoreGlen.resize(f.nextId);
      groupNarrowVStores(
          vstoreGid, vstoreGpos, vstoreGlen,
          [](Inst* i, void*) -> bool { return i->aux != 4 && narrow(i) && !isVecFloat(i->args[1]->ty); },
          nullptr,
          [](Inst* st0, void* ctx) -> u32 {
            auto& gs = static_cast<Sel*>(ctx)->vstoreGrps;
            gs.push(StoreGrp{st0, {}});
            return gs.n;
          },
          this);
      // POWER8 little endian: lane order matters to byte permutes and dots, partial stores, vectors by value,
      // and when narrow accesses mix with full-vector loads (not feeding VUnpack),
      // full-vector stores or VFirst; lanes in memory order then (lxvd2x + xxswapd)
      if (!isa3() && !be) {
        bool hasNarrow = false, hasFull = false;
        for (Block* b : f.blocks)
          for (Inst* i : b->insts) {
            if (i->dead)
              continue;
            if (i->op == ::Op::VPerm || i->op == ::Op::VDotB || i->op == ::Op::VZip ||
                (i->op == ::Op::VStore && i->aux == 4 && i->size < 16))
              swapLE = true;
            if (i->op == ::Op::Arg || i->op == ::Op::CallRes || i->op == ::Op::Ret || isCall(i)) {
              swapLE |= isVecTy(i->ty);
              for (Inst* a : i->args)
                swapLE |= isVecTy(a->ty);
            }
            if (i->op == ::Op::VUnpack || narrow(i))
              hasNarrow = true;
            if ((i->op == ::Op::VStore && !narrow(i) && i->aux != 4) || i->op == ::Op::VFirst)
              hasFull = true;
            if (i->op == ::Op::VLoad && !narrow(i))
              for (Inst* u : i->users)
                if (u->op != ::Op::DbgValue && u->op != ::Op::VUnpack)
                  hasFull = true;
          }
        if (hasNarrow && hasFull)
          swapLE = true;
      }
    }
  }
  struct StoreGrp {
    Inst* st0;
    u32 vals[4];
  };
  Vec<u32> vstoreGid;
  Vec<u8> vstoreGpos, vstoreGlen;
  Vec<StoreGrp> vstoreGrps;
  bool swapLE = false;
  // little endian with lanes in big-endian order (lxvd2x unswapped, POWER8):
  // the two words a doubleword holds in a general register, swapped
  bool lanesBE() const { return !be && !isa3() && !swapLE; }
  RIVR_NOINLINE static bool narrow(Inst* i) {
    return (i->op == ::Op::VLoad || i->op == ::Op::VStore) &&
           i->size < laneBytes(i->op == ::Op::VLoad ? i->ty : i->args[1]->ty);
  }
  // full POWER8 LE VLoad whose only real users are VUnpack (directly or via
  // lane-wise Not) can skip XXPERMDI and flip hi on the first unpack level
  RIVR_NOINLINE bool unswappedVLoad(Inst* i) const {
    if (!vsx() || isa3() || be || i->op != ::Op::VLoad || narrow(i) || i->imm >= 2)
      return false;
    bool any = false;
    for (Inst* u : i->users) {
      if (u->dead || u->op == ::Op::DbgValue)
        continue;
      if (u->op == ::Op::VUnpack) {
        any = true;
        continue;
      }
      if (u->op == ::Op::Not) {
        bool anyN = false;
        for (Inst* nu : u->users) {
          if (nu->dead || nu->op == ::Op::DbgValue)
            continue;
          if (nu->op != ::Op::VUnpack)
            return false;
          anyN = true;
        }
        if (anyN) {
          any = true;
          continue;
        }
      }
      return false;
    }
    return any;
  }
  bool unswappedSrc(Inst* x) const {
    return unswappedVLoad(x) || (x->op == ::Op::Not && unswappedVLoad(x->args[0]));
  }
  // fmsub, xvmsuba (fnmadd and fnmsub negate the rounded result: other signed
  // zeros); AltiVec has vmaddfp alone (vnmsubfp: the same)
  u32 fmaNegs(u8 ty) override { return isVecTy(ty) && !(ext & EXT_VSX) ? 0 : 2; }
  bool notForms() override { return true; }
  // x & ~y, x | ~y, x ^ ~y as andc, orc, eqv
  RIVR_NOINLINE bool notOperand(Inst* i) {
    Inst *x = i->args[0], *y = i->args[1];
    if (folded[x->id] == F_NOT && x->op == ::Op::Not)
      std::swap(x, y);
    if (folded[y->id] != F_NOT || y->op != ::Op::Not)
      return false;
    putR(i->op == ::Op::And ? ANDC : i->op == ::Op::Or ? ORC
                                                       : EQV,
         v(i), reg(x), reg(y->args[0]));
    return true;
  }

  // stack slots for moves between register files without fmove: one per
  // conversion of a block, so the scheduler may overlap them
  Vec<u32> cvtSlots;
  u32 cvtNext = 0;
  struct XxevalTree {
    Inst* leaf[3];
    u8 nl, imm;
  };
  Vec<u8> xxevalMark;
  Vec<u32> xxevalIdx;
  Vec<XxevalTree> xxevalTrees;
  RIVR_NOINLINE bool canXxevalOp(Inst* x, Block* b) {
    if (x->dead || x->bb != b || !isVecTy(x->ty))
      return false;
    if (x->op != ::Op::And && x->op != ::Op::Or && x->op != ::Op::Xor && x->op != ::Op::Not)
      return false;
    if (flipOnly(x) || allFused(x) || inBlend(x))
      return false;
    BitMux bl;
    return !blendOf(x, bl);
  }
  RIVR_NOINLINE void matchXxeval(Block* b) {
    if (!xxevalMark.n) {
      xxevalMark.assign(f.nextId, 0);
      xxevalIdx.assign(f.nextId, 0);
    }
    auto addLeaf = [](Vec<Inst*>& ls, Inst* x) {
      for (Inst* y : ls)
        if (y == x)
          return;
      ls.push(x);
    };
    for (u32 idx = b->insts.n; idx-- > 0;) {
      Inst* root = b->insts[idx];
      if (xxevalMark[root->id] || !canXxevalOp(root, b))
        continue;
      Vec<Inst*> nodes, leaves;
      nodes.push(root);
      for (Inst* x : root->args)
        addLeaf(leaves, x);
      bool progress = true;
      while (progress) {
        progress = false;
        for (u32 k = 0; k < leaves.n; k++) {
          Inst* c = leaves[k];
          if (!canXxevalOp(c, b) || realUsers(c) != 1 || xxevalMark[c->id])
            continue;
          Vec<Inst*> trial, extra;
          for (u32 j = 0; j < leaves.n; j++)
            if (j != k)
              trial.push(leaves[j]);
          extra.push(c);
          for (Inst* a : c->args) {
            if (a->op == ::Op::Not && canXxevalOp(a, b) && realUsers(a) == 1 && !xxevalMark[a->id]) {
              bool dup = false;
              for (Inst* e : extra)
                if (e == a)
                  dup = true;
              if (!dup)
                extra.push(a);
              addLeaf(trial, a->args[0]);
            } else {
              addLeaf(trial, a);
            }
          }
          if (trial.n <= 3) {
            leaves = std::move(trial);
            for (Inst* e : extra)
              nodes.push(e);
            progress = true;
            break;
          }
        }
      }
      if (nodes.n < 2 || !leaves.n || leaves.n > 3)
        continue;
      // Power ISA 3.1 xxeval truth table: index = 4*A + 2*B + C selects IMM.bit[index] (MSB = bit 0)
      static const u8 ttVar[3] = {0x0F, 0x33, 0x55};
      auto evalTT = [&](auto& self, Inst* x) -> u8 {
        for (u32 k = 0; k < leaves.n; k++)
          if (leaves[k] == x)
            return ttVar[k];
        u8 a = self(self, x->args[0]);
        if (x->op == ::Op::Not)
          return (u8)~a;
        u8 bv = self(self, x->args[1]);
        return x->op == ::Op::And ? (u8)(a & bv) : x->op == ::Op::Or ? (u8)(a | bv)
                                                                     : (u8)(a ^ bv);
      };
      u8 imm = evalTT(evalTT, root);
      xxevalMark[root->id] = 2;
      for (u32 j = 1; j < nodes.n; j++)
        xxevalMark[nodes[j]->id] = 1;
      XxevalTree t = {{leaves[0], leaves.n > 1 ? leaves[1] : leaves[0], leaves.n > 2 ? leaves[2] : leaves[0]}, (u8)leaves.n, imm};
      xxevalIdx[root->id] = xxevalTrees.n;
      xxevalTrees.push(t);
    }
  }
  void prepare(Block* b) override {
    cvtNext = 0;
    if (isa31() && vsx() && hasVecOps())
      matchXxeval(b);
    // fold condbr of two integer compares (c1 & c2, c1 | c2) into two branches
    Inst* t = b->term();
    if (t && t->op == ::Op::CondBr) {
      Inst* c = t->args[0];
      if ((c->op == ::Op::And || c->op == ::Op::Or) && c->bb == b && !isVecTy(c->ty) && realUsers(c) == 1) {
        Inst *c1 = c->args[0], *c2 = c->args[1];
        if (c1 != c2 && isCmp(c1->op) && isCmp(c2->op) && c1->bb == b && c2->bb == b &&
            !isVecTy(c1->args[0]->ty) && !isVecTy(c2->args[0]->ty) &&
            realUsers(c1) == 1 && realUsers(c2) == 1) {
          folded[c->id] = F_COND;
          folded[c1->id] = F_COND;
          folded[c2->id] = F_COND;
        }
      }
    }
    if (!w32)
      for (Inst* i : b->insts) {
        Inst* hx = nullptr;
        u32 hsh = 0, htag = 0;
        if (!i->dead && highTagShift(i, hx, hsh, htag)) {
          Inst* ha = isC(i->args[0]) ? i->args[1] : i->args[0];
          if (!folded[ha->id])
            folded[ha->id] = F_TAG;
        }
      }
  }

  // POWER8 moves between the register files, else they go through memory
  bool fmove() const { return !w32 && (M.features & FT_FMOVE); }
  bool vsx() const { return !w32 && (ext & EXT_VSX); }
  bool isa3() const { return !w32 && (ext & EXT_ISA3); }
  bool isa31() const { return !w32 && (ext & EXT_ISA31); }
  bool fpcvt() const { return !w32 && (ext & EXT_FPCVT); }

  bool fp(u32 r) { return isVreg(r) ? mf.vregClass(r) == RC_FP : r >= F0; }
  RIVR_NOINLINE MInst& putMov(VReg d, VReg s) {
    u32 rs = s.get(this), rd = d.get(this);
    return putI(fp(rd) ? (u16)P_FMV : (u16)P_MV, rd, rs);
  }

  // FPUs before POWER8 cannot move to and from GPRs, data goes through memory
  RIVR_NOINLINE u32 cvtSlot() {
    if (cvtNext == cvtSlots.n) {
      mf.slots.push(MSlot{8, 8, 0});
      cvtSlots.push(mf.slots.n - 1);
    }
    return cvtSlots[cvtNext++];
  }
  RIVR_NOINLINE static void atSlot(MInst& m, i64 off, u32 s) {
    m.flags = MF_FRAME;
    m.sym = s;
    m.imm = off;
  }
  // a doubleword between the register files (through memory without direct moves)
  RIVR_NOINLINE u32 toFpr(u32 x) {
    u32 t = newV(RC_FP);
    if (fmove())
      putI(MTVSRD, t, x, 0);
    else {
      u32 s = cvtSlot();
      atSlot(putS(STD, R1, x, 0), 0, s);
      atSlot(putI(LFD, t, R1, 0), 0, s);
    }
    return t;
  }
  RIVR_NOINLINE u32 toGpr(u32 f, u32 t) {
    if (fmove())
      putI(MFVSRD, t, f, 0);
    else {
      u32 s = cvtSlot();
      atSlot(putS(STFD, R1, f, 0), 0, s);
      atSlot(putI(LD, t, R1, 0), 0, s);
    }
    return t;
  }
  // d = m ? y : x for a mask m of all zeros or ones
  RIVR_NOINLINE void blend(u32 d, u32 x, u32 y, u32 m) {
    u32 t = newV(), u = newV();
    putR(XOR, t, x, y);
    putR(AND, u, t, m);
    putR(XOR, d, x, u);
  }

  // i64 to f32 without ISA 2.06's fcfids, from fcfid (POWER4, e5500)
  RIVR_NOINLINE void itof(Inst* i) {
    u32 y = reg(i->args[0]);
    Inst* x = i->args[0];
    if ((x->zeroAbove && x->zeroAbove <= 53) || (x->signBits && x->signBits <= 53)) {
      u32 c = newV(RC_FP);
      putI(FCFID, c, toFpr(y), 0);
      putI(FRSP, v(i), c, 0);
      return;
    }
    // singles: outside [-2^53, 2^53) rounded to odd at bit 11, so fcfid is
    // exact and the rounding to single the only one (rounding to odd: Boldo
    // and Melquiond, IEEE Trans. Computers 57(4), 2008)
    {
      u32 t = newV(), t1 = newV(), t2 = newV(), t3 = newV(), m = newV();
      putI(SRADI, t, y, 53);
      putI(ADDI, t1, t, 1);
      putI(SRDI, t2, t1, 1);
      putI(NEG, t3, t2, 0);
      putI(SRADI, m, t3, 63);
      u32 s = newV(), s1 = newV(), s2 = newV(), s3 = newV(), s4 = newV(), z = newV();
      putI(CLRLDI, s, y, 53);
      putI(ADDI, s1, s, 2047);
      putR(OR, s2, s1, y);
      putI(SRDI, s3, s2, 11);
      putI(SLDI, s4, s3, 11);
      blend(z, y, s4, m);
      y = z;
    }
    u32 c = newV(RC_FP);
    putI(FCFID, c, toFpr(y), 0);
    putI(FRSP, v(i), c, 0);
  }

  // the table holds the targets' offsets from its start; its address is
  // TOC-relative (64-bit) or comes from LR, saved like for calls
  // address of data: TOC-relative (64-bit), absolute or PC-relative (32-bit
  // pic, its bcl uses LR, saved like for calls)
  RIVR_NOINLINE void la(u32 d, u32 sym, bool func = false) {
    const bool tls = !func && M.globals[sym].tls;
    putSym(func ? P_LAF : tls ? P_TLS
                              : P_LA,
           d, sym);
    if (w32 && pic && !tls)
      mf.hasCalls = true;
  }
  RIVR_NOINLINE void poolLoad(u32 d, u64 bits, bool single) {
    u32 g = T.poolEntry(M, bits, single ? 4 : 8);
    u16 op = single ? LFS : LFD;
    if (!w32) {
      MInst& m = putIA(op, d, R2, 0, 1);
      m.flags = MF_DATA;
      m.sym = g;
      return;
    }
    u32 base = newV();
    la(base, g);
    putIA(op, d, base, 0, 1);
  }

  // Power ISA 3.1B xxspltidp: subnormal binary32 immediates are undefined
  static bool xxspltidpOk(u32 u) {
    u32 exp = (u >> 23) & 0xffu;
    return (u & 0x7fffffffu) == 0 || (exp != 0 && exp != 0xffu);
  }
  static bool f64AsF32(u64 bits, u32& u) {
    double db;
    memcpy(&db, &bits, 8);
    float fl = (float)db;
    memcpy(&u, &fl, 4);
    double db2 = fl;
    u64 bits2;
    memcpy(&bits2, &db2, 8);
    return bits2 == bits && xxspltidpOk(u);
  }
  // FPRs hold singles in double format, so f32 constants use the double bits;
  // f16 constants live in VSR[d][48:63]
  RIVR_NOINLINE void fconst(u32 d, Inst* c) {
    if (c->ty == IT_F16) {
      if (c->imm == 0 && isa3() && vsx()) {
        MInst& m = putI(XXSPLTIB, d, 0, 0);
        m.nu = 0;
        return;
      }
      u32 t = newV();
      li(cb->insts, t, (i64)(u16)c->imm, isa31());
      putI(MTVSRD, d, t, 0);
      return;
    }
    if (c->imm == 0 && isa3() && vsx()) {
      MInst& m = putI(XXSPLTIB, d, 0, 0);
      m.nu = 0;
      return;
    }
    if (isa31() && vsx()) {
      u32 u = (u32)c->imm;
      if ((c->ty == IT_F32 && xxspltidpOk(u)) || (c->ty == IT_F64 && f64AsF32((u64)c->imm, u))) {
        MInst& m = putI(XXSPLTIDP, d, 0, u);
        m.nu = 0;
        return;
      }
    }
    if (!fmove()) {
      poolLoad(d, (u64)c->imm, c->ty == IT_F32);
      return;
    }
    u64 bits = (u64)c->imm;
    if (c->ty == IT_F32) {
      float fl;
      u32 u = (u32)bits;
      memcpy(&fl, &u, 4);
      double db = fl;
      memcpy(&bits, &db, 8);
    }
    u32 t = newV();
    li(cb->insts, t, (i64)bits, isa31());
    putI(MTVSRD, d, t, 0);
  }

  void selImm(u32 d, i64 v) override { li(cb->insts, d, v, isa31()); }
  void selFConst(u32 d, Inst* i) override { fconst(d, i); }
  void selLa(u32 d, Inst* i) override { la(d, (u32)i->imm, i->op == ::Op::Func); }
  void selMov(u32 d, u32 s, u8 ty) override {
    if (isVecTy(ty))
      putR(VOR, d, s, s);
    else
      putMov(d, s);
  }

  RIVR_NOINLINE void rr(u16 op, Inst* d, Inst* a, Inst* b) {
    u32 ra = reg(a), rb = reg(b);
    putR(op, v(d), ra, rb);
  }

  // addc, addic and subfc setting CA for the AddC or SubC after them (kept
  // though nothing else reads them); adde, and a - k - !CA as a + ~k + CA
  RIVR_NOINLINE void carry(Inst* d, Inst* a, Inst* b) {
    if ((d->op == ::Op::Add || d->op == ::Op::AddC) && isC(a))
      std::swap(a, b);
    bool c = isC(b);
    i64 k = !c ? 0 : d->op == ::Op::SubC ? ~b->imm
                                         : b->imm;
    u32 ra = reg(a);
    MInst m;
    if (d->op == ::Op::Add)
      if (c && fits16(k))
        setI(m, ADDIC, v(d), ra, k);
      else {
        u32 _h0 = reg(b);
        setR(m, ADDC, v(d), ra, _h0);
      }
    else if (d->op == ::Op::Sub)
      if (c && k && fits16(-(u64)k))
        setI(m, ADDIC, v(d), ra, -k);
      else {
        u32 _h1 = reg(b);
        setR(m, SUBFC, v(d), _h1, ra);
      }
    else if (d->op == ::Op::SubC && !c) {
      u32 _h2 = reg(b);
      setR(m, SUBFE, v(d), _h2, ra);
    } else if (c && (k == 0 || k == -1))
      setI(m, k ? ADDME : ADDZE, v(d), ra, 0);
    else {
      u32 _h3 = c ? kreg(k) : reg(b);
      setR(m, ADDE, v(d), ra, _h3);
    }
    if (d->op == ::Op::Add || d->op == ::Op::Sub)
      m.flags |= MF_VOL;
    put(m);
  }
  RIVR_NOINLINE u32 kreg(i64 k) {
    u32 t = newV();
    li(cb->insts, t, k, isa31());
    return t;
  }

  // ((x & mask) == tag) / != tag where mask = ~((1ULL << k) - 1), k in [33, 63],
  // (tag & ~mask) == 0, and (tag >> k) fits in u16 -> srdi + cmplwi
  bool highTagShift(Inst* c, Inst*& x, u32& sh, u32& tag) const {
    if (w32 || (c->op != ::Op::Eq && c->op != ::Op::Ne) || c->imm == 32)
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
    u64 hi = tv >> k;
    if (hi > 0xffffull)
      return false;
    x = ax;
    sh = k;
    tag = (u32)hi;
    return true;
  }
  // ordered compare against a 64-bit constant with low s zeros (< / >=) or
  // ones (<= / >) whose high bits fit in 16 bits -> srdi/sradi + cmplwi/cmpdi
  bool highImmCmp(Inst* c, bool uns, bool swapped, u64 k, u32& sh, i64& imm) const {
    if (w32 || c->imm == 32 || c->op < ::Op::LtS || c->op > ::Op::LeU)
      return false;
    if (uns ? fitsU16((i64)k) : fits16((i64)k))
      return false;
    bool lowZero = (c->op == ::Op::LtS || c->op == ::Op::LtU) != swapped;
    u64 bits = lowZero ? k : ~k;
    if (!bits)
      return false;
    u32 tz = (u32)__builtin_ctzll(bits);
    u32 s = tz >= 48 ? 48 : tz;
    if (uns) {
      if (s < 32)
        return false;
      u64 hi = k >> s;
      if (hi > 0xffffull)
        return false;
      sh = s;
      imm = (i64)hi;
      return true;
    }
    if (s < 33)
      return false;
    i64 hi = (i64)k >> s;
    if (!fits16(hi))
      return false;
    sh = s;
    imm = hi;
    return true;
  }

  // compare into cr0, signed or unsigned
  // compare c's operands as words, or as words of 32 bits for imm 32
  // a constant first swaps the operands: lt and gt trade places in bit
  RIVR_NOINLINE void cmp(Inst* c, bool uns, u32* bit = nullptr) {
    u8 cc;
    if (bit && flagsHold(c, cc)) {
      *bit = cc;
      return;
    }
    Inst* hx = nullptr;
    u32 hsh = 0, htag = 0;
    if (highTagShift(c, hx, hsh, htag)) {
      Inst* ha = isC(c->args[0]) ? c->args[1] : c->args[0];
      if (folded[ha->id] == F_TAG) {
        u32 t = newV();
        putI(SRDI, t, reg(hx), hsh);
        MInst m;
        m.op = CMPLWI;
        m.r[0] = t;
        m.nu = 1;
        m.imm = htag;
        put(m);
        if (bit)
          flagsSet(c, (u8)*bit);
        return;
      }
    }
    Inst *a = c->args[0], *b = c->args[1];
    bool w = w32 || c->imm == 32;
    bool swapped = false;
    if (bit && isC(a) && !isC(b)) {
      std::swap(a, b);
      *bit = *bit == CR_LT ? (u32)CR_GT : *bit == CR_GT ? (u32)CR_LT
                                                        : *bit;
      swapped = true;
    }
    u32 ra = reg(a);
    if (bit && signTestLoad(a)) {
      putI(ANDI, newV(), ra, 0x80).flags |= MF_VOL;
      *bit = CR_GT;
      flagsSet(c, (u8)*bit);
      return;
    }
    if (isK0(b) && recorded(ra)) {
      if (bit)
        flagsSet(c, (u8)*bit);
      return;
    }
    i64 himm = 0;
    if (!w && isC(b) && !isC(a) && highImmCmp(c, uns, swapped, (u64)b->imm, hsh, himm)) {
      u32 t = newV();
      putI(uns ? SRDI : SRADI, t, ra, hsh);
      MInst m;
      m.op = uns ? CMPLWI : CMPDI;
      m.r[0] = t;
      m.nu = 1;
      m.imm = himm;
      put(m);
      if (bit)
        flagsSet(c, (u8)*bit);
      return;
    }
    cmpOps(ra, b, uns, w);
    if (bit)
      flagsSet(c, (u8)*bit);
  }
  RIVR_NOINLINE void cmpOps(u32 ra, Inst* b, bool uns, bool w) {
    MInst m;
    m.r[0] = ra;
    if (isC(b) && (uns ? fitsU16(b->imm) : fits16(b->imm))) {
      m.op = w ? (uns ? CMPLWI : CMPWI) : (uns ? CMPLDI : CMPDI);
      m.nu = 1;
      m.imm = b->imm;
    } else {
      m.op = w ? (uns ? CMPLW : CMPW) : (uns ? CMPLD : CMPD);
      m.nu = 2;
      m.r[1] = reg(b);
    }
    put(m);
  }
  // LtC's 0/1 value by the borrow of a - b, subfc of the low and subfe of the
  // high words (signed: their sign bits flipped): CA - 1 is -(a < b)
  RIVR_NOINLINE void wideCond(Inst* i) {
    Inst *bl = i->args[1], *bh = i->args[3];
    u32 lo = newV(), t = newV(), m = newV(), ral = reg(i->args[0]), x = reg(i->args[2]);
    u32 y = isC(bh) ? kreg((i32)((u32)bh->imm ^ (i->sign ? 0x80000000u : 0u))) : reg(bh);
    bool k = isC(bl) && bl->imm && fits16(-bl->imm);
    u32 rbl = k ? 0u : reg(bl);
    if (i->sign) {
      u32 fx = newV();
      putI(XORIS, fx, x, 0x8000);
      x = fx;
      if (!isC(bh)) {
        u32 fy = newV();
        putI(XORIS, fy, y, 0x8000);
        y = fy;
      }
    }
    MInst& s = k ? putI(ADDIC, lo, ral, -bl->imm) : putR(SUBFC, lo, rbl, ral);
    s.flags |= MF_VOL;
    putR(SUBFE, t, y, x);
    putR(SUBFE, m, t, t);
    putI(i->imm ? ADDI : NEG, v(i), m, i->imm ? 1 : 0);
  }

  // r from an andi. (or vector compare when vec) of this block with CR
  // unchanged since: its CR stands for the compare (PowerPC Compiler Writer's
  // Guide 3.1.1.3)
  RIVR_NOINLINE bool recorded(u32 r, bool vec = false) {
    for (u32 k = cb->insts.n; k-- > 0;) {
      MInst& m = cb->insts[k];
      if (m.flags & MF_DBG)
        continue;
      if (vec ? (m.op >= VCMPEQUB && m.op <= VCMPGTUD && m.r[0] == r) : (m.op == ANDI && m.r[0] == r)) {
        if (vec) {
          m.aux = 1;
          flagsCond = nullptr;
        }
        m.flags |= MF_VOL;
        return true;
      }
      SchedInfo si;
      T.schedInfo(m, si);
      if (si.cls == OC_NONE)
        return false;
      for (u32 d : si.defs)
        if (d == RES0)
          return false;
      if (vec)
        for (u32 u : si.uses)
          if (u == RES0)
            return false;
      for (u32 j = 0; j < m.nd; j++)
        if (m.r[j] == r)
          return false;
    }
    return false;
  }
  // rlwimi rotates any field of y's low word into x's (on 64-bit keeping
  // x's upper half, else cleared first), rldimi y's low bits into a field
  // of the doubleword; a constant one from li where and and ori would not
  // do as well
  bool hasInsert() override { return true; }
  bool insertOk(const Insert& r) override {
    u64 K = (u64)r.k << r.lsb;
    if ((r.bits == 64 && r.off) || (r.bits == 32 && !w32 && !r.upx && !r.up0))
      return false;
    return r.y || (fits16(r.k) && (!fitsU16((i64)K) || (r.lsb && r.lsb + r.width < r.bits)));
  }
  RIVR_NOINLINE void insert(Inst* i, const Insert& r) {
    u32 s = r.y ? reg(r.y) : newV();
    if (!r.y)
      li(cb->insts, s, r.k, isa31());
    if (r.bits == 32 && !w32 && !r.upx)
      putI(CLRLDI, v(i), reg(r.x), 32);
    else
      putMov(v(i), reg(r.x));
    putRI(r.bits == 64 ? RLDIMI : RLWIMI, v(i), v(i), s, r.bits == 64 ? r.lsb | (64 - r.lsb - r.width) << 8 : ((r.lsb - r.off) & 31) | (32 - r.lsb - r.width) << 8 | (31 - r.lsb) << 16);
  }
  // d = a & the run of len ones from bit n: rlwinm in the low word, rldicl or rldicr
  void putMaskRot(u32 d, u32 a, u32 n, u32 len) {
    if (n + len <= 32 || (n && n + len != 64))
      putI(RLWINM, d, a, ((32 - n - len) & 31) | ((31 - n) & 31) << 8);
    else
      putI(n ? CLRRDI : CLRLDI, d, a, n ? n : 64 - len);
  }
  RIVR_NOINLINE bool emitShiftMask(Inst* i, Inst* a, u32 n, u32 len) {
    if ((a->op != ::Op::ShrL && a->op != ::Op::ShrA && a->op != ::Op::Shl) || !isC(a->args[1]))
      return false;
    u32 bits = w32 ? 32 : 64;
    u32 c = (u32)(a->args[1]->imm & (bits - 1));
    if (!c)
      return false;
    u32 rx = reg(a->args[0]);
    if (n + len <= 32) {
      if (a->op == ::Op::Shl) {
        if (c >= n + len)
          return false;
        if (n < c) {
          len -= c - n;
          n = c;
        }
        putI(RLWINM, v(i), rx, ((32 - n - len) & 31) | ((31 - n) & 31) << 8 | c << 16);
        return true;
      }
      if (n + len + c <= 32) {
        putI(RLWINM, v(i), rx, ((32 - n - len) & 31) | ((31 - n) & 31) << 8 | ((32 - c) & 31) << 16);
        return true;
      }
      if (w32 && a->op == ::Op::ShrL && n < 32 - c) {
        len = 32 - c - n;
        putI(RLWINM, v(i), rx, ((32 - n - len) & 31) | ((31 - n) & 31) << 8 | ((32 - c) & 31) << 16);
        return true;
      }
    }
    if (!w32 && !n && a->op != ::Op::Shl) {
      if (len + c <= 64) {
        putI(CLRLDI, v(i), rx, (64 - len) | ((64 - c) & 63) << 8);
        return true;
      }
      if (a->op == ::Op::ShrL) {
        putI(CLRLDI, v(i), rx, c | ((64 - c) & 63) << 8);
        return true;
      }
    }
    return false;
  }
  RIVR_NOINLINE static bool cmpZeroInBlock(Inst* i) {
    for (Inst* u : i->users)
      if (u->bb == i->bb && (u->op == ::Op::CondBr || (isCmp(u->op) && (isK0(u->args[0]) || isK0(u->args[1])))))
        return true;
    return false;
  }

  // cr0 bit and whether it must be set for the condition to hold
  RIVR_NOINLINE static void cond(::Op op, u32& bit, bool& t, bool& uns) {
    uns = op == ::Op::LtU || op == ::Op::LeU;
    switch (op) {
    case ::Op::Eq:
      bit = CR_EQ;
      t = true;
      break;
    case ::Op::Ne:
      bit = CR_EQ;
      t = false;
      break;
    case ::Op::LtS:
    case ::Op::LtU:
      bit = CR_LT;
      t = true;
      break;
    case ::Op::LeS:
    case ::Op::LeU:
      bit = CR_GT;
      t = false;
      break;
    default: fatal("internal: bad compare");
    }
  }

  // X-form: base + index, without shift or displacement
  bool dispOk(i64 d) override { return isa31() ? fits34(d) : fits16(d); }
  bool dataNear(i64 d, u32) override { return fits16(d); }
  // 64-bit: addis of r2 and the access at the low part, DS-form (ld, std,
  // lwa) where it is a multiple of 4
  bool dataFold(Inst* g, i64 d, u32 size) override { return !w32 && (size <= 4 || (M.globals[(u32)g->imm].align >= 4 && !(d & 3))); }

  RIVR_NOINLINE void addrMode(Inst* a, MInst& m, u32 baseIdx, u32 size) {
    Addr r = address(a, size);
    bool ds = m.op == LWA || m.op == LD || m.op == STD;
    bool ok = foldsData && m.op != LXSIHZX && m.op != STXSIHX &&
              (!ds || (r.base && r.base->op == ::Op::Global && M.globals[(u32)r.base->imm].align >= 4 && !(r.disp & 3)));
    placeAddr(r, m, baseIdx, size, R2, ok);
    if (isa31() && !m.index && !(m.flags & (MF_DATA | MF_FRAME)) && fits34(m.imm) && (!fits16(m.imm) || (m.imm & 3))) {
      if (m.op == LD)
        m.op = PLD;
      else if (m.op == STD)
        m.op = PSTD;
    }
  }

  // update forms (pre: lwzu, stfdu): not lwa (no D form), not byte-reversed
  // accesses (no update forms), DS forms (ldu, stdu) only at multiples of 4
  bool updateOk(Inst* m, Inst* u, i64 c, bool pre) override {
    bool st = m->op == ::Op::Store;
    if (st) {
      Inst* b = m->args[1];
      if (b->op == ::Op::Bswap && !swapLoad(b) && swapStores(b))
        return false;
    } else if (Inst* ru = realUser(m); ru && ru->op == ::Op::Bswap && swapLoad(ru))
      return false;
    bool f = isFloatTy(st ? m->args[1]->ty : m->ty);
    if (f && m->size == 2)
      return false;
    if (!f && m->size == 8 && (c & 3))
      return false;
    if (!f && !st && !w32 && m->sign && m->size == 4 && isC(u->args[1]))
      return false;
    return ISel::updateOk(m, u, c, pre);
  }
  RIVR_NOINLINE bool updateForm(MInst& m, Inst* i, bool store) {
    Update up = update(i);
    if (!up.u)
      return false;
    updateRegs(m, up, store);
    m.imm = up.c;
    m.aux |= AUX_UPD | (up.s ? AUX_UREG : 0);
    return true;
  }

  RIVR_NOINLINE void load(Inst* i) {
    u16 op = memOps.load(i);
    // microcoded lwa and lha (Cell): the zero-extending load, then extsw or extsh
    u16 ext = !isFloatTy(i->ty) && i->sign ? (i->size == 1 ? (rawByteLoad(i) || signTestLoad(i) ? 0 : EXTSB) : sx && op == LWA ? EXTSW
                                                                                                           : sx && op == LHA   ? EXTSH
                                                                                                                               : 0)
                                           : 0;
    if (ext == EXTSW || ext == EXTSH)
      op = op == LWA ? LWZ : LHZ;
    MInst m = mI(op, v(i), 0, 0);
    access(m, i, 1, isFloatTy(i->ty));
    put(m);
    if (ext)
      putI(ext, v(i), v(i), 0);
  }

  void access(MInst& m, Inst* i, u32 bi, bool) override {
    if (!updateForm(m, i, !bi))
      addrMode(i->args[0], m, bi, i->size);
  }

  // P_ENTRY and P_CALL aux bits 0-7 r3-r10, 8-20 f1-f13; arguments and
  // results in r3 and up, f1 and up
  static u32 argBit(u32 r) { return r >= F1 ? 1u << (ARG_GPRS + r - F1) : 1u << (r - R3); }
  static u32 argReg(const ArgLoc& l) { return l.vec ? V0 + 2 + l.reg : l.fp ? F1 + l.reg
                                                                            : R3 + l.reg; }

  // stack argument store and load by type: words, singles, doubles
  static u16 stOp(u8 ty) { return ty == IT_F32 ? STFS : ty == IT_F64 ? STFD
                                                                     : STW; }
  static u16 ldOp(u8 ty) { return ty == IT_F32 ? LFS : ty == IT_F64 ? LFD
                                                                    : LWZ; }

  // a stack argument word: 32-bit words, singles and doubles, 64-bit
  // doublewords and doubles (singles of aggregate images)
  RIVR_NOINLINE u16 abiStackOp(const ArgLoc& l, u8 ty, bool load) override {
    if (l.vec)
      return isa3() ? (load ? LXV : STXV) : (load ? LVX : STVX);
    if (w32)
      return load ? ldOp(ty) : stOp(ty);
    if (!isFloatTy(ty))
      return load ? LD : STD;
    return l.single ? (load ? LFS : STFS) : (load ? LFD : STFD);
  }
  // the locations are the callee's: a 32-bit pair's low word in r4 comes
  // first, CallRes takes the high word from r3
  u32 abiArgBit(const ArgLoc& l) override { return l.vec ? 0 : argBit(argReg(l)); }
  u32 abiArgReg(const ArgLoc& l) override { return argReg(l); }
  // the imm of 64-bit entries, calls and returns: twice the vectors in registers
  static i64 vecRegs(const Vec<ArgLoc>& locs) {
    i64 n = 0;
    for (const ArgLoc& l : locs)
      n += l.vec && !l.stack ? 2 : 0;
    return n;
  }
  // System V PowerPC ABI 3-21: cr6's bit 6 is set iff floats are passed in registers
  i64 callImm(Inst* i) {
    if (!w32)
      return vecRegs(callSig(i).locs);
    if (!callSig(i).variadic)
      return 0;
    for (const ArgLoc& l : callSig(i).locs)
      if (l.fp && !l.stack)
        return 1;
    return -1;
  }
  i64 imm = 0;
  void abiCallInd(MInst& c, u32 tgt) override {
    ISel::abiCallInd(c, tgt);
    c.imm = imm;
  }
  void abiCallDir(MInst& c, u32 sym) override {
    c.sym = sym;
    c.imm = imm;
  }
  void call(Inst* i) {
    imm = callImm(i);
    stdCall(i, P_CALL, P_CALLR);
    imm = 0;
  }

  // ELFv2: not to a function another module may provide (a call stub
  // saves r2 for the TOC restore after the call)
  bool tailOk(Inst* i) override {
    return w32 ? !callSig(i).variadic
               : !(T.object || T.pic || T.jit) ||
                     (i->op == ::Op::Call && !M.funcs[(u32)i->imm]->exported && M.funcs[(u32)i->imm]->blocks.n);
  }
  u32 tailReg() override { return R12; }
  bool tailStack() override { return true; }
  void tailCall(Inst* i) override {
    stdTailCall(i, P_TAIL);
    cb->insts.back().imm = w32 ? 0 : callImm(i);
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
    case ::Op::FNeg: putI(FNEG, v(i), reg(a), 0); break;
    case ::Op::FAbs: putI(FABS, v(i), reg(a), 0); break;
    case ::Op::FSqrt: putI(FSQRT, v(i), reg(a), single); break;
    case ::Op::FMin:
    case ::Op::FMax: {
      u32 ra = reg(a), rb = reg(i->args[1]);
      u16 op = i->imm == FMM_IEEE ? (i->op == ::Op::FMin ? XSMINJDP : XSMAXJDP)
                                  : (i->op == ::Op::FMin ? XSMINDP : XSMAXDP);
      putR(op, v(i), ra, rb);
      break;
    }
    // friz, frim, frip, frin (halves away from zero); no mode to even
    case ::Op::FRound: {
      static const u8 k[] = {1, 3, 2, 0};
      putI(FRI, v(i), reg(a), k[i->imm]);
      break;
    }
    case ::Op::FMA: {
      u32 neg = 0, ra = reg(fmaArg(i, 0, neg)), rb = reg(fmaArg(i, 1, neg)), rc = reg(fmaArg(i, 2, neg));
      MInst& m = putR3(FMADD, v(i), ra, rb, rc);
      m.imm = single;
      m.aux = neg >> 1;
      break;
    }
    case ::Op::FEq:
    case ::Op::FNe:
    case ::Op::FLt:
    case ::Op::FLe: {
      // isel of 1 or 0 on the bit (a <= b: neither gt nor unordered)
      if (M.features & FT_SELECT) {
        u32 bit, one = kreg(1), t = i->op == ::Op::FLe ? newV() : v(i);
        bool tr;
        fcmp(i, bit, tr);
        u32 ra = tr ? one : R0, rb = tr ? kreg(0) : one;
        putRI(ISEL, t, ra, rb, bit);
        if (i->op == ::Op::FLe)
          putRI(ISEL, v(i), R0, t, 3);
        break;
      }
      u32 _h0 = reg(a);
      u32 _h1 = reg(b);
      MInst& c = putP(FCMPU);
      c.nu = 2;
      c.r[0] = _h0;
      c.r[1] = _h1;
      // unordered leaves LT, GT and EQ clear; a <= b ors LT into EQ first
      MInst& s = putP(SETCR);
      s.nd = 1;
      s.r[0] = v(i);
      s.imm = i->op == ::Op::FLt ? CR_LT : i->op == ::Op::FNe ? (CR_EQ | 0x10)
                                       : i->op == ::Op::FLe   ? (CR_EQ | 0x20)
                                                              : CR_EQ;
      break;
    }
    // 32-bit: the double 2^52 + 2^31 + x (or 2^52 + x unsigned) built in memory
    // minus the same constant without x gives x exactly
    case ::Op::IToF:
      if (w32) {
        u32 x = reg(a), lo = x, hi = newV();
        if (i->sign) {
          lo = newV();
          putI(XORIS, lo, x, 0x8000);
        }
        li(cb->insts, hi, 0x43300000);
        u32 sl = cvtSlot();
        atSlot(putS(STW, R1, hi, 0), be ? 0 : 4, sl);
        atSlot(putS(STW, R1, lo, 0), be ? 4 : 0, sl);
        u32 d = newV(RC_FP), c = newV(RC_FP), r = i->ty == IT_F32 ? newV(RC_FP) : v(i);
        atSlot(putI(LFD, d, R1, 0), 0, sl);
        poolLoad(c, i->sign ? 0x4330000080000000ull : 0x4330000000000000ull, false);
        putR(FSUB, r, d, c);
        if (i->ty == IT_F32)
          putI(FRSP, v(i), r, 0);
        break;
      } else if (!fpcvt() && i->ty == IT_F32) {
        itof(i);
        break;
      } else {
        putI(FCFID, v(i), toFpr(reg(a)), (i->ty == IT_F32) | (i->sign ? 0 : 2));
        break;
      }
    // unsigned words without fpcvt are expand.cc's
    case ::Op::FToI:
    case ::Op::FRint: {
      bool rnd = i->op == ::Op::FRint;
      if (w32) {
        u32 t = newV(RC_FP), sl = cvtSlot();
        putI(rnd ? FCTIW : FCTIWZ, t, reg(a), 0);
        atSlot(putS(STFD, R1, t, 0), 0, sl);
        atSlot(putI(LWZ, v(i), R1, 0), be ? 4 : 0, sl);
        break;
      } else {
        u32 t = newV(RC_FP);
        putI(rnd ? FCTID : FCTIDZ, t, reg(a), rnd || i->sign ? 0 : 2);
        toGpr(t, v(i));
        break;
      }
    }
    // singles already are in double format; ISA 3.0 xscvhpdp/xscvdphp convert f16 directly
    case ::Op::FConv:
      if (a->ty == IT_F16)
        putI(XSCVHPDP, v(i), reg(a), 0);
      else if (i->ty == IT_F16)
        putI(XSCVDPHP, v(i), reg(a), 0);
      else if (i->ty == IT_F32)
        putI(FRSP, v(i), reg(a), 0);
      else
        putMov(v(i), reg(a));
      break;
    default: fatal("internal: bad float operation");
    }
  }

  // Mac OS X: a call of the imported function by Darwin's convention (Mac OS
  // X ABI Function Call Guide, 32-bit PowerPC): each argument has its place in
  // a list from r1 + 24 on, whose first eight words are r3-r10 and always have
  // their memory; floats go in f1-f13 and leave their words' registers out
  void importSig(Inst* i, CallSig& g) override {
    u32 words = 0, floats = 0;
    for (Inst* a : i->args) {
      ArgLoc l;
      l.fp = isFloatTy(a->ty);
      l.stack = l.fp ? floats >= ARG_FPRS : words >= ARG_GPRS;
      l.reg = l.fp ? floats++ : words;
      l.off = 24 + words * 4;
      words += a->ty == IT_F64 ? 2 : 1;
      g.locs.push(l);
    }
    g.argStack = 16 + std::max(words, (u32)ARG_GPRS) * 4;
  }
  RIVR_NOINLINE void importCall(Inst* i) {
    CallSig g;
    importSig(i, g);
    Vec<u32> av;
    for (Inst* a : i->args)
      av.push(abiReg(a));
    mf.outArgs = std::max(mf.outArgs, g.argStack);
    for (u32 k = 0; k < av.n; k++)
      if (g.locs[k].stack || g.locs[k].fp)
        abiStoreArg(g.locs[k], av[k], i->args[k]->ty, false);
    // a variadic function reads a float's words where integers are
    Vec<ArgLoc> copies;
    Vec<u32> cv;
    for (u32 k = 0; k < av.n; k++)
      for (u32 off = g.locs[k].off, end = off + (i->args[k]->ty == IT_F64 ? 8 : 4); g.locs[k].fp && off < end; off += 4)
        if ((off - 24) / 4 < ARG_GPRS) {
          ArgLoc l;
          l.reg = (off - 24) / 4;
          copies.push(l);
          cv.push(newV());
          putI(LWZ, cv.back(), R1, off);
        }
    u32 to = newV();
    putSym(P_LAI, to, (u32)i->imm);
    MInst c = mP(P_CALLR);
    c.aux = abiMoveArgs(i, 0, av, g.locs, false);
    for (u32 k = 0; k < cv.n; k++) {
      abiMoveArg(copies[k], cv[k], IT_I32, false);
      c.aux |= abiArgBit(copies[k]);
    }
    abiCallInd(c, to);
    put(c);
    mf.hasCalls = true;
    if (hasRealUser(i))
      putI(P_MV, v(i), R3);
  }

  RIVR_NOINLINE void syscall(Inst* i) {
    if (i->ptr) {
      importCall(i);
      return;
    }
    Vec<u32> av;
    for (Inst* a : i->args)
      av.push(reg(a));
    for (u32 k = 1; k < av.n; k++)
      putI(P_MV, R3 + k - 1, av[k]);
    MInst& c = putP(SC);
    c.nu = 1;
    c.r[0] = av[0];
    c.aux = av.n - 1;
    if (hasRealUser(i))
      putI(P_MV, v(i), R3);
  }

  // A compare's 0/1 value without mfcr (slow: 5 cycles on the e6500's CFX,
  // E6500RM table 10-4; 34 unpipelined on the Cell PPE, its Handbook's table
  // A-1): isel where the CPU has it; else (Hacker's Delight 2-12; the
  // PowerPC Compiler Writer's Guide, appendix D.1) == by leading zeros,
  // != and unsigned < by the carry, signed < by the sign bits and the carry,
  // tests of 0 by the sign bit, of low words by the sign of a wide difference
  RIVR_NOINLINE void setCond(Inst* i) {
    Inst *a = i->args[0], *b = i->args[1];
    u32 bit, d = v(i);
    bool tr, uns, w = w32 || i->imm == 32, full = w32 || i->imm != 32;
    cond(i->op, bit, tr, uns);
    // ISA 3.1: the bit itself or its complement
    if (isa31()) {
      cmp(i, uns, &bit);
      MInst& m = putP(SETBC);
      m.nd = 1;
      m.r[0] = d;
      m.imm = bit | (tr ? 0 : 16);
      return;
    }
    // not for tests of 0, which take no compare
    if ((M.features & FT_SELECT) && !(isK0(b) && (i->op == ::Op::Eq || (i->op == ::Op::Ne && full)))) {
      u32 one = kreg(1);
      cmp(i, uns, &bit);
      u32 ra = tr ? one : R0, rb = tr ? kreg(0) : one;
      putRI(ISEL, d, ra, rb, bit);
      return;
    }
    auto diff = [&]() -> u32 {
      Inst* hx = nullptr;
      u32 hsh = 0, htag = 0;
      if (highTagShift(i, hx, hsh, htag)) {
        Inst* ha = isC(i->args[0]) ? i->args[1] : i->args[0];
        if (folded[ha->id] == F_TAG) {
          u32 t = newV(), x = newV();
          putI(SRDI, t, reg(hx), hsh);
          putI(XORI, x, t, htag);
          return x;
        }
      }
      if (isC(a) && !isC(b))
        std::swap(a, b);
      if (isC(b) && !b->imm)
        return reg(a);
      u32 t = newV(), ra = reg(a);
      if (isC(b) && b->imm > 0 && b->imm < 0x10000)
        putI(XORI, t, ra, b->imm);
      else
        putR(XOR, t, ra, reg(b));
      return t;
    };
    if (i->op == ::Op::Eq || (i->op == ::Op::Ne && !full)) {
      u32 x = diff(), z = newV();
      putI(w ? CNTLZW : CNTLZD, z, x, 0);
      putI(w32 ? SRWI : SRDI, i->op == ::Op::Ne ? z : d, z, w ? 5 : 6);
      if (i->op == ::Op::Ne)
        putI(XORI, d, z, 1);
      return;
    }
    if (i->op == ::Op::Ne) {
      u32 x = diff(), t = newV();
      putI(ADDIC, t, x, -1);
      putR(SUBFE, d, t, x);
      return;
    }
    // a - b borrows (CA clear) exactly for a < b: -(a < b) is CA - 1
    if (uns && full) {
      u32 t = newV(), m = newV(), ra = reg(a), rb = reg(b);
      bool lt = i->op == ::Op::LtU;
      putR(SUBFC, t, lt ? rb : ra, lt ? ra : rb);
      putR(SUBFE, m, t, t);
      putI(lt ? NEG : ADDI, d, m, lt ? 0 : 1);
      return;
    }
    // x < 0 is its sign bit, x >= 0 its complement's (of the low word for imm 32)
    bool neg = i->op == ::Op::LtS && isK0(b) && !isC(a), nonneg = i->op == ::Op::LeS && isK0(a) && !isC(b);
    if (neg || nonneg) {
      u32 x = reg(neg ? a : b);
      if (nonneg) {
        u32 n = newV();
        putR(NOR, n, x, x);
        x = n;
      }
      putI(w ? SRWI : SRDI, d, x, w ? 31 : 63);
      return;
    }
    // a < b of low words: the sign of their extensions' difference, which
    // cannot overflow; a <= b is !(b < a)
    bool lt = i->op == ::Op::LtS || i->op == ::Op::LtU;
    if (!full) {
      u32 t = wideDiff(i), s = lt ? d : newV();
      putI(SRDI, s, t, 63);
      if (!lt)
        putI(XORI, d, s, 1);
      return;
    }
    // signed compare with 16-bit constant: k >= x is (k < 0 ? -1 : 0) + (x >>> 63) + CA(k - x)
    // via subfic + addme/addze; x >= k (k > 0) is (x >> 63) + CA(x - k) via addic + addze
    if (isC(a) != isC(b)) {
      bool ca = isC(a);
      i64 k = (ca ? a : b)->imm;
      u32 rx = reg(ca ? b : a);
      if (ca && !lt && k > 0 && fits16(-k)) {
        u32 sx = newV(), t = newV();
        putI(w ? SRAWI : SRADI, sx, rx, w ? 31 : 63);
        MInst& s = putI(ADDIC, t, rx, -k);
        s.flags |= MF_VOL;
        putI(ADDZE, d, sx, 0);
        return;
      }
      i64 c = (ca == lt) ? k : (k > -32768 ? k - 1 : -32769);
      if (fits16(c)) {
        u32 sy = newV(), t = newV(), g = ca ? newV() : d;
        putI(w ? SRWI : SRDI, sy, rx, w ? 31 : 63);
        MInst& s = putI(SUBFIC, t, rx, c);
        s.flags |= MF_VOL;
        putI(c < 0 ? ADDME : ADDZE, g, sy, 0);
        if (ca)
          putI(XORI, d, g, 1);
        return;
      }
    }
    // signed a >= b is (a >> 63) + (b >>> 63) + CA of a - b; a < b its
    // complement, a <= b is b >= a
    u32 rx = reg(lt ? a : b), ry = reg(lt ? b : a), sx = newV(), sy = newV(), t = newV(), g = lt ? newV() : d;
    putI(w ? SRAWI : SRADI, sx, rx, w ? 31 : 63);
    putI(w ? SRWI : SRDI, sy, ry, w ? 31 : 63);
    MInst& s = putR(SUBFC, t, ry, rx);
    s.flags |= MF_VOL;
    putR(ADDE, g, sx, sy);
    if (lt)
      putI(XORI, d, g, 1);
  }
  // signed compare of an 8-bit sign-extended value with a constant K in [-128, 127]:
  // biasing by ^ 0x80 (or + 128) maps it to unsigned [0, 255] vs K + 128
  RIVR_NOINLINE bool biasedS8(Inst* c, Inst*& src, bool& raw, i64& k, bool& ca, bool& lt) {
    if ((c->op != ::Op::LtS && c->op != ::Op::LeS) || (!w32 && c->imm == 32))
      return false;
    Inst *a = c->args[0], *b = c->args[1];
    if (isC(a) == isC(b))
      return false;
    ca = isC(a);
    lt = c->op == ::Op::LtS;
    i64 K = (ca ? a : b)->imm;
    if (K < -128 || K > 127)
      return false;
    k = K + 128;
    if ((ca != lt) && k == 0)
      return false;
    Inst* s = ca ? b : a;
    if (s->op == ::Op::SExt && s->imm == 8 && s->args[0]->zeroAbove && s->args[0]->zeroAbove <= 8) {
      src = s->args[0];
      raw = true;
      return true;
    }
    if (s->op == ::Op::Load && s->size == 1 && s->sign && !isFloatTy(s->ty)) {
      src = s;
      raw = rawByteLoad(s);
      return true;
    }
    return false;
  }
  // a signed byte load whose only user is a biased compare folded into Add: skip extsb
  bool rawByteLoad(Inst* ld) {
    if ((M.features & FT_SELECT) || realUsers(ld) != 1)
      return false;
    Inst* c = realUser(ld);
    if (!c || c->bb != ld->bb || folded[c->id] != F_COND || realUsers(c) != 1)
      return false;
    Inst* u = realUser(c);
    if (!u || u->op != ::Op::Add || u->ty != IT_W || carryUser(u) || u->args[0] == u->args[1])
      return false;
    if ((c->op != ::Op::LtS && c->op != ::Op::LeS) || (!w32 && c->imm == 32))
      return false;
    Inst *a = c->args[0], *b = c->args[1];
    if (isC(a) == isC(b))
      return false;
    bool ca = isC(a), lt = c->op == ::Op::LtS;
    i64 K = (ca ? a : b)->imm;
    return K >= -128 && K <= 127 && ((ca == lt) || K + 128 > 0);
  }
  // a signed byte load whose only user is x < 0, the branch condition of its
  // block (not a value: those take the extended byte): lbz, andi. of the sign bit (gt)
  bool signTestLoad(Inst* ld) {
    if (sr || ld->op != ::Op::Load || ld->size != 1 || !ld->sign || isFloatTy(ld->ty))
      return false;
    Inst* c = realUsers(ld) == 1 ? realUser(ld) : nullptr;
    Inst* u = c && realUsers(c) == 1 ? realUser(c) : nullptr;
    return u && u == c->bb->term() && u->op == ::Op::CondBr && c->bb == ld->bb && folded[c->id] == F_COND && c->op == ::Op::LtS &&
           c->args[0] == ld && isK0(c->args[1]);
  }
  // unsigned compare with 16-bit constant where addic/subfic sets CA directly to the result
  static bool immCarry(i64 k, bool ca, bool lt, u16& op, i64& imm) {
    if ((u64)k > 32768)
      return false;
    if (ca) {
      i64 m = lt ? k + 1 : k;
      if (m < 1 || m > 32768)
        return false;
      op = ADDIC;
      imm = -m;
      return true;
    }
    i64 m = lt ? k - 1 : k;
    if (m < 0 || m > 32767)
      return false;
    op = SUBFIC;
    imm = m;
    return true;
  }
  // x + c, x - c and -c of an unsigned compare take the carry of its subfc
  // (PowerPC Compiler Writer's Guide D.5): addze adds CA, subfe gives CA - 1
  bool carryForm(Inst* c) { return (c->op == ::Op::LtU || c->op == ::Op::LeU) && (w32 || c->imm != 32); }
  // a low word's extension: none where the value is one already, whatever
  // form it is computed in where its users are narrow (lowBits)
  using ISel::ext32;
  RIVR_NOINLINE u32 ext32(Inst* x, bool uns) {
    u32 r = reg(x);
    bool own = (x->op == ::Op::Load || x->op == ::Op::Arg || isCall(x)) && x->size && x->size <= 4;
    if (uns ? (x->zeroAbove && x->zeroAbove <= 32) || (own && !x->sign)
            : (x->signBits && x->signBits <= 32 && !x->lowBits) || (own && (x->sign || x->size < 4)) || (isC(x) && x->imm == (i32)x->imm) ||
                  (x->op == ::Op::SExt && x->imm <= 32))
      return r;
    u32 e = newV();
    putI(uns ? CLRLDI : EXTSW, e, r, uns ? 32 : 0);
    return e;
  }
  // a - b of a low-word compare's extended operands (b - a for <=)
  RIVR_NOINLINE u32 wideDiff(Inst* c) {
    bool uns = c->op == ::Op::LtU || c->op == ::Op::LeU, lt = c->op == ::Op::LtS || c->op == ::Op::LtU;
    Inst *a = c->args[lt ? 0 : 1], *b = c->args[lt ? 1 : 0];
    u32 t = newV();
    auto low = [&](Inst* x) { return uns ? (i64)(u32)x->imm : (i64)(i32)x->imm; };
    if (isC(a) && fits16(low(a)))
      putI(SUBFIC, t, ext32(b, uns), low(a));
    else if (isC(b) && fits16(-low(b)))
      putI(ADDI, t, ext32(a, uns), -low(b));
    else {
      u32 x = ext32(a, uns), y = ext32(b, uns);
      putR(SUBF, t, y, x);
    }
    return t;
  }
  // -(a < b) of low words: the wide difference's sign mask (sradi), taken by
  // -c, x - c and x + c; -(a <= b) is its complement's
  bool signForm(Inst* c) { return !w32 && c->imm == 32 && c->op >= ::Op::LtS && c->op <= ::Op::LeU; }
  bool hasFoldsUse() override { return true; }
  bool foldsUse(Inst* c, Inst* u) override {
    if (u->ty != IT_W || carryUser(u))
      return false;
    bool neg = u->op == ::Op::Neg || (u->op == ::Op::Sub && u->args[1] == c && isK0(u->args[0]));
    if (isa31() && isCmp(c->op))
      return neg;
    if (signForm(c)) {
      if (M.features & FT_SELECT)
        return neg;
      bool lt = c->op == ::Op::LtS || c->op == ::Op::LtU;
      return neg || (lt && ((u->op == ::Op::Add && u->args[0] != u->args[1]) || (u->op == ::Op::Sub && u->args[1] == c && u->args[0] != c)));
    }
    if (!carryForm(c)) {
      if (!(M.features & FT_SELECT) && u->op == ::Op::Add && u->args[0] != u->args[1]) {
        Inst* src;
        bool raw, ca, lt;
        i64 k;
        if (biasedS8(c, src, raw, k, ca, lt))
          return true;
      }
      return false;
    }
    if (M.features & FT_SELECT)
      return neg;
    return (u->op == ::Op::Add && u->args[0] != u->args[1]) || neg ||
           (u->op == ::Op::Sub && u->args[1] == c && u->args[0] != c && c->op == ::Op::LtU);
  }
  // d = x + c, x - c (sub), -c (no x): CA is !c for a < b, c for a <= b
  RIVR_NOINLINE void carryOp(Inst* d, Inst* x, Inst* c, bool sub) {
    if (x && sub && isK0(x))
      x = nullptr;
    if (isa31() && !x && sub) {
      u32 bit;
      bool tr, uns;
      cond(c->op, bit, tr, uns);
      cmp(c, uns, &bit);
      MInst& m = putP(SETBC);
      m.nd = 1;
      m.r[0] = v(d);
      m.imm = bit | (tr ? 32 : 48);
      return;
    }
    if (signForm(c)) {
      bool lt = c->op == ::Op::LtS || c->op == ::Op::LtU;
      u32 m = x || !lt ? newV() : v(d);
      putI(SRADI, m, wideDiff(c), 63);
      if (x)
        if (sub)
          putR(ADD, v(d), reg(x), m);
        else
          putR(SUBF, v(d), m, reg(x));
      else if (!lt)
        putR(NOR, v(d), m, m);
      return;
    }
    if (x && !sub) {
      Inst* src = nullptr;
      bool raw = false, ca = false, lt = false;
      i64 k = 0;
      u16 op = 0;
      i64 imm = 0;
      if (biasedS8(c, src, raw, k, ca, lt) && immCarry(k, ca, lt, op, imm)) {
        u32 rx = reg(x), rs = reg(src), b = newV(), t = newV();
        putI(raw ? XORI : ADDI, b, rs, 0x80);
        MInst& s = putI(op, t, b, imm);
        s.flags |= MF_VOL;
        putI(ADDZE, v(d), rx, 0);
        return;
      }
      if (carryForm(c) && isC(c->args[0]) != isC(c->args[1])) {
        ca = isC(c->args[0]);
        lt = c->op == ::Op::LtU;
        k = (ca ? c->args[0] : c->args[1])->imm;
        if (immCarry(k, ca, lt, op, imm)) {
          u32 rx = reg(x), rs = reg(ca ? c->args[1] : c->args[0]), t = newV();
          MInst& s = putI(op, t, rs, imm);
          s.flags |= MF_VOL;
          putI(ADDZE, v(d), rx, 0);
          return;
        }
      }
    }
    u32 rx = x ? reg(x) : 0, ra = reg(c->args[0]), rb = reg(c->args[1]), t = newV();
    bool lt = c->op == ::Op::LtU;
    // its difference unused: kept for CA (MF_VOL) from dead code removal
    MInst& s = putR(SUBFC, t, lt ? rb : ra, lt ? ra : rb);
    s.flags |= MF_VOL;
    if (x && !lt) {
      putI(ADDZE, v(d), rx, 0);
      return;
    }
    u32 m = x || !lt ? newV() : v(d);
    putR(SUBFE, m, t, t);
    if (x)
      if (sub)
        putR(ADD, v(d), rx, m);
      else
        putR(SUBF, v(d), m, rx);
    else if (!lt)
      putR(NOR, v(d), m, m);
  }
  bool foldsSelect(Inst* c) override { return isCmp(c->op) || (isFCmp(c->op) && c->op != ::Op::FLe && isFloatTy(c->args[0]->ty)); }
  bool foldsBranch(Inst* c) override { return isCmp(c->op) || c->op == ::Op::VAll || c->op == ::Op::LtC || (isFCmp(c->op) && isFloatTy(c->args[0]->ty)); }
  // fcmpu into cr0: unordered sets only SO (bit 3); a <= b is neither gt nor unordered
  RIVR_NOINLINE void fcmp(Inst* c, u32& bit, bool& tr) {
    bit = c->op == ::Op::FLt ? CR_LT : c->op == ::Op::FLe ? CR_GT
                                                          : CR_EQ;
    tr = c->op == ::Op::FLt || c->op == ::Op::FEq;
    u8 cc;
    if (flagsHold(c, cc))
      return;
    u32 _h0 = reg(c->args[0]);
    u32 _h1 = reg(c->args[1]);
    MInst& m = putP(FCMPU);
    m.nu = 2;
    m.r[0] = _h0;
    m.r[1] = _h1;
    flagsSet(c, (u8)bit);
  }
  RIVR_NOINLINE void branch(Inst* t) {
    Inst* c = t->args[0];
    MInst b = mP(BC);
    b.sym = t->tgt[0]->id;
    if (folded[c->id] && c->op == ::Op::VAll) {
      b.imm = allLanes(c) | 0x10;
    } else if ((folded[c->id] || flagsCond == c) && isFCmp(c->op)) {
      u32 bit;
      bool tr;
      fcmp(c, bit, tr);
      if (c->op == ::Op::FLe) {
        MInst& u = putP(BC);
        u.sym = t->tgt[1]->id;
        u.imm = 3 | 0x10;
      }
      b.imm = bit | (tr ? 0x10 : 0);
    } else if (folded[c->id] && (c->op == ::Op::And || c->op == ::Op::Or)) {
      bool isOr = c->op == ::Op::Or;
      u32 bit;
      bool tr, uns;
      for (u32 k = 0; k < 2; k++) {
        Inst* ck = c->args[k];
        cond(ck->op, bit, tr, uns);
        cmp(ck, uns, &bit);
        if (!k) {
          MInst& b1 = putP(BC);
          b1.sym = t->tgt[isOr ? 0 : 1]->id;
          b1.imm = bit | ((tr == isOr) ? 0x10 : 0);
        } else {
          b.imm = bit | (tr ? 0x10 : 0);
        }
      }
    } else if (folded[c->id] && c->op == ::Op::LtC) {
      // the high words decide unless they are equal
      u32 ra = reg(c->args[2]);
      cmpOps(ra, c->args[3], !c->sign, true);
      MInst& lt = putP(BC);
      lt.sym = t->tgt[c->imm ? 1 : 0]->id;
      lt.imm = CR_LT | 0x10;
      MInst& gt = putP(BC);
      gt.sym = t->tgt[c->imm ? 0 : 1]->id;
      gt.imm = CR_GT | 0x10;
      ra = reg(c->args[0]);
      cmpOps(ra, c->args[1], true, true);
      b.imm = CR_LT | (c->imm ? 0 : 0x10);
    } else if (folded[c->id] || (flagsCond == c && isCmp(c->op))) {
      u32 bit;
      bool tr, uns;
      cond(c->op, bit, tr, uns);
      cmp(c, uns, &bit);
      b.imm = bit | (tr ? 0x10 : 0);
    } else {
      u32 rc = reg(c);
      if (!recorded(rc)) {
        MInst m;
        m.op = w32 ? CMPWI : CMPDI;
        m.nu = 1;
        m.r[0] = rc;
        m.imm = 0;
        put(m);
      }
      b.imm = CR_EQ;
    }
    put(b);
    putBr(P_J, t->tgt[1]->id);
  }

  // --- POWER8 VMX/VSX vectors: element order of lxvw4x/lxvd2x is the same
  // for loads and stores, which element-wise loops need only ---
  static u32 lg(u32 bytes) { return bytes == 1 ? 0 : bytes == 2 ? 1
                                                 : bytes == 4   ? 2
                                                                : 3; }
  RIVR_NOINLINE void vmem(MInst& m, Inst* a, u32 baseIdx) {
    Addr r = address(a, 16);
    if ((m.op == LXV || m.op == STXV) && !r.index) {
      if (r.slot >= 0) {
        m.r[baseIdx] = R1;
        m.flags = MF_FRAME;
        m.sym = (u32)r.slot;
        m.imm = r.disp;
        return;
      }
      if (r.base && !(r.disp & 15) && fits16(r.disp)) {
        m.r[baseIdx] = reg(r.base);
        m.imm = r.disp;
        return;
      }
    }
    if (r.slot < 0 && r.base && !(r.index && r.disp) && (r.index || r.disp)) {
      m.r[baseIdx] = reg(r.base);
      u32 x = m.nd + m.nu++;
      m.r[x] = r.index ? reg(r.index) : kreg(r.disp);
      m.base = (u8)baseIdx;
      m.index = (u8)x;
    } else {
      m.r[baseIdx] = reg(a);
    }
  }
  RIVR_NOINLINE MInst& putVMemLd(u16 op, u32 d, Inst* a) {
    MInst m = mI(op, d, 0, 0);
    vmem(m, a, 1);
    return put(m);
  }
  RIVR_NOINLINE MInst& putVMemSt(u16 op, Inst* a, u32 val) {
    MInst m = mS(op, 0, val, 0);
    vmem(m, a, 0);
    return put(m);
  }
  // vspltis, once per block and value
  u32 splatBlock = ~0u;
  Vec<MInst> splats;
  RIVR_NOINLINE u32 vsplti(u32 k, i64 c) {
    if (splatBlock != (u32)(cb - &mf.blocks[0]))
      splats.clear();
    splatBlock = (u32)(cb - &mf.blocks[0]);
    for (const MInst& s : splats)
      if (s.op == VSPLTISB + k && s.imm == c)
        return s.r[0];
    MInst& m = putI((u16)(VSPLTISB + k), newV(RC_VEC), 0, c);
    m.nu = 0;
    splats.push(m);
    return m.r[0];
  }
  // 0x80000000 in every word: -1 shifted by 31, the low bits of -1
  RIVR_NOINLINE u32 signMask() {
    u32 o = vsplti(2, -1), t = newV(RC_VEC);
    putR(VSLW, t, o, o);
    return t;
  }
  // 1.0 / 2^s in every f32 lane: a splatted word 1 converted (vcfsx scales)
  RIVR_NOINLINE u32 fpow2(u32 s) {
    u32 t = newV(RC_VEC);
    putI(VCFSX, t, vsplti(2, 1), s);
    return t;
  }
  // estimates refined by a Newton-Raphson step (AltiVec PEM 4.2.2.1):
  // y0 + y0 (1 - b y0), and y0 + y0 / 2 (1 - (b y0) y0) for 1 / sqrt(b),
  // b y0 first: y0^2 of a large b flushes to 0 where the unit has no denormals
  RIVR_NOINLINE u32 recip(u32 b) {
    u32 y0 = newV(RC_VEC), t = newV(RC_VEC), y1 = newV(RC_VEC);
    putI(VREFP, y0, b, 0);
    putR3(VNMSUBFP, t, y0, b, fpow2(0));
    putR3(VMADDFP, y1, y0, t, y0);
    return y1;
  }
  RIVR_NOINLINE u32 rsqrt(u32 b) {
    u32 y0 = newV(RC_VEC), s = newV(RC_VEC), h = newV(RC_VEC), t = newV(RC_VEC), y1 = newV(RC_VEC), z = signMask();
    putI(VRSQRTEFP, y0, b, 0);
    putR3(VMADDFP, s, b, y0, z);
    putR3(VMADDFP, h, y0, fpow2(1), z);
    putR3(VNMSUBFP, t, s, y0, fpow2(0));
    putR3(VMADDFP, y1, t, h, y0);
    return y1;
  }
  // a square root only a division of its block divides by: 1 / sqrt in it
  RIVR_NOINLINE bool rsqrtOf(Inst* x) {
    if (x->op != ::Op::FSqrt || realUsers(x) != 1)
      return false;
    Inst* u = realUser(x);
    return u->op == ::Op::FDiv && u->bb == x->bb && u->args[1] == x && u->args[0] != x;
  }
  static bool fone(Inst* x) {
    return x->op == ::Op::VSplat && x->args[0]->op == ::Op::Const && (u32)x->args[0]->imm == 0x3f800000u;
  }
  // a shift count in every lane: vspltis with counts modulo the lane width
  RIVR_NOINLINE u32 vcount(u32 k, u32 c) {
    if (k < 3)
      return vsplti(k, k == 2 && c >= 16 ? (i64)c - 32 : (i64)c);
    if (c < 16 || c >= 48)
      return vsplti(0, c >= 48 ? (i64)c - 64 : (i64)c);
    if (isa3()) {
      MInst& m = putI(XXSPLTIB, newV(RC_VEC), 0, c);
      m.nu = 0;
      return m.r[0];
    }
    u32 r = kreg(c), t = newV(RC_VEC);
    putI(MTVSRD, t, r, 0);
    putR(XXPERMDI, t, t, t);
    return t;
  }

  u32 vecZero() override { return vsplti(2, 0); }

  // x ^ the lanes' sign bits: x (unsigned compares of flipped values)
  RIVR_NOINLINE Inst* unflip(Inst* x) {
    if (x->op != ::Op::Xor)
      return nullptr;
    u64 sb = 1ull << (8 * laneBytes(x->ty) - 1);
    for (u32 k = 0; k < 2; k++) {
      Inst* s = x->args[k];
      if (s->op == ::Op::VSplat && isC(s->args[0]) && ((u64)s->args[0]->imm & (sb | (sb - 1))) == sb)
        return x->args[1 - k];
    }
    return nullptr;
  }
  bool ltU(Inst* c) { return c->op == ::Op::LtS && unflip(c->args[0]) && unflip(c->args[1]); }
  RIVR_NOINLINE bool flipXor(Inst* x) {
    if (!unflip(x))
      return false;
    for (Inst* u : x->users)
      if (u->op != ::Op::DbgValue && !ltU(u))
        return false;
    return true;
  }
  RIVR_NOINLINE bool flipOnly(Inst* x) {
    if (x->op == ::Op::VSplat) {
      for (Inst* u : x->users)
        if (u->op != ::Op::DbgValue && (!flipXor(u) || unflip(u) == x))
          return false;
      return true;
    }
    return flipXor(x);
  }
  // a lane compare that only its block's VAll tests, in the record form there;
  // an And tree of (-1 < x) (all lanes non-negative) folds to a vor tree + one vcmpgts.
  RIVR_NOINLINE static bool isNonNeg(Inst* c) {
    return c->op == ::Op::LtS && !isVecFloat(c->ty) && c->args[0]->op == ::Op::VSplat &&
           isC(c->args[0]->args[0]) && c->args[0]->args[0]->imm == -1;
  }
  RIVR_NOINLINE bool allNonNeg(Inst* x, Block* bb) {
    return x->bb == bb && realUsers(x) == 1 &&
           (isNonNeg(x) || (x->op == ::Op::And && allNonNeg(x->args[0], bb) && allNonNeg(x->args[1], bb)));
  }
  RIVR_NOINLINE bool allFused(Inst* c) {
    Inst* u = realUser(c);
    if ((c->op == ::Op::Eq || c->op == ::Op::LtS || c->op == ::Op::LtU) && realUsers(c) == 1 && u->op == ::Op::VAll && u->bb == c->bb)
      return true;
    if (!(c->op == ::Op::And || isNonNeg(c)))
      return false;
    Inst* top = c;
    while (realUsers(top) == 1 && (u = realUser(top))->op == ::Op::And && u->bb == c->bb)
      top = u;
    return top->op == ::Op::And && realUsers(top) == 1 && (u = realUser(top))->op == ::Op::VAll &&
           u->bb == c->bb && allNonNeg(top, c->bb);
  }
  RIVR_NOINLINE u32 emitOrTree(Inst* x, Inst*& negOne) {
    if (isNonNeg(x)) {
      negOne = x->args[0];
      return reg(x->args[1]);
    }
    u32 a = emitOrTree(x->args[0], negOne), b = emitOrTree(x->args[1], negOne), d = newV(RC_VEC);
    putR(VOR, d, a, b);
    return d;
  }
  // vcmpequ, vcmpgts with the operands swapped, vcmpgtu of unflipped ones
  RIVR_NOINLINE void vcmp(Inst* c, u32 d, bool rec) {
    u32 k = lg(laneBytes(c->ty));
    Inst *a = c->args[0], *b = c->args[1];
    u16 op = (u16)(VCMPEQUB + k);
    if (c->op == ::Op::LtS) {
      op = (u16)((ltU(c) ? VCMPGTUB : VCMPGTSB) + k);
      a = ltU(c) ? unflip(c->args[1]) : b;
      b = ltU(c) ? unflip(c->args[0]) : c->args[0];
    } else if (c->op == ::Op::LtU) {
      op = (u16)(VCMPGTUB + k);
      std::swap(a, b);
    }
    MInst& m = putR(op, d, reg(a), reg(b));
    m.aux = rec;
    m.flags |= rec ? MF_VOL : 0;
  }
  // VAll's condition in cr6: every lane of a fused compare true, or none of
  // the mask's lanes equal to zero (MF_VOL: the record kept for cr6 alone)
  RIVR_NOINLINE u32 allLanes(Inst* c) {
    Inst* m = c->args[0];
    if (m->op == ::Op::And && allNonNeg(m, c->bb)) {
      Inst* negOne = nullptr;
      u32 o = emitOrTree(m, negOne);
      MInst& e = putR((u16)(VCMPGTSB + lg(laneBytes(m->ty))), newV(RC_VEC), o, reg(negOne));
      e.aux = 1;
      e.flags |= MF_VOL;
      return CR_6 | CR_LT;
    }
    if (allFused(m)) {
      vcmp(m, newV(RC_VEC), true);
      return CR_6 | CR_LT;
    }
    u32 rm = reg(m);
    if (recorded(rm, true))
      return CR_6 | CR_LT;
    u32 z = vsplti(2, 0);
    MInst& e = putR((u16)(VCMPEQUB + lg(laneBytes(m->ty))), newV(RC_VEC), rm, z);
    e.aux = 1;
    e.flags |= MF_VOL;
    return CR_6 | CR_EQ;
  }

  // e ^ ((t ^ e) & m), the vectorizer's blend, is vsel; where t ^ e is one as
  // well, every other from the innermost on: what one takes in is computed nowhere
  RIVR_NOINLINE bool blendOf(Inst* o, BitMux& r) {
    bool is = false;
    BitMux n;
    for (Inst* x = o; x->op == ::Op::Xor && !flipOnly(x) && matchBitMux(x, n, 1); x = n.s1, is = !is)
      if (x == o)
        r = n;
    return is;
  }
  RIVR_NOINLINE bool inBlend(Inst* x) {
    Inst* u = realUser(x);
    BitMux r;
    if (!u || realUsers(x) != 1)
      return false;
    if (x->op == ::Op::And)
      return blendOf(u, r) && r.s0 == x;
    Inst* o = u->op == ::Op::And ? realUser(u) : nullptr;
    return x->op == ::Op::Xor && o && blendOf(o, r) && r.s1 == x;
  }

  // a 16-bit lane product only add x takes: vmladduhm a, b, the other addend
  RIVR_NOINLINE Inst* mulOf(Inst* x) {
    for (u32 k = 0; x->op == ::Op::Add && x->ty == IT_V16 && k < 2; k++) {
      Inst* p = x->args[k];
      if (p->op == ::Op::Mul && p->bb == x->bb && realUsers(p) == 1)
        return p;
    }
    return nullptr;
  }
  RIVR_NOINLINE bool mulPair(Inst* s) {
    if (s->op != ::Op::Add || s->ty != IT_V16)
      return false;
    Inst *p0 = s->args[0], *p1 = s->args[1];
    return p0 != p1 && p0->op == ::Op::Mul && p1->op == ::Op::Mul && p0->bb == s->bb && p1->bb == s->bb &&
           realUsers(p0) == 1 && realUsers(p1) == 1;
  }
  // Add(Add(Mul, Mul), c): fold c into the first vmladduhm
  RIVR_NOINLINE Inst* mul2Of(Inst* x) {
    if (x->op != ::Op::Add || x->ty != IT_V16 || x->args[0] == x->args[1] || mulOf(x))
      return nullptr;
    for (u32 k = 0; k < 2; k++) {
      Inst* s = x->args[k];
      if (s->bb == x->bb && realUsers(s) == 1 && mulPair(s))
        return s;
    }
    return nullptr;
  }
  bool inMla(Inst* p) {
    if (p->ty != IT_V16 || realUsers(p) != 1)
      return false;
    Inst* u = realUser(p);
    if (p->op == ::Op::Add)
      return mul2Of(u) == p;
    if (p->op == ::Op::Mul)
      return mulOf(u) == p || (u->op == ::Op::Add && realUsers(u) == 1 && mul2Of(realUser(u)) == u);
    return false;
  }

  // lanes of 1 << s bytes extended to 1 << L into d: merges with zeros or
  // signed unpacks of the high half (big-endian numbering) or the low one,
  // the first by hi, the others where the previous left the lanes
  RIVR_NOINLINE void widen(u32 d, u32 x, u32 s, u32 L, bool sign, bool hi) {
    u32 z = sign ? 0 : vsplti(2, 0);
    for (; s < L; s++, hi = be) {
      u32 t = s + 1 == L ? d : newV(RC_VEC);
      if (sign)
        putI((u16)((hi ? VUPKHSB : VUPKLSB) + s), t, x, 0);
      else
        putR((u16)((hi ? VMRGHB : VMRGLB) + s), t, z, x);
      x = t;
    }
  }
  struct UnpackKey {
    u32 src, l, dst;
    bool hi, sign;
  };
  u32 unpackBlock = ~0u;
  Vec<UnpackKey> unpacks;
  // VUnpack: part j's elements of x, one half per level (big endian the
  // high one for a clear bit, little endian the low one: lvx; POWER8's first
  // level the other one of doublewords lxvd2x left unswapped)
  RIVR_NOINLINE void unpack(Inst* i, u32 x) {
    u32 bid = (u32)(cb - &mf.blocks[0]);
    if (unpackBlock != bid) {
      unpacks.clear();
      unpackBlock = bid;
    }
    // f16 -> f32 (xvcvhpsp) and f32 -> f64 (xvcvspdp): duplicate each element across its target lane
    if (isVecFloat(i->ty)) {
      bool hi = (be != (i->imm & 1)) ^ (!be && !isa3() && (!swapLE || unswappedSrc(i->args[0])));
      u32 t = newV(RC_VEC);
      if (i->ty == IT_VF32) {
        putR(hi ? VMRGHH : VMRGLH, t, x, x);
        putI(XVCVHPSP, v(i), t, 0);
      } else {
        putR(hi ? XXMRGHW : XXMRGLW, t, x, x);
        putI(XVCVSPDP, v(i), t, 0);
      }
      return;
    }
    u32 L = lg(laneBytes(i->ty)), s = lg(i->size), z = i->sign ? 0 : vsplti(2, 0);
    for (u32 l = s; l < L; l++) {
      bool bit = (u64)i->imm >> (L - 1 - l) & 1;
      bool hi = (be != bit) ^ (vsx() && !be && !isa3() && (!swapLE || unswappedSrc(i->args[0])) && l == s);
      if (l + 1 < L) {
        bool hit = false;
        for (const UnpackKey& u : unpacks)
          if (u.src == x && u.l == l && u.hi == hi && u.sign == (bool)i->sign) {
            x = u.dst;
            hit = true;
            break;
          }
        if (hit)
          continue;
      }
      u32 t = l + 1 == L ? v(i) : newV(RC_VEC);
      if (i->sign)
        putI((u16)((hi ? VUPKHSB : VUPKLSB) + l), t, x, 0);
      else
        putR((u16)((hi ? VMRGHB : VMRGLB) + l), t, z, x);
      if (l + 1 < L)
        unpacks.push(UnpackKey{x, l, t, hi, (bool)i->sign});
      x = t;
    }
  }
  // a VLoad of narrower elements, their n bytes in lane order: POWER8 loads
  // them into a general register (big endian shifted to the top); AltiVec
  // permutes the aligned vectors of the first and the last byte (one if
  // aligned to n) by lvsl (lvsr little endian)
  RIVR_NOINLINE void extLoad(Inst* i, Inst* a) {
    u32 L = lg(laneBytes(i->ty)), s = lg(i->size), n = 16u >> (L - s), x = newV(RC_VEC);
    if (vsx()) {
      u32 g = newV();
      MInst m = mI(n == 8 ? LD : n == 4 ? LWZ
                                        : LHZ,
                   g, 0, 0);
      addrMode(a, m, 1, n);
      put(m);
      if (be && n < 8) {
        u32 h = newV();
        putI(SLDI, h, g, 64 - 8 * n);
        g = h;
      }
      bool fl = isVecFloat(i->ty);
      if (fl && lanesBE()) {
        u32 h = newV();
        putI(ROTLDI, h, g, 32);
        g = h;
      }
      putI(MTVSRD, x, g, 0);
      // f16 -> f32 (vmrghh + xvcvhpsp) and f32 -> f64 (xxmrghw + xvcvspdp)
      if (fl) {
        u32 t = newV(RC_VEC);
        if (i->ty == IT_VF32) {
          putR(VMRGHH, t, x, x);
          putI(XVCVHPSP, v(i), t, 0);
        } else {
          putR(XXMRGHW, t, x, x);
          putI(XVCVSPDP, v(i), t, 0);
        }
        return;
      }
    } else {
      u32 ra = reg(a), lo = newV(RC_VEC), hi = lo, c = newV(RC_VEC);
      putI(LVX, lo, ra, 0);
      if (!(i->aux & 2)) {
        u32 e = newV();
        hi = newV(RC_VEC);
        putI(ADDI, e, ra, n - 1);
        putI(LVX, hi, e, 0);
      }
      putI(be ? LVSL : LVSR, c, ra, 0);
      putR3(VPERM, x, be ? lo : hi, be ? hi : lo, c);
    }
    widen(v(i), x, s, L, i->sign, be || vsx());
  }
  // a VStore of narrower elements: the lanes packed modulo with themselves
  // repeat their n bytes over the vector, stored from a general register
  // (POWER8) or as the words at the address aligned to n (AltiVec stvewx)
  RIVR_NOINLINE void truncStore(Inst* i, Inst* a, Inst* b) {
    u32 L = lg(laneBytes(b->ty)), s = lg(i->size), n = 16u >> (L - s), x = reg(b);
    // f32 -> f16 (xvcvsphp + vpkuwum) and f64 -> f32 (xvcvdpsp + xxsldwi)
    if (isVecFloat(b->ty)) {
      u32 c = newV(RC_VEC), w = newV(RC_VEC), g = newV();
      if (b->ty == IT_VF32) {
        putI(XVCVSPHP, c, x, 0);
        putR(VPKUWUM, w, c, c);
      } else {
        putI(XVCVDPSP, c, x, 0);
        putRI(XXSLDWI, w, c, c, 1);
      }
      putI(MFVSRD, g, w, 0);
      if (lanesBE()) {
        u32 h = newV();
        putI(ROTLDI, h, g, 32);
        g = h;
      }
      MInst m = mS(STD, 0, g, 0);
      addrMode(a, m, 0, 8);
      put(m);
      return;
    }
    for (u32 w = L; w > s; w--) {
      u32 t = newV(RC_VEC);
      putR((u16)(VPKUHUM + w - 1), t, x, x);
      x = t;
    }
    if (vsx()) {
      u32 g = newV();
      putI(MFVSRD, g, x, 0);
      MInst m = mS(n == 8 ? STD : n == 4 ? STW
                                         : STH,
                   0, g, 0);
      addrMode(a, m, 0, n);
      put(m);
      return;
    }
    u32 ra = reg(a);
    if (!(i->aux & 2))
      fatal("internal: AltiVec truncating store not aligned to its bytes");
    for (u32 o = 0; o < n; o += 4) {
      u32 c = o ? kreg(o) : 0;
      MInst& m = putS(STVEWX, ra, x, 0);
      if (o) {
        m.nu = 3;
        m.r[2] = c;
        m.index = 2;
      }
    }
  }

  // a load of a permute control, which only VPerm takes as such
  RIVR_NOINLINE static bool permCtl(Inst* c) {
    bool any = false;
    for (Inst* u : c->users) {
      if (u->op == ::Op::DbgValue)
        continue;
      if (u->op != ::Op::VPerm || u->args[1] != c || u->args[0] == c || (u->args.n > 2 && u->args[2] == c))
        return false;
      any = true;
    }
    return any;
  }
  // VStore aux 4 of size bytes (POWER8): pieces of 8, 4, 2 and 1 bytes from
  // the doubleword holding each (mfvsrd reads the first in big-endian
  // numbering, which holds the bytes 0 to 7 on big endian, 8 to 15 reversed
  // on little endian), shifted down
  RIVR_NOINLINE void partStore(Inst* i, Inst* a, u32 x) {
    u32 ra = reg(a), sw = 0;
    u32 g[2] = {};
    for (u32 o = 0; o < i->size;) {
      u32 n = i->size - o >= 8 ? 8 : i->size - o >= 4 ? 4
                                 : i->size - o >= 2   ? 2
                                                      : 1,
          dw = o / 8, b = o % 8;
      if (!g[dw]) {
        u32 r = x;
        if ((dw == 1) == be) {
          if (!sw) {
            sw = newV(RC_VEC);
            putRI(XXPERMDI, sw, x, x, 2);
          }
          r = sw;
        }
        g[dw] = newV();
        putI(MFVSRD, g[dw], r, 0);
      }
      u32 v = g[dw], sh = 8 * (be ? 8 - b - n : b);
      if (sh) {
        v = newV();
        putI(SRDI, v, g[dw], sh);
      }
      putS(n == 8 ? STD : n == 4 ? STW
                      : n == 2   ? STH
                                 : STB,
           ra, v, o);
      o += n;
    }
  }

  void vecShiftBy(MInst& m, Inst* i) override {
    m.op = (u16)(m.op + lg(laneBytes(i->ty)));
    m.nu = 2;
    m.r[2] = reg(i->args[1]);
    put(m);
  }
  void vecPut(MInst& m, const VecForm& f, Inst* i) override {
    u32 k = lg(laneBytes(i->ty));
    if (f.shape == VS_SHIFT || f.shape == VS_ROTL) {
      m.op = (u16)(m.op + k);
      m.nu = 2;
      m.r[2] = vcount(k, (u32)m.imm);
      m.imm = 0;
    } else if (f.imm) {
      m.op = (u16)(m.op + k);
      m.imm = 0;
    }
    put(m);
  }

  RIVR_NOINLINE void spillVecWords(u32 vec, u32 sl, u16 stOp, u32* dst, u32 n) {
    u32 addr = newV();
    atSlot(putI(ADDI, addr, R1, 0), 0, sl);
    putS(stOp, addr, vec, 0);
    for (u32 j = 0; j < n; j++)
      atSlot(putI(LWZ, dst[j], R1, 0), j * 4, sl);
  }

  RIVR_NOINLINE void vred(Inst* i, Inst* a, u8 t) {
    if ((t != IT_V8 && t != IT_V16 && t != IT_V32) || i->imm != (i64)::Op::Add)
      fatal("internal: unsupported VRed for PPC");
    u32 ra = reg(a);
    if (t == IT_V32) {
      if (vsx()) {
        if (i->aux) {
          u32 z = vsplti(2, 0), h = newV(RC_VEC), l = newV(RC_VEC), s1 = newV(RC_VEC), sw = newV(RC_VEC), s = newV(RC_VEC);
          putR(VMRGHW, h, z, ra);
          putR(VMRGLW, l, z, ra);
          putR(VADDUDM, s1, h, l);
          putRI(XXPERMDI, sw, s1, s1, 2);
          putR(VADDUDM, s, s1, sw);
          putI(MFVSRD, v(i), s, 0);
        } else {
          u32 t1 = newV(RC_VEC), s1 = newV(RC_VEC), t2 = newV(RC_VEC), s = newV(RC_VEC), tmp = newV();
          putRI(XXPERMDI, t1, ra, ra, 2);
          putR(VADDUWM, s1, ra, t1);
          putI(VSPLTW, t2, s1, 1);
          putR(VADDUWM, s, s1, t2);
          putI(MFVSRD, tmp, s, 0);
          putI(SRDI, v(i), tmp, 32);
        }
      } else if (i->aux && !w32) {
        mf.slots.push(MSlot{16, 16, 0});
        u32 w[4], s0 = newV(), s1 = newV();
        for (u32 j = 0; j < 4; j++)
          w[j] = newV();
        spillVecWords(ra, mf.slots.n - 1, STVX, w, 4);
        putR(ADD, s0, w[0], w[1]);
        putR(ADD, s1, w[2], w[3]);
        putR(ADD, v(i), s0, s1);
      } else {
        u32 h = newV(RC_VEC), l = newV(RC_VEC), s1 = newV(RC_VEC), s2 = newV(RC_VEC), s = newV(RC_VEC), u = newV(RC_VEC), dst = v(i);
        putR(VMRGHW, h, ra, ra);
        putR(VMRGLW, l, ra, ra);
        putR(VADDUWM, s1, h, l);
        putR(VMRGLW, s2, s1, s1);
        putR(VADDUWM, s, s1, s2);
        putI(VSPLTW, u, s, 0);
        spillVecWords(u, cvtSlot(), STVEWX, &dst, 1);
      }
      return;
    }
    u32 z = vsplti(2, 0), q = newV(RC_VEC), s = newV(RC_VEC);
    if (t == IT_V8)
      putR(VSUM4UBS, q, ra, z);
    else
      putR3(VMSUMUHM, q, ra, vsplti(1, 1), z);
    putR(VSUMSWS, s, q, z);
    if (vsx()) {
      u32 u = newV(RC_VEC);
      putRI(XXPERMDI, u, s, s, 3);
      putI(MFVSRD, v(i), u, 0);
    } else {
      u32 u = newV(RC_VEC), dst = v(i);
      putI(VSPLTW, u, s, 3);
      spillVecWords(u, cvtSlot(), STVEWX, &dst, 1);
    }
  }

  RIVR_NOINLINE void vsplat(Inst* i, Inst* a, u8 t, u32 k) {
    if (isC(a) && t != IT_VF32 && t != IT_VF64) {
      i64 c = k == 0 ? (i8)a->imm : k == 1 ? (i16)a->imm
                                : k == 2   ? (i32)a->imm
                                           : a->imm;
      if (k < 3 && c >= -16 && c <= 15) {
        MInst& m = putI((u16)(VSPLTISB + k), v(i), 0, c);
        m.nu = 0;
        return;
      }
      if (k == 0 && isa3()) {
        MInst& m = putI(XXSPLTIB, v(i), 0, c & 0xff);
        m.nu = 0;
        return;
      }
      if (k == 3 && (c == 0 || c == -1)) {
        MInst& m = putI(VSPLTISW, v(i), 0, c);
        m.nu = 0;
        return;
      }
      if (isa31() && vsx() && (k == 1 || k == 2 || (k == 3 && (u32)c == (u32)((u64)c >> 32)))) {
        u32 w = k == 1 ? (u32)(u16)c * 0x00010001u : (u32)c;
        MInst& m = putI(XXSPLTIW, v(i), 0, w);
        m.nu = 0;
        return;
      }
    }
    if ((t == IT_VF32 || t == IT_VF64) && a->op == ::Op::Const && a->imm == 0) {
      MInst& m = putI(VSPLTISW, v(i), 0, 0);
      m.nu = 0;
      return;
    }
    if ((t == IT_VF32 || t == IT_VF64) && a->op == ::Op::Const && isa31() && vsx()) {
      u32 u = (u32)a->imm;
      if (t == IT_VF32) {
        MInst& m = putI(XXSPLTIW, v(i), 0, u);
        m.nu = 0;
        return;
      }
      if (f64AsF32((u64)a->imm, u)) {
        MInst& m = putI(XXSPLTIDP, v(i), 0, u);
        m.nu = 0;
        return;
      }
    }
    if (splatted(a)) {
      u32 w = (u32)a->imm ^ (be ? 0 : lanesBE() ? 1
                                                : 3);
      putI(XXSPLTW, v(i), reg(a->args[0]), w);
      return;
    }
    u32 x = reg(a), tv = newV(RC_VEC);
    if (!vsx()) {
      // AltiVec: through an aligned stack slot, the word or single in
      // element 0 (little endian: lvx reverses the bytes, element 3)
      mf.slots.push(MSlot{16, 16, 0});
      u32 sa = newV();
      atSlot(putI(ADDI, sa, R1, 0), 0, mf.slots.n - 1);
      putS(t == IT_VF32 ? STFS : STW, sa, x, 0);
      putI(LVX, tv, sa, 0);
      u32 e = k == 0 ? 3 : k == 1 ? 1
                                  : 0;
      putI((u16)(VSPLTB + k), v(i), tv, be ? e : (16u >> k) - 1);
      return;
    }
    if (t == IT_VF32) {
      putI(XSCVDPSPN, tv, x, 0);
      putI(XXSPLTW, v(i), tv, 0);
      return;
    }
    if (t == IT_VF64) {
      putR(XXPERMDI, v(i), x, x);
      return;
    }
    if (k == 3) {
      putI(MTVSRD, tv, x, 0);
      putR(XXPERMDI, v(i), tv, tv);
      return;
    }
    // the word lands in element 1 (big-endian numbering): its low byte, half or word
    putI(MTVSRWZ, tv, x, 0);
    putI((u16)(VSPLTB + k), v(i), tv, k == 0 ? 7 : k == 1 ? 3
                                                          : 1);
  }

  RIVR_NOINLINE void vinst(Inst* i) {
    if (i->op == ::Op::VMach || i->op == ::Op::Bitcast) {  // (a cast)
      selMov(v(i), reg(i->args[0]), i->ty);
      return;
    }
    if (((i->op == ::Op::Xor || i->op == ::Op::VSplat) && flipOnly(i)) || allFused(i) || inMla(i) ||
        ((i->op == ::Op::And || i->op == ::Op::Xor) && inBlend(i)))
      return;
    if (xxevalMark.n && xxevalMark[i->id] == 1)
      return;
    if (xxevalMark.n && xxevalMark[i->id] == 2) {
      const XxevalTree& xt = xxevalTrees[xxevalIdx[i->id]];
      u32 ra = reg(xt.leaf[0]), rb = xt.nl > 1 ? reg(xt.leaf[1]) : ra, rc = xt.nl > 2 ? reg(xt.leaf[2]) : rb;
      MInst& m = putR3(XXEVAL, v(i), ra, rb, rc);
      m.imm = xt.imm;
      return;
    }
    if (Inst* p = mulOf(i)) {
      u32 ra = reg(p->args[0]), rb = reg(p->args[1]);
      putR3(VMLADDUHM, v(i), ra, rb, reg(i->args[i->args[0] == p]));
      return;
    }
    if (Inst* s = mul2Of(i)) {
      Inst *p0 = s->args[0], *p1 = s->args[1];
      u32 t = newV(RC_VEC);
      putR3(VMLADDUHM, t, reg(p0->args[0]), reg(p0->args[1]), reg(i->args[i->args[0] == s]));
      putR3(VMLADDUHM, v(i), reg(p1->args[0]), reg(p1->args[1]), t);
      return;
    }
    BitMux bl;
    if (blendOf(i, bl)) {
      u32 re = reg(bl.ev), rt = reg(bl.tv);
      putR3(VSEL, v(i), re, rt, reg(bl.m));
      return;
    }
    // xvrspi*, xvrdpi* (VSX), vrfi* (AltiVec f32)
    if (i->op == ::Op::FRound) {
      putI(vsx() ? XVRPI : VRFI, v(i), reg(i->args[0]), i->imm | (i->ty == IT_VF64 ? 8 : 0));
      return;
    }
    if (i->op == ::Op::Neg && isa3() && vsx() && (i->ty == IT_V32 || i->ty == IT_V64)) {
      putI(i->ty == IT_V32 ? VNEGW : VNEGD, v(i), reg(i->args[0]), 0);
      return;
    }
    if (vecForm(i))
      return;
    Inst* a = i->args.n > 0 ? i->args[0] : nullptr;
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    u8 vt = i->op == ::Op::VStore ? b->ty : i->op == ::Op::VAll || i->op == ::Op::VFirst || i->op == ::Op::VRed ? a->ty
                                                                                                                : i->ty;
    u32 k = lg(laneBytes(vt));
    switch (i->op) {
    case ::Op::VLoad: {
      if (narrow(i)) {
        extLoad(i, a);
        break;
      }
      // little endian: a permute control complemented (vperm of swapped operands)
      if (!be && permCtl(i)) {
        u32 c = newV(RC_VEC), ld = isa3() ? c : newV(RC_VEC);
        putVMemLd(isa3() ? LXV : LXVD2X, ld, a);
        if (!isa3())
          putRI(XXPERMDI, c, ld, ld, 2);
        putR(VNOR, v(i), c, c);
        break;
      }
      bool doSwap = swapLE && !unswappedVLoad(i);
      u32 dst = doSwap ? newV(RC_VEC) : v(i);
      putVMemLd(!vsx() ? LVX : isa3() ? LXV
                                      : LXVD2X,
                dst, a);
      if (doSwap)
        putRI(XXPERMDI, v(i), dst, dst, 2);
      break;
    }
    case ::Op::VStore: {
      if (vstoreGid.n && vstoreGid[i->id]) {
        StoreGrp& g = vstoreGrps[vstoreGid[i->id] - 1];
        u32 pos = vstoreGpos[i->id], len = vstoreGlen[i->id];
        g.vals[pos] = reg(b);
        if (pos + 1 < len)
          break;
        u32 s = lg(i->size);
        bool firstHi = be || (!isa3() && !swapLE);
        u32 x = newV(RC_VEC);
        if (len == 2) {
          putR((u16)(VPKUHUM + s), x, firstHi ? g.vals[0] : g.vals[1], firstHi ? g.vals[1] : g.vals[0]);
        } else {
          u32 q01 = newV(RC_VEC), q23 = newV(RC_VEC);
          putR((u16)(VPKUHUM + s + 1), q01, be ? g.vals[0] : g.vals[1], be ? g.vals[1] : g.vals[0]);
          putR((u16)(VPKUHUM + s + 1), q23, be ? g.vals[2] : g.vals[3], be ? g.vals[3] : g.vals[2]);
          putR((u16)(VPKUHUM + s), x, firstHi ? q01 : q23, firstHi ? q23 : q01);
        }
        if (swapLE) {
          u32 sw = newV(RC_VEC);
          putRI(XXPERMDI, sw, x, x, 2);
          x = sw;
        }
        putVMemSt(isa3() ? STXV : STXVD2X, g.st0->args[0], x);
        break;
      }
      if (narrow(i)) {
        truncStore(i, a, b);
        break;
      }
      if (i->aux == 4 && i->size < 16) {
        partStore(i, a, reg(b));
        break;
      }
      u32 x = reg(b);
      if (swapLE) {
        u32 s = newV(RC_VEC);
        putRI(XXPERMDI, s, x, x, 2);
        x = s;
      }
      putVMemSt(!vsx() ? STVX : isa3() ? STXV
                                       : STXVD2X,
                a, x);
      break;
    }
    case ::Op::Eq:
    case ::Op::LtS:
    case ::Op::LtU: vcmp(i, v(i), false); break;
    case ::Op::VAll:
      if (!folded[i->id]) {
        auto _h0 = allLanes(i);
        u32 _h1 = v(i);
        MInst& s = putP(SETCR);
        s.imm = _h0;
        s.nd = 1;
        s.r[0] = _h1;
      }
      break;
    case ::Op::VFirst: {
      if (!vsx()) {
        // AltiVec: the zero lanes complemented through a slot, its words in
        // memory order (lwbrx little endian); each word's leading zeros added
        // while all before it are zero (the sum r is 32 j: (r + 128 - 32 j) >> 7)
        u32 n = newV(RC_VEC), addr = newV(), r = 0, ra = reg(a);
        putR(VNOR, n, ra, ra);
        mf.slots.push(MSlot{16, 16, 0});
        u32 sl = mf.slots.n - 1;
        atSlot(putI(ADDI, addr, R1, 0), 0, sl);
        putS(STVX, addr, n, 0);
        for (u32 j = 0; j < 4; j++) {
          u32 w = newV(), c = newV(), p = addr;
          if (be) {
            atSlot(putI(LWZ, w, R1, 0), j * 4, sl);
          } else {
            if (j)
              putI(ADDI, p = newV(), addr, j * 4);
            putI(LWBRX, w, p, 0);
          }
          putI(CNTLZW, c, w, 0);
          if (!j) {
            r = c;
            continue;
          }
          u32 z = newV(), f = newV(), mk = newV(), t = newV(), s = newV();
          putI(ADDI, z, r, 128 - 32 * j);
          putI(SRWI, f, z, 7);
          putI(NEG, mk, f, 0);
          putR(AND, t, c, mk);
          putR(ADD, s, r, t);
          r = s;
        }
        putI(SRWI, v(i), r, 3 + k);
        break;
      }
      // POWER8: the zero lanes' byte bits gathered by vbpermq with the bit
      // numbers 8 j of the bytes in lane order j, the first by leading zeros
      u32 z = kreg(0), c = newV(RC_VEC), p = newV(RC_VEC), n = newV(RC_VEC), g = newV(RC_VEC), r = newV(), q = newV(), ra = reg(a);
      putI(LVSL, c, z, 0);
      if (!be) {
        u32 f = vsplti(0, (swapLE || isa3()) ? 15 : 7), d = newV(RC_VEC);
        putR(VXOR, d, c, f);
        c = d;
      }
      putR(VSLB, p, c, vsplti(0, 3));
      putR(VNOR, n, ra, ra);
      putR(VBPERMQ, g, n, p);
      putI(MFVSRD, r, g, 0);
      putI(CNTLZD, q, r, 0);
      u32 e = k ? newV() : v(i);
      putI(ADDI, e, q, -48);
      if (k)
        putI(SRWI, v(i), e, k);
      break;
    }
    case ::Op::VRed: vred(i, a, vt); break;
    // the doubleword of the lane first, as mfvsrd and scalars have it
    case ::Op::VExtract: {
      if (splatted(i))
        break;
      u32 x = reg(a), n = 8 / i->size, dw = (u32)i->imm / n, w = (u32)i->imm % n;
      if (!be) {
        w = n - 1 - w;
        dw ^= !lanesBE();
      }
      bool one = i->ty == IT_F32;
      if (one ? dw || w : dw) {
        u32 t = i->ty == IT_F64 ? v(i) : newV(RC_VEC);
        putRI(one ? XXSLDWI : XXPERMDI, t, x, x, one ? 2 * dw + w : 2);
        x = t;
      } else if (i->ty == IT_F64) {
        putRI(XXPERMDI, v(i), x, x, 0);
      }
      if (one) {
        putI(XSCVSPDPN, v(i), x, 0);
      } else if (i->ty != IT_F64) {
        bool low = i->size == 8 || (w && i->lowBits && i->lowBits <= 32);
        u32 g = low ? v(i) : newV();
        putI(MFVSRD, g, x, 0);
        if (!low)
          putI(w ? CLRLDI : SRDI, v(i), g, 32);
      }
      break;
    }
    case ::Op::VSplat: vsplat(i, a, vt, k); break;
    case ::Op::VPack: {
      bool firstHi = be || (!isa3() && !swapLE);
      auto laneReg = [&](Inst* x) {
        u32 r = reg(x);
        if (vt == IT_VF64)
          return r;
        u32 tv = newV(RC_VEC);
        if (vt == IT_VF32) {
          putI(XSCVDPSPN, tv, r, 0);
        } else if (vt == IT_V64) {
          putI(MTVSRD, tv, r, 0);
        } else {
          u32 s = newV(RC_VEC);
          putI(MTVSRWZ, s, r, 0);
          putI(VSPLTW, tv, s, 1);
        }
        return tv;
      };
      if (i->args.n == 4) {
        u32 r0 = laneReg(i->args[0]), r1 = laneReg(i->args[1]);
        u32 r2 = laneReg(i->args[2]), r3 = laneReg(i->args[3]);
        u32 lo = newV(RC_VEC), hi = newV(RC_VEC);
        putR(VMRGHW, lo, be ? r0 : r1, be ? r1 : r0);
        putR(VMRGHW, hi, be ? r2 : r3, be ? r3 : r2);
        putR(XXPERMDI, v(i), firstHi ? lo : hi, firstHi ? hi : lo);
      } else {
        u32 ra = laneReg(a), rb = laneReg(b);
        putR(XXPERMDI, v(i), firstHi ? ra : rb, firstHi ? rb : ra);
      }
      break;
    }
    case ::Op::VSwap: {
      u32 x = reg(a);
      putRI(XXPERMDI, v(i), x, x, 2);
      break;
    }
    case ::Op::Bswap:
      putI(k == 1 ? XXBRH : k == 2 ? XXBRW
                                   : XXBRD,
           v(i), reg(a), 0);
      break;
    case ::Op::Clz:
      putI((u16)(VCLZB + k), v(i), reg(a), 0);
      break;
    case ::Op::Popcnt:
      putI((u16)(VPOPCNTB + k), v(i), reg(a), 0);
      break;
    case ::Op::Ctz:
      if (isa3()) {
        putI((u16)(VCTZB + k), v(i), reg(a), 0);
      } else {
        u32 ra = reg(a), t1 = newV(RC_VEC), t2 = newV(RC_VEC);
        putR((u16)(VADDUBM + k), t1, ra, vsplti(2, -1));
        putR(VANDC, t2, t1, ra);
        putI((u16)(VPOPCNTB + k), v(i), t2, 0);
      }
      break;
    // 4-bit nibble lookup via vperm (lut || lut ignores bits 4..7), then byte reverse for lanes > 1B
    case ::Op::BitRev: {
      u32 ra = reg(a), c4 = vsplti(0, 4);
      u32 rh = kreg(0x0008040C020A060Ell), rl = kreg(0x0109050D030B070Fll), lut = newV(RC_VEC);
      if (isa3()) {
        putR(MTVSRDD, lut, rh, rl);
      } else {
        u32 vh = newV(RC_VEC), vl = newV(RC_VEC);
        putI(MTVSRD, vh, rh, 0);
        putI(MTVSRD, vl, rl, 0);
        putR(XXPERMDI, lut, vh, vl);
      }
      u32 hi = newV(RC_VEC), rlo = newV(RC_VEC), rhi = newV(RC_VEC), rlo4 = newV(RC_VEC);
      u32 res = k ? newV(RC_VEC) : v(i);
      putR(VSRB, hi, ra, c4);
      putR3(VPERM, rlo, lut, lut, ra);
      putR3(VPERM, rhi, lut, lut, hi);
      putR(VSLB, rlo4, rlo, c4);
      putR(VOR, res, rlo4, rhi);
      if (k) {
        if (isa3()) {
          putI(k == 1 ? XXBRH : k == 2 ? XXBRW
                                       : XXBRD,
               v(i), res, 0);
        } else {
          u32 z = kreg(0), c = newV(RC_VEC), p = newV(RC_VEC);
          putI(LVSL, c, z, 0);
          putR(VXOR, p, c, vsplti(0, (1u << k) - 1)).aux = 1;
          putR3(VPERM, v(i), res, res, p);
        }
      }
      break;
    }
    // 2x64-bit carry-less multiply: isolate each lane against zero so vpmsumd produces its 128-bit product
    case ::Op::Clmul:
    case ::Op::ClmulH: {
      u32 ra = reg(a), rb = reg(b), z = vsplti(2, 0);
      u32 va0 = newV(RC_VEC), va1 = newV(RC_VEC), p0 = newV(RC_VEC), p1 = newV(RC_VEC);
      putRI(XXPERMDI, va0, ra, z, 0);
      putRI(XXPERMDI, va1, z, ra, 1);
      putR(VPMSUMD, p0, va0, rb);
      putR(VPMSUMD, p1, va1, rb);
      putRI(XXPERMDI, v(i), p0, p1, i->op == ::Op::Clmul ? 3 : 0);
      break;
    }
    // XOR with (16 - laneBytes) reverses lanes identically in BE, LE and unswapped POWER8 LE
    case ::Op::VReverse: {
      u32 ra = reg(a);
      if (k == 3 && vsx()) {
        putRI(XXPERMDI, v(i), ra, ra, 2);
      } else {
        u32 z = kreg(0), c = newV(RC_VEC), p = newV(RC_VEC);
        putI(LVSL, c, z, 0);
        putR(VXOR, p, c, vsplti(0, 16 - (1 << k))).aux = 1;
        putR3(VPERM, v(i), ra, ra, p);
      }
      break;
    }
    case ::Op::VZip: {
      u32 ra = reg(a), rb = reg(b);
      u32 first = be ? ra : rb, second = be ? rb : ra;
      if (k == 3) {
        bool hi = be != (bool)(i->imm & 1);
        putRI(XXPERMDI, v(i), first, second, hi ? 0 : 3);
      } else if (i->imm < 2) {
        bool hi = be != (bool)(i->imm & 1);
        putR((u16)((hi ? VMRGHB : VMRGLB) + k), v(i), first, second);
      } else {
        bool odd = (bool)(i->imm & 1);
        if ((be == odd) && (k < 2 || vsx())) {
          putR((u16)(VPKUHUM + k), v(i), first, second);
        } else {
          u32 z = kreg(0), c = newV(RC_VEC), p = newV(RC_VEC);
          putI(LVSL, c, z, 0);
          if (k == 0) {
            putR(VADDUBM, p, c, c).aux = 1;
          } else {
            u32 m = newV(RC_VEC);
            putR(VAND, m, c, vsplti(0, -(1 << k))).aux = 1;
            putR(VADDUBM, p, c, m).aux = 1;
          }
          if (be == odd) {
            u32 p2 = newV(RC_VEC);
            putR(VADDUBM, p2, p, vsplti(0, 4)).aux = 1;
            p = p2;
          }
          putR3(VPERM, v(i), first, second, p);
        }
      }
      break;
    }
    // realignment by -a (lvsr or lvsl and vperm, AltiVec PEM 3.1.6): an
    // aligned a takes all of hi;
    // little endian reverses the bytes, the control and the operands
    case ::Op::VAlignCtl: {
      u32 n = newV();
      putI(NEG, n, reg(a), 0);
      putI(be ? LVSR : LVSL, v(i), n, 0);
      break;
    }
    case ::Op::VUnpack: unpack(i, reg(a)); break;
    // vperm of a and zero by indexes into memory order; little endian (bytes
    // reversed) of zero and a by the complemented control; or'ed with the third
    case ::Op::VPerm: {
      u32 z = vsplti(2, 0), d = i->args.n > 2 ? newV(RC_VEC) : v(i), ra = reg(a), c = reg(b);
      // little endian: a control that is no load of one is complemented here
      if (!be && !(b->op == ::Op::VLoad && !narrow(b) && permCtl(b))) {
        c = newV(RC_VEC);
        putR(VNOR, c, reg(b), reg(b));
      }
      putR3(VPERM, d, be ? ra : z, be ? z : ra, c);
      if (i->args.n > 2)
        putR(VOR, v(i), d, reg(i->args[2]));
      break;
    }
    // VAccW: each word plus its four bytes (vmsumubm by ones, modulo 2^32) or
    // its two halfwords' products
    case ::Op::VAccW:
      if (b->ty == IT_V16)
        putR3(VMSUMSHM, v(i), reg(b), reg(i->args[2]), reg(a));
      else
        putR3(VMSUMUBM, v(i), reg(b), vsplti(0, 1), reg(a));
      break;
    case ::Op::VDotB: {
      u32 c = reg(i->args[2]), z = vecZero(), lo = newV(RC_VEC), hi = newV(RC_VEC);
      putR3(VMSUMUBM, lo, reg(a), c, z);
      putR3(VMSUMUBM, hi, reg(b), c, z);
      putR(VPKUWUM, v(i), be ? lo : hi, be ? hi : lo);
      break;
    }
    case ::Op::VNarrow: {
      u32 ra = reg(a), rb = reg(b);
      putR((u16)(VPKUHUM + k), v(i), be ? ra : rb, be ? rb : ra);
      break;
    }
    case ::Op::VRealign: {
      putR3(VPERM, v(i), reg(be ? a : b), reg(be ? b : a), reg(i->args[2]));
      break;
    }
    // high halves of 16-bit products: the even halfwords' 32-bit products
    // (vmuleuh) keep theirs in place, the odd ones' (vmulouh) shifted down
    // into the low halves (by position, either byte order)
    case ::Op::MulHRS: putR3(VMHRADDSHS, v(i), reg(a), reg(b), vsplti(2, 0)); break;
    case ::Op::MulHU:
    case ::Op::MulHS: {
      const bool s = i->op == ::Op::MulHS;
      if (k == 2) {
        u32 ra = reg(a), rb = reg(b), e = newV(RC_VEC), o = newV(RC_VEC);
        putR(s ? VMULESW : VMULEUW, e, ra, rb);
        putR(s ? VMULOSW : VMULOUW, o, ra, rb);
        putR(VMRGEW, v(i), e, o);
        break;
      }
      u32 ra = reg(a), rb = reg(b), n = vsplti(2, -16), e = newV(RC_VEC), o = newV(RC_VEC), eh = newV(RC_VEC),
          el = newV(RC_VEC), oh = newV(RC_VEC);
      putR(s ? VMULESH : VMULEUH, e, ra, rb);
      putR(s ? VMULOSH : VMULOUH, o, ra, rb);
      putR(VSRW, el, e, n);
      putR(VSLW, eh, el, n);
      putR(VSRW, oh, o, n);
      putR(VOR, v(i), eh, oh);
      break;
    }
    // 16-bit products a * b + 0; AltiVec 32-bit ones lo a * lo b (vmulouh)
    // plus the cross products (vmsumuhm, b's halves rotated) shifted up by 16,
    // none where both high halves are zero
    case ::Op::Mul: {
      if (k == 2 && ((i->aux & 1) || (laneMax(a) <= 0xffff && laneMax(b) <= 0xffff))) {
        putR((i->aux & 1) ? VMULOSH : VMULOUH, v(i), reg(a), reg(b));
        break;
      }
      u32 ra = reg(a), rb = reg(b), z = vsplti(2, 0), x = v(i), lo = 0, s = 0;
      if (k == 2) {
        u32 r = newV(RC_VEC);
        s = vsplti(2, -16);
        lo = newV(RC_VEC);
        x = newV(RC_VEC);
        putR(VMULOUH, lo, ra, rb);
        putR(VRLW, r, rb, s);
        rb = r;
      }
      putR3(k == 2 ? VMSUMUHM : VMLADDUHM, x, ra, rb, z);
      if (k == 2) {
        u32 h = newV(RC_VEC);
        putR(VSLW, h, x, s);
        putR(VADDUWM, v(i), lo, h);
      }
      break;
    }
    // VSX: the addend copied into d, xvmadda d, a, b (xvmsuba); AltiVec vmaddfp
    case ::Op::FMA: {
      u32 neg = 0, ra = reg(fmaArg(i, 0, neg)), rb = reg(fmaArg(i, 1, neg)), rc = reg(fmaArg(i, 2, neg));
      if (!(ext & EXT_VSX)) {
        putR3(VMADDFP, v(i), ra, rb, rc);
        break;
      }
      putR(VOR, v(i), rc, rc);
      MInst& m = putR3(XVMADDA, v(i), v(i), ra, rb);
      m.imm = i->ty == IT_VF64;
      m.aux = neg >> 1;
      break;
    }
    // AltiVec -ffast-math (VC_FAPPROX): a * 1/b, x * 1/sqrt(x) (0 where x <= 0)
    case ::Op::FDiv:
    case ::Op::FSqrt: {
      if (rsqrtOf(i))
        break;
      if (i->op == ::Op::FSqrt) {
        u32 rx = reg(a), p = newV(RC_VEC), m = newV(RC_VEC);
        u32 _h2 = signMask();
        putR3(VMADDFP, p, rx, rsqrt(rx), _h2);
        putR(VCMPGTFP, m, rx, vsplti(2, 0));
        putR(VAND, v(i), p, m);
        break;
      }
      u32 r = rsqrtOf(b) ? rsqrt(reg(b->args[0])) : recip(reg(b));
      if (fone(a))
        putR(VOR, v(i), r, r);
      else
        putR3(VMADDFP, v(i), reg(a), r, signMask());
      break;
    }
    // AltiVec: a * b + -0, a ^ -0
    case ::Op::FMul: {
      u32 ra = reg(a), rb = reg(b);
      putR3(VMADDFP, v(i), ra, rb, signMask());
      break;
    }
    case ::Op::FNeg: {
      u32 ra = reg(a);
      putR(VXOR, v(i), ra, signMask());
      break;
    }
    case ::Op::FAbs: {
      u32 ra = reg(a), s = signMask(), m = newV(RC_VEC);
      putR(VNOR, m, s, s);
      putR(VAND, v(i), ra, m);
      break;
    }
    default: fatal("internal: no VSX form of vector '%s'", opName(i->op));
    }
  }

  void inst(Inst* i) override {
    if ((isVecTy(i->ty) && i->op != ::Op::Arg && i->op != ::Op::CallRes && !isCall(i)) || i->op == ::Op::VStore || i->op == ::Op::VAll || i->op == ::Op::VFirst || i->op == ::Op::VRed || i->op == ::Op::VExtract) {
      vinst(i);
      return;
    }
    Inst* a = i->args.n > 0 ? i->args[0] : nullptr;
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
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
    case ::Op::CallRes: selMov(v(i), argReg(callSig(i->args[0]).rets[(u32)i->imm]), i->ty); break;
    case ::Op::Sp: putMov(v(i), R1); break;
    case ::Op::Alloca: {
      i64 hdr = alignUp((i64)(w32 ? 8 : 32) + mf.outArgs, 16);
      u32 t = newV(), sz = newV(), bc = newV();
      putI(ADDI, t, reg(a), 15 + hdr);
      putMaskRot(sz, t, 4, (w32 ? 32 : 64) - 4);
      putI(w32 ? LWZ : LD, bc, R1, 0);
      putR(SUBF, R1, sz, R1).flags |= MF_SIDE;
      putS(w32 ? STW : STD, R1, bc, 0);
      putI(ADDI, v(i), R1, hdr);
      break;
    }
    case ::Op::StackSave: putMov(v(i), R1); break;
    case ::Op::StackRestore: {
      u32 bc = newV();
      putI(w32 ? LWZ : LD, bc, R1, 0);
      putMov(R1, reg(a)).flags |= MF_SIDE;
      putS(w32 ? STW : STD, R1, bc, 0);
      break;
    }
    case ::Op::AtomicRmw:
    case ::Op::AtomicCmpXchg: stdAtomic(i, {ATOMIC_RMW, ATOMIC_CAS, R3, R3 + 1, R3 + 1, R3 + 2, R3}); break;
    // singles are in double format in FPRs: converted to word 0 and back
    case ::Op::Bitcast:
      if (isFloatTy(i->ty)) {
        u32 x = reg(a);
        if (i->ty == IT_F32) {
          u32 t = newV(), f = newV(RC_FP);
          putI(SLDI, t, x, 32);
          putI(MTVSRD, f, t, 0);
          putI(XSCVSPDPN, v(i), f, 0);
        } else
          putI(MTVSRD, v(i), x, 0);
      } else {
        u32 x = reg(a);
        if (a->ty == IT_F32) {
          u32 f = newV(RC_FP);
          putI(XSCVDPSPN, f, x, 0);
          putI(MFVSRD, v(i), f, 0);
          putI(SRDI, v(i), v(i), 32);
        } else if (a->ty == IT_F16 && (!i->lowBits || i->lowBits > 16)) {
          u32 t = newV();
          putI(MFVSRD, t, x, 0);
          putI(CLRLDI, v(i), t, 48);
        } else
          putI(MFVSRD, v(i), x, 0);
      }
      break;
    case ::Op::Add:
      if (carryUser(i)) {
        carry(i, a, b);
        break;
      }
      if (folded[a->id] == F_COND || folded[b->id] == F_COND) {
        bool ca = folded[a->id] == F_COND;
        carryOp(i, ca ? b : a, ca ? a : b, false);
        break;
      }
      if (isC(a))
        std::swap(a, b);
      if (isC(b) && fits16(b->imm))
        putI(ADDI, v(i), reg(a), b->imm);
      else if (isC(b) && !(b->imm & 0xffff) && fits16(b->imm >> 16))
        putI(ADDIS, v(i), reg(a), b->imm >> 16);
      else if (isa31() && isC(b) && fits34(b->imm))
        putI(PADDI, v(i), reg(a), b->imm);
      else
        rr(ADD, i, a, b);
      break;
    case ::Op::AddC:
    case ::Op::SubC: carry(i, a, b); break;
    case ::Op::Sub:
      if (carryUser(i)) {
        carry(i, a, b);
        break;
      }
      if (folded[b->id] == F_COND) {
        carryOp(i, a, b, true);
        break;
      }
      if (isC(b) && fits16(-(u64)b->imm))
        putI(ADDI, v(i), reg(a), -(i64)(u64)b->imm);
      else if (isC(b) && !(-(u64)b->imm & 0xffff) && fits16((i64) - (u64)b->imm >> 16))
        putI(ADDIS, v(i), reg(a), (i64) - (u64)b->imm >> 16);
      else if (isa31() && isC(b) && b->imm != INT64_MIN && fits34(-b->imm))
        putI(PADDI, v(i), reg(a), -b->imm);
      else
        rr(SUBF, i, b, a);
      break;
    case ::Op::Mul:
      if (isC(a))
        std::swap(a, b);
      if (isC(b) && fits16(b->imm))
        putI(MULLI, v(i), reg(a), b->imm);
      else
        rr(w32 || (i->lowBits && i->lowBits <= 32) ? MULLW : MULLD, i, a, b);
      break;
    case ::Op::DivS:
    case ::Op::DivU:
    case ::Op::RemS:
    case ::Op::RemU: {
      // 32-bit divides leave the upper half undefined in 64-bit mode: extended
      // where the users read it
      bool w = w32 || i->imm == 32, s = i->op == ::Op::DivS || i->op == ::Op::RemS;
      bool ext = !w32 && w && !(i->lowBits && i->lowBits <= 32);
      u32 ra = reg(a), rb = reg(b), d = ext ? newV() : v(i);
      // a remainder without ISA 3.0 is a - (a / b) * b (expand.cc)
      if (i->op >= ::Op::RemS)
        putR(w ? (s ? MODSW : MODUW) : (s ? MODSD : MODUD), d, ra, rb);
      else
        putR(w ? (s ? DIVW : DIVWU) : (s ? DIVD : DIVDU), d, ra, rb);
      if (ext)
        putI(s ? EXTSW : CLRLDI, v(i), d, s ? 0 : 32);
      break;
    }
    case ::Op::MulHU: rr(w32 ? MULHWU : MULHDU, i, a, b); break;
    case ::Op::MulHS: rr(w32 ? MULHW : MULHD, i, a, b); break;
    case ::Op::And:
      if (folded[i->id] == F_COND || notOperand(i))
        break;
      if (isC(a))
        std::swap(a, b);
      if (isC(b) && fitsU16(b->imm) && !sr && cmpZeroInBlock(i)) {
        putI(ANDI, v(i), reg(a), b->imm);
        break;
      }
      if (u32 n, len; isC(b) && maskRun((u64)b->imm, w32 || (i->lowBits && i->lowBits <= 32), n, len)) {
        if (emitShiftMask(i, a, n, len))
          break;
        u32 _h1 = reg(a);
        putMaskRot(v(i), _h1, n, len);
        break;
      }
      if (isC(b) && fitsU16(b->imm) && !sr) {
        putI(ANDI, v(i), reg(a), b->imm);
        break;
      }
      rr(AND, i, a, b);
      break;
    case ::Op::Or:
      if (folded[i->id] == F_COND || notOperand(i))
        break;
      if (isC(a))
        std::swap(a, b);
      if (isC(b) && fitsU16(b->imm))
        putI(ORI, v(i), reg(a), b->imm);
      else if (isC(b) && fitsU16Sh(b->imm, w32))
        putI(ORIS, v(i), reg(a), ((u64)b->imm >> 16) & 0xffff);
      else
        rr(OR, i, a, b);
      break;
    case ::Op::Xor:
      if (notOperand(i))
        break;
      if (isC(a))
        std::swap(a, b);
      if (isC(b) && fitsU16(b->imm))
        putI(XORI, v(i), reg(a), b->imm);
      else if (isC(b) && fitsU16Sh(b->imm, w32))
        putI(XORIS, v(i), reg(a), ((u64)b->imm >> 16) & 0xffff);
      else
        rr(XOR, i, a, b);
      break;
    case ::Op::Shl:
    case ::Op::ShrL:
    case ::Op::ShrA: {
      int k = (int)i->op - (int)::Op::Shl;
      u32 bits = w32 ? 32 : 64;
      bool ext32 = !w32 &&
                   ((i->op == ::Op::ShrL &&
                     ((a->op == ::Op::ZExt && a->imm == 32) ||
                      (a->op == ::Op::And && isC(a->args[1]) && (u64)a->args[1]->imm == 0xffffffffull))) ||
                    (i->op == ::Op::ShrA && a->op == ::Op::SExt && a->imm == 32));
      if (isC(b)) {
        u32 s = (u32)(b->imm & (bits - 1));
        if (!s)
          putI(P_MV, v(i), reg(a));
        else if (ext32 && s < 32)
          putI(i->op == ::Op::ShrL ? SRWI : SRAWI, v(i), reg(a->args[0]), s);
        else
          putI((u16)((w32 ? SLWI : SLDI) + k), v(i), reg(a), s);
      } else {
        // shift amounts are taken modulo the word size like on the other targets
        u32 ra = reg(ext32 ? a->args[0] : a), rb = reg(b), mb = w32 ? 5 : 6;
        if (!b->zeroAbove || b->zeroAbove > mb) {
          u32 t = newV();
          putMaskRot(t, rb, 0, mb);
          rb = t;
        }
        putR((u16)((w32 || ext32 ? SLW : SLD) + k), v(i), ra, rb);
      }
      break;
    }
    case ::Op::RotL:
    case ::Op::RotR: {
      // only rotate left exists: a right rotate by s is a left one by -s
      u32 bits = (u32)i->imm;
      bool w = bits == 32;
      if (isC(b)) {
        u32 s = (u32)b->imm & (bits - 1);
        if (i->op == ::Op::RotR)
          s = (bits - s) & (bits - 1);
        putI(w ? ROTLWI : ROTLDI, v(i), reg(a), s);
      } else {
        u32 ra = reg(a), rb = reg(b);
        if (i->op == ::Op::RotR) {
          u32 t = newV();
          putI(NEG, t, rb, 0);
          rb = t;
        }
        putR(w ? ROTLW : ROTLD, v(i), ra, rb);
      }
      break;
    }
    // n 32 or 64, narrower counts are expand.cc's
    case ::Op::Clz: putI(i->imm == 64 ? CNTLZD : CNTLZW, v(i), reg(a), 0); break;
    case ::Op::Ctz: putI(i->imm == 64 ? CNTTZD : CNTTZW, v(i), reg(a), 0); break;
    case ::Op::Popcnt: {
      u32 n = (u32)i->imm, ra = reg(a);
      if (n == 64) {
        putI(POPCNTD, v(i), ra, 0);
      } else if (w32 || (a->zeroAbove && a->zeroAbove <= n)) {
        putI(POPCNTW, v(i), ra, 0);
      } else {
        // popcntw counts both 32-bit halves independently, so zero-extend through clrlwi first
        u32 t = newV();
        putI(CLRLWI, t, ra, 0);
        putI(POPCNTW, v(i), t, 0);
      }
      break;
    }
    case ::Op::Clmul:
    case ::Op::ClmulH: {
      u32 n = (u32)i->imm, ra = reg(a), rb = reg(b);
      u32 va = newV(RC_VEC), vb = newV(RC_VEC), vp = newV(RC_VEC);
      if (n == 32) {
        putI(MTVSRWZ, va, ra, 0);
        putI(MTVSRWZ, vb, rb, 0);
        putR(VPMSUMW, vp, va, vb);
        bool low = i->op == ::Op::Clmul && i->lowBits && i->lowBits <= 32;
        u32 g = low ? v(i) : newV();
        putI(MFVSRD, g, vp, 0);
        if (!low)
          putI(i->op == ::Op::Clmul ? CLRLDI : SRDI, v(i), g, 32);
      } else {
        if (isa3()) {
          putI(MTVSRDD, va, ra, 0);
          putI(MTVSRDD, vb, rb, 0);
        } else {
          u32 ta = newV(RC_VEC), z = vsplti(2, 0);
          putI(MTVSRD, ta, ra, 0);
          putR(XXPERMDI, va, ta, z);
          putI(MTVSRD, vb, rb, 0);
        }
        putR(VPMSUMD, vp, va, vb);
        if (i->op == ::Op::ClmulH) {
          putI(MFVSRD, v(i), vp, 0);
        } else if (isa3()) {
          putI(MFVSRLD, v(i), vp, 0);
        } else {
          u32 sw = newV(RC_VEC);
          putRI(XXPERMDI, sw, vp, vp, 2);
          putI(MFVSRD, v(i), sw, 0);
        }
      }
      break;
    }
    case ::Op::Neg:
      if (folded[a->id] == F_COND)
        carryOp(i, nullptr, a, true);
      else
        putI(NEG, v(i), reg(a), 0);
      break;
    case ::Op::Not: {
      // nand, nor, eqv of the logical operation the not inverts
      if (folded[a->id] == F_NOT) {
        putR(a->op == ::Op::And ? NAND : a->op == ::Op::Or ? NOR
                                                           : EQV,
             v(i), reg(a->args[0]), reg(a->args[1]));
        break;
      }
      u32 ra = reg(a);
      putR(NOR, v(i), ra, ra);
      break;
    }
    case ::Op::Eq:
    case ::Op::Ne:
    case ::Op::LtS:
    case ::Op::LeS:
    case ::Op::LtU:
    case ::Op::LeU:
      if (!folded[i->id])
        setCond(i);
      break;
    case ::Op::LtC:
      if (!folded[i->id])
        wideCond(i);
      break;
    // isel on the condition's cr0 bit (operands swapped where it must be
    // clear), or on the value's compare with 0
    case ::Op::Select: {
      Inst *x = b, *y = i->args[2];
      u32 bit = CR_EQ;
      bool tr = false, uns;
      if ((folded[a->id] || (flagsCond == a && a->op != ::Op::FLe)) && isFCmp(a->op)) {
        fcmp(a, bit, tr);
      } else if (folded[a->id] || (flagsCond == a && isCmp(a->op))) {
        cond(a->op, bit, tr, uns);
        cmp(a, uns, &bit);
      } else {
        MInst m;
        m.op = w32 ? CMPWI : CMPDI;
        m.nu = 1;
        m.r[0] = reg(a);
        m.imm = 0;
        put(m);
      }
      if (!tr)
        std::swap(x, y);
      u32 rx = isK0(x) ? R0 : u32(reg(x)), ry = reg(y);
      putRI(ISEL, v(i), rx, ry, bit);
      break;
    }
    case ::Op::SExt:
      putI(i->imm == 8 ? EXTSB : i->imm == 16 ? EXTSH
                                              : EXTSW,
           v(i), reg(a), 0);
      break;
    case ::Op::ZExt:
      if (emitShiftMask(i, a, 0, (u32)i->imm))
        break;
      putI(w32 ? CLRLWI : CLRLDI, v(i), reg(a), (w32 ? 32 : 64) - i->imm);
      break;
    // byte swaps exist only within loads and stores (see expand.cc), before ISA 3.1
    case ::Op::Load: {
      Inst* u = nullptr;
      for (Inst* x : i->users)
        if (x->op != ::Op::DbgValue)
          u = x;
      if (!(u && u->op == ::Op::Bswap && swapLoad(u)))
        load(i);
      break;
    }
    case ::Op::Bswap: {
      u32 k = i->imm == 16 ? 0 : i->imm == 32 ? 1
                                              : 2;
      if (swapLoad(i) && k == 2 && !(ext & EXT_LDBRX)) {
        // without ldbrx: two lwbrx, the word at the lower address the high
        // half on little endian
        u32 p = reg(a->args[0]), p4 = newV(), x = newV(), y = newV(), h = newV();
        putI(ADDI, p4, p, 4);
        putI(LWBRX, x, p, 0);
        putI(LWBRX, y, p4, 0);
        putI(SLDI, h, be ? y : x, 32);
        putR(OR, v(i), h, be ? x : y);
      } else if (swapLoad(i)) {
        putVMemLd((u16)(LHBRX + k), v(i), a->args[0]);
      } else if (!swapStores(i)) {
        if (!isa31())
          fatal("internal: byte swap outside of a load or store");
        // brh and brw reverse every halfword and word: the others are cleared
        bool low = k == 2 || (i->lowBits && i->lowBits <= 16u << k);
        u32 t = low ? v(i) : newV();
        putI((u16)(BRH + k), t, reg(a), 0);
        if (!low)
          putI(CLRLDI, v(i), t, 64 - (16 << k));
      }
      break;
    }
    case ::Op::Store:
      if (b->op == ::Op::Bswap && !swapLoad(b) && swapStores(b) && i->size == 8 && !(ext & EXT_LDBRX)) {
        u32 ra = reg(a), rv = reg(b->args[0]), p4 = newV(), h = newV();
        putI(ADDI, p4, ra, 4);
        putI(SRDI, h, rv, 32);
        putS(STWBRX, ra, be ? rv : h, 0);
        putS(STWBRX, p4, be ? h : rv, 0);
      } else if (b->op == ::Op::Bswap && !swapLoad(b) && swapStores(b)) {
        u32 k = i->size == 2 ? 0 : i->size == 4 ? 1
                                                : 2;
        putVMemSt((u16)(STHBRX + k), a, reg(b->args[0]));
      } else {
        stdStore(i);
      }
      break;
    // X-form only: base + index, base + its displacement in a register
    // (invariant), or the address
    case ::Op::Prefetch: {
      Addr r = address(a, 1);
      MInst m = mS(DCBT, 0, 0, 0);
      m.nu = 1;
      m.aux = i->imm != 0;
      if (r.slot < 0 && r.base && !(r.index && r.disp)) {
        m.r[0] = reg(r.base);
        u32 x = r.index ? reg(r.index) : 0;
        if (r.disp) {
          x = newV();
          li(cb->insts, x, r.disp, isa31());
        }
        if (x) {
          m.r[1] = x;
          m.index = 1;
          m.nu = 2;
        }
      } else
        m.r[0] = reg(a);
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
    case ::Op::CondBr: branch(i); break;
    case ::Op::JumpTable:
      mf.hasCalls |= w32;
      stdJumpTable(i, {P_LAB, w32 || sx ? (u16)LWZ : (u16)LWA, ADD, P_JR, w32 ? (u16)SLWI : (u16)SLDI, 0,
                       sx && !w32 ? (u16)EXTSW : (u16)0, JT_IDX});
      break;
    // counted loops: mtctr of the count plus one (CL_DEC), bdnz
    case ::Op::CountSet: {
      u32 _h0 = reg(a);
      MInst& m = putP(MTCTR);
      m.nu = 1;
      m.r[0] = _h0;
      break;
    }
    case ::Op::CountBr: {
      MInst& c = putP(BC);
      c.imm = 0x50;
      c.sym = i->tgt[0]->id;
      putBr(P_J, i->tgt[1]->id);
      break;
    }
    case ::Op::Ret:
      stdRet(i, P_RET);
      cb->insts.back().imm = vecRegs(f.abi.rets);
      break;
    case ::Op::Ext64:
    case ::Op::Trunc64:
    default: fatal("internal: unexpected '%s' for this target", opName(i->op));
    }
  }

  void selRetAddr(u32 d) override {
    MInst& m = putP(MFLR);
    m.nd = 1;
    m.r[0] = d;
  }
  void entry() override {
    stdEntry(P_ENTRY);
    mf.blocks[0].insts[0].imm = vecRegs(f.abi.locs);
  }
};

}  // namespace

void PPC::isel(IRModule& m, IRFunc& f, MFunc& mf) {
  if (f.hasAlloca)
    reserveRegs(mf, RC_INT, R31);
  Sel s(m, f, mf, *this, w32 && this->pic);
  s.run();
}

}  // namespace ppc
