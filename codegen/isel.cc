// rivr - target independent instruction selection driver
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/isel.h"
#include "comp/simplify.h"
#include "comp/abi.h"

namespace {
struct ISelScratch {
  Vec<u32> vr, tables, at, bitIdx, insAt, predAt, gMark, gCost, gReg;
  Vec<u8> folded, addrUse, blkVisited, inLoop, slotEsc;
  Vec<Inst*> products, updStep, constAnchor;
  Vec<ISel::Bit> bits;
  Vec<ISel::Insert> ins;
  Vec<ISel::InsSrc> insSrc;
};
static thread_local ISelScratch iselScratch;

template <class T>
static void takeScratch(Vec<T>& dst, Vec<T>& src) {
  dst = std::move(src);
  dst.clear();
}
template <class T>
static void returnScratch(Vec<T>& dst, Vec<T>& src) {
  if ((size_t)src.cap * sizeof(T) > 16384)
    src.reset();
  else
    dst = std::move(src);
}
}  // namespace

ISel::ISel(IRModule& m, IRFunc& fn, MFunc& out) : M(m), f(fn), mf(out) {
  takeScratch(vr, iselScratch.vr);
  takeScratch(folded, iselScratch.folded);
  takeScratch(tables, iselScratch.tables);
  takeScratch(at, iselScratch.at);
  takeScratch(bitIdx, iselScratch.bitIdx);
  takeScratch(insAt, iselScratch.insAt);
  takeScratch(predAt, iselScratch.predAt);
  takeScratch(gMark, iselScratch.gMark);
  takeScratch(gCost, iselScratch.gCost);
  takeScratch(gReg, iselScratch.gReg);
  takeScratch(addrUse, iselScratch.addrUse);
  takeScratch(blkVisited, iselScratch.blkVisited);
  takeScratch(inLoop, iselScratch.inLoop);
  takeScratch(slotEsc, iselScratch.slotEsc);
  takeScratch(products, iselScratch.products);
  takeScratch(updStep, iselScratch.updStep);
  takeScratch(constAnchor, iselScratch.constAnchor);
  takeScratch(bits, iselScratch.bits);
  takeScratch(ins, iselScratch.ins);
  takeScratch(insSrc, iselScratch.insSrc);
  folded.resize(fn.nextId);
}
ISel::~ISel() {
  returnScratch(iselScratch.vr, vr);
  returnScratch(iselScratch.folded, folded);
  returnScratch(iselScratch.tables, tables);
  returnScratch(iselScratch.at, at);
  returnScratch(iselScratch.bitIdx, bitIdx);
  returnScratch(iselScratch.insAt, insAt);
  returnScratch(iselScratch.predAt, predAt);
  returnScratch(iselScratch.gMark, gMark);
  returnScratch(iselScratch.gCost, gCost);
  returnScratch(iselScratch.gReg, gReg);
  returnScratch(iselScratch.addrUse, addrUse);
  returnScratch(iselScratch.blkVisited, blkVisited);
  returnScratch(iselScratch.inLoop, inLoop);
  returnScratch(iselScratch.slotEsc, slotEsc);
  returnScratch(iselScratch.products, products);
  returnScratch(iselScratch.updStep, updStep);
  returnScratch(iselScratch.constAnchor, constAnchor);
  returnScratch(iselScratch.bits, bits);
  returnScratch(iselScratch.ins, ins);
  returnScratch(iselScratch.insSrc, insSrc);
}

bool ISel::flagsHold(Inst* c, u8& cc) {
  if (!c || flagsCond != c)
    return false;
  if (flagsIdx < cb->insts.n && cb->insts[flagsIdx].nd)
    cb->insts[flagsIdx].flags |= MF_VOL;  // kept for its flags
  cc = flagsCc;
  return true;
}

void ISel::flagsSet(Inst* c, u8 cc) {
  if (!tgt || !tgt->flagsRes())
    return;
  flagsCond = c;
  flagsCc = cc;
  // the instruction that wrote them: operand loads, moves and debug markers
  // may come after it
  flagsIdx = ~0u;
  for (u32 k = cb->insts.n; k-- > 0;)
    if (!(cb->insts[k].flags & MF_DBG) && writesFlags(cb->insts[k])) {
      flagsIdx = k;
      break;
    }
}

MInst mP(u16 op) {
  MInst m;
  m.op = op;
  return m;
}

MInst mI(u16 op, u32 d, u32 a, i64 imm) {
  MInst m;
  m.op = op;
  m.nd = 1;
  m.nu = 1;
  m.r[0] = d;
  m.r[1] = a;
  m.imm = imm;
  return m;
}

MInst mR(u16 op, u32 d, u32 a, u32 b) {
  MInst m;
  m.op = op;
  m.nd = 1;
  m.nu = 2;
  m.r[0] = d;
  m.r[1] = a;
  m.r[2] = b;
  return m;
}

MInst mS(u16 op, u32 base, u32 val, i64 imm) {
  MInst m;
  m.op = op;
  m.nu = 2;
  m.r[0] = base;
  m.r[1] = val;
  m.imm = imm;
  return m;
}

MInst& setP(MInst& m, u16 op) {
  m = MInst{};
  m.op = op;
  return m;
}

MInst& setI(MInst& m, u16 op, u32 d, u32 a, i64 imm) {
  m = MInst{};
  m.op = op;
  m.nd = 1;
  m.nu = 1;
  m.r[0] = d;
  m.r[1] = a;
  m.imm = imm;
  return m;
}

MInst& setR(MInst& m, u16 op, u32 d, u32 a, u32 b) {
  m = MInst{};
  m.op = op;
  m.nd = 1;
  m.nu = 2;
  m.r[0] = d;
  m.r[1] = a;
  m.r[2] = b;
  return m;
}

MInst& setS(MInst& m, u16 op, u32 base, u32 val, i64 imm) {
  m = MInst{};
  m.op = op;
  m.nu = 2;
  m.r[0] = base;
  m.r[1] = val;
  m.imm = imm;
  return m;
}

[[gnu::noinline]] static MInst& addInst(Vec<MInst>& out, u16 op) {
  MInst& m = out.add();
  m.op = op;
  return m;
}

MInst& pushP(Vec<MInst>& out, u16 op) { return addInst(out, op); }

MInst& pushI(Vec<MInst>& out, u16 op, u32 d, u32 a, i64 imm) {
  MInst& m = addInst(out, op);
  m.nd = 1;
  m.nu = 1;
  m.r[0] = d;
  m.r[1] = a;
  m.imm = imm;
  return m;
}

MInst& pushR(Vec<MInst>& out, u16 op, u32 d, u32 a, u32 b) {
  MInst& m = addInst(out, op);
  m.nd = 1;
  m.nu = 2;
  m.r[0] = d;
  m.r[1] = a;
  m.r[2] = b;
  return m;
}

MInst& pushS(Vec<MInst>& out, u16 op, u32 base, u32 val, i64 imm) {
  MInst& m = addInst(out, op);
  m.nu = 2;
  m.r[0] = base;
  m.r[1] = val;
  m.imm = imm;
  return m;
}

MInst& pushR3(Vec<MInst>& out, u16 op, u32 d, u32 a, u32 b, u32 c) {
  MInst& m = addInst(out, op);
  m.nd = 1;
  m.nu = 3;
  m.r[0] = d;
  m.r[1] = a;
  m.r[2] = b;
  m.r[3] = c;
  return m;
}

MInst& pushU(Vec<MInst>& out, u16 op, u32 d, i64 imm) {
  MInst& m = addInst(out, op);
  m.nd = 1;
  m.r[0] = d;
  m.imm = imm;
  return m;
}

bool Target::stdOperands(const MInst& m, const CallOps& c, Vec<u32>& uses, Vec<u32>& defs, bool& clobber, bool pushExplicit) {
  clobber = false;
  if (pushExplicit) {
    for (u32 j = 0; j < m.nd; j++)
      defs.push(m.r[j]);
    for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++)
      uses.push(m.r[j]);
  }
  auto pushMask = [](u32 mask, const u8* tbl, u8 n, Vec<u32>& out) {
    for (u32 k = 0; k < n; k++)
      if (mask >> k & 1)
        out.push(tbl[k]);
  };
  if (m.op == c.entry) {
    pushMask(m.aux, c.regs, c.nbits, defs);
    return true;
  }
  if (m.op == c.call || m.op == c.callr) {
    pushMask(m.aux, c.regs, c.nbits, uses);
    pushMask(c.callDefs, c.retRegs ? c.retRegs : c.regs, c.retRegs ? c.nret : c.nbits, defs);
    clobber = true;
    return true;
  }
  if (m.op == c.tail) {
    pushMask(m.aux, c.regs, c.nbits, uses);
    return true;
  }
  if (m.op == c.ret) {
    pushMask(m.aux, c.retRegs ? c.retRegs : c.regs, c.retRegs ? c.nret : c.nbits, uses);
    return true;
  }
  return false;
}

void asmOperands(const MFunc& f, const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) {
  clobber = false;
  const AsmBlob& b = (*f.asms)[m.sym];
  for (u32 r : b.inRegs)
    uses.push(r);
  for (u32 r : b.outRegs)
    defs.push(r);
  for (u32 r : b.clobRegs)
    defs.push(r);
}

u32 MFunc::newVreg(u8 cls) {
  vclass.push(cls);
  return nvregs++;
}

[[gnu::noinline]] MInst& ISel::finish(MInst& m) {
  if (flagsCond && !(m.flags & MF_DBG) && writesFlags(m))
    flagsCond = nullptr;
  m.line = line;
  m.file = (u16)file;
  m.site = (u16)site;
  return m;
}

MInst& ISel::put(const MInst& m) {
  cb->insts.pushFast(m);
  return finish(cb->insts.back());
}

MInst& ISel::putP(u16 op) { return finish(addInst(cb->insts, op)); }

MInst& ISel::putI(u16 op, VReg d, VReg a, i64 imm) {
  u32 ra = a.get(this), rd = d.get(this);
  return finish(pushI(cb->insts, op, rd, ra, imm));
}

MInst& ISel::putIA(u16 op, VReg d, VReg a, i64 imm, u32 aux) {
  u32 ra = a.get(this), rd = d.get(this);
  MInst& m = pushI(cb->insts, op, rd, ra, imm);
  m.aux = aux;
  return finish(m);
}

MInst& ISel::putR(u16 op, VReg d, VReg a, VReg b) {
  u32 rb = b.get(this), ra = a.get(this), rd = d.get(this);
  return finish(pushR(cb->insts, op, rd, ra, rb));
}

MInst& ISel::putRA(u16 op, VReg d, VReg a, VReg b, u32 aux) {
  u32 rb = b.get(this), ra = a.get(this), rd = d.get(this);
  MInst& m = pushR(cb->insts, op, rd, ra, rb);
  m.aux = aux;
  return finish(m);
}

MInst& ISel::putRI(u16 op, VReg d, VReg a, VReg b, i64 imm) {
  u32 rb = b.get(this), ra = a.get(this), rd = d.get(this);
  MInst& m = pushR(cb->insts, op, rd, ra, rb);
  m.imm = imm;
  return finish(m);
}

MInst& ISel::putS(u16 op, VReg base, VReg val, i64 imm) {
  u32 rv = val.get(this), rb = base.get(this);
  return finish(pushS(cb->insts, op, rb, rv, imm));
}

MInst& ISel::putSA(u16 op, VReg base, VReg val, i64 imm, u32 aux) {
  u32 rv = val.get(this), rb = base.get(this);
  MInst& m = pushS(cb->insts, op, rb, rv, imm);
  m.aux = aux;
  return finish(m);
}

MInst& ISel::putU(u16 op, VReg d, i64 imm) { return finish(pushU(cb->insts, op, d.get(this), imm)); }

MInst& ISel::putR3(u16 op, VReg d, VReg a, VReg b, VReg c) {
  u32 rc = c.get(this), rb = b.get(this), ra = a.get(this), rd = d.get(this);
  return finish(pushR3(cb->insts, op, rd, ra, rb, rc));
}

MInst& ISel::putFrame(u16 op, u32 d, u32 base, u32 slot, i64 imm) {
  MInst& m = pushI(cb->insts, op, d, base, imm);
  m.flags = MF_FRAME;
  m.sym = slot;
  return finish(m);
}

MInst& ISel::putSym(u16 op, u32 d, u32 sym) {
  MInst& m = addInst(cb->insts, op);
  m.nd = 1;
  m.r[0] = d;
  m.sym = sym;
  return finish(m);
}

MInst& ISel::putBr(u16 op, u32 sym) {
  MInst& m = addInst(cb->insts, op);
  m.sym = sym;
  return finish(m);
}

MInst& ISel::putBr1(u16 op, u32 a, u32 sym) {
  MInst& m = addInst(cb->insts, op);
  m.nu = 1;
  m.r[0] = a;
  m.sym = sym;
  return finish(m);
}

MInst& ISel::putBr2(u16 op, VReg a, VReg b, u32 sym) {
  u32 rb = b.get(this), ra = a.get(this);
  MInst& m = addInst(cb->insts, op);
  m.nu = 2;
  m.r[0] = ra;
  m.r[1] = rb;
  m.sym = sym;
  return finish(m);
}

MInst& ISel::put2(u16 op, VReg d, VReg b) {
  u32 rb = b.get(this), rd = d.get(this);
  return putR(op, rd, rd, rb);
}

MInst& ISel::put2A(u16 op, VReg d, VReg b, u32 aux) {
  u32 rb = b.get(this), rd = d.get(this);
  return putRA(op, rd, rd, rb, aux);
}

MInst& ISel::put2i(u16 op, u32 d, i64 imm) { return putI(op, d, d, imm); }

bool Target::writesFlags(const MInst& m) {
  if (m.op == OP_ASM)
    return true;
  static thread_local SchedInfo s;
  s.reset();
  schedInfo(m, s);
  for (u32 r : s.defs)
    if (r == flagsRes())
      return true;
  if (s.cls == OC_NONE)
    return true;
  static thread_local Vec<u32> uses, defs;
  uses.clear();
  defs.clear();
  bool clob = false;
  operands(m, uses, defs, clob);
  return clob;
}

bool ISel::writesFlags(const MInst& m) {
  if (m.op == OP_ASM)
    return true;
  return tgt->writesFlags(m);
}

u32 ISel::vNow(Inst* i) {
  if (i == physTmp)
    return physReg;
  if (folded[i->id] >= F_MEM && folded[i->id] != F_TAGM)
    fatal("internal: '%s' is folded into memory operands", opName(i->op));
  if (!vr[i->id])
    vr[i->id] = newV(cls(i));
  return vr[i->id];
}

void ISel::stdEntry(u16 opEntry, u32 inarg, u32 aux) {
  for (ArgLoc& l : f.abi.locs)
    if (!l.stack)
      aux |= abiArgBit(l);
  vaRegs([&](const ArgLoc& l, u8) { aux |= abiArgBit(l); });
  putP(opEntry).aux = aux;
  if (inarg)
    selMov(inargReg, inarg, IT_W);
  vaSave();
}

// the register arguments of '...' for va_arg
void ISel::vaSave() {
  const u32 base = vaSlot >= 0 ? vaBase() : 0;
  vaRegs([&](ArgLoc l, u8 ty) {
    if (base) {
      putS(abiStackOp(l, ty, false), base, abiArgReg(l), l.off);
      return;
    }
    abiStoreArg(l, abiArgReg(l), ty, vaSlot < 0);
    if (vaSlot >= 0) {
      MInst& m = cb->insts.back();
      m.flags = MF_FRAME;
      m.sym = (u32)vaSlot;
    }
  });
}

void ISel::selVaArea(Inst* i) {
  if (!hasRealUser(i))
    return;
  const bool own = cls(i) == addrCls;
  u32 t = own ? (u32)v(i) : newV(addrCls);
  if (u32 base = i->op == Op::VaSaved ? vaBase() : 0)
    putI(slotOp, t, base, i->imm);
  else if (i->op == Op::VaSaved)
    putFrame(slotOp, t, spReg, (u32)vaSlot, i->imm);
  else
    putI(slotOp, t, inargReg ? inargReg : spReg, inargOff + i->imm).flags = inargFlag;
  if (!own)
    selMov(v(i), t, IT_W);
}

void ISel::stdCall(Inst* i, u16 opCall, u16 opCallR) {
  const CallSig& g = callSig(i);
  u32 first = i->op == Op::CallInd ? 1 : 0, tgt = first ? abiReg(i->args[0]) : 0;
  Vec<u32> av;
  for (u32 k = first; k < i->args.n; k++)
    av.push(abiReg(i->args[k]));
  const Vec<ArgLoc>& al = g.locs;
  if (g.argStack > mf.outArgs)
    mf.outArgs = g.argStack;
  MInst c = mP(first ? opCallR : opCall);
  for (u32 k = 0; k < av.n; k++)
    if (al[k].stack)
      abiStoreArg(al[k], av[k], i->args[k + first]->ty, false);
  c.aux = abiMoveArgs(i, first, av, al, false);
  if (first)
    abiCallInd(c, tgt);
  else
    abiCallDir(c, (u32)i->imm);
  put(c);
  mf.hasCalls = true;
  if (i->ty != IT_VOID && hasRealUser(i))
    abiMoveRet(v(i), g.rets[0], i->ty);
}

void ISel::importSig(Inst* i, CallSig& g) {
  Vec<AbiArg> ps;
  for (Inst* a : i->args) {
    AbiArg& p = ps.add();
    p.ty = a->ty;
    p.size = a->ty == IT_F32 ? 4 : a->ty == IT_F64 ? 8
                                                   : M.wordBits / 8;
  }
  AbiArg r;
  r.ty = IT_W;
  r.size = M.wordBits / 8;
  AbiSig s;
  abiSignature(M, ps, r, s);
  for (ArgLoc& l : s.locs)
    g.locs.push(l);
  for (ArgLoc& l : s.rets)
    g.rets.push(l);
  g.argStack = s.argStack;
}

void ISel::stdTailCall(Inst* i, u16 opTail) {
  const CallSig& g = callSig(i);
  u32 first = i->op == Op::CallInd ? 1 : 0, tgt = first ? abiReg(i->args[0]) : 0;
  Vec<u32> av;
  for (u32 k = first; k < i->args.n; k++)
    av.push(abiReg(i->args[k]));
  const Vec<ArgLoc>& al = g.locs;
  for (u32 k = 0; k < av.n; k++)
    if (al[k].stack)
      abiStoreArg(al[k], av[k], i->args[k + first]->ty, true);
  MInst c = mP(opTail);
  c.aux = abiMoveArgs(i, first, av, al, true);
  if (first) {
    selMov(tailReg(), tgt, IT_W);
    c.nu = 1;
    c.r[0] = tailReg();
  } else
    abiCallDir(c, (u32)i->imm);
  put(c);
}

void ISel::stdRet(Inst* i, u16 opRet) {
  u32 aux = 0;
  for (u32 k = 0; k < i->args.n; k++) {
    const ArgLoc& l = f.abi.rets[k];
    copyTo(abiRetReg(l), i->args[k]);
    aux |= abiRetBit(l);
  }
  putP(opRet).aux = aux;
}

void ISel::selectAsm(Inst* i) {
  const AsmBlob& b = M.asms[(u32)i->imm];
  for (u32 k = 0; k < b.inRegs.n; k++) {
    copyTo(b.inRegs[k], i->args[k]);
    mf.usedRegs.set(b.inRegs[k]);
  }
  MInst& m = putP(OP_ASM);
  m.sym = (u32)i->imm;
  m.flags = b.vol ? MF_VOL : 0;
  mf.asmPush |= b.push;
  for (u32 r : b.outRegs)
    mf.usedRegs.set(r);
  for (u32 r : b.clobRegs)
    mf.usedRegs.set(r);
  auto copyFromPhys = [&](u32 dst, u32 phys, u8 ty) {
    Inst tmp;
    tmp.op = Op::Arg;
    tmp.ty = ty;
    tmp.id = 0;
    physTmp = &tmp;
    physReg = phys;
    copyTo(dst, &tmp);
    physTmp = nullptr;
  };
  if (b.outRegs.n >= 1 && i->ty != IT_VOID)
    copyFromPhys(v(i), b.outRegs[0], i->ty);
  for (Inst* u : i->users)
    if (!u->dead && u->op == Op::CallRes)
      copyFromPhys(v(u), b.outRegs[(u32)u->imm], u->ty);
}

Inst* ISel::carryUser(Inst* s) {
  for (Inst* u : s->users)
    if ((u->op == ::Op::AddC || u->op == ::Op::SubC) && u->args[2] == s)
      return u;
  return nullptr;
}

// Both halves of one word product, as legalization makes them for a wide multiply.
void ISel::pairProducts(Block* b) {
  for (Inst* hi : b->insts) {
    if (hi->dead || hi->op != Op::MulHU || hi->ty != IT_W || folded[hi->id])
      continue;
    Inst *x = hi->args[0], *y = hi->args[1];
    if (x->users.n > y->users.n)
      std::swap(x, y);
    for (Inst* lo : x->users) {
      if (lo->dead || lo->bb != b || lo->op != Op::Mul || lo->ty != IT_W || folded[lo->id] || productMate(lo))
        continue;
      if (lo->args[lo->args[0] == x ? 1 : 0] != y || absorbed(lo))
        continue;
      Inst *first = hi, *second = lo;
      if (at[lo->id] < at[hi->id])
        std::swap(first, second);
      if (!products.n)
        products.resize(f.nextId);
      products[first->id] = second;
      folded[second->id] = F_EXT32;
      break;
    }
  }
}

static bool peelableOr(Inst* a) {
  if (a->op != Op::Or || !ISel::isC(a->args[1]))
    return false;
  Inst* s = a->args[0];
  return s->op == Op::Shl && ISel::isC(s->args[1]) && (u64)s->args[1]->imm < 32 &&
         (u64)a->args[1]->imm < (1ull << (u32)s->args[1]->imm);
}

static bool isAccess(Op o) {
  return o == Op::Load || o == Op::LoadTrap || o == Op::VLoad || o == Op::Store || o == Op::StoreTrap || o == Op::VStore;
}

RIVR_NOINLINE bool ISel::onlyAddresses(Inst* x) {
  if (!addrUse.n)
    addrUse.assign(f.nextId, 0);
  if (addrUse[x->id] & A_ONLY_SEEN)
    return addrUse[x->id] & A_ONLY;
  bool only = true;
  for (Inst* u : x->users) {
    if (u->op == Op::DbgValue || u->op == Op::Add)
      continue;
    if (((u->op == Op::Shl && isC(u->args[1])) || peelableOr(u)) && u->args[0] == x && onlyAddresses(u))
      continue;
    if (!isAccess(u->op) || u->args[0] != x || (u->args.n > 1 && u->args[1] == x)) {
      only = false;
      break;
    }
  }
  addrUse[x->id] |= A_ONLY_SEEN | (only ? A_ONLY : 0);
  return only;
}

bool ISel::addressed(Inst* x) {
  for (Inst* u : x->users)
    if ((isAccess(u->op) || u->op == Op::Prefetch) && u->args[0] == x)
      return true;
  return onlyAddresses(x);
}

// Whether d may join an object's address: one far outside (of code that never runs) overflows with the frame's size
// or the object's place, in an image from 64 KB on; with an index (a table's bias) the place is in a register.
static bool nearObject(Inst* a, i64 d, bool index = false) {
  return (a->op != Op::Slot && a->op != Op::Global) || (d >= (a->op == Op::Slot || index ? -(1 << 30) : -0x10000) && d < 1 << 30);
}

Inst* ISel::peel(Inst* a, i64& d, bool top) {
  i64 nd;
  while ((a->op == Op::Add || (peelableOr(a) && !folded[a->id])) && (!insAt.n || !insAt[a->id]) && isC(a->args[1]) &&
         (top || onlyAddresses(a)) && !condUser(a) && !__builtin_add_overflow(d, a->args[1]->imm, &nd) && dispOk(nd) && nearObject(a->args[0], nd)) {
    top = false;
    d = nd;
    a = a->args[0];
  }
  return a;
}

// Cache the use properties once even for a base shared by many accesses.
u8 ISel::addrUses(Inst* a) {
  if (a->users.n <= 1)
    return a->users.n && a->users[0]->op == Op::Phi ? A_STEP : 0;
  if (!addrUse.n)
    addrUse.assign(f.nextId, 0);
  u8& flags = addrUse[a->id];
  if (!(flags & A_SEEN)) {
    flags |= A_SEEN;
    for (Inst* u : a->users) {
      if (u->op == Op::Phi)
        flags |= A_STEP;
      if (!u->dead && u->op != Op::DbgValue && u->bb != a->bb)
        flags |= A_CROSS;
    }
  }
  return flags;
}

// (u + v) + c, both sums only x's: one lea of its own, so the lea of a sum
// with x need not take c (a third part, slower on many cores)
static bool leaOfThree(Inst* x) {
  Inst* s = x->args.n ? x->args[0] : nullptr;
  return x->op == Op::Add && ISel::isC(x->args[1]) && s->op == Op::Add && !ISel::isC(s->args[1]) && irSoleUser(s) && irSoleUser(x);
}

void ISel::absAddress(Addr& r, u32 size) {
  if (const u32 here = (u32)(cb - &mf.blocks[0]); absBlock != here) {
    absBlock = here;
    absN = 0;
  }
  const i64 n = canonW((i64)((u64)r.base->imm + (u64)r.disp), M.wordBits);
  size = size ? size : 1;  // a prefetch
  for (u32 k = 0; k < absN; k++)
    if (i64 d = canonW((i64)((u64)n - (u64)absBase[k].imm), M.wordBits); dataNear(d, size)) {
      r.base = &absBase[k];
      r.disp = d;
      return;
    }
  if (absN == ABS_BASES)
    return;
  // the cheapest constant within an access's reach, of these the roundest
  auto cost = [&](i64 v) { return !v && zeroReg != ~0u ? 0 : M.cost->constCost(v); };
  i64 best = n;
  u32 least = cost(n);
  for (u32 bits = 16; bits > 4; bits--)
    for (bool sgn : {false, true}) {
      i64 d = extConst(n, bits, sgn), v = canonW((i64)((u64)n - (u64)d), M.wordBits);
      if (dataNear(d, size) && cost(v) < least) {
        best = v;
        least = cost(v);
      }
    }
  Inst& b = absBase[absN];
  b.op = Op::Const;
  b.ty = IT_W;
  b.id = r.base->id;
  b.bb = r.base->bb;
  b.imm = best;
  absReg[absN++] = 0;
  r.base = &b;
  r.disp = canonW((i64)((u64)n - (u64)best), M.wordBits);
}

void ISel::initConstAnchors() {
  if (!M.level || M.wordBits != 64 || M.ptrBits != 64 || !f.blocks.n)
    return;
  static thread_local Vec<Inst*> cands;
  cands.clear();
  for (Block* b : f.blocks)
    for (Inst* i : b->insts) {
      if (i->dead || i->op != Op::Const || i->ty != IT_W || dispOk(i->imm) || (u64)i->imm <= 0xffffffffull)
        continue;
      bool addr = false;
      for (Inst* u : i->users) {
        if (u->dead || u->op == Op::DbgValue)
          continue;
        if ((isAccess(u->op) && u->args[0] == i) ||
            (u->op == Op::Add && u->ty == IT_W && (u->args[0] == i || u->args[1] == i) && addressed(u))) {
          addr = true;
          break;
        }
      }
      if (addr)
        cands.push(i);
    }
  if (cands.n < 2)
    return;
  msort(cands, [](Inst* a, Inst* b) { return (u64)a->imm < (u64)b->imm; });
  for (u32 lo = 0; lo < cands.n;) {
    u64 baseV = (u64)cands[lo]->imm;
    u32 hi = lo + 1;
    while (hi < cands.n && (u64)cands[hi]->imm - baseV <= 65536ull)
      hi++;
    if (hi - lo >= 2) {
      Inst* anc = cands[lo];
      u32 bestU = anc->users.n;
      for (u32 k = lo + 1; k < hi; k++)
        if (cands[k]->users.n > bestU) {
          bestU = cands[k]->users.n;
          anc = cands[k];
        }
      for (u32 k = lo; k < hi; k++) {
        if (cands[k]->imm == anc->imm)
          continue;
        i64 off = (i64)((u64)cands[k]->imm - (u64)anc->imm);
        if (!dispOk(off))
          continue;
        if (!constAnchor.n)
          constAnchor.assign(f.nextId, nullptr);
        constAnchor[cands[k]->id] = anc;
      }
    }
    lo = hi;
  }
}

ISel::Addr ISel::address(Inst* a, u32 size, bool self) {
  Addr r;
  Inst* top = a;
  // an induction step is computed anyway: an access (not self, the sum
  // itself) takes it, so its operand need not live on (and an update
  // form may compute it)
  a = peel(a, r.disp, self || !(addrUses(a) & A_STEP));
  if (a->op == Op::Slot) {
    r.slot = (i32)a->imm;
    return r;
  }
  r.base = a;
  if (isC(a)) {
    if (constAnchor.n && a->id < constAnchor.n && constAnchor[a->id]) {
      Inst* anc = constAnchor[a->id];
      i64 off = (i64)((u64)a->imm - (u64)anc->imm), nd;
      if (!__builtin_add_overflow(r.disp, off, &nd) && dispOk(nd)) {
        r.base = anc;
        r.disp = nd;
        return r;
      }
    }
    if (absBlock != ~0u)
      absAddress(r, size);
    return r;
  }
  // the step an update form computes is the base, its operands need not live on
  if (a->op == Op::Add && folded[a->id] == F_EXT32)
    return r;
  if (foldsData && a->op == Op::Add)
    a = peelData(a, r.disp, a == top);
  r.base = a;
  u32 shifts = indexShifts(size);
  if (!shifts || a->op != Op::Add || condUser(a) || (insAt.n && insAt[a->id]))
    return r;
  // Across branches, fold a shared base and index into the access so the
  // sum need only be materialized on paths that use it as a value.
  if (a != top && !onlyAddresses(a) && (a->bb == top->bb || irSoleUser(a->args[0]) || irSoleUser(a->args[1])))
    return r;
  // a sum with a constant left whole (needed elsewhere) is the base
  i64 nd;
  if (isC(a->args[1]) && !__builtin_add_overflow(r.disp, a->args[1]->imm, &nd) && dispOk(nd))
    return r;
  auto shifted = [&](Inst* y, i64& d, u32& s) -> Inst* {
    i64 td = d;
    Inst* p = indexDisp() ? peel(y, td) : y;
    if (p->op == Op::Shl && isC(p->args[1]) && (u64)p->args[1]->imm < 32 && (shifts >> (u32)p->args[1]->imm & 1)) {
      d = td;
      s = (u32)p->args[1]->imm;
      return p->args[0];
    }
    return nullptr;
  };
  for (u32 k = 0; k < 2; k++) {
    // a shifted operand is the index, a slot only a base
    Inst *x = a->args[k], *b = a->args[1 - k];
    i64 d = r.disp;
    u32 s = 0;
    if (Inst* sx = shifted(x, d, s)) {
      x = sx;
    } else {
      i64 td = d;
      u32 ts = 0;
      if (!k && shifted(b, td, ts))
        continue;
      if (!(shifts & 1))
        continue;
    }
    // (j + c) << s is j << s plus c << s, unless j + c is computed anyway
    // (an induction variable's next value): then j would stay live too
    if (!(self && leaOfThree(x)) && x->op == Op::Add && isC(x->args[1]) && (!insAt.n || !insAt[x->id]) && onlyAddresses(x) && indexDisp() &&
        !condUser(x) &&
        !__builtin_add_overflow(d, (i64)((u64)x->args[1]->imm << s), &nd) && dispOk(nd)) {
      d = nd;
      x = x->args[0];
    }
    // Carry one shared address across blocks when neither input is needed
    // again and the scale already needs a register.
    if (!s && (x->op == Op::Shl || b->op == Op::Shl) && !fixedAddr(x) && !fixedAddr(b) &&
        irSoleUser(x) == a && irSoleUser(b) == a && !irSoleUser(a) && (addrUses(a) & A_CROSS))
      return r;
    if (x->op == Op::Slot || absorbed(x) || (!s && isC(x) && !isC(b)))
      continue;
    if (indexDisp() && !(self && leaOfThree(b)))
      b = peel(b, d);
    if (absorbed(b) || !nearObject(b, d, true))
      continue;
    if (constAnchor.n && b->id < constAnchor.n && constAnchor[b->id] && indexDisp()) {
      Inst* anc = constAnchor[b->id];
      i64 off = (i64)((u64)b->imm - (u64)anc->imm);
      if (!__builtin_add_overflow(d, off, &nd) && dispOk(nd)) {
        b = anc;
        d = nd;
      }
    }
    // without displacements a slot base becomes a register, sp + offset
    bool slot = b->op == Op::Slot && indexDisp();
    if (d && !indexDisp())
      continue;
    r.base = slot ? nullptr : b;
    r.slot = slot ? (i32)b->imm : -1;
    r.index = x;
    r.shift = s;
    r.disp = d;
    Inst* o = x->op == Op::Global ? x : b;
    r.far = (o->op == Op::Slot || o->op == Op::Global) && addrObject(a) != o;
    return r;
  }
  return r;
}

bool ISel::updateOk(Inst* m, Inst* u, i64 c, bool pre) {
  bool st = m->op == Op::Store, fp = isFloatTy(st ? m->args[1]->ty : m->ty);
  return isC(u->args[1]) ? M.addr.update(m->size, st, c, pre, fp) : M.addr.updateReg(m->size, st, pre, fp);
}

bool ISel::stepAdd(Inst* u) {
  if (u->op != Op::Add || carryUser(u) || condUser(u))
    return false;
  Inst* s = u->args[1];
  return isC(s) || (s != u->args[0] && s->ty == IT_W && s->bb != u->bb && !fixedAddr(s) && !folded[s->id]);
}

bool ISel::matchFunnelShift(Inst* i, Inst*& hi, Inst*& lo, u32& k, bool& w32) {
  if (i->op != Op::Or || i->ty != IT_W || i->args.n != 2)
    return false;
  for (u32 side = 0; side < 2; side++) {
    Inst *sr = i->args[side], *sl = i->args[1 - side];
    if (sr->op != Op::ShrL || sl->op != Op::Shl || !isC(sr->args[1]) || !isC(sl->args[1]))
      continue;
    u64 rk = (u64)sr->args[1]->imm, lk = (u64)sl->args[1]->imm;
    if (M.wordBits == 64 && rk >= 1 && rk < 64 && lk == 64 - rk) {
      lo = sr->args[0];
      hi = sl->args[0];
      k = (u32)rk;
      w32 = false;
      return true;
    }
    if (rk >= 1 && rk < 32 && lk == 32 - rk) {
      if (M.wordBits == 32 ||
          ((sr->args[0]->zeroAbove && sr->args[0]->zeroAbove <= 32) && ((i->lowBits && i->lowBits <= 32) || fuse32(i)))) {
        lo = sr->args[0];
        hi = sl->args[0];
        k = (u32)rk;
        w32 = true;
        return true;
      }
    }
  }
  return false;
}

bool ISel::bitField(Inst* i, u32 bits, Inst*& x, u32& lsb, u32& width, bool& sgn) {
  if (i->ty != IT_W || !i->args.n)
    return false;
  Inst* a = i->args[0];
  auto shift = [&](Inst* s, u32& n) {
    bool ok = isC(s->args[1]) && (u64)s->args[1]->imm - 1 < bits - 1;
    n = ok ? (u32)s->args[1]->imm : 0;
    return ok;
  };
  u32 w = 0, l = 0;
  sgn = i->op == Op::SExt;
  if (i->op == Op::And && isC(i->args[1]) && i->args[1]->imm > 0)
    w = maskWidth((u64)i->args[1]->imm);
  else if (i->op == Op::ZExt || i->op == Op::SExt)
    w = (u32)i->imm;
  else if ((i->op == Op::ShrL || i->op == Op::ShrA) && a->op == Op::Shl && shift(a, l) && shift(i, lsb) && l <= lsb) {
    x = a->args[0];
    sgn = i->op == Op::ShrA;
    width = bits - lsb;
    lsb -= l;
    return true;
  } else if (i->op == Op::ShrL && shift(i, lsb)) {
    u32 aw = 0;
    if (a->op == Op::ZExt)
      aw = (u32)a->imm;
    else if (a->op == Op::And && isC(a->args[1]) && a->args[1]->imm > 0)
      aw = maskWidth((u64)a->args[1]->imm);
    if (aw > lsb && aw < bits) {
      x = a->args[0];
      sgn = false;
      width = aw - lsb;
      return true;
    }
  } else if (i->op == Op::ShrA && a->op == Op::SExt && shift(i, lsb) && (u32)a->imm > lsb && (u32)a->imm < bits) {
    x = a->args[0];
    sgn = true;
    width = (u32)a->imm - lsb;
    return true;
  }
  if (!w || w >= bits || (a->op != Op::ShrL && a->op != Op::ShrA) || !shift(a, lsb))
    return false;
  // the field reaching past the top: a mask of a logical shift or the
  // sign extension of an arithmetic one only repeats the shift
  if (lsb + w > bits && (a->op == Op::ShrL) == !sgn)
    w = bits - lsb;
  x = a->args[0];
  width = w;
  return lsb + w <= bits;
}

void ISel::insSources(Inst* b, u64 V, Vec<InsSrc>& out) {
  u32 W = M.wordBits;
  u64 all = lowMask(W);
  i32 sh = 0;
  auto at = [&](u64 m) { return (sh >= 0 ? m << sh : m >> -sh) & all; };
  for (Inst* c = b; V && c->ty == IT_W && (u32)(sh < 0 ? -sh : sh) < W;) {
    out.push(InsSrc{c, V & at(c->zeroAbove ? lowMask(c->zeroAbove) : all), sh});
    Inst* s = c->args.n ? c->args[0] : nullptr;
    u64 n = s ? (u64)c->args[c->args.n - 1]->imm : 0;
    if (c->op == Op::And && isC(c->args[1]) && !isC(s))
      V &= at(n);
    else if (c->op == Op::Shl && isC(c->args[1]) && n < W) {
      V &= at(all & ~lowMask((u32)n));
      sh += (i32)n;
    } else if (c->op == Op::ShrL && isC(c->args[1]) && n < W) {
      V &= at(lowMask(W - (u32)n));
      sh -= (i32)n;
    } else if (c->op == Op::ZExt)
      V &= at(lowMask((u32)c->imm));
    else if (c->op != Op::SExt || (V & ~at(lowMask((u32)c->imm))))
      break;
    c = s;
  }
}

bool ISel::sameAt(Inst* a, Inst* u, u64 m) {
  auto ext = [&](Inst* e, Inst* o) {
    return (e->op == Op::ZExt || e->op == Op::SExt) && e->args[0] == o && !(m & ~lowMask((u32)e->imm));
  };
  return a == u || ext(a, u) || ext(u, a);
}

bool ISel::bitInsert(Inst* i, Insert& r) {
  if (i->ty != IT_W || (i->op != Op::Or && i->op != Op::Xor && i->op != Op::Add))
    return false;
  if (i->op == Op::Add)
    for (Inst* u : i->users)
      if (!u->dead && u->op == Op::AddC && u->args.n > 2 && u->args[2] == i)
        return false;
  u32 W = M.wordBits;
  u64 all = lowMask(W), dem = i->lowBits ? lowMask(i->lowBits) : all;
  Vec<InsSrc>& src = insSrc;
  for (u32 k = 0; k < 2; k++) {
    Inst *a = i->args[k], *b = i->args[1 - k], *x = nullptr;
    u64 C = 0, K = 0;
    bool konst = isC(b);
    src.clear();
    if (a->op == Op::And && isC(a->args[1]) && !isC(a->args[0]) && realUsers(a) == 1) {
      x = a->args[0];
      C = (u64)a->args[1]->imm & all;
      if (konst)
        K = (u64)b->imm & all;
      else
        insSources(b, all, src);
    } else if (i->op == Op::Xor && b->op == Op::And && isC(b->args[1]) && b->args[0]->op == Op::Xor && realUsers(b) == 1 &&
               realUsers(b->args[0]) == 1) {
      Inst* d = b->args[0];
      C = ~(u64)b->args[1]->imm & all;
      for (u32 j = 0; j < 2 && !x; j++)
        if (sameAt(a, d->args[j], ~C & all)) {
          x = a;
          insSources(d->args[1 - j], ~C & all, src);
          // a zero extension of x is a mask of it
          if (a->op == Op::ZExt && a->args[0] == d->args[j] && realUsers(a) == 1) {
            x = d->args[j];
            C &= lowMask((u32)a->imm);
          }
        }
      konst = false;
    }
    bool noMask = false;
    if (!x && !konst && realUsers(b) == 1) {
      x = a;
      C = all;
      noMask = true;
      insSources(b, all, src);
    }
    if (!x || !inReg(x) || !inReg(b) || (!konst && !src.n))
      continue;
    u64 xz = regZeroBits(x);
    for (u32 bits = W; bits >= 32; bits = bits == 64 ? 32 : 0) {
      u64 low = lowMask(bits), up = all & ~low;
      for (u32 c = konst ? 1 : src.n; c-- > 0;) {
        if (noMask && src[c].y == b)
          continue;
        u64 F = (konst ? K : src[c].V) & dem;
        if (konst) {
          F |= ~C & ~xz & dem & low;
          if (F)
            F = lowMask(64 - __builtin_clzll(F)) & ~lowMask(__builtin_ctzll(F));
        }
        u32 lsb = F ? __builtin_ctzll(F) : 0, w = F ? 64 - __builtin_clzll(F) - lsb : 0;
        if (!F || F != (lowMask(lsb + w) & ~lowMask(lsb)) || (F & up) || (F & C & ~xz & dem) ||
            (~F & low & ~C & ~xz & dem))
          continue;
        i32 off = konst ? 0 : (i32)lsb - src[c].sh;
        if (off < 0 || (u32)off + w > bits || (!konst && !inReg(src[c].y)))
          continue;
        r = Insert();
        r.x = x;
        r.y = konst ? nullptr : src[c].y;
        r.bits = bits;
        r.lsb = lsb;
        r.width = w;
        r.off = (u32)off;
        r.k = konst ? (i64)((K >> lsb) & lowMask(w)) : 0;
        r.up0 = !(C & ~xz & dem & up);
        r.upx = !(~C & ~xz & dem & up);
        if (insertOk(r))
          return true;
      }
    }
  }
  return false;
}

u64 ISel::regZeroBits(Inst* x) {
  u64 z = knownZeroBits(x, M.wordBits, true);
  return x->lowBits ? z & lowMask(x->lowBits) : z;
}

void ISel::absorb(Inst* n, Inst* i, const Insert& r) {
  bool part = n->op == Op::And || n->op == Op::Shl || n->op == Op::ShrL || n->op == Op::ZExt || n->op == Op::SExt || n->op == Op::Xor;
  if (n == r.x || n == r.y || !part || n->bb != i->bb || realUsers(n) != 1 || folded[n->id])
    return;
  folded[n->id] = F_INS;
  for (Inst* a : n->args)
    absorb(a, i, r);
}

// takes back what absorb marked
void ISel::release(Inst* n) {
  if (folded[n->id] != F_INS)
    return;
  folded[n->id] = 0;
  for (Inst* a : n->args)
    release(a);
}

void ISel::insertions(Block* b) {
  if (!M.level || !hasInsert())
    return;
  for (Inst* i : b->insts) {
    Insert r;
    // a sum whose carry is read stays an addition
    if (i->dead || folded[i->id] || (bitIdx.n && bitIdx[i->id]) || carryUser(i) || !bitInsert(i, r))
      continue;
    ins.push(r);
    insAt[i->id] = ins.n;
    for (Inst* a : i->args)
      absorb(a, i, r);
    // a source that an instruction outside the insertion took in (the
    // shifted operand of a mask in another block) has no register
    if (absorbed(r.x) || (r.y && absorbed(r.y))) {
      for (Inst* a : i->args)
        release(a);
      insAt[i->id] = 0;
      ins.pop();
    }
  }
}

Inst* ISel::bitNum(Inst* n) {
  u32 W = M.wordBits, lg = __builtin_ctz(W);
  for (;;)
    if ((n->op == Op::ZExt || n->op == Op::SExt) && (u32)n->imm >= lg)
      n = n->args[0];
    else if (n->op == Op::And && isC(n->args[1]) && ((u64)n->args[1]->imm & (W - 1)) == W - 1)
      n = n->args[0];
    else
      return n;
}

Inst* ISel::oneShl(Inst* b, bool inv, u32& w, bool& sgn) {
  w = 0;
  if (b->op == Op::ZExt || b->op == Op::SExt) {
    w = (u32)b->imm;
    sgn = b->op == Op::SExt;
    b = b->args[0];
  }
  if (inv && b->op != Op::Not)
    return nullptr;
  if (inv)
    b = b->args[0];
  return b->op == Op::Shl && isC(b->args[0]) && b->args[0]->imm == 1 ? b->args[1] : nullptr;
}

bool ISel::lowBit(Inst* i, Inst* x, Inst* b, bool c32, Bit& r) {
  u64 all = lowMask(M.wordBits);
  if ((x->op == Op::ZExt || x->op == Op::SExt) && b->op == x->op && b->imm == x->imm) {
    r.ext = (u8)x->imm;
    r.sgn = x->op == Op::SExt;
    x = x->args[0];
    b = b->args[0];
  }
  bool dec = b->op == Op::Add && b->args[0] == x && isC(b->args[1]) && ((u64)b->args[1]->imm & all) == all;
  bool neg = (b->op == Op::Sub && isK0(b->args[0]) && b->args[1] == x) || (b->op == Op::Neg && b->args[0] == x);
  if (i->op == Op::And && (dec || neg))
    r.kind = dec ? Bit::LCLR : Bit::LISO;
  else if (i->op == Op::Xor && dec)
    r.kind = Bit::LMSK;
  else
    return false;
  r.x = x;
  // a 32-bit compare with 0 tests the low half
  if (r.cond && c32 && !r.ext) {
    r.ext = 32;
    r.sgn = false;
  }
  return true;
}

bool ISel::singleBit(Inst* i, Bit& r) {
  if (i->ty != IT_W || (i->op != Op::Or && i->op != Op::Xor && i->op != Op::And))
    return false;
  u32 W = M.wordBits;
  u64 all = lowMask(W);
  Inst* c = realUsers(i) == 1 ? realUser(i) : nullptr;
  bool eq = c && (c->op == Op::Eq || c->op == Op::Ne) && (isK0(c->args[0]) || isK0(c->args[1]));
  // tested by its compare with 0, or a branch's or select's condition
  bool cond = i->op == Op::And && c && (eq || tested(c) == i);
  bool c32 = eq && c->imm == 32;
  for (u32 j = 0; j < 2; j++) {
    Inst *x = i->args[j], *b = i->args[1 - j];
    r = Bit();
    r.x = x;
    r.cond = cond;
    if (lowBit(i, x, b, c32, r))
      return true;
    r = Bit();
    r.x = x;
    r.cond = cond;
    // (x >> n) & 1; a constant n below an extension's width reads x's bit
    if (i->op == Op::And && isC(b) && ((u64)b->imm & all) == 1 && (x->op == Op::ShrL || x->op == Op::ShrA)) {
      r.kind = Bit::EXT;
      r.x = x->args[0];
      if (!isC(x->args[1])) {
        r.n = bitNum(x->args[1]);
        return true;
      }
      r.k = (u32)x->args[1]->imm & (W - 1);
      while ((r.x->op == Op::ZExt || r.x->op == Op::SExt) && r.k < r.x->imm)
        r.x = r.x->args[0];
      return true;
    }
    if (isC(b) && !isFloatTy(b->ty)) {
      u64 v = (u64)b->imm & all, nv = ~v & all;
      if (i->op != Op::And && isPow2(v))
        r.kind = i->op == Op::Or ? Bit::SET : Bit::INV;
      else if (i->op == Op::And && isPow2(nv))
        r.kind = Bit::CLR;
      else if (i->op == Op::And && cond && isPow2(v) && (!c32 || v >> 32 == 0))
        r.kind = Bit::TEST;
      else
        continue;
      r.k = log2u(r.kind == Bit::CLR ? nv : v);
      return true;
    }
    u32 w;
    bool sgn = false;
    Inst* n = oneShl(b, i->op == Op::And, w, sgn);
    if (n)
      r.kind = i->op == Op::Or ? Bit::SET : i->op == Op::Xor ? Bit::INV
                                                             : Bit::CLR;
    else if (cond && !c32 && (n = oneShl(b, false, w, sgn)))
      r.kind = Bit::TEST;
    else
      continue;
    r.n = bitNum(n);
    // op(ext(x), ext(1 << n)) is ext(op(x, 1 << n)); zero-extended x has
    // nothing to clear or test above w bits
    if (w) {
      bool same = sgn ? x->op == Op::SExt && x->imm <= w : x->zeroAbove && x->zeroAbove <= w;
      if (w >= W || !same || (sgn && r.kind == Bit::TEST))
        continue;
      r.ext = (u8)(sgn || (r.kind != Bit::CLR && r.kind != Bit::TEST) ? w : 0);
      r.sgn = sgn;
      if (i->lowBits && i->lowBits <= w)
        r.ext = 0;
    }
    return true;
  }
  return false;
}

void ISel::absorbBit(Inst* p, Inst* i, const Bit& r) {
  if (p == r.x || p == r.n || isC(p) || p->bb != i->bb || realUsers(p) != 1 || folded[p->id])
    return;
  folded[p->id] = F_BIT;
  for (Inst* a : p->args)
    absorbBit(a, i, r);
}

void ISel::singleBits(Block* b) {
  if (!M.level || !hasBit())
    return;
  for (Inst* i : b->insts) {
    Bit r;
    if (i->dead || (folded[i->id] && folded[i->id] != F_AND) || !singleBit(i, r))
      continue;
    // an and its compare tests (F_AND) is a test of the bit there
    if (folded[i->id] == F_AND && r.kind != Bit::EXT && r.kind != Bit::TEST && (r.kind < Bit::LCLR || !r.cond))
      continue;
    auto ok = [&] { return inReg(r.x) && (!r.n || inReg(r.n)) && bitOk(i, r); };
    if (!ok()) {
      // else bit 0 of the shift
      if (r.kind != Bit::EXT || !r.cond)
        continue;
      r = Bit();
      r.kind = Bit::TEST;
      r.cond = true;
      r.x = i->args[isC(i->args[0])];
      if (!ok())
        continue;
    }
    bits.push(r);
    bitIdx[i->id] = bits.n;
    for (Inst* a : i->args)
      absorbBit(a, i, r);
  }
}

u64 ISel::laneMax(Inst* x, u32 depth) {
  u32 bits = 8 * laneBytes(x->ty);
  u64 all = lowMask(bits), a, b;
  if (!depth)
    return all;
  auto arg = [&](u32 k) { return laneMax(x->args[k], depth - 1); };
  // a constant lane (~0: none)
  auto con = [&](Inst* s) {
    Inst* c = s->op == Op::VSplat ? s->args[0] : s;
    return isC(c) ? (u64)c->imm & all : ~0ull;
  };
  switch (x->op) {
  case Op::VLoad:
  case Op::VUnpack:
    return !x->sign && (x->op == Op::VUnpack || !x->imm) && x->size && x->size < laneBytes(x->ty) ? (1ull << 8 * x->size) - 1 : all;
  case Op::VSplat: return con(x) <= all ? con(x) : all;
  case Op::Add:
    a = arg(0), b = arg(1);
    return a <= all - b ? a + b : all;
  case Op::Sub: return con(x->args[0]) <= all && arg(1) <= con(x->args[0]) ? con(x->args[0]) : all;
  case Op::Mul:
    a = arg(0), b = arg(1);
    return a && b > all / a ? all : a * b;
  case Op::And:
    a = arg(0), b = arg(1);
    return a < b ? a : b;
  case Op::ShrL: return con(x->args[1]) < bits ? arg(0) >> con(x->args[1]) : all;
  // the lane bytes a constant control fills, with those of the or'ed operand
  case Op::VPerm: {
    Inst* c = x->args[1];
    if (c->op != Op::VLoad || c->args[0]->op != Op::Global)
      return all;
    const Global& g = M.globals[(u32)c->args[0]->imm];
    u32 L = bits / 8;
    if (g.sect != Global::RODATA || !g.data.n || (M.vec.bytes && g.data.n < M.vec.bytes))
      return all;
    u32 n = M.vec.bytes && M.vec.bytes < g.data.n ? M.vec.bytes : g.data.n;
    u64 m = x->args.n > 2 ? arg(2) : 0;
    for (u32 k = 0; k < n; k++)
      if (g.data[k] < 0x80)
        m |= 0xffull << 8 * (M.bigEndian ? L - 1 - k % L : k % L);
    for (u32 sh = 1; sh < 64; sh *= 2)
      m |= m >> sh;
    return m & all;
  }
  case Op::VNarrow:
    a = arg(0), b = arg(1);
    return a <= all && b <= all ? (a > b ? a : b) : all;
  default: return all;
  }
}

bool ISel::uses(Inst* x, Inst* v) {
  for (Inst* a : x->args)
    if (a == v)
      return true;
  return false;
}

// What findUpdate asks of the block, in one pass: each step belongs to the last
// access at its operand before it, and each value has its first and last use. A step
// ahead of the first access, read by nothing until there, is that access's (earlyStep).
void ISel::indexSteps(Block* b) {
  if (!lastAccess.n) {
    lastAccess.resize(f.nextId);
    firstUse.resize(f.nextId);
    lastUse.resize(f.nextId);
    stepAhead.resize(f.nextId);
  }
  accessSteps.assign(b->insts.n, nullptr);
  earlyStep.assign(b->insts.n, nullptr);
  nextStep.assign(b->insts.n, nullptr);
  lastStep.assign(b->insts.n, nullptr);
  for (u32 k = 0; k < b->insts.n; k++) {
    Inst* i = b->insts[k];
    firstUse[i->id] = nullptr;
    if (i->dead || i->op == Op::DbgValue)
      continue;
    for (Inst* a : i->args) {
      if (i->op == Op::Phi)
        break;
      if (!firstUse[a->id])
        firstUse[a->id] = i;
      lastUse[a->id] = i;
    }
    Inst* p = i->args.n ? i->args[0] : nullptr;
    if (i->op == Op::Load || i->op == Op::Store) {
      if (Inst* u = stepAhead[p->id]; u && u->bb == b && !firstUse[u->id])
        earlyStep[k] = u;
      stepAhead[p->id] = nullptr;
      lastAccess[p->id] = i;
    } else if (i->op == Op::Add) {
      if (Inst* m = lastAccess[p->id]; m && m->bb == b) {
        u32 mk = at[m->id];
        (lastStep[mk] ? nextStep[at[lastStep[mk]->id]] : accessSteps[mk]) = i;
        lastStep[mk] = i;
      } else
        stepAhead[p->id] = i;
    }
  }
}

ISel::Update ISel::findUpdate(Inst* m) {
  Update r;
  Inst* a = m->args[0];
  bool st = m->op == Op::Store;
  if (m->vol)
    return r;
  if (a->bb == m->bb && firstUse[a->id] == m && stepAdd(a) && !folded[a->id] && !fixedAddr(a->args[0]) && !onlyAddresses(a) &&
      !(st && (m->args[1] == a || m->args[1] == a->args[0])) && updateOk(m, a, stepC(a), true)) {
    r.u = a;
    r.p = a->args[0];
    r.pre = true;
    return r;
  }
  if (fixedAddr(a) || (st && m->args[1] == a))
    return r;
  // the step ahead where the access is the pointer's last use here: both in one register
  Inst* e = lastUse[a->id] == m ? earlyStep[at[m->id]] : nullptr;
  for (Inst* u = e ? e : accessSteps[at[m->id]]; u; u = u == e ? accessSteps[at[m->id]] : nextStep[at[u->id]]) {
    if (!stepAdd(u) || folded[u->id] || onlyAddresses(u) || (st && m->args[1] == u) || !updateOk(m, u, stepC(u), false))
      continue;
    r.u = u;
    r.p = a;
    return r;
  }
  return r;
}

void ISel::updates(Block* b) {
  if (!M.level || !(M.addr.post | M.addr.pre))
    return;
  indexSteps(b);
  for (Inst* m : b->insts) {
    updStep[m->id] = nullptr;
    if (m->dead || (m->op != Op::Load && m->op != Op::Store) || folded[m->id] ||
        (m->op == Op::Store && folded[m->args[1]->id] == F_RMW))
      continue;
    Update r = findUpdate(m);
    if (r.u) {
      updStep[m->id] = r.u;
      folded[r.u->id] = F_EXT32;
    }
  }
}

ISel::Update ISel::update(Inst* m) {
  Update r;
  r.u = updStep.n > m->id ? updStep[m->id] : nullptr;
  if (!r.u)
    return r;
  r.pre = m->args[0] == r.u;
  r.p = r.pre ? r.u->args[0] : m->args[0];
  r.c = stepC(r.u);
  r.s = isC(r.u->args[1]) ? nullptr : r.u->args[1];
  updStep[m->id] = nullptr;
  return r;
}

void ISel::updateRegs(MInst& m, const Update& r, bool store) {
  u32 nb = v(r.u);
  copyTo(nb, r.p);
  if (store) {
    m.nd = 1;
    m.nu = 2;
    m.r[2] = m.r[1];
    m.r[0] = m.r[1] = nb;
    m.flags |= MF_SIDE;
  } else {
    m.nd = 2;
    m.nu = 1;
    m.r[1] = m.r[2] = nb;
  }
  if (r.s)
    m.r[m.nd + m.nu++] = v(r.s);
}

Inst* ISel::peelData(Inst* a, i64& d, bool top) {
  i64 e = d, ne;
  Inst* x = a;
  while (x->op == Op::Add && isC(x->args[1]) && (top || onlyAddresses(x))) {
    if (__builtin_add_overflow(e, x->args[1]->imm, &ne))
      return a;
    top = false;
    e = ne;
    x = x->args[0];
  }
  if (x->op != Op::Global || !nearObject(x, e))
    return a;
  d = e;
  return x;
}

void ISel::findLoops() {
  u32 nb = f.blocks.n;
  if (!nb || (nb == 1 && !f.blocks[0]->succs.n)) {
    inLoop.clear();
    return;
  }
  inLoop.assign(nb, 0);
  static thread_local Vec<u8> st;
  static thread_local Vec<u32> seen, stk, cur, work;
  st.assign(nb, 0);
  seen.assign(nb, 0);
  u32 stamp = 0;
  stk.clear();
  cur.clear();
  work.clear();
  stk.push(0);
  cur.push(0);
  st[0] = 1;
  while (stk.n) {
    u32 u = stk.back();
    auto& succs = f.blocks[u]->succs;
    if (cur.back() < succs.n) {
      u32 v = succs[cur.back()++]->id;
      if (!st[v]) {
        st[v] = 1;
        stk.push(v);
        cur.push(0);
      } else if (st[v] == 1) {
        ++stamp;
        seen[v] = stamp;
        inLoop[v] = 1;
        if (u != v) {
          seen[u] = stamp;
          inLoop[u] = 1;
          work.push(u);
        }
        while (work.n) {
          u32 w = work.back();
          work.pop();
          for (Block* p : f.blocks[w]->preds)
            if (seen[p->id] != stamp && (p->id != 0 || v == 0)) {
              seen[p->id] = stamp;
              inLoop[p->id] = 1;
              work.push(p->id);
            }
        }
      }
    } else {
      st[u] = 2;
      stk.pop();
      cur.pop();
    }
  }
}

void ISel::dataUse(Inst* g, u32 c) {
  u32 k = (u32)g->imm;
  if (gMark[k] != stretch) {
    gMark[k] = stretch;
    gCost[k] = 0;
    gReg[k] = 0;
  }
  gCost[k] += c;
}

void ISel::dataCount(Inst* i) {
  bool mem = isAccess(i->op) || i->op == Op::Prefetch;
  for (u32 j = 0; j < i->args.n; j++) {
    Inst* x = i->args[j];
    if (mem && !j) {
      Addr r = address(x, i->size);
      // an index register takes the whole address
      if (r.index && r.index->op == Op::Global)
        dataUse(r.index, 2);
      if (r.slot >= 0 || r.base->op != Op::Global)
        continue;
      bool scalar = (i->op == Op::Load || i->op == Op::LoadTrap || i->op == Op::Store || i->op == Op::StoreTrap) && !r.index;
      dataUse(r.base, !scalar || !dataFold(r.base, r.disp, i->size)             ? 2
                      : dataNear(r.disp, i->size) && !dataShort(r.base, r.disp) ? 1
                                                                                : 0);
    } else if (x->op == Op::Global && !(i->op == Op::Add && !j && isC(i->args[1]) && onlyAddresses(i))) {
      dataUse(x, 2);
    }
  }
}

void ISel::dataStretch(Block* b, u32 k) {
  stretch++;
  for (; k < b->insts.n; k++) {
    Inst* i = b->insts[k];
    if (!i->dead && i->op != Op::DbgValue)
      dataCount(i);
    if (isCall(i))
      return;
  }
}

bool ISel::tryW32(u32 r, u32 from, bool fits, bool narrow) {
  u32 n = cb->insts.n;
  bool any = false, hasDef = false;
  for (u32 k = from; k < n; k++) {
    MInst& m = cb->insts[k];
    if (m.flags & MF_DBG)
      continue;
    bool def = m.nd && m.r[0] == r, use = false;
    for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++)
      use |= m.r[j] == r;
    if (!def) {
      if (use)
        return false;
      continue;
    }
    hasDef = true;
    bool last = true;
    for (u32 j = k + 1; j < n; j++)
      if (cb->insts[j].nd && cb->insts[j].r[0] == r)
        last = false;
    MInst c = m;
    if (!(fits && copy32(c)) && !w32(c, last))
      return false;
    any |= c.aux != m.aux || c.op != m.op;
  }
  if (!hasDef || (narrow && !any))
    return false;
  for (u32 k = from; k < n; k++) {
    MInst& m = cb->insts[k];
    if ((m.flags & MF_DBG) || !m.nd || m.r[0] != r)
      continue;
    bool last = true;
    for (u32 j = k + 1; j < n; j++)
      if (cb->insts[j].nd && cb->insts[j].r[0] == r)
        last = false;
    // a copy before a two-address operation (its low half is enough), or
    // of a value that fits
    if (!((fits || (narrow && !last)) && copy32(m)))
      w32(m, last);
  }
  return true;
}

void ISel::narrow32(Inst* i, u32 from, bool fits) {
  if (i->id >= vr.n || !vr[i->id])
    return;
  u32 r = vr[i->id];
  if (!tryW32(r, from, fits, true) || fits)
    return;
  // Other users may still need the low bits. The narrowed definition
  // also supplies the target's extension without a separate instruction.
  for (Inst* u : i->users)
    if (u->op == ext32() && u->imm == 32 && (u->bb == i->bb || !blkVisited[u->bb->id]) && !folded[u->id] && !vr[u->id]) {
      vr[u->id] = r;
      folded[u->id] = F_EXT32;
    }
  if (ext32() == Op::ZExt && i->signBits && (!i->zeroAbove || i->zeroAbove > 31))
    i->signBits = 0;
}

// True if every use of i in u reads at most bits 0..31 of i.
static bool onlyReadsLow32(Inst* u, Inst* i) {
  for (u32 k = 0; k < u->args.n; k++) {
    if (u->args[k] != i)
      continue;
    switch (u->op) {
    case Op::ZExt:
    case Op::SExt:
      if (u->imm <= 0 || u->imm > 32)
        return false;
      break;
    case Op::Store:
    case Op::StoreTrap:
      if (k != 1 || u->size > 4)
        return false;
      break;
    case Op::And:
      if (u->args.n == 2 && u->args[1 - k]->op == Op::Const && ((u64)u->args[1 - k]->imm >> 32) == 0)
        break;
      if (u->ty == IT_W && u->lowBits && u->lowBits <= 32)
        break;
      return false;
    case Op::Eq:
    case Op::Ne:
    case Op::LtS:
    case Op::LeS:
    case Op::LtU:
    case Op::LeU:
    case Op::DivS:
    case Op::DivU:
    case Op::RemS:
    case Op::RemU:
    case Op::RotL:
    case Op::RotR:
    case Op::Bswap:
    case Op::Clz:
    case Op::Ctz:
    case Op::Popcnt:
    case Op::BitRev:
    case Op::Clmul:
    case Op::ClmulH:
    case Op::UAddSat:
      if (u->imm <= 0 || u->imm > 32)
        return false;
      break;
    case Op::Crc32:
      if (k && u->size > 4)
        return false;
      break;
    case Op::Bitcast:
      if (u->ty != IT_F32 && u->ty != IT_F16)
        return false;
      break;
    case Op::VPack:
    case Op::VSplat:
      if (!isVecTy(u->ty) || isVecFloat(u->ty) || laneBytes(u->ty) > 4)
        return false;
      break;
    case Op::Add:
    case Op::Sub:
    case Op::Mul:
    case Op::Or:
    case Op::Xor:
    case Op::Not:
    case Op::Neg:
      if (!(u->ty == IT_W && u->lowBits && u->lowBits <= 32))
        return false;
      break;
    case Op::Shl:
      if (k == 0 && ((u->args[1]->op == Op::Const && (u64)u->args[1]->imm >= 32 && (u64)u->args[1]->imm < 64) ||
                     (u->ty == IT_W && u->lowBits && u->lowBits <= 32)))
        break;
      return false;
    case Op::Select:
      if (k >= 1 && u->ty == IT_W && u->lowBits && u->lowBits <= 32)
        break;
      return false;
    default:
      return false;
    }
  }
  return true;
}

RIVR_NOINLINE Inst* ISel::fuse32(Inst* i) {
  if (ext32() == Op::Const || M.wordBits != 64 || i->ty != IT_W)
    return nullptr;
  switch (i->op) {
  case Op::Add:
  case Op::Sub:
  case Op::Mul:
  case Op::Neg:
  case Op::Not:
  case Op::And:
  case Op::Or:
  case Op::Xor:
  case Op::Select:
    break;
  // a 32-bit shift takes its count modulo 32
  case Op::Shl:
    if ((isC(i->args[1]) && (u64)i->args[1]->imm < 32) || (i->args[1]->zeroAbove && i->args[1]->zeroAbove <= 5))
      break;
    return nullptr;
  case Op::ShrL:
    if (i->args[0]->zeroAbove && i->args[0]->zeroAbove <= 32 &&
        ((isC(i->args[1]) && (u64)i->args[1]->imm < 32) || (i->args[1]->zeroAbove && i->args[1]->zeroAbove <= 5)))
      break;
    return nullptr;
  // 32-bit rotates (FT_ROT32)
  case Op::RotL:
  case Op::RotR:
    if (i->imm == 32)
      break;
    return nullptr;
  // divisions of the low 32 bits (FT_DIV32)
  case Op::DivS:
  case Op::DivU:
  case Op::RemS:
  case Op::RemU:
  case Op::Bswap:
  case Op::Clz:
  case Op::Ctz:
  case Op::Popcnt:
    if (i->imm == 32)
      break;
    return nullptr;
  case Op::Load:
  case Op::LoadTrap:
    if (ext32() == Op::ZExt && !i->sign && i->size <= 4)
      break;
    return nullptr;
  case Op::ZExt:
    if (ext32() == Op::ZExt && i->imm <= 32)
      break;
    return nullptr;
  default: return nullptr;
  }
  const bool knownLow32 = i->lowBits && i->lowBits <= 32;
  Inst* x = nullptr;
  u32 nUsers = 0;
  for (Inst* u : i->users) {
    if (u->dead || u->op == Op::DbgValue)
      continue;
    nUsers++;
    if (u->op == ext32() && u->imm == 32 && (u->bb == i->bb || (!blkVisited[u->bb->id] && !vr[u->id])) && !folded[u->id]) {
      if (!x && (!vr[i->id] || !vr[u->id] || vr[i->id] == vr[u->id]))
        x = u;
      continue;
    }
    if (!knownLow32 && !onlyReadsLow32(u, i))
      return nullptr;
  }
  if (!x)
    return nullptr;
  if (nUsers > 1 && ext32() == Op::SExt && i->zeroAbove >= 32)
    return nullptr;
  return x;
}

const RmwForm* ISel::rmwOf(Op op) {
  for (u32 k = 0; k < nrmw; k++)
    if (rmw[k].op == op)
      return &rmw[k];
  return nullptr;
}

bool ISel::memUpdate(Inst* s, Inst* u, Inst* l) {
  const RmwForm* r = l->ty == IT_W && u->ty == IT_W ? rmwOf(u->op) : nullptr;
  return r && (r->commut || u->args[0] == l);
}

MInst ISel::rmwInst(Inst* s, Inst* u, bool imm) {
  const RmwForm* r = rmwOf(u->op);
  MInst m;
  m.op = imm ? r->mi : r->mr;
  m.msize = s->size;
  if (imm)
    m.aux = (u32)rmwOperand(u)->imm;
  return m;
}

const VecForm* ISel::vecOf(Op op, u8 ty) {
  if (!isVecTy(ty))
    return nullptr;
  for (u32 k = 0; k < nvec; k++)
    if (vec[k].op == op && (vec[k].lanes >> (ty - IT_V8) & 1))
      return &vec[k];
  return nullptr;
}

bool ISel::vecForm(Inst* i) {
  const VecForm* f = vecOf(i->op, i->ty);
  if (!f)
    return false;
  MInst m;
  m.op = f->mop;
  m.nd = 1;
  m.nu = 1;
  m.imm = f->imm;
  m.r[1] = memLoad(i->args[0]) ? 0 : v(i->args[0]);
  switch (f->shape) {
  case VS_BIN:
    m.nu = 2;
    m.r[2] = memLoad(i->args[1]) ? 0 : v(i->args[1]);
    break;
  case VS_REV:
    m.nu = 2;
    m.r[2] = m.r[1];
    m.r[1] = v(i->args[1]);
    break;
  case VS_SELF:
    m.nu = 2;
    m.r[2] = m.r[1];
    break;
  case VS_NEG:
    m.nu = 2;
    m.r[2] = m.r[1];
    m.r[1] = vecZero();
    break;
  case VS_SHIFT:
    if (isVecTy(i->args[1]->ty)) {
      m.r[0] = v(i);
      vecShiftBy(m, i);
      return true;
    }
    [[fallthrough]];
  case VS_ROTL:
  case VS_ROTR: {
    u32 bits = 8 * laneBytes(i->ty), c = (u32)i->args[1]->imm & (bits - 1);
    if (f->shape != VS_SHIFT && (f->shape == VS_ROTL) != (i->op == Op::RotL))
      c = (bits - c) & (bits - 1);
    m.imm |= c;
    break;
  }
  default: break;
  }
  m.r[0] = v(i);
  vecPut(m, *f, i);
  return true;
}

RIVR_NOINLINE bool ISel::privateObj(Inst* o) {
  if (o->op == Op::Global)
    return o->imm < M.escapes.n && !M.escapes[(u32)o->imm];
  if (!slotEsc.n) {
    slotEsc.assign(f.slots.n + 1, 0);
    for (Block* b : f.blocks)
      for (Inst* i : b->insts)
        if (!i->dead && i->op == Op::Slot && addressEscapes(i))
          slotEsc[(u32)i->imm] = 1;
  }
  return !slotEsc[(u32)o->imm];
}

bool ISel::keeps(Inst* w, Inst* l) {
  switch (w->op) {
  case Op::Call:
  case Op::CallInd:
  case Op::Syscall:
  case Op::Asm:
  case Op::VMachMem:
  case Op::AtomicRmw:
  case Op::AtomicCmpXchg: {
    Inst* o = addrObject(l->args[0]);
    return readOnlyObject(M, o) || (o && o->op == Op::Slot && privateObj(o));
  }
  case Op::Load:
  case Op::LoadTrap:
  case Op::VLoad: {
    if (!w->vol && w->op != Op::LoadTrap)
      return true;
    Inst* o = addrObject(l->args[0]);
    return readOnlyObject(M, o) || (o && privateObj(o));
  }
  case Op::Store:
  case Op::StoreTrap:
  case Op::VStore: {
    if (w->vol || w->op == Op::StoreTrap) {
      Inst* o = addrObject(l->args[0]);
      if (!readOnlyObject(M, o) && !(o && privateObj(o)))
        return false;
    }
    return !mayAlias(M, w->args[0], (w->op == Op::Store || w->op == Op::StoreTrap) ? w->size : 0, l->args[0],
                     (l->op == Op::Load || l->op == Op::LoadTrap) ? l->size : 0, [&](Inst* x) { return privateObj(x); });
  }
  // a block set or copied: bytes written at its first operand
  case Op::MemSet:
  case Op::MemCopy:
    return !mayAlias(M, w->args[0], 0, l->args[0], l->op == Op::Load ? l->size : 0, [&](Inst* x) { return privateObj(x); });
  default: return true;
  }
}

RIVR_NOINLINE bool ISel::unchanged(Inst* l, u32 e) {
  const u32 BUDGET = 256;
  u32 n = 0;
  bool haveObj = false, calm = false;
  Inst* o = nullptr;
  auto getObj = [&]() {
    if (!haveObj) {
      o = addrObject(l->args[0]);
      calm = readOnlyObject(M, o) || (o && o->op == Op::Slot && privateObj(o));
      haveObj = true;
    }
  };
  for (u32 p = at[l->id] + 1; p < e; p++) {
    Inst* w = l->bb->insts[p];
    if (w->op == Op::DbgValue)
      continue;
    if (++n > BUDGET)
      return false;
    switch (w->op) {
    case Op::Call:
    case Op::CallInd:
    case Op::Syscall:
    case Op::Asm:
    case Op::VMachMem:
    case Op::AtomicRmw:
    case Op::AtomicCmpXchg:
      getObj();
      if (!calm)
        return false;
      break;
    case Op::Load:
    case Op::LoadTrap:
    case Op::VLoad:
      if (w->vol || w->op == Op::LoadTrap) {
        getObj();
        if (!calm && !(o && privateObj(o)))
          return false;
      }
      break;
    case Op::Store:
    case Op::StoreTrap:
    case Op::VStore:
      if (w->vol || w->op == Op::StoreTrap) {
        getObj();
        if (!calm && !(o && privateObj(o)))
          return false;
      }
      if (mayAlias(M, w->args[0], (w->op == Op::Store || w->op == Op::StoreTrap) ? w->size : 0, l->args[0],
                   (l->op == Op::Load || l->op == Op::LoadTrap) ? l->size : 0, [&](Inst* x) { return privateObj(x); }))
        return false;
      break;
    case Op::MemSet:
    case Op::MemCopy:
      if (mayAlias(M, w->args[0], 0, l->args[0], l->op == Op::Load ? l->size : 0, [&](Inst* x) { return privateObj(x); }))
        return false;
      break;
    default: break;
    }
  }
  return true;
}

bool ISel::takenApart(Inst* u) {
  if (u->op != Op::Add)
    return false;
  for (Inst* w : u->users) {
    bool mem = isAccess(w->op) || w->op == Op::Prefetch;
    if ((mem && w->args[0] == u) || (w->op == Op::Add && isC(w->args[1]) && w->args[0] == u))
      return true;
  }
  return false;
}

bool ISel::condUser(Inst* u) {
  for (Inst* a : u->args)
    if (a->id < folded.n && folded[a->id] == F_COND && u->op != Op::CondBr && u->op != Op::Select)
      return true;
  return false;
}

void ISel::memOperands(Block* b) {
  if (!M.level)
    return;
  // store s of u = l op x (or x op l), l loaded from s's address
  for (Inst* s : b->insts) {
    if (s->op != Op::Store || s->vol)
      continue;
    Inst* u = s->args[1];
    if (u->bb != b || folded[u->id] || (bitIdx.n && bitIdx[u->id]) || takenApart(u) || condUser(u))
      continue;
    u32 ru = realUsers(u);
    if (ru != 1) {
      if (ru != 2 || !rmwFlags() || s->size != M.wordBits / 8)
        continue;
      Inst* t = b->term();
      if (!t || t->op != Op::CondBr)
        continue;
      Inst* c = t->args[0];
      if (c->bb != b || folded[c->id] != F_COND || (c->op != Op::Eq && c->op != Op::Ne) || c->imm ||
          realUsers(c) != 1 || !((c->args[0] == u && isC(c->args[1]) && !c->args[1]->imm) || (c->args[1] == u && isC(c->args[0]) && !c->args[0]->imm)))
        continue;
      bool ok = true;
      for (u32 k = at[s->id] + 1; k + 1 < b->insts.n; k++) {
        Inst* w = b->insts[k];
        if (!w->dead && w->op != Op::DbgValue && w->op != Op::Const && w != c)
          ok = false;
      }
      for (Block* su : b->succs)
        if (su->insts.n && su->insts[0]->op == Op::Phi)
          ok = false;
      if (!ok)
        continue;
    }
    for (Inst* l : u->args)
      if (single(l, b) && l->args[0] == s->args[0] && l->size == s->size && memUpdate(s, u, l) && unchanged(l, at[s->id])) {
        folded[l->id] = folded[u->id] = F_RMW;
        break;
      }
  }
  // a load its user reads from memory, one per instruction: at its
  // user's place, or a compare's branch or select that computes it
  for (Inst* l : b->insts) {
    bool vld = l->op == Op::VLoad && !l->vol && !l->dead && l->bb == b && realUsers(l) == 1;
    if ((!single(l, b) && !vld) || folded[l->id])
      continue;
    Inst* u = realUser(l);
    bool andTest = u->op == Op::And && folded[u->id] == F_AND;
    if (u->bb != b || u->op == Op::Phi || (!andTest && (folded[u->id] >= F_EXT32 || (bitIdx.n && bitIdx[u->id]))) ||
        takenApart(u) || condUser(u))
      continue;
    bool other = false;
    for (Inst* a : u->args)
      other |= memLoad(a);
    Inst* e = u;
    if (andTest) {
      if (realUsers(u) != 1)
        continue;
      e = realUser(u);
      if (e->bb != b)
        continue;
    }
    while (e && folded[e->id] == F_COND) {
      e = realUsers(e) == 1 ? realUser(e) : nullptr;
      if (e && e->bb != b)
        e = nullptr;
    }
    if (!e)
      continue;
    if (!other && memSource(u, l) && unchanged(l, at[e->id]))
      folded[l->id] = F_MEM;
  }
}

void ISel::fmaOperands(Block* b) {
  if (!M.level || !(M.features & (FT_FMA | FT_FMAF | FT_MADD)))
    return;
  for (Inst* i : b->insts) {
    if (i->dead || i->op != Op::FNeg)
      continue;
    bool all = realUsers(i) > 0;
    for (Inst* u : i->users)
      if (!u->dead && u->op != Op::DbgValue) {
        u32 n = u->op == Op::FMA ? fmaNegs(u->ty) : 0;
        if (!n)
          all = false;
        for (u32 k = 0; all && k < 3; k++)
          if (u->args[k] == i && !(n >> (k / 2) & 1))
            all = false;
      }
    if (all)
      folded[i->id] = F_NEG;
  }
  // an FMA only its negation uses: F_NEG, computed by the negation
  for (Inst* i : b->insts) {
    Inst* a = i->dead || i->op != Op::FNeg || folded[i->id] ? nullptr : i->args[0];
    if (a && a->op == Op::FMA && a->bb == b && realUsers(a) == 1 && fmaNegSum(a->ty))
      folded[a->id] = F_NEG;
  }
}

void ISel::notOperands(Block* b) {
  if (!M.level || !notForms())
    return;
  for (Inst* i : b->insts) {
    if (i->dead || i->op != Op::Not || i->ty != IT_W || folded[i->id])
      continue;
    bool all = realUsers(i) > 0;
    for (Inst* u : i->users)
      if (!u->dead && u->op != Op::DbgValue) {
        if (u->bb != b || !logical(u) || folded[u->id]) {
          all = false;
          break;
        }
        Inst* o = otherOf(u, i);
        all &= o != i && !isC(o) && o->op != Op::Not;
      }
    Inst* a = i->args[0];
    if (all)
      folded[i->id] = F_NOT;
    else if (logical(a) && a->bb == b && realUsers(a) == 1 && !folded[a->id] && !isC(a->args[0]) && !isC(a->args[1]) &&
             !folded[a->args[0]->id] && !folded[a->args[1]->id])
      folded[a->id] = F_NOT;
  }
}

Inst* ISel::fmaArg(Inst* i, u32 k, u32& neg) {
  Inst* a = i->args[k];
  if (folded[a->id] != F_NEG)
    return a;
  neg ^= k / 2 + 1;
  return a->args[0];
}

bool ISel::sameLoc(const ArgLoc& a, const ArgLoc& b) {
  return a == b;
}

bool ISel::disjSlotGlobal(Inst* a, Inst* b) {
  return (a->op == Op::Slot || a->op == Op::Global) && (b->op == Op::Slot || b->op == Op::Global) &&
         (a->op != b->op || a->imm != b->imm);
}

bool ISel::touchesMemory(Op op) {
  return op == Op::Load || op == Op::Store || isMemEffect(op);
}

bool ISel::hasVecOps() const {
  for (Block* b : f.blocks)
    for (Inst* i : b->insts)
      if (!i->dead && (isVecTy(i->ty) || i->op == Op::VStore || i->op == Op::VLen))
        return true;
  return false;
}

RIVR_NOINLINE void ISel::groupNarrowVStores(Vec<u32>& gid, Vec<u8>& gpos, Vec<u8>& glen,
                                            bool (*ok)(Inst*, void*), bool (*match)(Inst*, Inst*, u32, u32, void*),
                                            u32 (*onGroup)(Inst*, void*), void* ctx) {
  struct Open {
    Inst* base;
    i64 off0;
    u32 size, n, L, want;
    Inst* st[4];
    u8 cnt;
  };
  for (Block* b : f.blocks) {
    Vec<Open> open;
    for (Inst* i : b->insts) {
      if (i->dead)
        continue;
      if (i->op == Op::VStore) {
        if (!ok || ok(i, ctx)) {
          u32 n = i->imm >= 2 ? (u32)i->imm : 1;
          u32 L = (u32)__builtin_ctz(laneBytes(i->args[1]->ty)), s = (u32)__builtin_ctz(i->size);
          if (L == s + 1 || L == s + 2) {
            u32 want = L == s + 1 ? 2u : 4u, step = (16u / want) * n;
            i64 off;
            Inst* base = addrBase(i->args[0], off);
            for (u32 k = open.n; k-- > 0;)
              if (open[k].base != base && !disjSlotGlobal(open[k].base, base))
                open[k] = open[--open.n];
            bool matched = false;
            for (u32 k = 0; k < open.n; k++) {
              Open& o = open[k];
              if (o.base != base)
                continue;
              bool same = o.size == i->size && o.n == n && o.L == L && o.st[0]->args[1]->ty == i->args[1]->ty &&
                          off == o.off0 + (i64)o.cnt * (i64)step && (!match || match(o.st[0], i, n, want, ctx));
              if (same) {
                o.st[o.cnt++] = i;
                if (o.cnt == o.want) {
                  u32 g = onGroup(o.st[0], ctx);
                  for (u32 m = 0; m < o.want; m++) {
                    gid[o.st[m]->id] = g;
                    gpos[o.st[m]->id] = (u8)m;
                    glen[o.st[m]->id] = (u8)o.want;
                  }
                  open[k] = open[--open.n];
                }
                matched = true;
              } else {
                open[k] = open[--open.n];
              }
              break;
            }
            if (!matched)
              open.push(Open{base, off, i->size, n, L, want, {i, nullptr, nullptr, nullptr}, 1});
            continue;
          }
        }
        open.clear();
      } else if (i->op == Op::VLoad) {
        i64 loff;
        Inst* lbase = addrBase(i->args[0], loff);
        u32 ln = i->imm >= 2 ? (u32)i->imm : 1;
        i64 lbytes = (i64)((16u >> ((u32)__builtin_ctz(laneBytes(i->ty)) - (u32)__builtin_ctz(i->size))) * ln);
        for (u32 k = open.n; k-- > 0;) {
          Open& o = open[k];
          i64 sbytes = (i64)((16u / o.want) * o.n * o.cnt);
          if (o.base == lbase ? (loff < o.off0 + sbytes && loff + lbytes > o.off0) : !disjSlotGlobal(o.base, lbase))
            open[k] = open[--open.n];
        }
      } else if (touchesMemory(i->op)) {
        open.clear();
      }
    }
  }
}

// b's place among the predecessors of s
u32 ISel::predOf(Block* s, Block* b) {
  u32 k = predAt[b->id];
  if (k >= s->preds.n || s->preds[k] != b)
    for (k = 0; s->preds[k] != b;)
      k++;
  return k;
}

static bool derivesFromSlot(Inst* v, u32& budget) {
  if (!v || v->op == Op::Const || !budget)
    return false;
  budget--;
  switch (v->op) {
  case Op::Slot: return true;
  case Op::Add:
  case Op::Sub:
  case Op::Or:
  case Op::And:
  case Op::Xor: return derivesFromSlot(v->args[0], budget) || derivesFromSlot(v->args[1], budget);
  case Op::Bitcast:
  case Op::ZExt:
  case Op::SExt: return derivesFromSlot(v->args[0], budget);
  case Op::Select: return derivesFromSlot(v->args[1], budget) || derivesFromSlot(v->args[2], budget);
  case Op::Phi:
    for (Inst* a : v->args)
      if (derivesFromSlot(a, budget))
        return true;
    return false;
  default: return false;
  }
}

Inst* ISel::sibling(Block* b) {
  Inst* t = b->term();
  if (!M.level || !t)
    return nullptr;
  Inst* ret = t;
  Vec<Inst*> vals;
  if (t->op == Op::Br) {
    Block* r = t->tgt[0];
    ret = r->term();
    if (!ret || ret->op != Op::Ret)
      return nullptr;
    for (Inst* v : ret->args)
      vals.push(v);
    for (Inst* i : r->insts) {
      if (i->dead || i == ret || i->op == Op::DbgValue)
        continue;
      bool used = false;
      for (Inst* v : vals)
        used |= i == v;
      if (!used || i->op != Op::Phi)
        return nullptr;
    }
    for (u32 j = 0; j < vals.n; j++)
      if (vals[j]->bb == r)
        vals[j] = vals[j]->args[predOf(r, b)];
  } else {
    for (Inst* v : ret->args)
      vals.push(v);
  }
  if (ret->op != Op::Ret || ret->imm == RET_NEVER)
    return nullptr;
  Inst* c = nullptr;
  for (u32 k = b->insts.n - 1; k-- > 0 && !c;)
    if (!b->insts[k]->dead && b->insts[k]->op != Op::DbgValue && b->insts[k]->op != Op::CallRes)
      c = b->insts[k];
  if (!c || c->vol || (frameEscapes && !(c->aux & CALL_TAIL)) || (c->op != Op::Call && (c->op != Op::CallInd || tailReg() == ~0u)))
    return nullptr;
  // never tail-call with a pointer derived from a local slot (its frame is torn down first)
  if (f.slots.n)
    for (u32 k = c->op == Op::CallInd ? 1 : 0; k < c->args.n; k++) {
      u32 budget = 64;
      if (derivesFromSlot(c->args[k], budget))
        return nullptr;
    }
  for (u32 k = b->insts.n - 1; k-- > 0 && b->insts[k] != c;)
    if (!b->insts[k]->dead && b->insts[k]->op == Op::CallRes && b->insts[k]->args[0] != c)
      return nullptr;
  const CallSig& g = callSig(c);
  bool calleeSret = c->op == Op::Call && M.funcs[(u32)c->imm]->sret;
  bool res = (!vals.n && !f.abi.rets.n && !calleeSret && (c->ty == IT_VOID || !f.sret)) ||
             (vals.n && vals.n == g.rets.n && g.rets.n == f.abi.rets.n && vals[0] == c);
  for (u32 k = 0; res && k < vals.n; k++) {
    res &= sameLoc(g.rets[k], f.abi.rets[k]);
    if (k)
      res &= vals[k]->op == Op::CallRes && vals[k]->args[0] == c && (u32)vals[k]->imm == k;
  }
  for (const ArgLoc& l : g.locs)
    res &= !l.stack || tailStack();
  return res && g.argStack <= f.abi.argStack && !g.pop && !f.abi.pop && tailOk(c) ? c : nullptr;
}

Inst* ISel::tested(Inst* c) {
  bool cond = c->op == Op::CondBr || (c->op == Op::Select && c->args[1] != c->args[0] && c->args[2] != c->args[0]);
  if ((!cond && c->op != Op::Eq && c->op != Op::Ne) || c->args[0]->ty != IT_W)
    return nullptr;
  Inst *a = c->args[0], *z = cond ? nullptr : c->args[1];
  if (z && isC(a))
    std::swap(a, z);
  if ((z && (!isC(z) || z->imm)) || a->op != Op::And || a->bb != c->bb || realUsers(a) != 1 || (a->id < folded.n && folded[a->id] && folded[a->id] != F_AND))
    return nullptr;
  return a;
}

bool ISel::splatted(const Inst* x) {
  bool only = x->op == Op::VExtract && x->ty == IT_F32;
  for (const Inst* u : x->users)
    only &= u->op == Op::DbgValue || u->op == Op::VSplat;
  return only;
}

u32 ISel::realUsers(Inst* x) {
  u32 n = 0;
  for (u32 k = 0; k < x->users.n && n <= 2; k++)
    n += x->users[k]->op != Op::DbgValue;
  return n;
}

RIVR_NOINLINE bool ISel::foldable(Inst* c, Block* b) {
  if (c->bb != b)
    return false;
  for (Inst* u : c->users) {
    if (u->op == Op::DbgValue)
      continue;
    if (u->bb != b)
      return false;
    bool sel = u->op == Op::Select && u->args[1] != c && u->args[2] != c;
    if (u->op == Op::CondBr ? !foldsBranch(c) : sel ? !foldsSelect(c)
                                                    : !foldsUse(c, u))
      return false;
    // an operation computes one condition itself, its other operand is a value
    if (u->op != Op::CondBr && !sel)
      for (Inst* a : u->args)
        if (a != c && folded[a->id] == F_COND)
          return false;
  }
  return true;
}

Inst* ISel::realUser(Inst* x) {
  for (Inst* u : x->users)
    if (u->op != Op::DbgValue)
      return u;
  return nullptr;
}

static bool oneLiveUse(Inst* x, Inst* only) {
  bool found = false;
  for (Inst* u : x->users) {
    if (u->dead || u->op == Op::DbgValue)
      continue;
    if (u != only || found)
      return false;
    found = true;
  }
  return found;
}

RIVR_NOINLINE bool ISel::matchBitMux(Inst* i, BitMux& r, u32 forms) {
  if (i->op != Op::Xor && i->op != Op::Or)
    return false;
  Inst *a = i->args[0], *b = i->args[1];
  r = {};
  if ((forms & 1) && i->op == Op::Xor) {
    for (u32 side = 0; side < 2; side++) {
      Inst *an = side ? b : a, *ev = side ? a : b;
      if (an->op != Op::And || an->bb != i->bb || !oneLiveUse(an, i))
        continue;
      for (u32 j = 0; j < 2; j++) {
        Inst *xr = an->args[j], *mk = an->args[1 - j];
        if (xr->op != Op::Xor || xr->bb != i->bb || !oneLiveUse(xr, an))
          continue;
        if (xr->args[0] == ev || xr->args[1] == ev) {
          r = {xr->args[0] == ev ? xr->args[1] : xr->args[0], ev, mk, an, xr, nullptr};
          return true;
        }
      }
    }
  }
  if ((forms & 2) && a->op == Op::And && b->op == Op::And && a->bb == i->bb && b->bb == i->bb &&
      oneLiveUse(a, i) && oneLiveUse(b, i)) {
    for (u32 side = 0; side < 2; side++) {
      Inst *na = side ? b : a, *pa = side ? a : b;
      for (u32 j = 0; j < 2; j++) {
        Inst* n = na->args[j];
        if (n->op != Op::Not || n->bb != i->bb || !oneLiveUse(n, na))
          continue;
        Inst* mk = n->args[0];
        if (pa->args[0] == mk || pa->args[1] == mk) {
          r = {pa->args[0] == mk ? pa->args[1] : pa->args[0], na->args[1 - j], mk, a, b, n};
          return true;
        }
      }
    }
  }
  return false;
}

RIVR_NOINLINE bool ISel::vecTestsOnly(Inst* x) {
  for (Inst* u : x->users)
    if (u->op != Op::DbgValue && u->op != Op::VAll && u->op != Op::VFirst)
      return false;
  return true;
}

RIVR_NOINLINE bool ISel::vecFusedEq(Inst* e) {
  if ((e->op != Op::Eq && e->op != Op::LtS && e->op != Op::LtU) || !isVecTy(e->ty) || isVecFloat(e->ty))
    return false;
  for (Inst* u : e->users)
    if (u->op != Op::DbgValue && u->op != Op::VAll && u->op != Op::VFirst && !(u->op == Op::Not && vecTestsOnly(u)))
      return false;
  return true;
}

static bool isVecMaskCmp(Inst* e, Inst* u) {
  if (!e || (e->op != Op::Eq && e->op != Op::LtS && e->op != Op::LtU) || !isVecTy(e->ty) || isVecFloat(e->ty) ||
      u->bb != e->bb || u->ty != e->ty)
    return false;
  return oneLiveUse(e, u);
}

RIVR_NOINLINE bool ISel::vecFusedMaskAcc(Inst* e) {
  Inst* u = nullptr;
  for (Inst* x : e->users)
    if (!x->dead && x->op != Op::DbgValue) {
      if (u)
        return false;
      u = x;
    }
  if (!u || !isVecMaskCmp(e, u))
    return false;
  return (u->op == Op::Sub && u->args[1] == e && u->args[0] != e) ||
         (u->op == Op::Add && u->args[0] != u->args[1] &&
          (u->args[0] == e || (u->args[1] == e && !isVecMaskCmp(u->args[0], u))));
}

u32 ISel::table(Block* b) {
  u32 t = tables[b->id];
  MBlock& tb = mf.blocks[t];
  if (!tb.insts.n) {
    for (Block* s : b->succs) {
      MInst m;
      m.op = OP_TABLE;
      m.sym = s->id;
      m.aux = t;
      tb.insts.push(m);
    }
    for (i64 n = b->term()->imm; n > 0; n--) {
      MInst last = tb.insts.back();
      tb.insts.push(last);
    }
  }
  return t;
}

// Parallel-copy sequentialization directly into phi vregs (Briggs et al. 1998):
// omit self-copies and allocate a temporary only to break true swap cycles.
void ISel::phiCopies(Block* b) {
  auto emitCopy = [&](Inst* p, u32 dst, Inst* src) {
    u32 from = cb->insts.n;
    copyTo(dst, src);
    // a phi of values that fit in 32 bits takes them by 32-bit copies
    if (short32() && p->ty == IT_W && p->zeroAbove && p->zeroAbove <= 32)
      for (u32 k = from; k < cb->insts.n; k++)
        if (cb->insts[k].nd && cb->insts[k].r[0] == dst)
          copy32(cb->insts[k]);
  };
  auto regSrc = [](Inst* x) { return x->op != Op::Const && x->op != Op::Global && x->op != Op::Func && x->op != Op::Slot; };
  struct Copy {
    Inst* phi;
    Inst* src;
    Inst* srcPhi;
    u32 dst;
    u32 srcV;
    bool done;
  };
  for (u32 si = 0; si < b->succs.n; si++) {
    Block* s = b->succs[si];
    if (!s->insts.n || s->insts[0]->op != Op::Phi)
      continue;
    bool dup = false;
    for (u32 k = 0; k < si; k++)
      dup |= b->succs[k] == s;
    if (dup)
      continue;
    u32 pi = predOf(s, b);
    Vec<Copy> copies;
    for (Inst* p : s->insts) {
      if (p->op != Op::Phi)
        break;
      Inst* a = p->args[pi];
      u32 dst = v(p);
      if (a == p)
        continue;
      u32 sv = regSrc(a) ? v(a) : 0;
      if (sv == dst)
        continue;
      copies.push(Copy{p, a, nullptr, dst, sv, false});
    }
    // O(P) parallel-copy sequentialization via destination-use reference counts.
    u32 n = copies.n;
    u32 cap = 16;
    while (cap < n * 2)
      cap <<= 1;
    u32 mask = cap - 1;
    Vec<u32> htKey, htVal;
    htKey.assign(cap, ~0u);
    htVal.assign(cap, ~0u);
    for (u32 j = 0; j < n; j++) {
      u32 sl = (copies[j].dst * 2654435761u) & mask;
      while (htKey[sl] != ~0u)
        sl = (sl + 1) & mask;
      htKey[sl] = copies[j].dst;
      htVal[sl] = j;
    }
    auto findDst = [&](u32 v) -> u32 {
      u32 sl = (v * 2654435761u) & mask;
      while (htKey[sl] != ~0u) {
        if (htKey[sl] == v)
          return htVal[sl];
        sl = (sl + 1) & mask;
      }
      return ~0u;
    };
    Vec<u32> busy;
    busy.assign(n, 0);
    for (u32 j = 0; j < n; j++) {
      u32 d = findDst(copies[j].srcV);
      if (d != ~0u)
        busy[d]++;
    }
    Vec<u32> readyQ;
    for (u32 j = 0; j < n; j++)
      if (!busy[j])
        readyQ.push(j);
    u32 scan = 0;
    for (u32 rem = n; rem;) {
      if (readyQ.n) {
        u32 idx = readyQ.back();
        readyQ.pop();
        Copy& c = copies[idx];
        if (c.done)
          continue;
        if (c.src) {
          emitCopy(c.phi, c.dst, c.src);
        } else {
          u32 saved = vr[c.srcPhi->id];
          vr[c.srcPhi->id] = c.srcV;
          emitCopy(c.phi, c.dst, c.srcPhi);
          vr[c.srcPhi->id] = saved;
        }
        c.done = true;
        rem--;
        u32 d = findDst(c.srcV);
        if (d != ~0u && !copies[d].done && --busy[d] == 0)
          readyQ.push(d);
      } else {
        while (copies[scan].done)
          scan++;
        Inst* src = copies[scan].src;
        u32 sv = copies[scan].srcV, t = newV(cls(src));
        copyTo(t, src);
        u32 d = findDst(sv);
        for (Copy& c : copies)
          if (!c.done && c.srcV == sv) {
            c.srcPhi = src;
            c.src = nullptr;
            c.srcV = t;
            if (d != ~0u && !copies[d].done && --busy[d] == 0)
              readyQ.push(d);
          }
      }
    }
  }
}

void ISel::safepoint(Inst* i) {
  u32 n = i->args.n, from = cb->insts.n;
  mf.hasSafepoints = true;
  // The table's entry must sit at the exact return address of the preceding call:
  // place rematerialized constants before the call, and insert OP_SAFEPOINT right after
  // the call (before any post-call return-value copies like `mov vret, rax`).
  Vec<u32> regs;
  for (Inst* a : i->args)
    regs.push(reg(a));
  auto definedHere = [&](const MInst& m) -> bool {
    for (u32 d = 0; d < m.nd; d++)
      for (u32 r : regs)
        if (m.r[d] == r)
          return true;
    return false;
  };
  u32 call = from;
  bool clob = false;
  Vec<u32> uses, defs;
  while (call > 0) {
    const MInst& prev = cb->insts[call - 1];
    if (prev.flags & MF_DBG) {
      call--;
      continue;
    }
    uses.clear();
    defs.clear();
    clob = false;
    instOperands(*tgt, mf, prev, uses, defs, clob);
    if (clob)
      break;
    // Skip post-call return-value copies that do not define any safepoint root.
    u32 cd = 0, cs = 0;
    if (!definedHere(prev) && tgt->isCopy(prev, cd, cs)) {
      call--;
      continue;
    }
    break;
  }
  u32 insertAt = clob ? call : cb->insts.n;
  if (clob && cb->insts.n > from) {
    // Move rematerialized constants for safepoint operands before the call instruction.
    u32 dstCall = call - 1;
    for (u32 k = from; k < cb->insts.n && tgt->remat(cb->insts[k]); k++) {
      const MInst m = cb->insts[k];
      for (u32 j = k; j > dstCall; j--)
        cb->insts[j] = cb->insts[j - 1];
      cb->insts[dstCall++] = m;
      insertAt++;
    }
  }
  u32 nsp = n ? (n + 3u) / 4u : 1u;
  if (insertAt < cb->insts.n) {
    u32 oldN = cb->insts.n;
    cb->insts.resize(oldN + nsp);
    for (u32 j = oldN; j-- > insertAt;)
      cb->insts[j + nsp] = cb->insts[j];
  } else {
    insertAt = cb->insts.n;
    cb->insts.resize(insertAt + nsp);
  }
  for (u32 idx = 0, k = 0; idx < nsp; idx++, k += 4) {
    MInst m;
    m.imm = 0xE4;  // places 0 to 3
    m.op = OP_SAFEPOINT;
    m.flags = MF_SIDE;
    m.sym = (u32)i->imm;
    u32 cnt = k < n ? std::min(4u, n - k) : 0u;
    m.nu = (u8)cnt;
    for (u32 j = 0; j < cnt; j++)
      m.r[j] = regs[k + j];
    cb->insts[insertAt + idx] = m;
  }
}

void ISel::dbg(Inst* i) {
  mf.hasDbg = true;
  MInst m;
  m.op = OP_DBG;
  m.flags = MF_DBG;
  m.sym = (u32)i->imm;
  m.aux = i->args.n << 8;
  // a condition folded into its branch, a load or operation folded into
  // memory operands have no register, a value of more than two words (64
  // bits on 16-bit targets) no location yet: unavailable
  if (i->args.n > DBG_PIECES) {
    m.aux = 0;
    put(m);
    return;
  }
  for (Inst* a : i->args)
    if (folded[a->id] == F_COND || folded[a->id] >= F_MEM) {
      m.aux = 0;
      put(m);
      return;
    }
  u32 bits = i->args.n == 1 ? i->size * 8 : 0;
  bool param = i->bb == f.blocks[0] && f.dbgVars[m.sym].param;
  for (u32 k = 0; k < i->args.n; k++) {
    Inst* a = i->args[k];
    u32 kind = DK_REG;
    // an extension without users of its own: the narrow value
    while (!hasRealUser(a) && keepsBits(a, bits))
      a = a->args[0];
    Inst* arg = a;
    while (keepsBits(arg, bits))
      arg = arg->args[0];
    param &= arg->op == ::Op::Arg;
    // the bits above are any; a constant of 128 bits, of which imm has the half
    if ((a->lowBits && a->lowBits < bits) || (a->op == Op::Const && a->ty == IT_F128)) {
      m.aux = 0;
      break;
    }
    i64 val = 0;
    if (a->op == Op::Const) {
      kind = isFloatTy(a->ty) ? DK_FCONST : DK_CONST;
      val = a->imm;
    } else if (a->op == Op::Slot) {
      kind = DK_SLOTADDR;
      val = a->imm;
    } else if (a->op == Op::Global) {
      kind = DK_GLOBAL;
      val = a->imm;
    } else if (a->op == Op::Func) {
      kind = DK_FUNC;
      val = a->imm;
    } else {
      m.r[k] = PENDING | a->id;  // resolved after selection: no vreg numbering of its own
      hasDbgPending = true;
    }
    setDbgKind(m, k, kind);
    if (k == 0)
      m.imm = val;
    else
      m.coff = (i32)val;
  }
  if (param)
    m.aux |= DBG_ARG;
  put(m);
}

static bool usesAddrOf(Inst* u, Inst* p, Block* b, u32 depth = 0) {
  for (Inst* a : u->args) {
    if (a == p)
      return true;
    if (depth < 4 && a->bb == b &&
        (a->op == Op::Load || a->op == Op::LoadTrap || a->op == Op::VLoad || a->op == Op::Add || a->op == Op::Shl ||
         a->op == Op::Eq || a->op == Op::LtS || a->op == Op::LtU)) {
      u32 nu = 0;
      for (Inst* x : a->users)
        if (!x->dead && x->op != Op::DbgValue)
          nu++;
      if (nu == 1 && usesAddrOf(a, p, b, depth + 1))
        return true;
    }
  }
  return false;
}

// Sink loop IV steps next = Add(phi, inv) past the last use of phi (including
// through folded loads/addresses) in the same block, stopping before any user
// of next or the branch's flag-setting op, so phi dies before next is defined.
static void sinkLatchSteps(Block* b) {
  u32 n = b->insts.n;
  if (n < 3)
    return;
  Inst* t = b->term();
  Inst* brCond = t && t->op == Op::CondBr && t->args[0]->bb == b ? t->args[0] : nullptr;
  Inst* brFlag = nullptr;
  if (brCond && (brCond->op == Op::Eq || brCond->op == Op::Ne) && brCond->args.n == 2) {
    Inst* z = brCond->args[1]->op == Op::Const && !brCond->args[1]->imm   ? brCond->args[0]
              : brCond->args[0]->op == Op::Const && !brCond->args[0]->imm ? brCond->args[1]
                                                                          : nullptr;
    if (z && z->bb == b && (z->op == Op::Add || z->op == Op::Sub || z->op == Op::And))
      brFlag = z;
  }
  for (u32 k = n - 1; k-- > 0;) {
    Inst* s = b->insts[k];
    if (s->dead || s->op != Op::Add || s->ty != IT_W || s->args.n != 2)
      continue;
    Inst* p = s->args[0]->op == Op::Phi ? s->args[0] : s->args[1]->op == Op::Phi ? s->args[1]
                                                                                 : nullptr;
    if (!p || p->dead)
      continue;
    bool feeds = false;
    for (Inst* a : p->args)
      if (a == s) {
        feeds = true;
        break;
      }
    if (!feeds)
      continue;
    u32 lastP = 0;
    for (u32 j = k + 1; j < n - 1; j++) {
      Inst* u = b->insts[j];
      if (u->dead || u->op == Op::Phi || u->op == Op::DbgValue)
        continue;
      if (u == brCond || u == brFlag)
        break;
      bool uses = false;
      for (Inst* a : u->args)
        if (a == s) {
          uses = true;
          break;
        }
      if (uses)
        break;
      if (usesAddrOf(u, p, b))
        lastP = j;
    }
    if (lastP <= k)
      continue;
    // not between a sum and the AddC or SubC that takes its carry (flags);
    // skip debug markers and dead instructions so -g sees the same pair
    u32 nx = lastP + 1;
    while (nx < n - 1 && (b->insts[nx]->dead || b->insts[nx]->op == Op::DbgValue))
      nx++;
    if (nx < n - 1) {
      Inst* c = b->insts[nx];
      if ((c->op == Op::AddC || c->op == Op::SubC) && c->args.n > 2 && c->args[2] == b->insts[lastP]) {
        if (c->args[0] == s || c->args[1] == s)
          continue;
        lastP = nx;
      }
    }
    for (u32 j = k; j < lastP; j++)
      b->insts[j] = b->insts[j + 1];
    b->insts[lastP] = s;
  }
}

void ISel::run() {
  mf.name = f.name;
  mf.index = f.index;
  mf.nparams = f.nparams;
  mf.line = f.loc.line;
  mf.file = f.loc.file;
  mf.hasAlloca = f.hasAlloca;
  mf.hasEh = f.hasEh;
  mf.hasTraps = f.hasTraps;
  mf.jitCC = (f.abi.cc ? f.abi.cc : M.cc) == CC_JIT;
  mf.returnsTwice = f.returnsTwice;
  mf.keepPlaces = M.keepPlaces;
  if (mf.hasAlloca)
    for (Block* b : f.blocks)
      for (Inst* i : b->insts) {
        if (i->dead)
          continue;
        u32 st = 0;
        if (i->op == Op::Call || i->op == Op::CallInd) {
          st = callSig(i).argStack;
        } else if (i->op == Op::Syscall && (i->ptr || (tgt && tgt->pe))) {
          CallSig g;
          importSig(i, g);
          st = tgt && tgt->pe && tgt->is64 && g.argStack < 32 ? 32 : g.argStack;
        } else if (i->op == Op::MemCopy || i->op == Op::MemSet) {
          Vec<AbiArg> ps;
          for (u32 k = 0; k < 3; k++) {
            AbiArg& p = ps.add();
            p.ty = IT_W;
            p.size = M.wordBits / 8;
          }
          AbiArg r;
          r.ty = IT_W;
          r.size = M.wordBits / 8;
          AbiSig s;
          abiSignature(M, ps, r, s);
          st = s.argStack;
        }
        if (st > mf.outArgs)
          mf.outArgs = st;
      }
  // jump tables follow the code
  tables.resize(f.blocks.n);
  u32 nb = f.blocks.n;
  for (Block* b : f.blocks)
    if (b->term() && b->term()->op == Op::JumpTable)
      tables[b->id] = nb++;
  mf.blocks.resize(nb);
  for (Slot& s : f.slots)
    mf.slots.push(MSlot{s.size, s.align, 0});
  if (f.variadic)
    for (Block* b : f.blocks)
      for (Inst* i : b->insts)
        if (!i->dead && isVaArea(i->op))
          va = vaDesc(M.cc, M.macho);
  if (va) {
    frameEscapes = true;
    if (va->slot)
      cachedSlot(vaSlot, va->slot, 16);
    else
      vaRegs([&](const ArgLoc& l, u8) {
        if (l.off < 0 && mf.argHome < (u32)-l.off)
          mf.argHome = (u32)alignUp(-l.off, 16);
      });
  }
  bool doFma = M.level && (M.features & (FT_FMA | FT_FMAF | FT_MADD));
  bool doNot = M.level && notForms();
  bool doBit = M.level && hasBit();
  bool doMem = M.level && hasMemOps();
  bool doUpd = M.level && (M.addr.post | M.addr.pre);
  bool doIns = M.level && hasInsert();
  bool doFu = hasFoldsUse();
  // A value's known zero bits (zeroAbove) are its register's: the instructions
  // of its users take them as zero, also where they read fewer bits. Never use
  // both zeroAbove and lowBits on the same value: when lowBits <= zeroAbove
  // (e.g. u32 Add with zeroAbove=33, lowBits=32, or zeroAbove=32, lowBits=32),
  // users only read lowBits so drop zeroAbove to keep narrow 32-bit forms;
  // otherwise drop lowBits.
  for (Block* b : f.blocks)
    for (Inst* i : b->insts) {
      readsRA |= !i->dead && i->op == Op::RetAddr;
      if (i->zeroAbove && i->lowBits) {
        if (i->lowBits <= i->zeroAbove)
          i->zeroAbove = 0;
        else
          i->lowBits = 0;
      }
    }
  vr.resize(f.nextId);
  folded.resize(f.nextId);
  bool doAt = hasMemOps() || doUpd;
  if (doAt)
    at.resize(f.nextId);
  if (doUpd)
    updStep.resize(f.nextId);
  if (doIns)
    insAt.resize(f.nextId);
  if (doBit)
    bitIdx.resize(f.nextId);
  if (foldsData) {
    gMark.assign(M.globals.n, 0);
    gCost.resize(M.globals.n);
    gReg.resize(M.globals.n);
  }
  if (f.slots.n)
    for (Block* b : f.blocks)
      for (Inst* i : b->insts)
        frameEscapes |= !i->dead && i->op == Op::Slot && addressEscapes(i, nullptr, &M);
  if (doFma)
    for (Block* b : f.blocks)
      fmaOperands(b);
  static thread_local Vec<u8> tailEnd;
  tailEnd.clear();
  bool anyTail = false;
  static thread_local Vec<u32> weightIdx;
  weightIdx.clear();
  if (f.blockWeights.n) {
    weightIdx.assign(f.blocks.n, ~0u);
    for (u32 k = 0; k < f.blockWeights.n; k++) {
      Block* wb = f.blockWeights[k].b;
      if (wb->id < f.blocks.n && f.blocks[wb->id] == wb)
        weightIdx[wb->id] = k;
    }
  }
  // The blocks are selected in reverse postorder, each after those that
  // dominate it: what a block reads has been selected, with the form (a
  // register, a fold into its user) its own block gave it. Their code stays
  // in the order of the list.
  static thread_local Vec<Block*> order;
  order.clear();
  if (f.blocks.n) {
    static thread_local Vec<u8> seen;
    seen.assign(f.blocks.n, 0);
    static thread_local Vec<Pair<Block*, u32>> stack;
    stack.clear();
    stack.push(Pair<Block*, u32>{f.blocks[0], 0u});
    seen[f.blocks[0]->id] = 1;
    while (stack.n) {
      Block* b = stack.back().first;
      u32 k = stack.back().second++;
      if (k < b->succs.n) {
        Block* s = b->succs[k];
        if (!seen[s->id]) {
          seen[s->id] = 1;
          stack.push(Pair<Block*, u32>{s, 0u});
        }
      } else {
        order.push(b);
        stack.pop();
      }
    }
    for (u32 l = 0, r = order.n; l + 1 < r; l++, r--)
      std::swap(order[l], order[r - 1]);
    for (Block* b : f.blocks)
      if (!seen[b->id])
        order.push(b);
  }
  // where a block is among its phi successor's predecessors (its first place),
  // and among the successors of the block selected last
  static thread_local Vec<u32> succAt;
  succAt.assign(f.blocks.n, 0);
  predAt.assign(f.blocks.n, 0);
  for (Block* b : f.blocks)
    if (b->insts.n && b->insts[0]->op == Op::Phi)
      for (u32 k = b->preds.n; k-- > 0;)
        predAt[b->preds[k]->id] = k;
  initConstAnchors();
  blkVisited.assign(f.blocks.n, 0);
  for (Block* b : order) {
    blkVisited[b->id] = 1;
    cb = &mf.blocks[b->id];
    if (b->insts.n)
      cb->insts.reserve(b->insts.n * 2 + 4);
    flagsCond = nullptr;
    Inst* tail = b->ehPadIdx ? nullptr : sibling(b);
    if (tail) {
      if (!tailEnd.n)
        tailEnd.assign(f.blocks.n, 0);
      tailEnd[b->id] = 1;
      anyTail = true;
    }
    if (b->id == 0) {
      line = mf.line;
      file = mf.file;
      site = 0;
      entry();
      if (M.clearStale) {
        u32 n = cb->insts.n;
        selImm(VREG0, 0);
        if (cb->insts.n == n + 1)
          mf.zero = cb->insts.back();
        cb->insts.resize(n);
      }
      if (readsRA)
        selRetAddr(retAddr = newV());
    }
    if (M.level)
      sinkLatchSteps(b);
    prepare(b);
    for (Inst* i : b->insts)
      if (Inst* a = i->dead ? nullptr : tested(i))
        if (testsAnd(a, i))
          folded[a->id] = F_AND;
    Inst* t = b->term();
    if (t && t->op == Op::CondBr && foldable(t->args[0], b))
      folded[t->args[0]->id] = 1;
    for (Inst* i : b->insts) {
      if (!i->dead && i->op == Op::Select && foldable(i->args[0], b))
        folded[i->args[0]->id] = 1;
      if (doFu && !i->dead && i->op != Op::Select && i->op != Op::CondBr && !condUser(i))
        for (Inst* c : i->args)
          if (foldsUse(c, i) && foldable(c, b)) {
            folded[c->id] = 1;
            break;
          }
    }
    if (doNot)
      notOperands(b);
    if (doBit)
      singleBits(b);
    if (doAt)
      for (u32 k = 0; k < b->insts.n; k++)
        at[b->insts[k]->id] = k;
    if (doMem)
      memOperands(b);
    if (doUpd)
      updates(b);
    if (doIns)
      insertions(b);
    foldMore(b);
    absBlock = M.level ? b->id : ~0u;
    for (u32 k = 0; k < b->insts.n; k++) {
      Inst* i = b->insts[k];
      if (!k || isCall(b->insts[k - 1])) {
        absN = 0;
        if (foldsData)
          dataStretch(b, k);
      }
      line = i->loc.line;
      file = i->loc.file;
      site = i->loc.site;
      if (i == t && b->succs.n)
        phiCopies(b);
      if (i->op == Op::Phi)
        continue;
      if (i->op == Op::DbgValue) {
        dbg(i);
        continue;
      }
      if (i->op == Op::Safepoint) {
        safepoint(i);
        continue;
      }
      if (i->op == Op::Asm) {
        selectAsm(i);
        continue;
      }
      if (isVaArea(i->op)) {
        selVaArea(i);
        continue;
      }
      if (i->op == Op::RetAddr) {
        selMov(v(i), retAddr, IT_W);
        continue;
      }
      if (i->op == Op::CallRes && i->args[0]->op == Op::Asm)
        continue;
      if (i == tail) {
        tailCall(i);
        break;
      }
      if (folded[i->id] >= F_EXT32 && folded[i->id] != F_TAGM)
        continue;  // computed by its operand's 32-bit form, or its user
      // a condition in a register, no compare folded into its user
      if ((i->op == Op::CondBr || i->op == Op::Select) && folded[i->args[0]->id] == F_EXT32)
        folded[i->args[0]->id] = 0;
      // i defines the extension's vreg; if a 32-bit form is missing, the
      // extension still runs on that vreg
      if (Inst* x = fuse32(i)) {
        if (!vr[i->id])
          vr[i->id] = x->bb == i->bb ? v(x) : newV();
        u32 from = cb->insts.n;
        select(i);
        if (tryW32(vr[i->id], from, false, false)) {
          u32 r = vr[i->id];
          if (!vr[x->id])
            vr[x->id] = r;
          if (vr[x->id] == r)
            folded[x->id] = F_EXT32;
          for (Inst* u : i->users)
            if (u != x && !u->dead && u->op == ext32() && u->imm == 32 &&
                (u->bb == i->bb || !blkVisited[u->bb->id]) && !folded[u->id] && !vr[u->id]) {
              vr[u->id] = r;
              folded[u->id] = F_EXT32;
            }
          if (ext32() == Op::ZExt && i->signBits && (!i->zeroAbove || i->zeroAbove > 31))
            i->signBits = 0;
        }
        continue;
      }
      u32 from = cb->insts.n;
      select(i);
      if (updStep.n && updStep[i->id])
        fatal("internal: an update form not taken");
      // 32-bit forms compute the low half from the operands' low halves
      // and clear the upper one: exact where only the low half is read,
      // or where the value fits in it (not Abs: the sign is its operand's top bit)
      bool fits = i->zeroAbove && i->zeroAbove <= 32;
      if (short32() && folded[i->id] != F_TAGM && i->ty == IT_W && i->op != ::Op::Abs && ((i->lowBits && i->lowBits <= 32) || fits))
        narrow32(i, from, fits);
      if (i->vol)
        for (u32 mi = from; mi < cb->insts.n; mi++)
          if (MInst& m = cb->insts[mi]; !tgt->remat(m))
            m.flags |= isCall(i) ? MF_TERM : MF_VOL;
    }
    absBlock = ~0u;
    // a sibling call ends the function
    if (!tail) {
      bool hasW = weightIdx.n && weightIdx[b->id] != ~0u && f.blockWeights[weightIdx[b->id]].len == b->succs.n;
      u32 wOff = hasW ? f.blockWeights[weightIdx[b->id]].off : 0;
      for (u32 k = 0; k < b->succs.n; k++) {
        u32 sid = b->succs[k]->id, j = succAt[sid];
        if (j < cb->succs.n && cb->succs[j] == sid) {
          if (hasW)
            cb->weight[j] += f.edgeWeights[wOff + k];
          continue;
        }
        succAt[sid] = cb->succs.n;
        cb->succs.push(sid);
        if (hasW)
          cb->weight.push(f.edgeWeights[wOff + k]);
      }
    }
    cb->rem = b->rem;
    cb->isEhPad = b->isEhPad;
    cb->isDeopt = b->isDeopt;
    Block* ep = f.padOf(b);
    cb->ehPad = ep ? (i32)ep->id : -1;
    cb->ehAction = b->ehAction;
    if (ep) {
      u32 sid = ep->id;
      u32 j = 0;
      for (; j < cb->succs.n && cb->succs[j] != sid; j++)
        ;
      if (j == cb->succs.n) {
        cb->succs.push(sid);
        if (cb->weight.n)
          cb->weight.push(0.0);
      }
    }
    if (f.hasTraps)
      for (Inst* ti : b->insts)
        if (!ti->dead && (ti->op == Op::LoadTrap || ti->op == Op::StoreTrap) && ti->tgt[0]) {
          u32 sid = ti->tgt[0]->id;
          mf.blocks[sid].isEhPad = true;
          u32 j = 0;
          for (; j < cb->succs.n && cb->succs[j] != sid; j++)
            ;
          if (j == cb->succs.n) {
            cb->succs.push(sid);
            if (cb->weight.n)
              cb->weight.push(0.0);
          }
        }
  }
  // a return block that only sibling calls reached is left empty
  if (anyTail)
    for (Block* r : f.blocks) {
      bool gone = r->preds.n > 0;
      for (Block* p : r->preds)
        gone &= tailEnd[p->id] != 0;
      if (gone) {
        mf.blocks[r->id].insts.clear();
        mf.blocks[r->id].succs.clear();
        mf.blocks[r->id].weight.clear();
      }
    }
  // a value that never got a vreg is unavailable
  if (hasDbgPending)
    for (MBlock& mb : mf.blocks)
      for (MInst& m : mb.insts) {
        if (!(m.flags & MF_DBG))
          continue;
        for (u32 k = 0; k < dbgPieces(m); k++)
          if (dbgKind(m, k) == DK_REG && (m.r[k] & PENDING)) {
            m.r[k] = vr[m.r[k] & ~PENDING];
            if (!m.r[k])
              setDbgKind(m, k, DK_NONE);
          }
      }
}

u32 ISel::selSlot(u32 slot) {
  u32 t = newV(addrCls);
  putFrame(slotOp, t, spReg, slot);
  return t;
}

void ISel::selLa(u32 d, Inst* i) {
  u16 op = i->op == Op::Func ? lafOp : M.globals[(u32)i->imm].tls ? tlsOp
                                                                  : laOp;
  putSym(op, d, (u32)i->imm).imm = machoGot(i);
}

u32 ISel::selSym(Inst* i) {
  if (u32 s = dataReg(i))
    return s;
  u32 t = newV(addrCls);
  selLa(t, i);
  dataDef(i, t);
  return t;
}

RIVR_NOINLINE u32 ISel::regNow(Inst* i) {
  switch (i->op) {
  case Op::Const:
    if (isFloatTy(i->ty)) {
      if (u32 r = fconstReg(i); r != ~0u)
        return r;
      u32 d = newV(cls(i));
      selFConst(d, i);
      return d;
    }
    if (zeroReg != ~0u && !(M.wordBits == 32 ? (u32)i->imm : (u64)i->imm))
      return zeroReg;
    {
      u32* shared = absRegOf(i);
      if (shared && *shared)
        return *shared;
      u32 t = newV();
      selImm(t, i->imm);
      if (shared)
        *shared = t;
      return t;
    }
  case Op::Slot: return selSlot((u32)i->imm);
  case Op::Global:
  case Op::Func: return selSym(i);
  default: return vNow(i);
  }
}

void ISel::copyTo(u32 dst, Inst* a) {
  if (isC(a) && isFloatTy(a->ty))
    if (u32 r = fconstReg(a); r != ~0u)
      selMov(dst, r, a->ty);
    else
      selFConst(dst, a);
  else if (isC(a))
    selImm(dst, a->imm);
  else
    selMov(dst, reg(a), a->ty);
}

bool ISel::placeAddr(const Addr& r, MInst& m, u32 bi, u32 size, u32 dataBase, bool allowData) {
  m.imm = r.disp;
  if (r.slot >= 0) {
    m.r[bi] = spReg;
    m.flags |= MF_FRAME;
    m.sym = (u32)r.slot;
    return false;
  }
  if (allowData && !r.index && r.base->op == Op::Global && dataFolded(r.base, r.disp, size)) {
    m.r[bi] = dataBase;
    m.flags |= MF_DATA;
    m.sym = (u32)r.base->imm;
    return true;
  }
  m.r[bi] = reg(r.base);
  if (!r.index)
    return false;
  u32 x = m.nd + m.nu++;
  m.r[x] = reg(r.index);
  m.base = (u8)bi;
  m.index = (u8)x;
  m.shift = (u8)r.shift;
  return false;
}

void ISel::stdJumpTable(Inst* i, const JumpTableOps& jt) {
  u32 t = newV(), e = newV(), tb = table(i->bb);
  bool abs = jt.flags & JT_ABS;
  for (u32 k = 0; abs && k < mf.blocks[tb].insts.n; k++)
    mf.blocks[tb].insts[k].imm = 1;
  MInst& l = putSym(jt.lab, t, tb);
  if (jt.flags & JT_LAB_TEMP)
    l.r[l.nd++] = newV();
  if (jt.labBase)
    l.r[l.nd + l.nu++] = jt.labBase;
  u32 idx = 0;
  if (jt.shl) {
    idx = newV();
    if (jt.flags & JT_2ADDR_SHL) {
      copyTo(idx, i->args[0]);
      put2i(jt.shl, idx, 2);
    } else
      putI(jt.shl, idx, reg(i->args[0]), 2);
  } else
    idx = reg(i->args[0]);
  if (jt.flags & JT_RAW_IDX) {
    putR(jt.ld, e, t, idx);
  } else if (jt.flags & JT_IDX) {
    MInst& ld = putR(jt.ld, e, t, idx);
    ld.base = 1;
    ld.index = 2;
    if (!jt.shl)
      ld.shift = 2;
  } else {
    u32 p = newV();
    if (jt.sh2add) {
      MInst& sa = (jt.flags & JT_SH2_BASE) ? putR(jt.sh2add, p, t, idx) : putR(jt.sh2add, p, idx, t);
      sa.imm = jt.sh2imm;
    } else
      putR(jt.add, p, t, idx);
    putI(jt.ld, e, p, 0);
  }
  if (jt.sext && !abs)
    putI(jt.sext, e, e, jt.sextImm);
  u32 q = e;
  if (!abs && (jt.flags & JT_2ADDR_ADD))
    put2(jt.add, e, t);
  else if (!abs) {
    q = newV();
    putR(jt.add, q, t, e);
  }
  MInst& j = putP(jt.jr);
  j.nu = 1;
  j.r[0] = q;
}

u16 ISel::abiStackOp(const ArgLoc&, u8 ty, bool load) {
  if (ty == IT_F32 || ty == IT_F16)
    return load ? stLdF32 : stStF32;
  if (isFloatTy(ty))
    return load ? stLdF64 : stStF64;
  return load ? stLdW : stStW;
}

void ISel::abiStoreArg(const ArgLoc& l, u32 val, u8 ty, bool inarg) {
  MInst& s = putS(abiStackOp(l, ty, false), inarg && inargReg ? inargReg : spReg, val, (inarg ? inargOff : 0) + l.off);
  if (inarg)
    s.flags = MF_INARG;
}

void ISel::stdArg(Inst* i) {
  const ArgLoc& l = paramLoc(i);
  if (!l.stack) {
    selMov(v(i), abiArgReg(l), i->ty);
    return;
  }
  MInst& m = putI(abiStackOp(l, i->ty, true), v(i), spReg, inargOff + l.off);
  m.flags = MF_INARG;
}

u32 ISel::abiMoveArgs(Inst* i, u32 first, const Vec<u32>& av, const Vec<ArgLoc>& al, bool tail) {
  u32 aux = 0;
  if (abiSortArgs()) {
    Vec<u32> regs;
    for (u32 k = 0; k < av.n; k++)
      if (!al[k].stack)
        regs.push(k);
    msort(regs, [&](u32 x, u32 y) { return abiArgOrder(al[x]) < abiArgOrder(al[y]); });
    for (u32 k : regs) {
      abiMoveArg(al[k], av[k], i->args[k + first]->ty, tail);
      aux |= abiArgBit(al[k]);
    }
  } else {
    for (u32 k = 0; k < av.n; k++)
      if (!al[k].stack) {
        abiMoveArg(al[k], av[k], i->args[k + first]->ty, tail);
        aux |= abiArgBit(al[k]);
      }
  }
  return aux;
}

void ISel::select(Inst* i) {
  if (!isFloatOp(i->op) || isVecTy(i->ty))
    inst(i);
  else if (!folded[i->id])
    fop(i);
}

bool ISel::logicNot(u16 op, Inst* d, Inst* a, Inst* b) {
  if (b->op != Op::Not)
    std::swap(a, b);
  if (b->op != Op::Not)
    return false;
  u32 ra = reg(a), rn = reg(b->args[0]);
  putR(op, v(d), ra, rn);
  return true;
}

void ISel::floatArith(Inst* i, const u16 (&ops)[4], i64 imm) {
  u32 a = reg(i->args[0]), b = reg(i->args[1]);
  putRI(ops[(u32)i->op - (u32)Op::FAdd], v(i), a, b, imm);
}

u16 MemOps::load(const Inst* i) const {
  u32 k = log2u(i->size);
  return isFloatTy(i->ty) ? fld[k - 1] : ld[i->sign][k];
}
u16 MemOps::store(const Inst* i) const {
  u32 k = log2u(i->size);
  return isFloatTy(i->args[1]->ty) ? fst[k - 1] : st[k];
}
void ISel::stdLoad(Inst* i) {
  MInst m = mI(memOps.load(i), v(i), 0, 0);
  access(m, i, 1, isFloatTy(i->ty));
  put(m);
}
void ISel::stdStore(Inst* i) {
  MInst m = mS(memOps.store(i), 0, 0, 0);
  m.r[1] = reg(i->args[1]);
  access(m, i, 0, isFloatTy(i->args[1]->ty));
  put(m);
}

void ISel::stdAtomic(Inst* i, const AtomicRegs& r) {
  bool isRmw = i->op == ::Op::AtomicRmw;
  if (isFence(i)) {
    MInst& m = putP(r.rmw);
    m.imm = AO_FENCE;
    m.aux = fenceKind(i);
    return;
  }
  u32 ptr = reg(i->args[0]), x = isRmw ? reg(i->args[1]) : casExpected(i), des = isRmw ? 0 : reg(i->args[2]);
  selMov(r.ptr, ptr, IT_W);
  selMov(isRmw ? r.val : r.exp, x, IT_W);
  if (!isRmw)
    selMov(r.des, des, IT_W);
  MInst& m = putP(isRmw ? r.rmw : r.cas);
  m.aux = i->size;
  if (isRmw)
    m.imm = i->imm;
  selMov(v(i), r.ret, IT_W);
}

void ISel::stdSyscall(Inst* i, u16 op, u16 mvOp, u32 nrReg, u32 retReg, const u32* sysRegs, u32 nRegs, u32 lastReg) {
  Vec<u32> av;
  for (Inst* a : i->args)
    av.push(abiReg(a));
  if (av.n > nRegs + 1)
    fatal("system call with more than %u arguments", nRegs);
  u32 lastIdx = ~0u;
  for (u32 k = 1; k < av.n; k++) {
    u32 r = sysRegs ? sysRegs[k - 1] : retReg + k - 1;
    if (r == lastReg) {
      lastIdx = k;
      continue;
    }
    putI(mvOp, r, av[k]);
  }
  putI(mvOp, nrReg, av[0]);
  if (lastIdx != ~0u)
    putI(mvOp, lastReg, av[lastIdx]);
  MInst& c = putP(op);
  c.aux = av.n - 1;
  if (hasRealUser(i))
    putI(mvOp, v(i), retReg);
}

static bool poolMatches(const IRModule& M, const Target::PoolEnt& e) {
  if (e.idx >= M.globals.n)
    return false;
  const Global& g = M.globals[e.idx];
  if (g.sect != Global::RODATA || g.align != e.size || g.data.n != e.size || g.undef || g.exported || g.refs.n)
    return false;
  for (u32 k = 0; k < e.size; k++)
    if (g.data[k] != (u8)(e.bits >> (8 * (M.bigEndian ? e.size - 1 - k : k))))
      return false;
  return true;
}

u32 Target::poolEntry(IRModule& M, u64 bits, u32 size) {
  if (poolMod != &M || (pool.n && !poolMatches(M, pool.back()))) {
    pool.clear();
    poolMod = &M;
  }
  for (const PoolEnt& p : pool)
    if (p.bits == bits && p.size == size && poolMatches(M, p))
      return p.idx;
  Global& g = M.globals.add();
  char nm[32];
  snprintf(nm, sizeof nm, ".Lfp%u", M.globals.n - 1);
  g.name = strtab.intern(nm);
  g.align = size;
  for (u32 k = 0; k < size; k++)
    g.data.push((u8)(bits >> (8 * (M.bigEndian ? size - 1 - k : k))));
  pool.push(PoolEnt{bits, M.globals.n - 1, size});
  return M.globals.n - 1;
}
