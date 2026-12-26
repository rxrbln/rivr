// rivr - profile-guided optimization (PGO) and call-graph function ordering
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "comp/pgo.h"
#include "comp/compile.h"
#include "comp/opt.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

constexpr u32 PGO_MAGIC = 0x46505652u;  // "RVPF"
constexpr u32 PGO_VERSION = 1u;

static u64 fnv64(std::string_view s) {
  u64 h = 14695981039346656037ull;
  for (u8 c : s) {
    h ^= c;
    h *= 1099511628211ull;
  }
  return h;
}

static bool pgoEligible(const IRFunc* f) {
  if (!f || !f->blocks.n || f->hasEh || f->hasAlloca || f->variadic)
    return false;
  std::string_view n = S(f->name);
  if (n.size() >= 7 && svSub(n, 0, 7) == "__rivr_")
    return false;
  return true;
}

static bool pgoSyscalls(const IRModule& M, i64& sysOpenAt, i64& sysWrite, i64& sysClose) {
  switch (M.cc) {
  case CC_SYSV_X64: {
    const i64 bit = M.ptrBits == 32 ? 0x40000000 : 0;  // x32
    sysOpenAt = bit | 257;
    sysWrite = bit | 1;
    sysClose = bit | 3;
    return true;
  }
  case CC_AAPCS64:
  case CC_LP64D:
  case CC_ILP32D:
  case CC_ILP32F:
  case CC_ILP32:
    sysOpenAt = 56;
    sysWrite = 64;
    sysClose = 57;
    return true;
  case CC_ELFV2:
  case CC_PPC32:
    sysOpenAt = 286;
    sysWrite = 4;
    sysClose = 6;
    return true;
  case CC_I386:
    sysOpenAt = 295;
    sysWrite = 4;
    sysClose = 6;
    return true;
  default: return false;
  }
}

// Insert a counter increment at the start of block b (after Phis, Args, DbgValues).
static void emitCounterInc(IRFunc* f, Block* b, u32 bufGlob, u64 byteOff, u32 wb) {
  u32 pos = 0;
  while (pos < b->insts.n) {
    Op op = b->insts[pos]->op;
    if (op == Op::Phi || op == Op::Arg || op == Op::DbgValue)
      pos++;
    else
      break;
  }
  Inst* base = f->emitAt(b, pos++, Op::Global, IT_W);
  base->imm = bufGlob;
  Inst* ptr = base;
  if (byteOff) {
    Inst* off = f->emitConstAt(b, pos++, (i64)byteOff, IT_W);
    ptr = f->emitAt(b, pos++, Op::Add, IT_W, IRFunc::zeroLoc, base, off);
  }
  Inst* ld = f->emitAt(b, pos++, Op::Load, IT_W, IRFunc::zeroLoc, ptr);
  ld->size = (u8)wb;
  Inst* one = f->emitConstAt(b, pos++, 1, IT_W);
  Inst* inc = f->emitAt(b, pos++, Op::Add, IT_W, IRFunc::zeroLoc, ld, one);
  Inst* st = f->emitAt(b, pos++, Op::Store, IT_VOID, IRFunc::zeroLoc, ptr, inc);
  st->size = (u8)wb;
}

// Insert a single-slot value profiler before CallInd: tracks the target address
// and hit count using a 2-word slot (addr, count) with Majority/Boyer-Moore voting.
static void emitIndProfile(IRFunc* f, Block* b, u32 pos, Inst* fn, u32 bufGlob, u64 byteOff, u32 wb) {
  Inst* base = f->emitAt(b, pos++, Op::Global, IT_W);
  base->imm = bufGlob;
  Inst* off = f->emitConstAt(b, pos++, (i64)byteOff, IT_W);
  Inst* pAddr = f->emitAt(b, pos++, Op::Add, IT_W, IRFunc::zeroLoc, base, off);
  Inst* wbC = f->emitConstAt(b, pos++, (i64)wb, IT_W);
  Inst* pCnt = f->emitAt(b, pos++, Op::Add, IT_W, IRFunc::zeroLoc, pAddr, wbC);
  Inst* curAddr = f->emitAt(b, pos++, Op::Load, IT_W, IRFunc::zeroLoc, pAddr);
  curAddr->size = (u8)wb;
  Inst* curCnt = f->emitAt(b, pos++, Op::Load, IT_W, IRFunc::zeroLoc, pCnt);
  curCnt->size = (u8)wb;
  Inst* zero = f->emitConstAt(b, pos++, 0, IT_W);
  Inst* one = f->emitConstAt(b, pos++, 1, IT_W);
  Inst* eq = f->emitAt(b, pos++, Op::Eq, IT_W, IRFunc::zeroLoc, curAddr, fn);
  Inst* isZero = f->emitAt(b, pos++, Op::Eq, IT_W, IRFunc::zeroLoc, curCnt, zero);
  Inst* incCnt = f->emitAt(b, pos++, Op::Add, IT_W, IRFunc::zeroLoc, curCnt, one);
  Inst* decCnt = f->emitAt(b, pos++, Op::Sub, IT_W, IRFunc::zeroLoc, curCnt, one);
  // If curCnt == 0: addr = fn, cnt = 1; else if curAddr == fn: cnt++; else cnt--.
  Inst* newAddr = f->emitAt(b, pos++, Op::Select, IT_W, IRFunc::zeroLoc, isZero, fn, curAddr);
  Inst* nonZeroCnt = f->emitAt(b, pos++, Op::Select, IT_W, IRFunc::zeroLoc, eq, incCnt, decCnt);
  Inst* newCnt = f->emitAt(b, pos++, Op::Select, IT_W, IRFunc::zeroLoc, isZero, one, nonZeroCnt);
  Inst* stA = f->emitAt(b, pos++, Op::Store, IT_VOID, IRFunc::zeroLoc, pAddr, newAddr);
  stA->size = (u8)wb;
  Inst* stC = f->emitAt(b, pos++, Op::Store, IT_VOID, IRFunc::zeroLoc, pCnt, newCnt);
  stC->size = (u8)wb;
}

// Compute static block frequencies for call-graph edge weighting (when PGO is absent).
static void staticBlockFreqs(IRFunc* f, Vec<double>& freq) {
  u32 nb = f->blocks.n;
  freq.assign(nb, 1.0);
  if (!nb)
    return;
  Vec<u32> depth;
  // Simple backedge-based loop depth over RPO
  const Vec<Block*>& rpo = irRPO(f);
  Vec<u32> rpoIdx;
  rpoIdx.assign(nb, ~0u);
  for (u32 k = 0; k < rpo.n; k++)
    rpoIdx[rpo[k]->id] = k;
  depth.assign(nb, 0);
  Vec<u8> mark;
  Vec<u32> work;
  for (Block* b : rpo)
    for (Block* h : b->succs) {
      if (rpoIdx[h->id] > rpoIdx[b->id])
        continue;
      // Check h dominates b roughly via reverse walk bounded by h
      mark.assign(nb, 0);
      work.clear();
      mark[h->id] = 1;
      if (!mark[b->id]) {
        mark[b->id] = 1;
        work.push(b->id);
      }
      for (u32 wi = 0; wi < work.n; wi++) {
        Block* cur = f->blocks[work[wi]];
        for (Block* p : cur->preds)
          if (!mark[p->id] && rpoIdx[p->id] != ~0u && rpoIdx[p->id] >= rpoIdx[h->id]) {
            mark[p->id] = 1;
            work.push(p->id);
          }
      }
      for (u32 id = 0; id < nb; id++)
        if (mark[id] && depth[id] < 6)
          depth[id]++;
    }
  for (u32 id = 0; id < nb; id++) {
    double w = 1.0;
    for (u32 d = 0; d < depth[id]; d++)
      w *= 8.0;
    Block* b = f->blocks[id];
    Inst* t = b->term();
    if (t && t->op == Op::Ret && t->imm == RET_NEVER)
      w *= 0.001;
    freq[id] = w;
  }
}

static bool isColdFuncStatic(const IRModule& M, const IRFunc* f) {
  if (f->cold)
    return true;
  if (f->section) {
    std::string_view s = S(f->section);
    if (s.find(".init") != std::string_view::npos || s.find(".fini") != std::string_view::npos ||
        s.find(".cold") != std::string_view::npos)
      return true;
  }
  if (!f->blocks.n)
    return false;
  // Function whose entry block unconditionally ends in RET_NEVER (e.g. throw/abort wrapper)
  Inst* t = f->blocks[0]->term();
  if (t && t->op == Op::Ret && t->imm == RET_NEVER)
    return true;
  // Also check if referenced only by .init_array/.fini_array globals
  for (const Global& g : M.globals) {
    if (!g.section)
      continue;
    std::string_view s = S(g.section);
    if (s.find(".init_array") == std::string_view::npos && s.find(".fini_array") == std::string_view::npos)
      continue;
    for (const GlobalRef& r : g.refs)
      if (r.func && r.index == f->index)
        return true;
  }
  return false;
}

}  // namespace

void pgoInstrument(IRModule& M, const char* path) {
  if (!path || !*path)
    return;
  i64 sysOpenAt = 0, sysWrite = 0, sysClose = 0;
  if (M.syscallFn || !pgoSyscalls(M, sysOpenAt, sysWrite, sysClose))
    fatal("-fprofile-generate is not supported on this target yet");
  u32 wb = M.wordBits / 8;
  bool be = M.bigEndian;

  struct FnRec {
    u32 fi;
    u64 hash;
    u32 nBlocks;
    u64 cntOff;
  };
  struct IndRec {
    u32 fi;
    u32 bi;
    u32 pos;
    u64 callerHash;
    u32 siteIdx;
    u64 slotOff;
  };

  Vec<FnRec> fns;
  Vec<IndRec> inds;
  u32 origFuncs = M.funcs.n;
  for (u32 fi = 0; fi < origFuncs; fi++) {
    IRFunc* f = M.funcs[fi];
    if (!pgoEligible(f))
      continue;
    u64 h = fnv64(S(f->name));
    fns.push(FnRec{fi, h, f->blocks.n, 0});
    u32 siteIdx = 0;
    for (u32 bi = 0; bi < f->blocks.n; bi++) {
      Block* b = f->blocks[bi];
      for (u32 pi = 0; pi < b->insts.n; pi++) {
        Inst* i = b->insts[pi];
        if (!i->dead && i->op == Op::CallInd)
          inds.push(IndRec{fi, bi, pi, h, siteIdx++, 0});
      }
    }
  }
  if (!fns.n)
    return;

  // Build one contiguous DATA global holding the entire RVPF profile image:
  // Header (24 bytes): magic(4), version(4), wordBytes(4), pad(4), nFuncs(4), nInds(4)
  // FnTable: for each fn: hash(8), nBlocks(4), pad(4), counts[nBlocks * wb] (8-byte aligned)
  // IndTable: for each ind: callerHash(8), siteIdx(4), pad(4), addr(wb), count(wb)
  // AddrTable: for each fn: funcAddr(wb) [relocated], hash(8)
  Global buf;
  buf.name = strtab.intern("__rivr_pgo_buf");
  buf.sect = Global::DATA;
  buf.align = 8;
  putN(buf.data, PGO_MAGIC, 4, be);
  putN(buf.data, PGO_VERSION, 4, be);
  putN(buf.data, wb, 4, be);
  putN(buf.data, 0, 4, be);
  putN(buf.data, fns.n, 4, be);
  putN(buf.data, inds.n, 4, be);
  for (FnRec& r : fns) {
    padTo(buf.data, alignUp(buf.data.n, 8));
    putN(buf.data, r.hash, 8, be);
    putN(buf.data, r.nBlocks, 4, be);
    putN(buf.data, 0, 4, be);
    r.cntOff = buf.data.n;
    putPad(buf.data, r.nBlocks * wb);
  }
  for (IndRec& ir : inds) {
    padTo(buf.data, alignUp(buf.data.n, 8));
    putN(buf.data, ir.callerHash, 8, be);
    putN(buf.data, ir.siteIdx, 4, be);
    putN(buf.data, 0, 4, be);
    ir.slotOff = buf.data.n;
    putPad(buf.data, 2 * wb);
  }
  padTo(buf.data, alignUp(buf.data.n, 8));
  for (const FnRec& r : fns) {
    u32 refOff = buf.data.n + (be ? wb - M.ptrBits / 8 : 0);
    putPad(buf.data, wb);
    buf.refs.push(GlobalRef{refOff, true, r.fi, 0});
    if (wb < 8)
      putPad(buf.data, 8 - wb);
    putN(buf.data, r.hash, 8, be);
  }
  buf.size = buf.data.n;
  u32 bufGlob = M.globals.n;
  M.globals.push(std::move(buf));

  // Path string global
  Global pathG;
  pathG.name = strtab.intern("__rivr_pgo_path");
  pathG.sect = Global::RODATA;
  pathG.align = 1;
  putZStr(pathG.data, path);
  pathG.size = pathG.data.n;
  u32 pathGlob = M.globals.n;
  M.globals.push(std::move(pathG));

  // Instrument indirect calls first (walking backwards per block so indices stay valid),
  // then instrument block entry counters.
  for (u32 k = inds.n; k-- > 0;) {
    const IndRec& ir = inds[k];
    IRFunc* f = M.funcs[ir.fi];
    Block* b = f->blocks[ir.bi];
    Inst* callInd = b->insts[ir.pos];
    emitIndProfile(f, b, ir.pos, callInd->args[0], bufGlob, ir.slotOff, wb);
  }
  for (const FnRec& r : fns) {
    IRFunc* f = M.funcs[r.fi];
    for (u32 bi = 0; bi < r.nBlocks; bi++)
      emitCounterInc(f, f->blocks[bi], bufGlob, r.cntOff + (u64)bi * wb, wb);
    f->cfgEpoch++;
  }

  // Emit __rivr_pgo_dump() and register it in .fini_array
  IRFunc* dump = M.A.make<IRFunc>();
  dump->name = strtab.intern("__rivr_pgo_dump");
  dump->index = M.funcs.n;
  dump->retTy = IT_VOID;
  dump->retVal = false;
  dump->noinline = true;
  dump->cold = true;
  Block* b0 = dump->newBlock(nullptr);
  Block* bLoop = dump->newBlock(nullptr);
  Block* bBody = dump->newBlock(nullptr);
  Block* bStep = dump->newBlock(nullptr);
  Block* bClose = dump->newBlock(nullptr);
  Block* bRet = dump->newBlock(nullptr);

  // b0: fd = openat(AT_FDCWD, path, O_WRONLY|O_CREAT|O_TRUNC, 0644)
  Inst* cOpen = dump->emitConstEnd(b0, sysOpenAt, IT_W);
  Inst* cAt = dump->emitConstEnd(b0, -100, IT_W);
  Inst* pPath = dump->emitEnd(b0, Op::Global, IT_W);
  pPath->imm = pathGlob;
  Inst* cFlags = dump->emitConstEnd(b0, 0x241, IT_W);
  Inst* cMode = dump->emitConstEnd(b0, 0644, IT_W);
  Inst* fd = dump->emitEnd(b0, Op::Syscall, IT_W);
  addArg(fd, cOpen);
  addArg(fd, cAt);
  addArg(fd, pPath);
  addArg(fd, cFlags);
  addArg(fd, cMode);
  Inst* zero0 = dump->emitConstEnd(b0, 0, IT_W);
  Inst* okOpen = dump->emitEnd(b0, Op::LeS, IT_W, IRFunc::zeroLoc, zero0, fd);
  Inst* bufPtr0 = dump->emitEnd(b0, Op::Global, IT_W);
  bufPtr0->imm = bufGlob;
  Inst* total0 = dump->emitConstEnd(b0, (i64)M.globals[bufGlob].size, IT_W);
  irEmitCondBr(dump, b0, okOpen, bLoop, bRet, IRFunc::zeroLoc);

  // bLoop: phi ptr, phi rem; if rem > 0 goto bBody else bClose
  Inst* pPhi = dump->emitEnd(bLoop, Op::Phi, IT_W);
  Inst* rPhi = dump->emitEnd(bLoop, Op::Phi, IT_W);
  Inst* zeroL = dump->emitConstEnd(bLoop, 0, IT_W);
  Inst* hasRem = dump->emitEnd(bLoop, Op::LtS, IT_W, IRFunc::zeroLoc, zeroL, rPhi);
  irEmitCondBr(dump, bLoop, hasRem, bBody, bClose, IRFunc::zeroLoc);

  // bBody: n = write(fd, pPhi, rPhi); if n > 0 goto bStep else bClose
  Inst* cWrite = dump->emitConstEnd(bBody, sysWrite, IT_W);
  Inst* nw = dump->emitEnd(bBody, Op::Syscall, IT_W);
  addArg(nw, cWrite);
  addArg(nw, fd);
  addArg(nw, pPhi);
  addArg(nw, rPhi);
  Inst* zeroB = dump->emitConstEnd(bBody, 0, IT_W);
  Inst* okW = dump->emitEnd(bBody, Op::LtS, IT_W, IRFunc::zeroLoc, zeroB, nw);
  irEmitCondBr(dump, bBody, okW, bStep, bClose, IRFunc::zeroLoc);

  // bStep: pNext = pPhi + nw; rNext = rPhi - nw; br bLoop
  Inst* pNext = dump->emitEnd(bStep, Op::Add, IT_W, IRFunc::zeroLoc, pPhi, nw);
  Inst* rNext = dump->emitEnd(bStep, Op::Sub, IT_W, IRFunc::zeroLoc, rPhi, nw);
  irEmitBr(dump, bStep, bLoop, IRFunc::zeroLoc);

  addArg(pPhi, bufPtr0);
  addArg(pPhi, pNext);
  addArg(rPhi, total0);
  addArg(rPhi, rNext);

  // bClose: close(fd); br bRet
  Inst* cClose = dump->emitConstEnd(bClose, sysClose, IT_W);
  Inst* scClose = dump->emitEnd(bClose, Op::Syscall, IT_W);
  addArg(scClose, cClose);
  addArg(scClose, fd);
  irEmitBr(dump, bClose, bRet, IRFunc::zeroLoc);

  // bRet: ret
  dump->emitEnd(bRet, Op::Ret, IT_VOID);
  M.funcs.push(dump);

  // Register dump in .fini_array so wrapMain / CRT calls it at program exit
  u32 pb = M.ptrBits / 8;
  Global fini;
  fini.name = strtab.intern("__rivr_pgo_fini");
  fini.section = strtab.intern(".fini_array");
  fini.sect = Global::RELRO;
  fini.align = pb;
  fini.size = pb;
  putPad(fini.data, pb);
  fini.refs.push(GlobalRef{0, true, dump->index, 0});
  M.globals.push(std::move(fini));
}

void pgoApply(IRModule& M, const char* path) {
  if (!path || !*path)
    return;
  u32 len = 0;
  char* raw = readFile(path, len);
  struct FreeRaw {
    char* p;
    ~FreeRaw() { free(p); }
  } owner{raw};
  const u8* d = (const u8*)raw;
  bool be = M.bigEndian;
  if (len < 24)
    fatal("profile '%s' is truncated", path);
  u32 magic = (u32)getN(d, 4, be);
  u32 ver = (u32)getN(d + 4, 4, be);
  u32 wb = (u32)getN(d + 8, 4, be);
  u32 nFuncs = (u32)getN(d + 16, 4, be);
  u32 nInds = (u32)getN(d + 20, 4, be);
  if (magic != PGO_MAGIC || ver != PGO_VERSION || (wb != 4 && wb != 8))
    fatal("profile '%s' has invalid header", path);

  struct ProfFn {
    u64 hash;
    u32 nBlocks;
    u32 off;
  };
  struct ProfInd {
    u64 callerHash;
    u32 siteIdx;
    u64 targetAddr;
    u64 count;
  };
  struct AddrEntry {
    u64 addr;
    u64 hash;
  };

  Vec<ProfFn> pfns;
  Vec<ProfInd> pinds;
  Vec<AddrEntry> addrs;
  u32 pos = 24;
  for (u32 k = 0; k < nFuncs; k++) {
    pos = (u32)alignUp(pos, 8);
    if (pos + 16 > len)
      fatal("profile '%s' is truncated", path);
    u64 h = getN(d + pos, 8, be);
    u32 nb = (u32)getN(d + pos + 8, 4, be);
    pos += 16;
    if ((u64)pos + (u64)nb * wb > len)
      fatal("profile '%s' is truncated", path);
    pfns.push(ProfFn{h, nb, pos});
    pos += nb * wb;
  }
  for (u32 k = 0; k < nInds; k++) {
    pos = (u32)alignUp(pos, 8);
    if ((u64)pos + 16 + 2 * wb > len)
      fatal("profile '%s' is truncated", path);
    u64 ch = getN(d + pos, 8, be);
    u32 si = (u32)getN(d + pos + 8, 4, be);
    u64 ta = getN(d + pos + 16, wb, be);
    u64 cnt = getN(d + pos + 16 + wb, wb, be);
    pinds.push(ProfInd{ch, si, ta, cnt});
    pos += 16 + 2 * wb;
  }
  pos = (u32)alignUp(pos, 8);
  for (u32 k = 0; k < nFuncs; k++) {
    if ((u64)pos + 16 > len)
      break;
    u64 a = getN(d + pos, wb, be);
    u64 h = getN(d + pos + 8, 8, be);
    if (a)
      addrs.push(AddrEntry{a, h});
    pos += 16;
  }
  std::sort(pfns.p, pfns.p + pfns.n, [](const ProfFn& a, const ProfFn& b) {
    return a.hash != b.hash ? a.hash < b.hash : a.nBlocks < b.nBlocks;
  });
  std::sort(pinds.p, pinds.p + pinds.n, [](const ProfInd& a, const ProfInd& b) {
    return a.callerHash != b.callerHash ? a.callerHash < b.callerHash : a.siteIdx < b.siteIdx;
  });
  std::sort(addrs.p, addrs.p + addrs.n, [](const AddrEntry& a, const AddrEntry& b) {
    return a.addr < b.addr;
  });
  auto addrToHash = [&](u64 a) -> u64 {
    const AddrEntry* it = std::lower_bound(addrs.p, addrs.p + addrs.n, a,
                                           [](const AddrEntry& e, u64 v) { return e.addr < v; });
    return it != addrs.p + addrs.n && it->addr == a ? it->hash : 0;
  };

  // Map function name hashes to IRFunc indices
  Vec<Pair<u64, u32>> hashToFn;
  for (u32 fi = 0; fi < M.funcs.n; fi++)
    if (M.funcs[fi]->blocks.n)
      hashToFn.push(makePair(fnv64(S(M.funcs[fi]->name)), fi));
  std::sort(hashToFn.p, hashToFn.p + hashToFn.n, [](const Pair<u64, u32>& a, const Pair<u64, u32>& b) {
    return a.first != b.first ? a.first < b.first : a.second < b.second;
  });
  auto findByHash = [&](u64 h) -> IRFunc* {
    if (!h)
      return nullptr;
    const auto* it = std::lower_bound(hashToFn.p, hashToFn.p + hashToFn.n, h,
                                      [](const Pair<u64, u32>& kv, u64 v) { return kv.first < v; });
    return it != hashToFn.p + hashToFn.n && it->first == h ? M.funcs[it->second] : nullptr;
  };

  u64 totalEntry = 0;
  for (u32 fi = 0; fi < M.funcs.n; fi++) {
    IRFunc* f = M.funcs[fi];
    if (!pgoEligible(f))
      continue;
    u64 h = fnv64(S(f->name));
    ProfFn key{h, f->blocks.n, 0};
    const ProfFn* it = std::lower_bound(pfns.p, pfns.p + pfns.n, key, [](const ProfFn& a, const ProfFn& b) {
      return a.hash != b.hash ? a.hash < b.hash : a.nBlocks < b.nBlocks;
    });
    const ProfFn* pf = it != pfns.p + pfns.n && it->hash == h && it->nBlocks == f->blocks.n ? it : nullptr;
    if (!pf)
      continue;
    f->pgoCounts.resize(pf->nBlocks);
    for (u32 bi = 0; bi < pf->nBlocks; bi++)
      f->pgoCounts[bi] = getN(d + pf->off + bi * wb, wb, be);
    f->pgoEntry = f->pgoCounts[0];
    totalEntry += f->pgoEntry;
  }
  if (!totalEntry)
    return;
  M.hasPgo = true;

  // Apply branch probabilities, cold marking, hot switch peeling, and CallInd devirtualization
  for (u32 fi = 0; fi < M.funcs.n; fi++) {
    IRFunc* f = M.funcs[fi];
    if (!f->pgoCounts.n)
      continue;
    if (f->pgoEntry == 0) {
      f->cold = true;
      continue;
    }

    // 1. Set exact branch probabilities (CondBr::aux) from block counts
    for (Block* b : f->blocks) {
      Inst* term = b->term();
      if (!term || term->op != Op::CondBr || b->succs.n != 2)
        continue;
      Block *t0 = term->tgt[0], *t1 = term->tgt[1];
      if (t0 == t1)
        continue;
      u64 cb = f->pgoCounts[b->id];
      if (!cb)
        continue;
      u64 c0 = f->pgoCounts[t0->id] < cb ? f->pgoCounts[t0->id] : cb;
      u64 c1 = f->pgoCounts[t1->id] < cb ? f->pgoCounts[t1->id] : cb;
      // a join's count includes its other predecessors: the edge is the block's rest
      if (t0->preds.n == 1 && t1->preds.n > 1)
        c1 = cb - c0;
      else if (t1->preds.n == 1 && t0->preds.n > 1)
        c0 = cb - c1;
      u64 sum = c0 + c1;
      if (!sum)
        continue;
      u32 permille = (u32)((c0 * 1000 + sum / 2) / sum);
      if (permille > 1000)
        permille = 1000;
      term->aux = 1 + permille;
    }

    // 2. Hot Switch case peeling: peel top case if it takes >= 40% of >= 100 hits
    Vec<Block*> origBlocks;
    origBlocks.reserve(f->blocks.n);
    for (Block* b : f->blocks)
      origBlocks.push(b);
    for (Block* b : origBlocks) {
      Inst* sw = b->term();
      if (!sw || sw->op != Op::Switch || b->succs.n < 3 || sw->args.n < 2)
        continue;
      u64 total = b->id < f->pgoCounts.n ? f->pgoCounts[b->id] : 0;
      if (total < 100)
        continue;
      u32 bestK = 0;
      u64 bestCnt = 0;
      for (u32 k = 1; k < b->succs.n; k++) {
        Block* s = b->succs[k];
        if (s->id >= f->pgoCounts.n || s == b)
          continue;
        u64 cnt = s->preds.n == 1 ? f->pgoCounts[s->id] : (f->pgoCounts[s->id] < total ? f->pgoCounts[s->id] : total);
        if (cnt > bestCnt) {
          bestCnt = cnt;
          bestK = k;
        }
      }
      if (!bestK || bestCnt * 10 < total * 4)
        continue;
      // Peel case bestK: b tests (val == c_k) -> hotTarget else restBlock (remaining switch)
      Block* hotTgt = b->succs[bestK];
      Inst* val = sw->args[0];
      Inst* cnst = sw->args[bestK];
      Block* rest = irBlockAfter(f, b);
      // Move remaining switch cases into rest
      Inst* nsw = f->emitEnd(rest, Op::Switch, IT_VOID, sw->loc, val);
      nsw->imm = sw->imm;
      for (u32 k = 1; k < sw->args.n; k++)
        if (k != bestK)
          addArg(nsw, sw->args[k]);
      for (u32 k = 0; k < b->succs.n; k++) {
        if (k == bestK)
          continue;
        Block* s = b->succs[k];
        // Update pred edge from b -> s to rest -> s; when s == hotTgt, keep the
        // first b entry for b -> hotTgt and replace a duplicate b entry with rest.
        bool skippedHot = false, replaced = false;
        for (u32 p = 0; p < s->preds.n; p++) {
          if (s->preds[p] != b)
            continue;
          if (s == hotTgt && !skippedHot) {
            skippedHot = true;
            continue;
          }
          s->preds[p] = rest;
          replaced = true;
          break;
        }
        if (replaced)
          rest->succs.push(s);
        else {
          for (Inst* phi : s->insts) {
            if (phi->dead)
              continue;
            if (phi->op != Op::Phi)
              break;
            for (u32 p = 0; p < s->preds.n; p++)
              if (s->preds[p] == b) {
                addArg(phi, phi->args[p]);
                break;
              }
          }
          irAddEdge(rest, s);
        }
      }
      // Replace sw in b with Eq + CondBr
      dropArgs(sw);
      sw->dead = true;
      b->insts.pop();
      b->succs.clear();
      Inst* cmp = f->emitEnd(b, Op::Eq, IT_W, sw->loc, val, cnst);
      Inst* br = f->emitEnd(b, Op::CondBr, IT_VOID, sw->loc, cmp);
      br->tgt[0] = hotTgt;
      br->tgt[1] = rest;
      u32 permille = (u32)((bestCnt * 1000 + total / 2) / total);
      br->aux = 1 + (permille > 1000 ? 1000 : permille);
      b->succs.push(hotTgt);
      b->succs.push(rest);
      rest->preds.push(b);
      f->cfgEpoch++;
      irEpoch++;
    }

    // 3. Indirect-call speculative devirtualization:
    // if a CallInd site has a dominant callee (>= 100 hits) matching a known IRFunc,
    // guard with (fn == &g) ? Call(g, args...) : CallInd(fn, args...).
    u64 fh = fnv64(S(f->name));
    struct DevirtSite {
      Block* b;
      u32 pos;
      IRFunc* target;
    };
    Vec<DevirtSite> devirts;
    u32 siteIdx = 0;
    for (Block* b : origBlocks) {
      for (u32 pi = 0; pi < b->insts.n; pi++) {
        Inst* ci = b->insts[pi];
        if (ci->dead || ci->op != Op::CallInd)
          continue;
        u32 curSite = siteIdx++;
        const ProfInd* hit = nullptr;
        ProfInd key{fh, curSite, 0, 0};
        const ProfInd* it = std::lower_bound(pinds.p, pinds.p + pinds.n, key, [](const ProfInd& a, const ProfInd& b) {
          return a.callerHash != b.callerHash ? a.callerHash < b.callerHash : a.siteIdx < b.siteIdx;
        });
        for (; it != pinds.p + pinds.n && it->callerHash == fh && it->siteIdx == curSite; ++it)
          if (it->count >= 100 && it->targetAddr) {
            hit = it;
            break;
          }
        if (!hit)
          continue;
        IRFunc* g = findByHash(addrToHash(hit->targetAddr));
        if (!g || g == f || g->variadic || g->sret || g->abi.retTy.n > 1 || g->retTy != ci->ty ||
            g->nparams != ci->args.n - 1)
          continue;
        bool sigOk = true;
        for (u32 a = 0; a < g->nparams; a++)
          if (g->paramTy[a] != ci->args[a + 1]->ty)
            sigOk = false;
        if (!sigOk)
          continue;
        devirts.push(DevirtSite{b, pi, g});
      }
    }
    // Apply backwards so block splits don't invalidate earlier indices
    for (u32 di = devirts.n; di-- > 0;) {
      Block* b = devirts[di].b;
      u32 pos = devirts[di].pos;
      IRFunc* g = devirts[di].target;
      Inst* ci = b->insts[pos];
      if (ci->dead || ci->op != Op::CallInd)
        continue;
      // Skip if CallInd is followed by CallRes (multi-word return)
      if (pos + 1 < b->insts.n && b->insts[pos + 1]->op == Op::CallRes)
        continue;
      Block* fastB = irBlockAfter(f, b);
      Block* slowB = irBlockAfter(f, fastB);
      Block* joinB = irBlockAfter(f, slowB);
      // Move instructions after ci into joinB
      for (u32 k = pos + 1; k < b->insts.n; k++) {
        Inst* mv = b->insts[k];
        mv->bb = joinB;
        joinB->insts.push(mv);
      }
      b->insts.resize(pos);
      // Transfer b's outgoing edges to joinB
      for (Block* s : b->succs) {
        for (u32 p = 0; p < s->preds.n; p++)
          if (s->preds[p] == b)
            s->preds[p] = joinB;
        joinB->succs.push(s);
      }
      b->succs.clear();
      // b: cmp = Eq(fn, Func(g)); CondBr(cmp, fastB, slowB)
      Inst* fnVal = ci->args[0];
      Inst* gRef = f->emitEnd(b, Op::Func, IT_W, ci->loc);
      gRef->imm = g->index;
      Inst* cmp = f->emitEnd(b, Op::Eq, IT_W, ci->loc, fnVal, gRef);
      Inst* br = irEmitCondBr(f, b, cmp, fastB, slowB, ci->loc);
      br->aux = 1 + 950;
      // fastB: direct Call(g, args...)
      Inst* dcall = f->emitEnd(fastB, Op::Call, ci->ty, ci->loc);
      dcall->imm = g->index;
      for (u32 a = 1; a < ci->args.n; a++)
        addArg(dcall, ci->args[a]);
      irEmitBr(f, fastB, joinB, ci->loc);
      // slowB: original CallInd
      ci->bb = slowB;
      slowB->insts.push(ci);
      irEmitBr(f, slowB, joinB, ci->loc);
      // joinB: Phi(dcall, ci) if non-void
      if (ci->ty != IT_VOID) {
        Inst* phi = f->emitAt(joinB, 0, Op::Phi, ci->ty, ci->loc);
        replaceAllUses(ci, phi);
        addArg(phi, dcall);
        addArg(phi, ci);
      }
      f->cfgEpoch++;
      irEpoch++;
    }
    if (f->hasEh)
      demoteOverPads(M, f);
  }
}

void orderFunctions(const IRModule& M, const Vec<u8>& done, Vec<u32>& order) {
  order.clear();
  u32 nf = M.funcs.n;
  if (!nf)
    return;

  // Partition into hot/normal vs cold functions
  Vec<u8> isCold;
  isCold.assign(nf, 0);
  Vec<double> fnWeight;
  fnWeight.assign(nf, 0.0);
  Vec<u32> fnSz;
  fnSz.assign(nf, 0);
  for (u32 fi = 0; fi < nf; fi++) {
    if (!done[fi] || !M.funcs[fi]->blocks.n)
      continue;
    IRFunc* f = M.funcs[fi];
    isCold[fi] = isColdFuncStatic(M, f) ? 1 : 0;
    u32 sz = 0;
    for (const Block* b : f->blocks)
      for (const Inst* i : b->insts)
        sz += !i->dead && i->op != Op::DbgValue;
    fnSz[fi] = sz;
    if (M.hasPgo && f->pgoCounts.n)
      fnWeight[fi] = (double)f->pgoEntry;
    else
      fnWeight[fi] = (M.hasMain && fi == M.mainIdx) ? 100.0 : 1.0;
  }

  // Collect weighted directed call edges (caller -> callee) among hot/normal functions
  struct CEdge {
    u32 from, to;
    double w;
  };
  Vec<CEdge> edges;
  Vec<double> bfreq;
  for (u32 fi = 0; fi < nf; fi++) {
    if (!done[fi] || !M.funcs[fi]->blocks.n || isCold[fi])
      continue;
    IRFunc* f = M.funcs[fi];
    bool usePgo = M.hasPgo && f->pgoCounts.n == f->blocks.n;
    if (!usePgo)
      staticBlockFreqs(f, bfreq);
    for (Block* b : f->blocks) {
      double bw = usePgo ? (double)f->pgoCounts[b->id] : bfreq[b->id];
      if (bw <= 0.0)
        continue;
      for (Inst* i : b->insts) {
        if (i->dead || i->op != Op::Call)
          continue;
        u32 ti = (u32)i->imm;
        if (ti == fi || ti >= nf || !done[ti] || !M.funcs[ti]->blocks.n || isCold[ti])
          continue;
        edges.push(CEdge{fi, ti, bw});
      }
    }
  }

  // Aggregate parallel call edges (same from -> to)
  std::sort(edges.p, edges.p + edges.n, [](const CEdge& a, const CEdge& b) {
    return a.from != b.from ? a.from < b.from : a.to < b.to;
  });
  Vec<CEdge> merged;
  for (const CEdge& e : edges)
    if (merged.n && merged.back().from == e.from && merged.back().to == e.to)
      merged.back().w += e.w;
    else
      merged.push(e);
  for (const CEdge& e : merged)
    fnWeight[e.to] += e.w;

  // Pettis-Hansen / C3 greedy call-chain clustering:
  // Sort edges by descending weight; merge caller chain + callee chain up to page-friendly size cap.
  std::sort(merged.p, merged.p + merged.n, [](const CEdge& a, const CEdge& b) {
    if (a.w != b.w)
      return a.w > b.w;
    return a.from != b.from ? a.from < b.from : a.to < b.to;
  });
  Vec<i32> next, head, tail;
  Vec<u32> chainSz;
  Vec<double> chainW;
  next.assign(nf, -1);
  head.resize(nf);
  tail.resize(nf);
  chainSz.resize(nf);
  chainW.resize(nf);
  for (u32 fi = 0; fi < nf; fi++) {
    head[fi] = tail[fi] = (i32)fi;
    chainSz[fi] = fnSz[fi];
    chainW[fi] = fnWeight[fi];
  }
  constexpr u32 MAX_CHAIN_IR = 1024;  // ~4 KiB of machine code per hot cluster
  for (const CEdge& e : merged) {
    u32 hu = (u32)head[e.from], hv = (u32)head[e.to];
    if (hu == hv)
      continue;
    if (chainSz[hu] + chainSz[hv] > MAX_CHAIN_IR)
      continue;
    // Place callee chain right before caller chain so hot callers/callees stay
    // adjacent in .text while callees compile first for interprocedural regalloc.
    next[tail[hv]] = (i32)hu;
    tail[hv] = tail[hu];
    chainSz[hv] += chainSz[hu];
    chainW[hv] += chainW[hu];
    for (i32 x = (i32)hu; x >= 0; x = next[(u32)x])
      head[(u32)x] = (i32)hv;
  }

  // Order hot/normal chains by descending weight (main's chain first when static), then cold functions last
  Vec<u32> chains, coldFns;
  for (u32 fi = 0; fi < nf; fi++) {
    if (!done[fi] || !M.funcs[fi]->blocks.n)
      continue;
    if (isCold[fi])
      coldFns.push(fi);
    else if ((u32)head[fi] == fi)
      chains.push(fi);
  }
  u32 mainChain = M.hasMain && M.mainIdx < nf ? (u32)head[M.mainIdx] : ~0u;
  std::sort(chains.p, chains.p + chains.n, [&](u32 a, u32 b) {
    if (!M.hasPgo && (a == mainChain) != (b == mainChain))
      return a == mainChain;
    if (chainW[a] != chainW[b])
      return chainW[a] > chainW[b];
    return a < b;
  });
  for (u32 h : chains)
    for (i32 x = (i32)h; x >= 0; x = next[(u32)x])
      order.push((u32)x);
  for (u32 fi : coldFns)
    order.push(fi);
}
