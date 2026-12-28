// rivr - shared JIT and IR-building helpers for example VMs
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include "codegen/jit.h"
#include "codegen/target.h"
#include "comp/ir.h"
#include "vm_slab.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <string>
#ifdef __linux__
#include <pthread.h>
#endif

inline uintptr_t vmGetStackLimit(size_t reserveBytes = 512u * 1024u) {
#ifdef __linux__
  pthread_attr_t attr;
  if (pthread_getattr_np(pthread_self(), &attr) == 0) {
    void* addr = nullptr;
    size_t sz = 0;
    uintptr_t lim = 0;
    if (pthread_attr_getstack(&attr, &addr, &sz) == 0 && addr && sz > 256u * 1024u)
      lim = (uintptr_t)addr + (sz > reserveBytes * 2u ? reserveBytes : sz / 4u);
    pthread_attr_destroy(&attr);
    return lim;
  }
#endif
  return 0;
}

inline size_t vmAdaptiveGcThreshold(size_t live, size_t minThresh, size_t maxThresh, size_t mul = 4) {
  return std::clamp<size_t>(live * mul, minThresh, maxThresh);
}

inline double vmNowMs() {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

inline u64 vmF64Bits(double d) {
  u64 u = 0;
  std::memcpy(&u, &d, sizeof(u));
  return u;
}

inline double vmBitsToF64(u64 u) {
  double d = 0.0;
  std::memcpy(&d, &u, sizeof(d));
  return d;
}

inline std::unique_ptr<Target> vmMakeHostTarget(bool allowWide = true) {
  const char* host = hostTarget();
  std::unique_ptr<Target> t(host ? targetByName(host) : nullptr);
  if (t)
    enableHostExts(*t, allowWide);
  return t;
}

inline void vmInitModule(IRModule& M, const Target& T) {
  M.wordBits = T.wordBits();
  M.ptrBits = T.ptrBits();
  M.bigEndian = T.bigEndian;
  M.cc = T.cc;
}

inline IRFunc* vmAddIRFunc(IRModule& M, const char* name, u8 ret, std::initializer_list<u8> params,
                           bool exported = false) {
  IRFunc* f = M.A.make<IRFunc>();
  f->name = strtab.intern(name);
  f->index = M.funcs.n;
  f->retTy = ret;
  f->retVal = ret != IT_VOID;
  f->exported = exported;
  for (u8 t : params)
    f->paramTy.push(t);
  f->nparams = f->paramTy.n;
  M.funcs.push(f);
  return f;
}

inline bool vmReadFile(const char* path, std::string& out) {
  FILE* fp = std::fopen(path, "rb");
  if (!fp)
    return false;
  char buf[4096];
  size_t n;
  while ((n = std::fread(buf, 1, sizeof(buf), fp)) > 0)
    out.append(buf, n);
  std::fclose(fp);
  return true;
}

struct VmHostDesc {
  const char* name;
  void* fn;
  u8 ret;
  u8 np;
  u8 p[6];
  bool isConst = false;
};

inline u32 vmGetHost(IRModule& M, Vec<JitSym>& syms, const VmHostDesc* descs, u32* cache, u32 id, bool nothrow = true) {
  if (cache[id] != UINT32_MAX)
    return cache[id];
  const VmHostDesc& d = descs[id];
  syms.push(JitSym{d.name, d.fn});
  IRFunc* f = vmAddIRFunc(M, d.name, d.ret, {}, false);
  for (u8 i = 0; i < d.np; i++)
    f->paramTy.push(d.p[i]);
  f->nparams = f->paramTy.n;
  f->nothrow = nothrow;
  f->isConst = d.isConst;
  return cache[id] = f->index;
}

inline u32 vmRegHost(IRModule& M, Vec<JitSym>& syms, const char* name, void* fn, u8 ret,
                     std::initializer_list<u8> params, bool nothrow = false) {
  syms.push(JitSym{name, fn});
  IRFunc* f = vmAddIRFunc(M, name, ret, params, false);
  f->nothrow = nothrow;
  return f->index;
}

inline constexpr u32 VM_PROB_LIKELY = 1000;  // 99.9% tgt[0] (hot fast path)
inline constexpr u32 VM_PROB_UNLIKELY = 2;   //  0.1% tgt[0] (cold slow path)
inline constexpr u32 VM_PROB_LOOP = 951;     // 95.0% back-edge taken

inline Inst* vmEmitCondBrProb(IRFunc* f, Block* from, Inst* cond, Block* t, Block* e, u32 prob = 0,
                              const Loc& loc = IRFunc::zeroLoc) {
  Inst* br = irEmitCondBr(f, from, cond, t, e, loc);
  if (prob)
    br->aux = prob;
  return br;
}

struct VmIRBuilder {
  IRFunc* f;

  [[gnu::noinline]] Inst* cW(Block* b, i64 v) const { return f->emitConstEnd(b, v, IT_W); }
  [[gnu::noinline]] Inst* cF(Block* b, double d) const { return f->emitConstEnd(b, (i64)vmF64Bits(d), IT_F64); }
  [[gnu::noinline]] Inst* cF32(Block* b, float v) const {
    u32 u = 0;
    std::memcpy(&u, &v, sizeof(u));
    return f->emitConstEnd(b, (i64)u, IT_F32);
  }
  [[gnu::noinline]] Inst* arg(Block* b, u32 i, u8 ty = IT_W) const {
    Inst* a = f->emitEnd(b, Op::Arg, ty);
    a->imm = i;
    return a;
  }
  [[gnu::noinline]] Inst* slot(Block* b, u32 bytes = 8, u32 align = 8) const {
    u32 idx = f->slots.n;
    f->slots.push(Slot{bytes, align});
    Inst* s = f->emitEnd(b, Op::Slot, IT_W);
    s->imm = idx;
    return s;
  }
  [[gnu::noinline]] Inst* ld(Block* b, Inst* p, u8 ty = IT_W, u8 tc = TC_ANY, u8 sz = 8, bool sgn = false) const {
    Inst* i = f->emitEnd(b, Op::Load, ty, IRFunc::zeroLoc, p);
    i->size = sz;
    i->sign = sgn;
    i->tc = tc;
    return i;
  }
  [[gnu::noinline]] void st(Block* b, Inst* p, Inst* v, u8 tc = TC_ANY, u8 sz = 8) const {
    Inst* i = f->emitEnd(b, Op::Store, IT_VOID, IRFunc::zeroLoc, p, v);
    i->size = sz;
    i->tc = tc;
  }
  [[gnu::noinline]] Inst* ldOff(Block* b, Inst* base, i64 off, u8 ty = IT_W, u8 tc = TC_ANY, u8 sz = 8,
                                bool sgn = false) const {
    Inst* p = off ? bin(b, Op::Add, IT_W, base, cW(b, off)) : base;
    return ld(b, p, ty, tc, sz, sgn);
  }
  [[gnu::noinline]] void stOff(Block* b, Inst* base, i64 off, Inst* v, u8 tc = TC_ANY, u8 sz = 8) const {
    Inst* p = off ? bin(b, Op::Add, IT_W, base, cW(b, off)) : base;
    st(b, p, v, tc, sz);
  }
  [[gnu::noinline]] Inst* elemPtr(Block* b, Inst* base, Inst* idx, u32 sh = 3) const {
    Inst* off = sh ? bin(b, Op::Shl, IT_W, idx, cW(b, sh)) : idx;
    return bin(b, Op::Add, IT_W, base, off);
  }
  [[gnu::noinline]] Inst* ext(Block* b, Op op, Inst* x, u32 bits = 32) const {
    Inst* r = f->emitEnd(b, op, IT_W, IRFunc::zeroLoc, x);
    r->imm = bits;
    return r;
  }
  [[gnu::noinline]] Inst* fToI(Block* b, Inst* x, bool sgn = true, u8 ty = IT_W) const {
    Inst* r = f->emitEnd(b, Op::FToI, ty, IRFunc::zeroLoc, x);
    r->sign = sgn;
    return r;
  }
  [[gnu::noinline]] Inst* iToF(Block* b, Inst* x, bool sgn = true, u8 ty = IT_F64) const {
    Inst* r = f->emitEnd(b, Op::IToF, ty, IRFunc::zeroLoc, x);
    r->sign = sgn;
    return r;
  }
  [[gnu::noinline]] Inst* un(Block* b, Op op, u8 ty, Inst* a) const {
    return f->emitEnd(b, op, ty, IRFunc::zeroLoc, a);
  }
  [[gnu::noinline]] Inst* bin(Block* b, Op op, u8 ty, Inst* a, Inst* y) const {
    return f->emitEnd(b, op, ty, IRFunc::zeroLoc, a, y);
  }
  [[gnu::noinline]] Inst* cmp(Block* b, Op op, Inst* a, Inst* y) const {
    return f->emitEnd(b, op, IT_W, IRFunc::zeroLoc, a, y);
  }
  [[gnu::noinline]] Inst* sel(Block* b, Inst* c, Inst* t, Inst* e, u8 ty = IT_W) const {
    return f->emitEnd(b, Op::Select, ty, IRFunc::zeroLoc, c, t, e);
  }
  [[gnu::noinline]] Inst* bitcastW(Block* b, Inst* v) const { return un(b, Op::Bitcast, IT_W, v); }
  [[gnu::noinline]] Inst* bitcastF(Block* b, Inst* v) const { return un(b, Op::Bitcast, IT_F64, v); }
  [[gnu::noinline]] Inst* phi2(Block* b, u8 ty, Inst* a, Inst* y) const {
    Inst* p = f->emitEnd(b, Op::Phi, ty);
    addArg(p, a);
    addArg(p, y);
    return p;
  }
  [[gnu::noinline]] Inst* call(Block* b, u32 idx, u8 retTy, std::initializer_list<Inst*> args) const {
    Inst* c = f->emitEnd(b, Op::Call, retTy);
    c->imm = idx;
    for (Inst* a : args)
      addArg(c, a);
    return c;
  }
  [[gnu::noinline]] Inst* br(Block* from, Block* to) const { return irEmitBr(f, from, to, IRFunc::zeroLoc); }
  [[gnu::noinline]] Inst* condBr(Block* from, Inst* c, Block* t, Block* e, u32 prob = 0) const {
    return vmEmitCondBrProb(f, from, c, t, e, prob);
  }
  [[gnu::noinline]] Inst* ret(Block* b, Inst* v = nullptr) const {
    return v ? f->emitEnd(b, Op::Ret, IT_VOID, IRFunc::zeroLoc, v) : f->emitEnd(b, Op::Ret, IT_VOID, IRFunc::zeroLoc);
  }
  [[gnu::noinline]] Inst* safepoint(Block* b, u32 id, std::initializer_list<Inst*> args) const {
    Inst* s = f->emitEnd(b, Op::Safepoint, IT_VOID);
    s->imm = (i64)id;
    for (Inst* a : args)
      addArg(s, a);
    return s;
  }
  [[gnu::noinline]] Inst* emitFastBumpAlloc(Block*& b, Block* slowB, void* bumpP, void* endP, void* flP, size_t elemSz,
                                            size_t nextOff, u8 bumpTc, u8 nextTc) const {
    Inst* bumpAddr = cW(b, (i64)(uintptr_t)bumpP);
    Inst* ptr = ld(b, bumpAddr, IT_W, bumpTc, 8);
    Inst* end = ld(b, cW(b, (i64)(uintptr_t)endP), IT_W, bumpTc, 8);
    Block *bBump = f->newBlock(nullptr), *bTryFree = f->newBlock(nullptr), *bFree = f->newBlock(nullptr),
          *bOk = f->newBlock(nullptr);
    condBr(b, bin(b, Op::LtU, IT_W, ptr, end), bBump, bTryFree, VM_PROB_LIKELY);
    st(bBump, bumpAddr, bin(bBump, Op::Add, IT_W, ptr, cW(bBump, (i64)elemSz)), bumpTc, 8);
    br(bBump, bOk);
    Inst* flAddr = cW(bTryFree, (i64)(uintptr_t)flP);
    Inst* fPtr = ld(bTryFree, flAddr, IT_W, bumpTc, 8);
    condBr(bTryFree, bin(bTryFree, Op::Ne, IT_W, fPtr, cW(bTryFree, 0)), bFree, slowB, VM_PROB_LIKELY);
    Inst* nxt = ldOff(bFree, fPtr, (i64)nextOff, IT_W, nextTc, 8);
    st(bFree, flAddr, nxt, bumpTc, 8);
    br(bFree, bOk);
    b = bOk;
    return phi2(bOk, IT_W, ptr, fPtr);
  }
  [[gnu::noinline]] Inst* emitGcFrameLink(Block* b, void* topAddr, Inst* frameSlot, Inst* slotsPtr, i64 count,
                                          u8 topTc, u8 frameTc) const {
    Inst* topA = cW(b, (i64)(uintptr_t)topAddr);
    Inst* prev = ld(b, topA, IT_W, topTc, 8);
    stOff(b, frameSlot, (i64)offsetof(VmGcFrame, prev), prev, frameTc, 8);
    stOff(b, frameSlot, (i64)offsetof(VmGcFrame, slots), slotsPtr, frameTc, 8);
    stOff(b, frameSlot, (i64)offsetof(VmGcFrame, count), cW(b, count), frameTc, 8);
    st(b, topA, frameSlot, topTc, 8);
    return prev;
  }
  [[gnu::noinline]] void emitGcFrameUnlink(Block* b, void* topAddr, Inst* prev, u8 topTc) const {
    st(b, cW(b, (i64)(uintptr_t)topAddr), prev, topTc, 8);
  }
  [[gnu::noinline]] void emitStackCheck(Block*& b, Inst* spAddr, uintptr_t limit, u32 throwIdx,
                                        std::initializer_list<Inst*> args) const {
    Block *bOk = f->newBlock(nullptr), *bErr = f->newBlock(nullptr);
    condBr(b, bin(b, Op::LtU, IT_W, spAddr, cW(b, (i64)limit)), bErr, bOk, VM_PROB_UNLIKELY);
    call(bErr, throwIdx, IT_W, args);
    br(bErr, bOk);
    b = bOk;
  }
};

// Shared fixed-width IT_VF64 SIMD helpers
alignas(64) inline constexpr double kVmVecRampF64[8] = {0.0, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0};

inline u32 vmSimdF64Lanes(const Target& T, u32 requiredCaps = 0) {
  if (!(T.features & FT_VEC) || !T.vec.bytes || T.vec.words)
    return 0;
  u32 bytes = T.vec.width(IT_VF64);
  if (bytes < 16 || (bytes & 7u) != 0 || bytes > sizeof(kVmVecRampF64))
    return 0;
  if ((T.vec.caps[IT_VF64 - IT_V8] & requiredCaps) != requiredCaps)
    return 0;
  return bytes / 8;
}

inline Inst* vmEmitVLoad(IRFunc* f, Block* b, Inst* addr, u32 lanes, u8 tc = TC_ANY, u8 elemSize = 8,
                         u8 vecTy = IT_VF64) {
  Inst* vl = f->emitEnd(b, Op::VLoad, vecTy, IRFunc::zeroLoc, addr, f->emitConstEnd(b, (i64)lanes, IT_W));
  vl->size = elemSize;
  vl->tc = tc;
  return vl;
}

inline Inst* vmEmitVStore(IRFunc* f, Block* b, Inst* addr, Inst* val, u32 lanes, u8 tc = TC_ANY, u8 elemSize = 8) {
  Inst* vs = f->emitEnd(b, Op::VStore, IT_VOID, IRFunc::zeroLoc, addr, val, f->emitConstEnd(b, (i64)lanes, IT_W));
  vs->size = elemSize;
  vs->tc = tc;
  return vs;
}

inline Inst* vmEmitVSplatF64(IRFunc* f, Block* b, Inst* scalar) {
  return f->emitEnd(b, Op::VSplat, IT_VF64, IRFunc::zeroLoc, scalar);
}

inline Inst* vmEmitVSplatF64(IRFunc* f, Block* b, double d) {
  return vmEmitVSplatF64(f, b, f->emitConstEnd(b, (i64)vmF64Bits(d), IT_F64));
}

inline Inst* vmEmitVPack2(IRFunc* f, Block* b, Inst* a, Inst* y, u8 vecTy = IT_VF64) {
  return f->emitEnd(b, Op::VPack, vecTy, IRFunc::zeroLoc, a, y);
}

inline Inst* vmEmitVPack4(IRFunc* f, Block* b, Inst* a0, Inst* a1, Inst* a2, Inst* a3, u8 vecTy = IT_VF64) {
  Inst* p = f->emitEnd(b, Op::VPack, vecTy, IRFunc::zeroLoc, a0, a1);
  addArg(p, a2);
  addArg(p, a3);
  return p;
}

inline Inst* vmEmitVExtract(IRFunc* f, Block* b, Inst* v, i64 lane, u8 ty = IT_F64, u8 sz = 8) {
  Inst* e = f->emitEnd(b, Op::VExtract, ty, IRFunc::zeroLoc, v);
  e->size = sz;
  e->imm = lane;
  return e;
}

inline Inst* vmEmitVecRampF64(IRFunc* f, Block* b, u32 lanes, u8 tc = TC_RO) {
  Inst* addr = f->emitConstEnd(b, (i64)(uintptr_t)kVmVecRampF64, IT_W);
  return vmEmitVLoad(f, b, addr, lanes, tc, 8, IT_VF64);
}

inline Inst* vmEmitVRedFAdd(IRFunc* f, Block* b, const Target& T, Inst* vec, u32 lanes, u8 spillTc = TC_FLOAT + 3) {
  if (T.vec.caps[IT_VF64 - IT_V8] & VC_RED) {
    Inst* r = f->emitEnd(b, Op::VRed, IT_F64, IRFunc::zeroLoc, vec, f->emitConstEnd(b, (i64)lanes, IT_W));
    r->imm = (i64)Op::FAdd;
    return r;
  }
  u32 bytes = lanes * 8;
  u32 sIdx = f->slots.n;
  f->slots.push(Slot{bytes, bytes});
  Inst* sp = f->emitEnd(b, Op::Slot, IT_W);
  sp->imm = sIdx;
  vmEmitVStore(f, b, sp, vec, lanes, spillTc, 8);
  Inst* sum = nullptr;
  for (u32 j = 0; j < lanes; j++) {
    Inst* p = j ? f->emitEnd(b, Op::Add, IT_W, IRFunc::zeroLoc, sp, f->emitConstEnd(b, (i64)j * 8, IT_W)) : sp;
    Inst* lv = f->emitEnd(b, Op::Load, IT_F64, IRFunc::zeroLoc, p);
    lv->size = 8;
    lv->tc = spillTc;
    sum = sum ? f->emitEnd(b, Op::FAdd, IT_F64, IRFunc::zeroLoc, sum, lv) : lv;
  }
  return sum;
}
