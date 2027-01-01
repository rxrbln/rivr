// rivr - binary SSA IR serialization and loading (.rvir)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "comp/ir_io.h"
#include "comp/compile.h"
#include "comp/diag.h"
#include "codegen/target.h"
#include <cstdio>

namespace {

constexpr u8 RVIR_MAGIC[4] = {'R', 'V', 'I', 'R'};
constexpr u32 RVIR_VERSION = 20;

enum InstFlag : u8 {
  IF_SIGN = 1u << 0,
  IF_VOL = 1u << 1,
  IF_PTR = 1u << 2,
  IF_AUX = 1u << 3,
  IF_IMM = 1u << 4,
  IF_LOC = 1u << 5,
  IF_TC = 1u << 6,
  IF_SIZE = 1u << 7,
};
constexpr u8 TY_NO_OVF = 1u << 7;  // with the type: Inst::noOvf

struct Codec {
  bool write;
  Vec<u8> buf;
  Vec<u32> symMap;
  const char* path = nullptr;
  const u8* p = nullptr;
  u32 pos = 0, len = 0;
  Vec<Sym> syms;
  Vec<u32> blkIdx, instIdx, argIds, argCounts;
  Vec<Inst*> allInsts;

  explicit Codec(bool w) : write(w) {}

  [[noreturn]] RIVR_NOINLINE void bad(const char* why = "corrupt or truncated") {
    fatal("invalid IR file '%s': %s", path, why);
  }
  RIVR_NOINLINE void chk(bool ok) {
    if (!ok)
      bad();
  }
  RIVR_NOINLINE u8 u8b(u8 v = 0) {
    if (write) {
      buf.push(v);
      return v;
    }
    if (pos >= len)
      bad();
    return p[pos++];
  }
  RIVR_NOINLINE bool flag(bool v = false) { return u8b(v ? 1 : 0) != 0; }
  RIVR_NOINLINE void bytes(void* ptr, u32 n) {
    if (write) {
      if (!n)
        return;
      u32 o = buf.n;
      buf.resize(o + n);
      memcpy(buf.p + o, ptr, n);
      return;
    }
    if (n > len - pos)
      bad();
    if (n)
      memcpy(ptr, p + pos, n);
    pos += n;
  }
  RIVR_NOINLINE u64 uvar(u64 v = 0) {
    if (write) {
      do {
        u8 b = (u8)(v & 0x7f);
        v >>= 7;
        if (v)
          b |= 0x80;
        buf.push(b);
      } while (v);
      return 0;
    }
    u64 r = 0;
    u32 sh = 0;
    for (;;) {
      u8 b = u8b();
      r |= (u64)(b & 0x7f) << sh;
      if (!(b & 0x80))
        return r;
      sh += 7;
      if (sh >= 64)
        bad("varint overflow");
    }
  }
  RIVR_NOINLINE u32 u32v(u32 v = 0) {
    u64 t = uvar(v);
    if (!write && t > 0xffffffffu)
      bad("u32 overflow");
    return write ? v : (u32)t;
  }
  RIVR_NOINLINE u32 cnt(u32 n, u32 minBytes = 1) {
    n = u32v(n);
    if (!write && (u64)n * minBytes > (u64)(len - pos))
      bad();
    return n;
  }
  RIVR_NOINLINE i64 svar(i64 v = 0) {
    if (write) {
      uvar(((u64)v << 1) ^ (u64)(v >> 63));
      return v;
    }
    u64 t = uvar();
    return (i64)((t >> 1) ^ -(i64)(t & 1));
  }
  RIVR_NOINLINE i32 i32v(i32 v = 0) {
    i64 t = svar(v);
    if (!write && (t < INT32_MIN || t > INT32_MAX))
      bad("i32 overflow");
    return write ? v : (i32)t;
  }
  RIVR_NOINLINE std::string_view str(std::string_view s = {}) {
    if (write) {
      u32v((u32)s.size());
      bytes(const_cast<char*>(s.data()), (u32)s.size());
      return s;
    }
    u32 n = cnt(0);
    std::string_view r((const char*)(p + pos), n);
    pos += n;
    return r;
  }
  RIVR_NOINLINE Sym sym(Sym s = 0) {
    if (write) {
      u32 id = 0;
      if (s) {
        if (symMap.n <= s)
          symMap.resize(s + 1);
        if (!symMap[s]) {
          syms.push(s);
          symMap[s] = syms.n;
        }
        id = symMap[s];
      }
      u32v(id);
      return s;
    }
    u32 id = u32v();
    chk(id <= syms.n);
    return id ? syms[id - 1] : 0;
  }
  RIVR_NOINLINE void loc(Loc& l) {
    u32 f = u32v(l.file);
    l.line = u32v(l.line);
    l.col = u32v(l.col);
    u32 s = u32v(l.site);
    if (!write) {
      chk(f == (u16)~0u || f < srcFiles.n);
      chk(s <= 0xffffu);
      l.file = (u16)f;
      l.site = (u16)s;
    }
  }
  RIVR_NOINLINE void byteVec(Vec<u8>& v, bool checkTy = false) {
    u32 n = cnt(v.n);
    if (!write)
      v.resize(n);
    bytes(v.p, n);
    if (!write && checkTy)
      for (u8 t : v)
        chk(t <= IT_VF16);
  }
  RIVR_NOINLINE void u32Vec(Vec<u32>& v) {
    u32 n = cnt(v.n);
    if (!write)
      v.resize(n);
    for (u32 k = 0; k < n; k++)
      v[k] = u32v(v[k]);
  }
  RIVR_NOINLINE void argLocs(Vec<ArgLoc>& v) {
    u32 n = cnt(v.n, 2);
    if (!write)
      v.resize(n);
    for (u32 k = 0; k < n; k++) {
      ArgLoc& a = v[k];
      u8 fl = u8b((a.stack ? 1 : 0) | (a.fp ? 2 : 0) | (a.single ? 4 : 0) | (a.ptr ? 8 : 0) | (a.byte ? 16 : 0) | (a.high ? 32 : 0) | (a.vec ? 64 : 0));
      a.stack = (fl & 1) != 0;
      a.fp = (fl & 2) != 0;
      a.single = (fl & 4) != 0;
      a.ptr = (fl & 8) != 0;
      a.byte = (fl & 16) != 0;
      a.high = (fl & 32) != 0;
      if (fl & 64)
        a.vec = u8b(a.vec);
      if (a.stack)
        a.off = i32v(a.off);
      else {
        u32 r = u32v(a.reg);
        if (!write) {
          chk(r < 32);
          a.reg = (u16)r;
        }
      }
    }
  }
  RIVR_NOINLINE void sig(CallSig& s) {
    s.argStack = u32v(s.argStack);
    s.named = u32v(s.named);
    s.pop = u32v(s.pop);
    s.ngr = u8b(s.ngr);
    s.nfr = u8b(s.nfr);
    s.variadic = u8b(s.variadic ? 1 : 0) != 0;
    argLocs(s.locs);
    argLocs(s.rets);
    u32Vec(s.locFirst);
    byteVec(s.retTy, true);
    byteVec(s.argBits);
    s.retBits = u8b(s.retBits);
    if (!write)
      for (u32 x : s.locFirst)
        chk(x <= s.locs.n);
  }
  RIVR_NOINLINE void edges(IRFunc* f, SmallVec<Block*, 2>& e, u32 nblks) {
    u32 n = cnt(e.n);
    for (u32 k = 0; k < n; k++) {
      u32 idx = u32v(write ? blkIdx[e[k]->id] : 0);
      if (!write) {
        chk(idx < nblks);
        e.push(f->blocks[idx]);
      }
    }
  }
};

struct Header {
  u8 wordBits = 0, ptrBits = 0, cc = 0, abiExt = 0;
  bool bigEndian = false, pe = false, regStack = false, softFloat = false, softDouble = false;
  bool ownHelpers = false, hasMain = false, debug = false, lib = false;
  bool emitEhFrame = false;
  u64 features = 0;
  u32 mainIdx = 0;
  i32 ehFrame = -1;
  i32 ehTable = -1;
  u32 ehPersonality = 0;
};

RIVR_NOINLINE void codecHeader(Codec& c, Header& h) {
  u8 magic[4] = {RVIR_MAGIC[0], RVIR_MAGIC[1], RVIR_MAGIC[2], RVIR_MAGIC[3]};
  c.bytes(magic, sizeof magic);
  if (!c.write && std::string_view((const char*)magic, sizeof magic) != "RVIR")
    c.bad("bad magic");
  u32 ver = c.u32v(RVIR_VERSION);
  if (!c.write && ver != RVIR_VERSION)
    c.bad("unsupported version");
  h.wordBits = c.u8b(h.wordBits);
  h.ptrBits = c.u8b(h.ptrBits);
  h.bigEndian = c.flag(h.bigEndian);
  h.cc = c.u8b(h.cc);
  h.abiExt = c.u8b(h.abiExt);
  h.pe = c.flag(h.pe);
  h.regStack = c.flag(h.regStack);
  h.softFloat = c.flag(h.softFloat);
  h.softDouble = c.flag(h.softDouble);
  h.ownHelpers = c.flag(h.ownHelpers);
  h.hasMain = c.flag(h.hasMain);
  h.debug = c.flag(h.debug);
  h.lib = c.flag(h.lib);
  h.emitEhFrame = c.flag(h.emitEhFrame);
  h.features = c.uvar(h.features);
  h.mainIdx = c.u32v(h.mainIdx);
  h.ehFrame = c.i32v(h.ehFrame);
  h.ehTable = c.i32v(h.ehTable);
  h.ehPersonality = c.u32v(h.ehPersonality);
}

RIVR_NOINLINE void opArgBounds(Op op, u32& lo, u32& hi) {
  switch (op) {
  case Op::Const:
  case Op::Arg:
  case Op::Slot:
  case Op::Global:
  case Op::Func:
  case Op::Br:
  case Op::CountBr:
  case Op::VLanes:
  case Op::Sp:
  case Op::Pc:
  case Op::Bsp:
  case Op::SlotEnd:
  case Op::Fp:
  case Op::RetAddr:
  case Op::EhPtr:
  case Op::EhSel:
  case Op::VaStack:
  case Op::VaSaved:
  case Op::StackSave: lo = hi = 0; return;
  case Op::Neg:
  case Op::Not:
  case Op::Bswap:
  case Op::Clz:
  case Op::Ctz:
  case Op::Popcnt:
  case Op::BitRev:
  case Op::ZBytes:
  case Op::Abs:
  case Op::SExt:
  case Op::ZExt:
  case Op::Load:
  case Op::CondBr:
  case Op::JumpTable:
  case Op::CountSet:
  case Op::FNeg:
  case Op::FToI:
  case Op::FConv:
  case Op::FSqrt:
  case Op::FAbs:
  case Op::FRound:
  case Op::FRint:
  case Op::Bitcast:
  case Op::Ext64:
  case Op::Trunc64:
  case Op::CallRes:
  case Op::VLen:
  case Op::VSplat:
  case Op::VAll:
  case Op::VFirst:
  case Op::VMask:
  case Op::VLoaded:
  case Op::VAlignCtl:
  case Op::VUnpack:
  case Op::VReverse:
  case Op::VSwap:
  case Op::Prefetch:
  case Op::VField:
  case Op::BuildError:
  case Op::Alloca:
  case Op::StackRestore: lo = hi = 1; return;
  case Op::IToF:
  case Op::VLoad:
    lo = 1;
    hi = 2;
    return;
  case Op::VMach:
  case Op::VMachMem:
    lo = 1;
    hi = 6;
    return;
  case Op::Add:
  case Op::Sub:
  case Op::Mul:
  case Op::DivS:
  case Op::DivU:
  case Op::RemS:
  case Op::RemU:
  case Op::And:
  case Op::Or:
  case Op::Xor:
  case Op::Shl:
  case Op::ShrL:
  case Op::ShrA:
  case Op::RotL:
  case Op::RotR:
  case Op::Crc32:
  case Op::Clmul:
  case Op::ClmulH:
  case Op::UAddSat:
  case Op::SMin:
  case Op::SMax:
  case Op::UMin:
  case Op::UMax:
  case Op::Eq:
  case Op::Ne:
  case Op::LtS:
  case Op::LeS:
  case Op::LtU:
  case Op::LeU:
  case Op::Store:
  case Op::FAdd:
  case Op::FSub:
  case Op::FMul:
  case Op::FDiv:
  case Op::FEq:
  case Op::FNe:
  case Op::FLt:
  case Op::FLe:
  case Op::FMin:
  case Op::FMax:
  case Op::MulHU:
  case Op::MulHS:
  case Op::MulHRS:
  case Op::VDot:
  case Op::VIota:
  case Op::VNarrow:
  case Op::VZip:
  case Op::UAvg:
  case Op::UAbd: lo = hi = 2; return;
  case Op::VPack:
    lo = 2;
    hi = 4;
    return;
  case Op::AtomicRmw:
    lo = 0;
    hi = 2;
    return;
  case Op::VExtract:
    lo = 1;
    hi = 2;
    return;
  case Op::VRed:
  case Op::VPerm:
  case Op::VDotB:
  case Op::VAccW:
    lo = 2;
    hi = 3;
    return;
  case Op::FMA:
  case Op::Select:
  case Op::VRealign:
  case Op::AddC:
  case Op::SubC:
  case Op::MemCopy:
  case Op::MemSet:
  case Op::AtomicCmpXchg: lo = hi = 3; return;
  case Op::LtC: lo = hi = 4; return;
  case Op::PatchJmp:
    lo = hi = 0;
    return;
  case Op::LoadTrap:
  case Op::VShuffle:
  case Op::VByteShiftL:
  case Op::VByteShiftR:
    lo = hi = 1;
    return;
  case Op::StoreTrap:
  case Op::VInsertLane:
    lo = hi = 2;
    return;
  case Op::Safepoint:
    lo = 0;
    hi = ~0u;
    return;
  case Op::CallInd:
  case Op::Switch:
    lo = 1;
    hi = ~0u;
    return;
  case Op::VStore:
    lo = 2;
    hi = ~0u;
    return;
  case Op::Phi:
  case Op::Call:
  case Op::Syscall:
  case Op::Ret:
  case Op::DbgValue:
  case Op::Asm:
  case Op::COUNT:
    lo = 0;
    hi = ~0u;
    return;
  }
}

RIVR_NOINLINE void codecFunc(Codec& c, IRModule& M, u32 fi, u32 nfuncs, u32 ndbgTypes, bool hasDbg,
                             bool keepDbg, const Vec<u8>* keep) {
  IRFunc* f = c.write ? M.funcs[fi] : M.A.make<IRFunc>();
  if (!c.write)
    M.funcs.push(f);
  f->name = c.sym(f->name);
  f->alias = c.sym(f->alias);
  f->section = c.sym(f->section);
  c.loc(f->loc);
  f->index = c.u32v(f->index);
  f->nparams = c.u32v(f->nparams);
  f->retTy = c.u8b(f->retTy);
  if (M.texts.n) {
    u32 t = c.u32v((u32)(f->text + 1));
    f->textOff = c.u32v(f->textOff);
    f->textSize = c.u32v(f->textSize);
    if (!c.write) {
      c.chk(t < 0x80000001u && t <= M.texts.n);
      f->text = (i32)t - 1;
      c.chk(f->text < 0 || (u64)f->textOff + f->textSize <= M.texts[(u32)f->text].n);
    }
  }
  u32 ffl = c.u32v((f->retVal ? 1u : 0) | (f->inlineHint ? 2u : 0) | (f->exported ? 4u : 0) |
                   (f->cConv ? 8u : 0) | (f->sret ? 16u : 0) | (f->hasAlloca ? 32u : 0) |
                   (f->variadic ? 64u : 0) | (f->isConst ? 128u : 0) | (f->isPure ? 256u : 0) |
                   (f->returnsTwice ? 512u : 0) | (f->weak ? 1024u : 0) | (f->noinline ? 2048u : 0) |
                   (f->undef ? 4096u : 0) | (f->softInline ? 8192u : 0) | (f->replaceable ? 16384u : 0) |
                   (f->nothrow ? 32768u : 0) | (f->hasEh ? 65536u : 0) | (f->cold ? 131072u : 0) |
                   (f->alwaysInline ? 262144u : 0));
  if (!c.write) {
    c.chk(f->index == fi && f->retTy <= IT_VF16);
    f->retVal = (ffl & 1) != 0;
    f->inlineHint = (ffl & 2) != 0;
    f->softInline = (ffl & 8192) != 0;
    f->exported = (ffl & 4) != 0;
    f->cConv = (ffl & 8) != 0;
    f->sret = (ffl & 16) != 0;
    f->hasAlloca = (ffl & 32) != 0;
    f->variadic = (ffl & 64) != 0;
    f->isConst = (ffl & 128) != 0;
    f->isPure = (ffl & 256) != 0;
    f->returnsTwice = (ffl & 512) != 0;
    f->weak = (ffl & 1024) != 0;
    f->noinline = (ffl & 2048) != 0;
    f->undef = (ffl & 4096) != 0;
    f->replaceable = (ffl & 16384) != 0;
    f->nothrow = (ffl & 32768) != 0;
    f->hasEh = (ffl & 65536) != 0;
    f->cold = (ffl & 131072) != 0;
    f->alwaysInline = (ffl & 262144) != 0;
  }
  f->dbgRet = c.i32v(f->dbgRet);
  if (!c.write && hasDbg)
    c.chk(f->dbgRet >= -1 && (f->dbgRet < 0 || (u32)f->dbgRet < ndbgTypes));
  c.byteVec(f->paramTy, true);
  c.byteVec(f->noCapture);
  if (!c.write) {
    c.chk(f->nparams <= f->paramTy.n);
    for (u8 nc : f->noCapture)
      c.chk(nc <= 2);
  }
  c.sig(f->abi);
  if (!c.write && f->abi.locFirst.n)
    c.chk(f->nparams <= f->abi.locFirst.n);
  u32 nsl = c.cnt(f->slots.n, 2);
  if (!c.write)
    f->slots.resize(nsl);
  for (u32 k = 0; k < nsl; k++) {
    f->slots[k].size = c.u32v(f->slots[k].size);
    f->slots[k].align = c.u32v(f->slots[k].align);
    if (!c.write)
      c.chk(f->slots[k].align && isPow2(f->slots[k].align) && f->slots[k].align <= MAX_ALIGN);
  }
  if (hasDbg) {
    u32 nv = c.cnt(f->dbgVars.n, 9);
    if (!c.write)
      f->dbgVars.resize(nv);
    for (u32 k = 0; k < nv; k++) {
      DbgVar& v = f->dbgVars[k];
      v.name = c.sym(v.name);
      v.type = c.u32v(v.type);
      c.loc(v.loc);
      v.param = c.flag(v.param);
      v.slot = c.i32v(v.slot);
      v.site = c.u32v(v.site);
      if (!c.write)
        c.chk(v.type < ndbgTypes && v.slot >= -1 && (v.slot < 0 || (u32)v.slot < f->slots.n));
    }
    u32 ns = c.cnt(f->sites.n, 6);
    if (!c.write)
      f->sites.resize(ns);
    for (u32 k = 0; k < ns; k++) {
      f->sites[k].callee = c.u32v(f->sites[k].callee);
      c.loc(f->sites[k].call);
      f->sites[k].parent = c.u32v(f->sites[k].parent);
      if (!c.write)
        c.chk(f->sites[k].callee < nfuncs && f->sites[k].parent <= k && f->sites[k].call.site <= k);
    }
    if (!c.write) {
      c.chk(f->loc.site <= ns);
      for (const DbgVar& v : f->dbgVars)
        c.chk(v.site <= ns && v.loc.site <= ns);
    }
  } else if (!c.write) {
    c.chk(f->loc.site == 0);
  }
  u32 nblks = 0;
  if (c.write && f->blocks.n && (!keep || f->index >= keep->n || (*keep)[f->index]))
    nblks = f->blocks.n;
  nblks = c.cnt(nblks, 4);
  if (!nblks) {
    if (!c.write) {
      f->hasEh = false;
      if (!keepDbg) {
        f->dbgVars.reset();
        f->sites.reset();
        f->dbgRet = -1;
      }
    }
    return;
  }
  u32 totalInsts = 0;
  if (c.write) {
    u32 maxB = 0;
    for (const Block* b : f->blocks)
      if (b->id >= maxB)
        maxB = b->id + 1;
    c.blkIdx.assign(maxB, ~0u);
    for (u32 k = 0; k < nblks; k++)
      c.blkIdx[f->blocks[k]->id] = k;
    c.instIdx.assign(f->nextId, ~0u);
    for (const Block* b : f->blocks)
      for (const Inst* i : b->insts)
        if (!i->dead)
          c.instIdx[i->id] = totalInsts++;
  }
  totalInsts = c.cnt(totalInsts, 4);
  if (!c.write) {
    f->blocks.reserve(nblks);
    for (u32 bi = 0; bi < nblks; bi++)
      f->newBlock(nullptr);
    c.allInsts.clear();
    c.allInsts.reserve(totalInsts);
    c.argIds.clear();
    c.argCounts.clear();
    c.argCounts.reserve(totalInsts);
  }

  if (f->hasEh) {
    u32 np = c.cnt(f->ehPads.n);
    if (!c.write) {
      c.chk(np <= 0xffffu);
      f->ehPads.resize(np);
    }
    for (u32 k = 0; k < np; k++) {
      u32 idx = c.u32v(c.write ? c.blkIdx[f->ehPads[k]->id] : 0);
      if (!c.write) {
        c.chk(idx < nblks);
        f->ehPads[k] = f->blocks[idx];
      }
    }
    u32 nt = c.cnt(f->ehTypes.n);
    if (!c.write)
      f->ehTypes.resize(nt);
    for (u32 k = 0; k < nt; k++) {
      i32 gi = c.i32v(f->ehTypes[k]);
      if (!c.write) {
        c.chk(gi >= -1 && (gi < 0 || (u32)gi < M.globals.n));
        f->ehTypes[k] = gi;
      }
    }
    u32 na = c.cnt(f->ehActions.n, 2);
    if (!c.write) {
      c.chk(na <= 0xffffu);
      f->ehActions.resize(na);
    }
    for (u32 k = 0; k < na; k++) {
      i32 filt = c.i32v(f->ehActions[k].first);
      i32 next = c.i32v(f->ehActions[k].second);
      if (!c.write) {
        c.chk(filt >= -1 && filt <= (i32)nt && next >= 0 && next <= (i32)na);
        f->ehActions[k] = makePair(filt, next);
      }
    }
  }

  for (u32 bi = 0; bi < nblks; bi++) {
    Block* b = f->blocks[bi];
    b->rem = c.flag(b->rem);
    b->called = c.flag(b->called);
    if (f->hasEh) {
      b->isEhPad = c.flag(b->isEhPad);
      u32 pi = c.u32v(b->ehPadIdx);
      u32 ai = c.u32v(b->ehAction);
      if (!c.write) {
        c.chk(pi <= f->ehPads.n && ai <= f->ehActions.n);
        b->ehPadIdx = (u16)pi;
        b->ehAction = (u16)ai;
      }
    }
    c.edges(f, b->preds, nblks);
    c.edges(f, b->succs, nblks);

    u32 ninst = 0;
    if (c.write)
      for (const Inst* i : b->insts)
        ninst += !i->dead;
    ninst = c.cnt(ninst, 4);
    if (!c.write)
      b->insts.reserve(ninst);

    u32 wi = 0;
    for (u32 k = 0; k < ninst; k++) {
      Inst* i = nullptr;
      u8 fl = 0;
      if (c.write) {
        while (b->insts[wi]->dead)
          wi++;
        i = b->insts[wi++];
        bool tgt = hasTgt(i->op), berr = i->op == Op::BuildError;
        bool hasLoc = i->loc.line || i->loc.col || i->loc.file || i->loc.site;
        fl = (i->sign ? IF_SIGN : 0) | (i->vol ? IF_VOL : 0) | (i->ptr ? IF_PTR : 0) |
             (i->aux ? IF_AUX : 0) | (!tgt && !berr && i->imm ? IF_IMM : 0) |
             (hasLoc ? IF_LOC : 0) | (i->tc != TC_ANY ? IF_TC : 0) | (i->size ? IF_SIZE : 0);
      }
      u8 opb = c.u8b(c.write ? (u8)i->op : 0);
      u8 ty = c.u8b(c.write ? i->ty | (i->noOvf ? TY_NO_OVF : 0) : 0);
      bool noOvf = ty & TY_NO_OVF;
      ty &= ~TY_NO_OVF;
      fl = c.u8b(fl);
      if (!c.write) {
        c.chk(opb < (u8)Op::COUNT && ty <= IT_VF16);
        i = f->emitEnd(b, (Op)opb, ty, Loc{});
        i->sign = (fl & IF_SIGN) != 0;
        i->vol = (fl & IF_VOL) != 0;
        i->ptr = (fl & IF_PTR) != 0;
        i->noOvf = noOvf;
      }
      if (fl & IF_SIZE)
        i->size = c.u8b(i->size);
      if (fl & IF_TC) {
        i->tc = c.u8b(i->tc);
        M.restricts |= i->op == Op::Arg && i->tc == 2;
      }
      if (fl & IF_AUX)
        i->aux = c.u32v(i->aux);
      if (fl & IF_LOC) {
        c.loc(i->loc);
        if (!c.write)
          c.chk(i->loc.site <= f->sites.n);
      }
      if (u8 nt = tgtCount(i->op)) {
        u32 t0 = c.u32v(c.write && i->tgt[0] ? c.blkIdx[i->tgt[0]->id] + 1 : 0);
        u32 t1 = c.u32v(c.write && i->tgt[1] ? c.blkIdx[i->tgt[1]->id] + 1 : 0);
        if (!c.write) {
          c.chk(t0 > 0 && t0 <= nblks && t1 <= nblks);
          c.chk(nt == 1 ? t1 == 0 : t1 > 0);
          i->tgt[0] = f->blocks[t0 - 1];
          i->tgt[1] = t1 ? f->blocks[t1 - 1] : nullptr;
        }
      } else if (i->op == Op::BuildError) {
        i->imm = (i64)c.sym((Sym)i->imm);
      } else if (fl & IF_IMM) {
        i->imm = c.svar(i->imm);
      }
      if (!c.write) {
        i64 bound = -1;
        switch (i->op) {
        case Op::Arg: bound = f->nparams; break;
        case Op::Call:
        case Op::Func: bound = nfuncs; break;
        case Op::Global: bound = M.globals.n; break;
        case Op::Slot:
        case Op::SlotEnd: bound = f->slots.n; break;
        case Op::CallInd: bound = M.sigs.n; break;
        case Op::Asm: bound = M.asms.n; break;
        case Op::DbgValue: bound = hasDbg ? (i64)f->dbgVars.n : -1; break;
        case Op::FMin:
        case Op::FMax: bound = FMM_COUNT; break;
        case Op::FRound: bound = FR_COUNT; break;
        default: break;
        }
        if (bound >= 0)
          c.chk(i->imm >= 0 && i->imm < bound);
        if (i->op == Op::Syscall && i->ptr)
          c.chk(i->imm >= 0 && (u64)i->imm < M.imports.n);
        if (isFence(i))
          c.chk((u64)i->imm >> 8 < FENCE_KINDS);
        if (i->op == Op::Load || i->op == Op::Store)
          c.chk(i->size == 1 || i->size == 2 || i->size == 4 || i->size == 8 || i->size == 12 || i->size == 16);
      }
      u32 na = c.cnt(c.write ? i->args.n : 0);
      if (c.write) {
        for (const Inst* a : i->args) {
          u32 id = a->id < c.instIdx.n ? c.instIdx[a->id] : ~0u;
          if (id == ~0u)
            fatal("internal: IR serializer encountered unindexed operand");
          c.u32v(id);
        }
      } else {
        u32 lo = 0, hi = ~0u;
        opArgBounds(i->op, lo, hi);
        c.chk(na >= lo && na <= hi);
        if (i->op == Op::Phi)
          c.chk(na == b->preds.n);
        else if (i->op == Op::Switch)
          c.chk(na == b->succs.n);
        else if (i->op == Op::Syscall)
          c.chk(na || M.imports.n);
        else if (i->op == Op::Asm)
          c.chk(na == M.asms[(u32)i->imm].inRegs.n);
        c.argCounts.push(na);
        for (u32 j = 0; j < na; j++)
          c.argIds.push(c.u32v());
        c.allInsts.push(i);
      }
    }
  }

  if (!c.write) {
    c.chk(c.allInsts.n == totalInsts);
    u32 ap = 0;
    for (u32 k = 0; k < totalInsts; k++) {
      u32 na = c.argCounts[k];
      Inst* dst = c.allInsts[k];
      if (!keepDbg && dst->op == Op::DbgValue) {
        dst->dead = true;
        ap += na;
        continue;
      }
      for (u32 j = 0; j < na; j++) {
        u32 aid = c.argIds[ap++];
        c.chk(aid < totalInsts);
        addArg(dst, c.allInsts[aid]);
      }
    }
    if (!keepDbg) {
      f->dbgVars.reset();
      f->sites.reset();
      f->dbgRet = -1;
      for (Block* b : f->blocks) {
        u32 n = 0;
        for (Inst* i : b->insts)
          if (!i->dead)
            b->insts[n++] = i;
        b->insts.resize(n);
      }
    }
  }
}

RIVR_NOINLINE void codecBody(Codec& c, IRModule& M, u32 ptrBytes, bool hasDbg, bool keepDbg, const Vec<u8>* keep) {
  u32 nimp = c.cnt(M.imports.n);
  if (!c.write)
    M.imports.resize(nimp);
  for (u32 k = 0; k < nimp; k++)
    M.imports[k] = c.sym(M.imports[k]);

  u32 nsigs = c.cnt(M.sigs.n, 6);
  if (!c.write)
    M.sigs.resize(nsigs);
  for (u32 k = 0; k < nsigs; k++)
    c.sig(M.sigs[k]);

  u32 nasms = c.cnt(M.asms.n, 6);
  if (!c.write)
    M.asms.resize(nasms);
  for (u32 k = 0; k < nasms; k++) {
    AsmBlob& a = M.asms[k];
    c.byteVec(a.bytes);
    c.u32Vec(a.outRegs);
    c.u32Vec(a.inRegs);
    c.u32Vec(a.clobRegs);
    c.byteVec(a.outTys, true);
    u8 fl = c.u8b((a.vol ? 1 : 0) | (a.clobMem ? 2 : 0) | (a.clobCC ? 4 : 0) | (a.readMem ? 8 : 0) | (a.push ? 16 : 0));
    a.vol = (fl & 1) != 0;
    a.clobMem = (fl & 2) != 0;
    a.clobCC = (fl & 4) != 0;
    a.readMem = (fl & 8) != 0;
    a.push = (fl & 16) != 0;
    if (!c.write) {
      c.chk(a.outRegs.n == a.outTys.n);
      for (u32 r : a.outRegs)
        c.chk(r < NPHYS);
      for (u32 r : a.inRegs)
        c.chk(r < NPHYS);
      for (u32 r : a.clobRegs)
        c.chk(r < NPHYS);
    }
  }

  u32 ntexts = c.cnt(M.texts.n, 1);
  if (!c.write)
    M.texts.resize(ntexts);
  for (u32 k = 0; k < ntexts; k++)
    c.byteVec(M.texts[k]);

  u32 nglob = c.cnt(M.globals.n, 11);
  if (!c.write)
    M.globals.resize(nglob);
  for (u32 k = 0; k < nglob; k++) {
    Global& g = M.globals[k];
    g.name = c.sym(g.name);
    g.section = c.sym(g.section);
    g.sect = c.u8b(g.sect);
    g.exported = c.flag(g.exported);
    g.weak = c.flag(g.weak);
    g.keep = c.flag(g.keep);
    g.hidden = c.flag(g.hidden);
    g.undef = c.flag(g.undef);
    g.tls = c.flag(g.tls);
    g.align = c.u32v(g.align);
    g.size = c.uvar(g.size);
    c.byteVec(g.data);
    u32 nr = c.cnt(g.refs.n, 4);
    if (!c.write)
      g.refs.resize(nr);
    for (u32 j = 0; j < nr; j++) {
      GlobalRef& r = g.refs[j];
      r.off = c.u32v(r.off);
      r.func = c.flag(r.func);
      r.index = c.u32v(r.index);
      r.addend = c.svar(r.addend);
      if (!c.write)
        c.chk((u64)r.off + ptrBytes <= g.data.n);
    }
    if (!c.write)
      c.chk(g.sect <= Global::NONE && (!g.align || (isPow2(g.align) && g.align <= MAX_ALIGN)) &&
            (!g.size || g.size >= g.data.n) && g.size <= (1ull << 48) &&
            (g.sect == Global::NONE || g.tls == (g.sect == Global::TDATA || g.sect == Global::TBSS)));
  }
  if (!c.write)
    c.chk(M.ehFrame >= -1 && (M.ehFrame < 0 || (u32)M.ehFrame < M.globals.n) &&
          M.ehTable >= -1 && (M.ehTable < 0 || (u32)M.ehTable < M.globals.n));

  u32 ndbgTypes = 0;
  if (hasDbg) {
    u32 nt = c.cnt(M.dbgTypes.n, 7);
    ndbgTypes = nt;
    if (!c.write)
      M.dbgTypes.resize(nt);
    for (u32 k = 0; k < nt; k++) {
      DbgType& t = M.dbgTypes[k];
      u8 kd = c.u8b((u8)t.kind);
      if (!c.write) {
        c.chk(kd <= DbgType::Function);
        t.kind = (DbgType::Kind)kd;
      }
      t.encoding = c.u8b(t.encoding);
      t.size = c.u32v(t.size);
      t.name = c.sym(t.name);
      t.elem = c.u32v(t.elem);
      t.count = c.uvar(t.count);
      if (!c.write && (t.kind == DbgType::Pointer || t.kind == DbgType::Volatile || t.kind == DbgType::Array ||
                       (t.kind == DbgType::Function && t.count)))
        c.chk(t.elem < nt);
      u32 nm = c.cnt(t.members.n, 3);
      if (!c.write)
        t.members.resize(nm);
      for (u32 j = 0; j < nm; j++) {
        t.members[j].name = c.sym(t.members[j].name);
        t.members[j].type = c.u32v(t.members[j].type);
        t.members[j].off = c.uvar(t.members[j].off);
        t.members[j].bits = c.u32v(t.members[j].bits);
        if (!c.write && (t.kind == DbgType::Struct || t.kind == DbgType::Union || t.kind == DbgType::Function))
          c.chk(t.members[j].type < nt);
      }
    }
    u32 ng = c.cnt(M.dbgGlobals.n, 8);
    if (!c.write)
      M.dbgGlobals.resize(ng);
    for (u32 k = 0; k < ng; k++) {
      DbgGlobal& g = M.dbgGlobals[k];
      g.name = c.sym(g.name);
      g.type = c.u32v(g.type);
      c.loc(g.loc);
      g.global = c.u32v(g.global);
      g.constSize = c.u8b(g.constSize);
      g.value = g.constSize ? c.uvar(g.value) : 0;
      if (!c.write)
        c.chk(g.type < nt && g.global < M.globals.n && g.loc.site == 0);
    }
    if (!c.write && !keepDbg) {
      M.dbgTypes.reset();
      M.dbgGlobals.reset();
    }
  }

  u32 nfuncs = c.cnt(M.funcs.n, 16);
  if (!c.write) {
    c.chk(!M.hasMain || M.mainIdx < nfuncs);
    c.chk(M.ehTable < 0 ? M.ehPersonality == 0 : M.ehPersonality < nfuncs);
    for (const Global& g : M.globals)
      for (const GlobalRef& r : g.refs)
        c.chk(r.func ? r.index < nfuncs : r.index < M.globals.n);
    M.funcs.reserve(nfuncs);
  }
  for (u32 fi = 0; fi < nfuncs; fi++)
    codecFunc(c, M, fi, nfuncs, ndbgTypes, hasDbg, keepDbg, keep);
  if (!c.write) {
    for (IRFunc* f : M.funcs)
      for (Block* b : f->blocks)
        for (Inst* i : b->insts)
          if (i->op == Op::Call) {
            IRFunc* g = M.funcs[(u32)i->imm];
            u32 exp = g->abi.locFirst.n ? g->abi.locFirst.n : g->nparams;
            bool var = g->variadic || g->abi.variadic;
            c.chk(var ? i->args.n >= exp : i->args.n == exp);
            if (!var && g->abi.locs.n)
              c.chk(i->args.n <= g->abi.locs.n);
          } else if (i->op == Op::CallInd) {
            const CallSig& s = M.sigs[(u32)i->imm];
            u32 nargs = i->args.n - 1;
            c.chk(s.variadic ? nargs >= s.locFirst.n : nargs == s.locFirst.n);
            if (!s.variadic && s.locs.n)
              c.chk(nargs <= s.locs.n);
          }
  }
}

}  // namespace

bool isIRFile(const char* path) {
  FILE* f = fopen(path, "rb");
  if (!f)
    return false;
  u8 hdr[4];
  size_t n = fread(hdr, 1, sizeof hdr, f);
  fclose(f);
  return n == sizeof hdr && std::string_view((const char*)hdr, sizeof hdr) == "RVIR";
}

bool writeIR(const char* path, const IRModule& M, bool lib, const Vec<u8>* keep) {
  Codec c(true);
  codecBody(c, const_cast<IRModule&>(M), M.ptrBits / 8, M.debug, M.debug, keep);
  Vec<u8> body = std::move(c.buf);
  c.buf.clear();

  Header h{(u8)M.wordBits, (u8)M.ptrBits, M.cc, M.abiExt, M.bigEndian, M.pe, M.regStack, M.softFloat, M.softDouble,
           M.ownHelpers, M.hasMain, M.debug, lib, M.emitEhFrame, M.features, M.mainIdx, M.ehFrame,
           M.ehTable, M.ehPersonality};
  codecHeader(c, h);
  c.u32v(c.syms.n);
  for (Sym s : c.syms)
    c.str(S(s));
  c.u32v(srcFiles.n);
  for (const SrcFile& sf : srcFiles)
    c.str(sf.name ? std::string_view(sf.name) : std::string_view());

  FILE* out = fopen(path, "wb");
  if (!out)
    return false;
  bool ok = fwrite(c.buf.p, 1, c.buf.n, out) == c.buf.n &&
            fwrite(body.p, 1, body.n, out) == body.n;
  return fclose(out) == 0 && ok;
}

void readIR(const char* path, IRModule& M, const Target& T, bool lib, u64 features, bool wantDbg, bool& own,
            bool& hasDbg) {
  u32 len = 0;
  char* raw = readFile(path, len);
  Codec c(false);
  c.path = path;
  c.p = (const u8*)raw;
  c.len = len;

  Header h;
  codecHeader(c, h);
  own = h.ownHelpers;
  M.hasMain = h.hasMain;
  hasDbg = h.debug;
  M.emitEhFrame = h.emitEhFrame;
  M.mainIdx = h.mainIdx;
  M.ehFrame = h.ehFrame;
  M.ehTable = h.ehTable;
  M.ehPersonality = h.ehPersonality;

  if (h.wordBits != T.wordBits() || h.ptrBits != T.ptrBits() || h.bigEndian != T.bigEndian || h.cc != T.cc ||
      h.abiExt != T.abiExt || h.pe != T.pe || h.regStack != T.regStack || h.softFloat != T.softFloat ||
      h.softDouble != T.softDouble)
    fatal("IR file '%s' was compiled for a different target/ABI", path);
  if (!lib && !M.hasMain)
    fatal("IR file '%s' has no main function", path);
  if (lib && !h.lib)
    fatal("IR file '%s' was emitted for an executable, not an object or shared library", path);
  constexpr u64 helperFeats = FT_MUL | FT_DIV | FT_FSQRT | FT_FMA | FT_FROUND | FT_F16 | FT_F16CVT;
  if ((h.features & ~features) & helperFeats)
    fatal("IR file '%s' requires target features disabled here (missing runtime helpers)", path);
  if (T.wordBits() < 64 && ((h.features ^ features) & FT_MULDIV64))
    fatal("IR file '%s' has incompatible 64-bit mul/div helper configuration", path);

  u32 nsyms = c.cnt(0);
  c.syms.resize(nsyms);
  for (u32 k = 0; k < nsyms; k++)
    c.syms[k] = strtab.intern(c.str());

  clearSrcFiles();
  u32 nfiles = c.cnt(0);
  c.chk(nfiles <= 0xfffe);
  for (u32 k = 0; k < nfiles; k++) {
    Sym nm = strtab.intern(c.str());
    srcFiles.push(SrcFile{S(nm), "", 0, false, false});
  }

  codecBody(c, M, h.ptrBits / 8, hasDbg, wantDbg && hasDbg, nullptr);
  c.chk(c.pos == len);
  free(raw);
  for (IRFunc* f : M.funcs)
    if (f->blocks.n)
      irVerify(M, f, "read-ir");
}
