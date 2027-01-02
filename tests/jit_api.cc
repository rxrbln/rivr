// rivr - standalone in-process IR -> native JIT library (librivr.a) test
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/jit.h"
#include "examples/vm/vm_diskcache.h"
#include "examples/vm/vm_safepoint.h"
#include "examples/vm/vm_watchpoint.h"
#include "codegen/link.h"
#include "codegen/target.h"
#include "comp/abi.h"
#include "comp/compile.h"
#include "comp/ir_io.h"
#include <cmath>
#include <cstdio>
#include <memory>
#ifndef _WIN32
#include <pthread.h>
#ifdef __linux__
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>
#endif
#include <signal.h>
#endif

static float hostScale(float x, float k) { return x * k + 1.5f; }

static void* gSafepointPc = nullptr;
static const JitImage* gSafepointImg = nullptr;
static const Obj* gSafepointObj = nullptr;
static intptr_t gSafepointSlot[10];
// x86: the values that the table says are in slots, while the function waits for its call
[[gnu::noinline]] static void safepointProbe() {
  gSafepointPc = __builtin_return_address(0);
#if defined(__x86_64__) || defined(__i386__)
  const char* sp = (const char*)__builtin_frame_address(0) + 2 * sizeof(void*);
  if (const SafepointEntry* e = gSafepointImg->lookupSafepoint(*gSafepointObj, gSafepointPc))
    for (u32 k = 0; k < e->locCnt && k < countof(gSafepointSlot); k++)
      if (const SafepointLoc& loc = gSafepointObj->safepointLocs[e->locOff + k]; loc.kind == 1)
        memcpy(&gSafepointSlot[k], sp + loc.slotOff, sizeof(void*));
#endif
}
static intptr_t patchTargetA(intptr_t x) { return x + 10; }
static intptr_t patchTargetB(intptr_t x) { return x * 3; }
static intptr_t touchSlot(intptr_t* p) { return *p; }
static intptr_t tailCallee(intptr_t a, intptr_t b) { return a * 7 + b; }
static intptr_t readTaggedSlot(uintptr_t tagged) {
  volatile intptr_t clobber[16];
  for (int i = 0; i < 16; i++)
    clobber[i] = 0x55aa55aa;
  (void)clobber;
  uintptr_t mask = sizeof(void*) == 8 ? (uintptr_t)0x0000ffffffffffffull : ~(uintptr_t)1u;
  return *(intptr_t*)(tagged & mask) + 7;
}

static IRFunc* addFunc(IRModule& M, const char* name, u8 retTy, std::initializer_list<u8> params, bool exported) {
  IRFunc* f = M.A.make<IRFunc>();
  f->name = strtab.intern(name);
  f->index = M.funcs.n;
  f->retTy = retTy;
  f->retVal = retTy != IT_VOID;
  f->exported = exported;
  for (u8 t : params)
    f->paramTy.push(t);
  f->nparams = f->paramTy.n;
  M.funcs.push(f);
  return f;
}

static bool testScalarAndVec(Target& T) {
  IRModule M;
  M.wordBits = T.wordBits();
  M.cc = T.cc;

  // scalar: i64 add_mul(i64 a, i64 b, i64 c) { return a * b + c; }
  {
    IRFunc* f = addFunc(M, "add_mul", IT_W, {IT_W, IT_W, IT_W}, true);
    Block* b = f->newBlock(nullptr);
    Inst* a = f->newInst(Op::Arg, IT_W, b);
    a->imm = 0;
    b->insts.push(a);
    Inst* bp = f->newInst(Op::Arg, IT_W, b);
    bp->imm = 1;
    b->insts.push(bp);
    Inst* c = f->newInst(Op::Arg, IT_W, b);
    c->imm = 2;
    b->insts.push(c);
    Inst* m = f->newInst(Op::Mul, IT_W, b, IRFunc::zeroLoc, a, bp);
    b->insts.push(m);
    Inst* s = f->newInst(Op::Add, IT_W, b, IRFunc::zeroLoc, m, c);
    b->insts.push(s);
    Inst* r = f->newInst(Op::Ret, IT_VOID, b, IRFunc::zeroLoc, s);
    b->insts.push(r);
  }

  // 4-lane vector: void vfma4(const float* a, const float* b, const float* c, float* out)
  // fixed units of exactly four lanes, or partial ones of at least four
  u32 w = T.vec.width(IT_VF32);
  bool hasVec = (T.features & FT_VEC) && (T.vec.partial ? w >= 16 : w == 16);
  if (hasVec) {
    IRFunc* f = addFunc(M, "vfma4", IT_VOID, {IT_W, IT_W, IT_W, IT_W}, true);
    Block* b = f->newBlock(nullptr);
    Inst* pa = f->newInst(Op::Arg, IT_W, b);
    pa->imm = 0;
    b->insts.push(pa);
    Inst* pb = f->newInst(Op::Arg, IT_W, b);
    pb->imm = 1;
    b->insts.push(pb);
    Inst* pc = f->newInst(Op::Arg, IT_W, b);
    pc->imm = 2;
    b->insts.push(pc);
    Inst* pout = f->newInst(Op::Arg, IT_W, b);
    pout->imm = 3;
    b->insts.push(pout);

    Inst* rem = f->newConst(4, IT_W, b);
    b->insts.push(rem);
    // VLen only on units with partial vectors; fixed ones take the lanes
    Inst* vl = rem;
    if (T.vec.partial) {
      vl = f->newInst(Op::VLen, IT_W, b, IRFunc::zeroLoc, rem);
      vl->imm = 4;
      b->insts.push(vl);
    }

    Inst* va = f->newInst(Op::VLoad, IT_VF32, b, IRFunc::zeroLoc, pa, vl);
    va->size = 4;
    b->insts.push(va);
    Inst* vb = f->newInst(Op::VLoad, IT_VF32, b, IRFunc::zeroLoc, pb, vl);
    vb->size = 4;
    b->insts.push(vb);
    Inst* vc = f->newInst(Op::VLoad, IT_VF32, b, IRFunc::zeroLoc, pc, vl);
    vc->size = 4;
    b->insts.push(vc);

    Inst* prod = f->newInst(Op::FMul, IT_VF32, b, IRFunc::zeroLoc, va, vb);
    b->insts.push(prod);
    Inst* sum = f->newInst(Op::FAdd, IT_VF32, b, IRFunc::zeroLoc, prod, vc);
    b->insts.push(sum);

    Inst* st = f->newInst(Op::VStore, IT_VOID, b, IRFunc::zeroLoc, pout, sum, vl);
    st->size = 4;
    b->insts.push(st);
    Inst* r = f->newInst(Op::Ret, IT_VOID, b);
    b->insts.push(r);
  }

  CompileOptions opt;
  opt.optLevel = 2;
  JitImage img;
  Obj o;
  StrBuf err;
  if (!jitCompileIR(M, T, opt, img, o, &err)) {
    fprintf(stderr, "testScalarAndVec compile failed: %s\n", err.c_str());
    return false;
  }

  auto fnAddMul = (intptr_t (*)(intptr_t, intptr_t, intptr_t))img.lookup(o, "add_mul");
  if (!fnAddMul) {
    fprintf(stderr, "lookup(add_mul) returned null\n");
    return false;
  }
  intptr_t got = fnAddMul(7, 6, 5);
  if (got != 47) {
    fprintf(stderr, "add_mul(7, 6, 5) = %lld, want 47\n", (long long)got);
    return false;
  }

  if (hasVec) {
    auto fnVfma = (void (*)(const float*, const float*, const float*, float*))img.lookup(o, "vfma4");
    if (!fnVfma) {
      fprintf(stderr, "lookup(vfma4) returned null\n");
      return false;
    }
    alignas(32) float a[4] = {1.5f, -2.0f, 3.25f, 4.0f};
    alignas(32) float b[4] = {2.0f, 3.0f, 4.0f, -0.5f};
    alignas(32) float c[4] = {0.5f, 1.0f, -1.0f, 10.0f};
    alignas(32) float out[4] = {};
    fnVfma(a, b, c, out);
    for (int i = 0; i < 4; i++) {
      float want = a[i] * b[i] + c[i];
      if (std::fabs(out[i] - want) > 1e-5f) {
        fprintf(stderr, "vfma4[%d] = %f, want %f\n", i, out[i], want);
        return false;
      }
    }
  }
  return true;
}

static bool testHostCallbacks(Target& T) {
  IRModule M;
  M.wordBits = T.wordBits();
  M.cc = T.cc;

  // External host function declaration (no blocks): float host_scale(float, float)
  IRFunc* ext = addFunc(M, "host_scale", IT_F32, {IT_F32, IT_F32}, false);

  // Signature for CallInd: float(float, float)
  Vec<AbiArg> params;
  params.resize(2);
  for (u32 i = 0; i < 2; i++) {
    params[i].ty = IT_F32;
    params[i].size = 4;
  }
  AbiArg retArg;
  retArg.ty = IT_F32;
  retArg.size = 4;
  AbiSig sig;
  abiSignature(M, params, retArg, sig);
  CallSig cs;
  cs.locs = std::move(sig.locs);
  cs.rets = std::move(sig.rets);
  cs.locFirst = std::move(sig.locFirst);
  cs.retTy.push(IT_F32);
  cs.argStack = sig.argStack;
  cs.pop = sig.pop;
  u32 sigIdx = M.sigs.n;
  M.sigs.push(std::move(cs));

  // float call_indirect(float (*fn)(float, float), float x, float k)
  {
    IRFunc* f = addFunc(M, "call_indirect", IT_F32, {IT_W, IT_F32, IT_F32}, true);
    Block* b = f->newBlock(nullptr);
    Inst* fn = f->newInst(Op::Arg, IT_W, b);
    fn->imm = 0;
    b->insts.push(fn);
    Inst* x = f->newInst(Op::Arg, IT_F32, b);
    x->imm = 1;
    b->insts.push(x);
    Inst* k = f->newInst(Op::Arg, IT_F32, b);
    k->imm = 2;
    b->insts.push(k);
    Inst* call = f->newInst(Op::CallInd, IT_F32, b, IRFunc::zeroLoc, fn, x, k);
    call->imm = sigIdx;
    b->insts.push(call);
    Inst* r = f->newInst(Op::Ret, IT_VOID, b, IRFunc::zeroLoc, call);
    b->insts.push(r);
  }

  // float call_host_sym(float x, float k)
  {
    IRFunc* f = addFunc(M, "call_host_sym", IT_F32, {IT_F32, IT_F32}, true);
    Block* b = f->newBlock(nullptr);
    Inst* x = f->newInst(Op::Arg, IT_F32, b);
    x->imm = 0;
    b->insts.push(x);
    Inst* k = f->newInst(Op::Arg, IT_F32, b);
    k->imm = 1;
    b->insts.push(k);
    Inst* call = f->newInst(Op::Call, IT_F32, b, IRFunc::zeroLoc, x, k);
    call->imm = ext->index;
    b->insts.push(call);
    Inst* r = f->newInst(Op::Ret, IT_VOID, b, IRFunc::zeroLoc, call);
    b->insts.push(r);
  }

  Vec<JitSym> hostSyms;
  hostSyms.push(JitSym{"host_scale", (void*)&hostScale});

  CompileOptions opt;
  opt.optLevel = 2;
  JitImage img;
  Obj o;
  StrBuf err;
  if (!jitCompileIR(M, T, opt, img, o, &err, &hostSyms)) {
    fprintf(stderr, "testHostCallbacks compile failed: %s\n", err.c_str());
    return false;
  }

  auto fnInd = (float (*)(float (*)(float, float), float, float))img.lookup(o, "call_indirect");
  auto fnSym = (float (*)(float, float))img.lookup(o, "call_host_sym");
  if (!fnInd || !fnSym) {
    fprintf(stderr, "lookup(call_indirect/call_host_sym) returned null\n");
    return false;
  }
  float want = hostScale(3.0f, 4.0f);
  float r1 = fnInd(&hostScale, 3.0f, 4.0f);
  float r2 = fnSym(3.0f, 4.0f);
  if (std::fabs(r1 - want) > 1e-5f || std::fabs(r2 - want) > 1e-5f) {
    fprintf(stderr, "callbacks: ind=%f sym=%f want=%f\n", r1, r2, want);
    return false;
  }
  return true;
}

#ifndef _WIN32
struct Counter {
  intptr_t (*count)(intptr_t);
  intptr_t start, got;
};

static bool testThreadLocal(Target& T) {
  IRModule M;
  M.wordBits = T.wordBits();
  M.ptrBits = T.ptrBits();
  M.bigEndian = T.bigEndian;
  M.cc = T.cc;
  const u32 W = M.wordBits / 8;

  // thread_local word n = 5; word count(word k) { return n += k; }
  Global& g = M.globals.add();
  g.name = strtab.intern("n");
  g.sect = Global::TDATA;
  g.tls = true;
  g.align = 64;
  g.size = W;
  putN(g.data, 5, W, M.bigEndian);
  IRFunc* f = addFunc(M, "count", IT_W, {IT_W}, true);
  Block* b = f->newBlock(nullptr);
  Inst* k = f->emitEnd(b, Op::Arg);
  Inst* p = f->emitEnd(b, Op::Global);
  Inst* v = f->emitEnd(b, Op::Load, IT_W, IRFunc::zeroLoc, p);
  Inst* s = f->emitEnd(b, Op::Add, IT_W, IRFunc::zeroLoc, v, k);
  Inst* st = f->emitEnd(b, Op::Store, IT_VOID, IRFunc::zeroLoc, p, s);
  v->size = st->size = (u8)W;
  f->emitEnd(b, Op::Ret, IT_VOID, IRFunc::zeroLoc, s);

  CompileOptions opt;
  opt.optLevel = 2;
  JitImage img;
  Obj o;
  StrBuf err;
  if (!jitCompileIR(M, T, opt, img, o, &err)) {
    fprintf(stderr, "testThreadLocal compile failed: %s\n", err.c_str());
    return false;
  }
  Counter c[4];
  pthread_t t[countof(c)];
  c[0].count = (intptr_t (*)(intptr_t))img.lookup(o, "count");
  c[0].count(100);
  for (u32 i = 0; i < countof(c); i++) {
    c[i].count = c[0].count;
    c[i].start = i;
    pthread_create(&t[i], nullptr, [](void* a) -> void* {
      Counter* x = (Counter*)a;
      for (u32 r = 0; r < 1000; r++)
        x->got = x->count(x->start);
      return nullptr; }, &c[i]);
  }
  for (u32 i = 0; i < countof(c); i++) {
    pthread_join(t[i], nullptr);
    if (c[i].got != 5 + 1000 * (intptr_t)i) {
      fprintf(stderr, "thread %u counted %lld\n", i, (long long)c[i].got);
      return false;
    }
  }
  return c[0].count(1) == 106;
}
#endif

static bool testNonFatalError(Target& T) {
  IRModule M;
  M.wordBits = T.wordBits();
  M.cc = T.cc;

  // Call an unresolved symbol with no hostSyms -> JitImage::load calls fatal(),
  // which jitCompileIR must catch and return false with diagnostics in err.
  IRFunc* ext = addFunc(M, "rivr_nonexistent_test_sym_987654", IT_W, {}, false);
  IRFunc* f = addFunc(M, "bad_caller", IT_W, {}, true);
  Block* b = f->newBlock(nullptr);
  Inst* call = f->newInst(Op::Call, IT_W, b);
  call->imm = ext->index;
  b->insts.push(call);
  Inst* r = f->newInst(Op::Ret, IT_VOID, b, IRFunc::zeroLoc, call);
  b->insts.push(r);

  CompileOptions opt;
  opt.optLevel = 2;
  JitImage img;
  Obj o;
  StrBuf err;
  if (jitCompileIR(M, T, opt, img, o, &err)) {
    fprintf(stderr, "testNonFatalError unexpectedly succeeded\n");
    return false;
  }
  if (err.empty()) {
    fprintf(stderr, "testNonFatalError returned empty error buffer\n");
    return false;
  }
  return true;
}

// ARM's PLT stub loads the pc from the slot: ldr ip, [pc, #4]; ldr pc, [pc, ip]
static bool testIrTargetRoundTrip(Target& T) {
  const size_t savedFiles = srcFiles.n;
  srcFiles.push(SrcFile{"test.rv", nullptr, 0, false});
  IRModule M;
  M.wordBits = T.wordBits();
  M.ptrBits = T.ptrBits();
  M.cc = T.cc;
  M.abiExt = T.abiExt;
  M.bigEndian = T.bigEndian;
  M.pe = T.pe;
  M.regStack = T.regStack;
  M.softFloat = T.softFloat;
  M.softDouble = T.softDouble;
  M.ownHelpers = T.helpers().provides != 0;

  IRFunc* fast = addFunc(M, "fast_target", IT_W, {}, true);
  fast->sites.push(InlineSite{});
  {
    Block* b = fast->newBlock(nullptr);
    fast->emitEnd(b, Op::Ret, IT_VOID, IRFunc::zeroLoc, fast->emitConstEnd(b, 999, IT_W));
  }
  IRFunc* disp = addFunc(M, "patch_dispatch", IT_W, {}, true);
  disp->sites.push(InlineSite{});
  {
    Block* entry = disp->newBlock(nullptr);
    Block* fb = disp->newBlock(nullptr);
    irEmitPatchJmp(disp, entry, fb, 0x1234u);
    disp->emitEnd(fb, Op::Ret, IT_VOID, IRFunc::zeroLoc, disp->emitConstEnd(fb, 100, IT_W));
  }
  IRFunc* ld = addFunc(M, "load_or_trap", IT_W, {IT_W, IT_W}, true);
  ld->sites.push(InlineSite{});
  {
    Block* entry = ld->newBlock(nullptr);
    Block* trap = ld->newBlock(nullptr);
    Inst* ptr = ld->emitEnd(entry, Op::Arg, IT_W);
    ptr->imm = 0;
    Inst* fb = ld->emitEnd(entry, Op::Arg, IT_W);
    fb->imm = 1;
    Inst* v = ld->emitEnd(entry, Op::LoadTrap, IT_W, IRFunc::zeroLoc, ptr);
    v->size = 8;
    v->tgt[0] = trap;
    ld->hasTraps = true;
    ld->emitEnd(entry, Op::Ret, IT_VOID, IRFunc::zeroLoc, v);
    Inst* c7 = ld->emitConstEnd(trap, 7, IT_W);
    Inst* res = ld->emitEnd(trap, Op::Add, IT_W, IRFunc::zeroLoc, fb, c7);
    ld->emitEnd(trap, Op::Ret, IT_VOID, IRFunc::zeroLoc, res);
  }
  IRFunc* st = addFunc(M, "store_or_trap", IT_VOID, {IT_W, IT_W}, true);
  st->sites.push(InlineSite{});
  {
    Block* entry = st->newBlock(nullptr);
    Block* trap = st->newBlock(nullptr);
    Inst* ptr = st->emitEnd(entry, Op::Arg, IT_W);
    ptr->imm = 0;
    Inst* val = st->emitEnd(entry, Op::Arg, IT_W);
    val->imm = 1;
    Inst* v = st->emitEnd(entry, Op::StoreTrap, IT_VOID, IRFunc::zeroLoc, ptr, val);
    v->size = 8;
    v->tgt[0] = trap;
    st->hasTraps = true;
    st->emitEnd(entry, Op::Ret, IT_VOID);
    st->emitEnd(trap, Op::Ret, IT_VOID);
  }

  const char* path = "tmp/jit-api-targets.rvir";
  if (!writeIR(path, M, true))
    return fprintf(stderr, "testIrTargetRoundTrip: write failed\n"), false;
  IRModule N;
  bool own = false, hasDbg = false;
  readIR(path, N, T, true, 0, false, own, hasDbg);
  remove(path);
  srcFiles.resize(savedFiles);
  return N.funcs.n == 4;
}

static bool testArmPlt() {
  Target* T = targetByName("arm");
  const u64 pltVA = 0x10f1c2f0, slotVA = 0x10f1d000;
  Vec<u8> plt;
  if (!T || !emitPltStub(plt, *T, pltVA, slotVA) || plt.n != pltStubSize(*T))
    return fprintf(stderr, "testArmPlt: no stub\n"), false;
  u32 w[4] = {};
  for (u32 i = 0; i < 16; i++)
    w[i / 4] |= (u32)plt[i] << i % 4 * 8;
  if (w[0] != 0xe59fc004 || w[1] != 0xe79ff00c || pltVA + 12 + w[3] != slotVA)
    return fprintf(stderr, "testArmPlt: %08x %08x .. %08x\n", w[0], w[1], w[3]), false;
  return true;
}

// IA-64's PLT stub loads the descriptor pointer from the GOT slot, reads {ip, gp}, and jumps to b6
static bool testIa64Plt() {
  Target* T = targetByName("ia64");
  if (!T)
    return true;
  const u64 pltVA = 0x4000000000010000ull, slotVA = 0x4000000000021238ull;
  Vec<u8> plt;
  if (!emitPltStub(plt, *T, pltVA, slotVA) || plt.n != 48 || plt.n != pltStubSize(*T))
    return fprintf(stderr, "testIa64Plt: bad stub size %u\n", plt.n), false;
  if ((plt[0] & 0x1f) != 0x05 || (plt[16] & 0x1f) != 0x0b || (plt[32] & 0x1f) != 0x11)
    return fprintf(stderr, "testIa64Plt: bad templates %02x %02x %02x\n", plt[0] & 0x1f, plt[16] & 0x1f, plt[32] & 0x1f), false;
  return true;
}

static bool testFMinMaxModes(Target& T) {
  IRModule M;
  M.wordBits = T.wordBits();
  M.cc = T.cc;

  auto addBin = [&](const char* name, Op op, u8 ty, u8 mode) {
    IRFunc* f = addFunc(M, name, ty, {ty, ty}, true);
    Block* b = f->newBlock(nullptr);
    Inst* a = f->newInst(Op::Arg, ty, b);
    a->imm = 0;
    b->insts.push(a);
    Inst* bp = f->newInst(Op::Arg, ty, b);
    bp->imm = 1;
    b->insts.push(bp);
    Inst* r = f->newInst(op, ty, b, IRFunc::zeroLoc, a, bp);
    r->imm = mode;
    b->insts.push(r);
    b->insts.push(f->newInst(Op::Ret, IT_VOID, b, IRFunc::zeroLoc, r));
  };
  addBin("fmin_ord", Op::FMin, IT_F64, FMM_ORD);
  addBin("fmax_ord", Op::FMax, IT_F64, FMM_ORD);
  addBin("fmin_num", Op::FMin, IT_F64, FMM_NUM);
  addBin("fmax_num", Op::FMax, IT_F64, FMM_NUM);
  addBin("fmin_ieee", Op::FMin, IT_F64, FMM_IEEE);
  addBin("fmax_ieee", Op::FMax, IT_F64, FMM_IEEE);
  addBin("fminf_num", Op::FMin, IT_F32, FMM_NUM);
  addBin("fmaxf_ieee", Op::FMax, IT_F32, FMM_IEEE);

  CompileOptions opt;
  opt.optLevel = 2;
  JitImage img;
  Obj o;
  StrBuf err;
  if (!jitCompileIR(M, T, opt, img, o, &err)) {
    fprintf(stderr, "testFMinMaxModes compile failed: %s\n", err.c_str());
    return false;
  }

  using D2 = double (*)(double, double);
  using F2 = float (*)(float, float);
  auto fmin_ord = (D2)img.lookup(o, "fmin_ord");
  auto fmax_ord = (D2)img.lookup(o, "fmax_ord");
  auto fmin_num = (D2)img.lookup(o, "fmin_num");
  auto fmax_num = (D2)img.lookup(o, "fmax_num");
  auto fmin_ieee = (D2)img.lookup(o, "fmin_ieee");
  auto fmax_ieee = (D2)img.lookup(o, "fmax_ieee");
  auto fminf_num = (F2)img.lookup(o, "fminf_num");
  auto fmaxf_ieee = (F2)img.lookup(o, "fmaxf_ieee");
  if (!fmin_ord || !fmax_ord || !fmin_num || !fmax_num || !fmin_ieee || !fmax_ieee || !fminf_num || !fmaxf_ieee) {
    fprintf(stderr, "testFMinMaxModes: missing symbol\n");
    return false;
  }
  auto b64 = [](double x) {
    u64 u = 0;
    memcpy(&u, &x, sizeof u);
    return u;
  };
  double pz = 0.0, nz = -0.0, nan = std::nan("");
  u64 s64 = 1ull << 63;
  if (b64(fmin_ord(nz, pz)) != 0 || b64(fmin_ord(pz, nz)) != s64 || fmin_ord(nan, 1.0) != 1.0 || !std::isnan(fmin_ord(1.0, nan)))
    return fprintf(stderr, "testFMinMaxModes: fmin_ord failed\n"), false;
  if (b64(fmax_ord(nz, pz)) != 0 || b64(fmax_ord(pz, nz)) != s64 || fmax_ord(nan, 1.0) != 1.0 || !std::isnan(fmax_ord(1.0, nan)))
    return fprintf(stderr, "testFMinMaxModes: fmax_ord failed\n"), false;
  if (b64(fmin_num(nz, pz)) != s64 || b64(fmin_num(pz, nz)) != s64 || fmin_num(nan, 1.0) != 1.0 || fmin_num(1.0, nan) != 1.0 || !std::isnan(fmin_num(nan, nan)))
    return fprintf(stderr, "testFMinMaxModes: fmin_num failed\n"), false;
  if (b64(fmax_num(nz, pz)) != 0 || b64(fmax_num(pz, nz)) != 0 || fmax_num(nan, 1.0) != 1.0 || fmax_num(1.0, nan) != 1.0 || !std::isnan(fmax_num(nan, nan)))
    return fprintf(stderr, "testFMinMaxModes: fmax_num failed\n"), false;
  if (b64(fmin_ieee(nz, pz)) != s64 || b64(fmin_ieee(pz, nz)) != s64 || !std::isnan(fmin_ieee(nan, 1.0)) || !std::isnan(fmin_ieee(1.0, nan)))
    return fprintf(stderr, "testFMinMaxModes: fmin_ieee failed\n"), false;
  if (b64(fmax_ieee(nz, pz)) != 0 || b64(fmax_ieee(pz, nz)) != 0 || !std::isnan(fmax_ieee(nan, 1.0)) || !std::isnan(fmax_ieee(1.0, nan)))
    return fprintf(stderr, "testFMinMaxModes: fmax_ieee failed\n"), false;
  // IEEE 754-2019 9.6: a signaling NaN gives a quiet one
  const u64 quiet = 1ull << 51, sbits = 0x7FFull << 52 | 1ull << 50;
  double snan = 0;
  memcpy(&snan, &sbits, sizeof snan);
  for (auto fn : {fmin_ieee, fmax_ieee})
    if (!(b64(fn(snan, 1.0)) & quiet) || !(b64(fn(1.0, snan)) & quiet) || !std::isnan(fn(snan, 1.0)) || !std::isnan(fn(1.0, snan)))
      return fprintf(stderr, "testFMinMaxModes: signaling NaN\n"), false;
  float fnan = std::nanf("");
  if (fminf_num(fnan, 2.0f) != 2.0f || fminf_num(2.0f, fnan) != 2.0f || !std::isnan(fmaxf_ieee(fnan, 2.0f)) || !std::isnan(fmaxf_ieee(2.0f, fnan)))
    return fprintf(stderr, "testFMinMaxModes: f32 failed\n"), false;
  return true;
}

static bool testJitFeatures(Target& T) {
  // 1. Op::Safepoint stackmaps (register + spilled roots) + CompileOptions::jitFast
  {
    IRModule M;
    M.wordBits = T.wordBits();
    M.ptrBits = T.ptrBits();
    M.bigEndian = T.bigEndian;
    M.cc = T.cc;

    IRFunc* probe = addFunc(M, "sp_probe", IT_VOID, {}, false);
    IRFunc* f = addFunc(M, "sp_test", IT_W, {IT_W, IT_W, IT_W, IT_W, IT_W, IT_W}, true);
    Block* b = f->newBlock(nullptr);
    Inst* args[6];
    for (u32 i = 0; i < 6; i++) {
      args[i] = f->newInst(Op::Arg, IT_W, b);
      args[i]->imm = i;
      b->insts.push(args[i]);
    }
    // Derive 4 more live values so 10 values stay live across the call (forces spills on x86-64).
    Inst* vals[10];
    for (u32 i = 0; i < 6; i++)
      vals[i] = args[i];
    for (u32 i = 0; i < 4; i++) {
      vals[6 + i] = f->newInst(Op::Add, IT_W, b, IRFunc::zeroLoc, args[i], args[i + 1]);
      b->insts.push(vals[6 + i]);
    }
    Inst* c = f->newInst(Op::Call, IT_VOID, b);
    c->imm = probe->index;
    b->insts.push(c);
    Inst* sp = f->newInst(Op::Safepoint, IT_VOID, b);
    sp->imm = 42;
    for (u32 i = 0; i < 10; i++)
      addArg(sp, vals[i]);
    b->insts.push(sp);
    Inst* acc = vals[0];
    for (u32 i = 1; i < 10; i++) {
      acc = f->newInst(Op::Add, IT_W, b, IRFunc::zeroLoc, acc, vals[i]);
      b->insts.push(acc);
    }
    b->insts.push(f->newInst(Op::Ret, IT_VOID, b, IRFunc::zeroLoc, acc));

    Vec<JitSym> syms;
    syms.push(JitSym{"sp_probe", (void*)&safepointProbe});
    CompileOptions opt;
    opt.optLevel = 2;
    opt.jitFast = true;
    JitImage img;
    Obj o;
    StrBuf err;
    if (!jitCompileIR(M, T, opt, img, o, &err, &syms))
      return fprintf(stderr, "testJitFeatures(safepoint) compile failed: %s\n", err.c_str()), false;
    auto fn = (intptr_t (*)(intptr_t, intptr_t, intptr_t, intptr_t, intptr_t, intptr_t))img.lookup(o, "sp_test");
    if (!fn)
      return fprintf(stderr, "testJitFeatures(safepoint): missing sp_test\n"), false;
    gSafepointPc = nullptr;
    gSafepointImg = &img, gSafepointObj = &o;
    intptr_t got = fn(1, 2, 3, 4, 5, 6);
    intptr_t want = (1 + 2 + 3 + 4 + 5 + 6) + (3 + 5 + 7 + 9);
    if (got != want)
      return fprintf(stderr, "testJitFeatures(safepoint): got %lld want %lld\n", (long long)got, (long long)want), false;
    if (!o.safepoints.n || o.safepoints[0].id != 42 || o.safepoints[0].locCnt != 10)
      return fprintf(stderr, "testJitFeatures(safepoint): bad table n=%u\n", o.safepoints.n), false;
    const SafepointEntry* e = img.lookupSafepoint(o, gSafepointPc);
    if (o.safepoints.n != 1 || !e || e->id != 42 || e->locCnt != 10)
      return fprintf(stderr, "testJitFeatures(safepoint): bad lookup n=%u off=%u pc=%p\n", o.safepoints.n, o.safepoints[0].off, gSafepointPc), false;
    u32 nReg = 0, nSlot = 0;
    for (u32 k = 0; k < o.safepoints[0].locCnt; k++) {
      const SafepointLoc& loc = o.safepointLocs[o.safepoints[0].locOff + k];
      if (loc.kind == 0)
        nReg++;
      else if (loc.kind == 1)
        nSlot++;
#if defined(__x86_64__) || defined(__i386__)
      const intptr_t value = k < 6 ? k + 1 : 2 * k - 9;
      if (loc.kind == 1 && gSafepointSlot[k] != value)
        return fprintf(stderr, "testJitFeatures(safepoint): value %u is %lld, not %lld\n", k, (long long)gSafepointSlot[k], (long long)value), false;
#endif
    }
    if (nReg + nSlot != 10 || nReg == 0)
      return fprintf(stderr, "testJitFeatures(safepoint): locs reg=%u slot=%u\n", nReg, nSlot), false;
  }

  // 2. Shared JitCodeCache + cross-bundle direct call + patchGot / jitPatchRel32
  {
    JitCodeCache cache;
    CompileOptions opt;
    opt.optLevel = 2;
    opt.jitFast = true;

    // Bundle 1 in cache: i64 callee1(i64 x) { return x + 100; }
    JitImage img1;
    Obj o1;
    void* fn1Ptr = nullptr;
    {
      IRModule M;
      M.wordBits = T.wordBits();
      M.ptrBits = T.ptrBits();
      M.bigEndian = T.bigEndian;
      M.cc = T.cc;
      IRFunc* f = addFunc(M, "callee1", IT_W, {IT_W}, true);
      Block* b = f->newBlock(nullptr);
      Inst* x = f->newInst(Op::Arg, IT_W, b);
      b->insts.push(x);
      Inst* s = f->newInst(Op::Add, IT_W, b, IRFunc::zeroLoc, x, f->newConst(100, IT_W, b));
      b->insts.push(s);
      b->insts.push(f->newInst(Op::Ret, IT_VOID, b, IRFunc::zeroLoc, s));
      StrBuf err;
      if (!jitCompileIR(M, T, opt, img1, o1, &err, nullptr, nullptr, &cache))
        return fprintf(stderr, "testJitFeatures(cache1) failed: %s\n", err.c_str()), false;
      fn1Ptr = img1.lookup(o1, "callee1");
      if (!fn1Ptr || !img1.fromCache)
        return fprintf(stderr, "testJitFeatures(cache1): not in cache\n"), false;
    }

    // Bundle 2 in same cache: calls callee1 (direct rel32 on x86-64!) AND calls patch_fn (via GOT or rel32)
    JitImage img2;
    Obj o2;
    {
      IRModule M;
      M.wordBits = T.wordBits();
      M.ptrBits = T.ptrBits();
      M.bigEndian = T.bigEndian;
      M.cc = T.cc;
      IRFunc* e1 = addFunc(M, "callee1", IT_W, {IT_W}, false);
      IRFunc* ep = addFunc(M, "patch_fn", IT_W, {IT_W}, false);
      IRFunc* f = addFunc(M, "caller2", IT_W, {IT_W}, true);
      Block* b = f->newBlock(nullptr);
      Inst* x = f->newInst(Op::Arg, IT_W, b);
      b->insts.push(x);
      Inst* r1 = f->newInst(Op::Call, IT_W, b, IRFunc::zeroLoc, x);
      r1->imm = e1->index;
      b->insts.push(r1);
      Inst* r2 = f->newInst(Op::Call, IT_W, b, IRFunc::zeroLoc, r1);
      r2->imm = ep->index;
      b->insts.push(r2);
      b->insts.push(f->newInst(Op::Ret, IT_VOID, b, IRFunc::zeroLoc, r2));

      Vec<JitSym> syms;
      syms.push(JitSym{"callee1", fn1Ptr, true});
      syms.push(JitSym{"patch_fn", (void*)&patchTargetA});
      StrBuf err;
      if (!jitCompileIR(M, T, opt, img2, o2, &err, &syms, nullptr, &cache))
        return fprintf(stderr, "testJitFeatures(cache2) failed: %s\n", err.c_str()), false;
      auto fn2 = (intptr_t (*)(intptr_t))img2.lookup(o2, "caller2");
      if (!fn2 || fn2(5) != 115)
        return fprintf(stderr, "testJitFeatures(cache2): got %lld want 115\n", fn2 ? (long long)fn2(5) : -1ll), false;
#if defined(__x86_64__) && defined(__linux__)
      // Near-text JitCodeCache hint puts both cross-bundle and host C++ calls within +/-1 GB: both are direct, and
      // only the one that can be patched has a slot for targets out of reach
      if (img2.extGot.n != 1 || img2.extRel32.n < 2)
        return fprintf(stderr, "testJitFeatures(near-text): extGot=%u extRel32=%u\n", img2.extGot.n, img2.extRel32.n), false;
#endif
      // Live patch patch_fn -> patchTargetB via unified patchCall() (handles both GOT and direct rel32 sites).
      if (!img2.patchCall("patch_fn", (void*)&patchTargetB) || fn2(5) != 315)
        return fprintf(stderr, "testJitFeatures(patchCall): got %lld want 315\n", (long long)fn2(5)), false;

      // A target that a direct call does not reach: an image of its own lies far from the program's text
      IRModule farM;
      farM.wordBits = T.wordBits();
      farM.ptrBits = T.ptrBits();
      farM.bigEndian = T.bigEndian;
      farM.cc = T.cc;
      IRFunc* ff = addFunc(farM, "far_fn", IT_W, {IT_W}, true);
      Block* fb = ff->newBlock(nullptr);
      Inst* fx = ff->newInst(Op::Arg, IT_W, fb);
      fb->insts.push(fx);
      Inst* fr = ff->newInst(Op::Mul, IT_W, fb, IRFunc::zeroLoc, fx, ff->newConst(7, IT_W, fb));
      fb->insts.push(fr);
      fb->insts.push(ff->newInst(Op::Ret, IT_VOID, fb, IRFunc::zeroLoc, fr));
      JitImage farImg;
      Obj farObj;
      if (!jitCompileIR(farM, T, opt, farImg, farObj, &err))
        return fprintf(stderr, "testJitFeatures(far) failed: %s\n", err.c_str()), false;
      void* farFn = farImg.lookup(farObj, "far_fn");
      if (!img2.patchCall("patch_fn", farFn) || fn2(5) != 735)
        return fprintf(stderr, "testJitFeatures(far target): got %lld want 735\n", (long long)fn2(5)), false;
      if (!img2.patchCall("patch_fn", (void*)&patchTargetB) || fn2(5) != 315)
        return fprintf(stderr, "testJitFeatures(near again): got %lld want 315\n", (long long)fn2(5)), false;
    }
  }

  // 3. CALL_TAIL (guaranteed tail call even with escaping stack slot) + NaN-box high-bit tag compare folding
  {
    IRModule M;
    M.wordBits = T.wordBits();
    M.ptrBits = T.ptrBits();
    M.bigEndian = T.bigEndian;
    M.cc = T.cc;
    IRFunc* eTouch = addFunc(M, "touch_slot", IT_W, {IT_W}, false);
    IRFunc* eTail = addFunc(M, "tail_callee", IT_W, {IT_W, IT_W}, false);
    IRFunc* f = addFunc(M, "tail_with_slot", IT_W, {IT_W, IT_W}, true);
    Block* b = f->newBlock(nullptr);
    Inst* a = f->newInst(Op::Arg, IT_W, b);
    a->imm = 0;
    b->insts.push(a);
    Inst* bp = f->newInst(Op::Arg, IT_W, b);
    bp->imm = 1;
    b->insts.push(bp);
    u32 sl = f->slots.n;
    f->slots.push(Slot{8, 8});
    Inst* sp = f->newInst(Op::Slot, IT_W, b);
    sp->imm = sl;
    b->insts.push(sp);
    Inst* st = f->newInst(Op::Store, IT_VOID, b, IRFunc::zeroLoc, sp, a);
    st->size = (u8)(M.wordBits / 8);
    b->insts.push(st);
    Inst* v = f->newInst(Op::Call, IT_W, b, IRFunc::zeroLoc, sp);
    v->imm = eTouch->index;
    b->insts.push(v);
    Inst* tc = f->newInst(Op::Call, IT_W, b, IRFunc::zeroLoc, v, bp);
    tc->imm = eTail->index;
    tc->aux = CALL_TAIL;
    b->insts.push(tc);
    b->insts.push(f->newInst(Op::Ret, IT_VOID, b, IRFunc::zeroLoc, tc));

    // NaN-box high-bit tag compare folding (64-bit): ((x & 0xffff000000000000) == 0xfff9000000000000)
    if (M.wordBits == 64) {
      IRFunc* ft = addFunc(M, "is_int_tag", IT_W, {IT_W}, true);
      Block* bt = ft->newBlock(nullptr);
      Inst* x = ft->newInst(Op::Arg, IT_W, bt);
      bt->insts.push(x);
      Inst* msk = ft->newInst(Op::And, IT_W, bt, IRFunc::zeroLoc, x, ft->newConst((i64)0xffff000000000000ull, IT_W, bt));
      bt->insts.push(msk);
      Inst* eq = ft->newInst(Op::Eq, IT_W, bt, IRFunc::zeroLoc, msk, ft->newConst((i64)0xfff9000000000000ull, IT_W, bt));
      bt->insts.push(eq);
      bt->insts.push(ft->newInst(Op::Ret, IT_VOID, bt, IRFunc::zeroLoc, eq));
    }

    // Inlined CALL_TAIL callee must not sibling-tail-call with a tagged local slot pointer
    IRFunc* eReadTagged = addFunc(M, "read_tagged_slot", IT_W, {IT_W}, false);
    IRFunc* fFwd = addFunc(M, "tail_forward", IT_W, {IT_W}, false);
    {
      Block* bf = fFwd->newBlock(nullptr);
      Inst* p = fFwd->newInst(Op::Arg, IT_W, bf);
      bf->insts.push(p);
      Inst* c = fFwd->newInst(Op::Call, IT_W, bf, IRFunc::zeroLoc, p);
      c->imm = eReadTagged->index;
      c->aux = CALL_TAIL;
      bf->insts.push(c);
      bf->insts.push(fFwd->newInst(Op::Ret, IT_VOID, bf, IRFunc::zeroLoc, c));
    }
    auto makeTaggedSlotCaller = [&](const char* name, u32 calleeIdx, u32 callAux) {
      IRFunc* fc = addFunc(M, name, IT_W, {IT_W}, true);
      Block* bc = fc->newBlock(nullptr);
      Inst* x = fc->newInst(Op::Arg, IT_W, bc);
      bc->insts.push(x);
      u32 s = fc->slots.n;
      fc->slots.push(Slot{8, 8});
      Inst* sp = fc->newInst(Op::Slot, IT_W, bc);
      sp->imm = s;
      bc->insts.push(sp);
      Inst* st = fc->newInst(Op::Store, IT_VOID, bc, IRFunc::zeroLoc, sp, x);
      st->size = (u8)(M.wordBits / 8);
      bc->insts.push(st);
      i64 tag = M.wordBits == 64 ? (i64)0xfffe000000000000ull : 1;
      Inst* tagged = fc->newInst(Op::Or, IT_W, bc, IRFunc::zeroLoc, sp, fc->newConst(tag, IT_W, bc));
      bc->insts.push(tagged);
      Inst* c = fc->newInst(Op::Call, IT_W, bc, IRFunc::zeroLoc, tagged);
      c->imm = calleeIdx;
      c->aux = callAux;
      bc->insts.push(c);
      bc->insts.push(fc->newInst(Op::Ret, IT_VOID, bc, IRFunc::zeroLoc, c));
    };
    makeTaggedSlotCaller("inlined_tail_tagged_slot", fFwd->index, 0);
    makeTaggedSlotCaller("direct_tail_tagged_slot", eReadTagged->index, CALL_TAIL);

    Vec<JitSym> syms;
    syms.push(JitSym{"touch_slot", (void*)&touchSlot});
    syms.push(JitSym{"tail_callee", (void*)&tailCallee});
    syms.push(JitSym{"read_tagged_slot", (void*)&readTaggedSlot});
    CompileOptions opt;
    opt.optLevel = 2;
    JitImage img;
    Obj o;
    StrBuf err;
    if (!jitCompileIR(M, T, opt, img, o, &err, &syms))
      return fprintf(stderr, "testJitFeatures(tail/tag) failed: %s\n", err.c_str()), false;
    auto fnTail = (intptr_t (*)(intptr_t, intptr_t))img.lookup(o, "tail_with_slot");
    if (!fnTail || fnTail(6, 5) != 47)
      return fprintf(stderr, "testJitFeatures(CALL_TAIL): got %lld want 47\n", fnTail ? (long long)fnTail(6, 5) : -1ll), false;
    auto fnInlTag = (intptr_t (*)(intptr_t))img.lookup(o, "inlined_tail_tagged_slot");
    if (!fnInlTag || fnInlTag(42) != 49)
      return fprintf(stderr, "testJitFeatures(inlined CALL_TAIL tagged slot): got %lld want 49\n", fnInlTag ? (long long)fnInlTag(42) : -1ll), false;
    auto fnDirTag = (intptr_t (*)(intptr_t))img.lookup(o, "direct_tail_tagged_slot");
    if (!fnDirTag || fnDirTag(42) != 49)
      return fprintf(stderr, "testJitFeatures(direct CALL_TAIL tagged slot): got %lld want 49\n", fnDirTag ? (long long)fnDirTag(42) : -1ll), false;
    if (M.wordBits == 64) {
      auto fnTag = (intptr_t (*)(intptr_t))img.lookup(o, "is_int_tag");
      if (!fnTag || fnTag((intptr_t)0xfff900000000002aull) != 1 || fnTag((intptr_t)0xfffa00000000002aull) != 0 || fnTag(42) != 0)
        return fprintf(stderr, "testJitFeatures(tag_fold) failed\n"), false;
    }
  }

  // 4. 4-lane IT_VF64 VPack + VExtract + per-function IRFunc::contract on host extensions
  {
    std::unique_ptr<Target> Tw(targetByName(hostTarget()));
    enableHostExts(*Tw, true);
    IRModule M;
    M.wordBits = Tw->wordBits();
    M.ptrBits = Tw->ptrBits();
    M.bigEndian = Tw->bigEndian;
    M.cc = Tw->cc;

    bool has4f64 = (Tw->features & FT_VEC) && Tw->vec.width(IT_VF64) >= 32;
    if (has4f64) {
      IRFunc* f = addFunc(M, "vpack4_sum", IT_F64, {IT_F64, IT_F64, IT_F64, IT_F64}, true);
      Block* b = f->newBlock(nullptr);
      Inst* a[4];
      for (u32 i = 0; i < 4; i++) {
        a[i] = f->newInst(Op::Arg, IT_F64, b);
        a[i]->imm = i;
        b->insts.push(a[i]);
      }
      Inst* vp = f->newInst(Op::VPack, IT_VF64, b);
      for (u32 i = 0; i < 4; i++)
        addArg(vp, a[i]);
      b->insts.push(vp);
      Inst* doubled = f->newInst(Op::FAdd, IT_VF64, b, IRFunc::zeroLoc, vp, vp);
      b->insts.push(doubled);
      Inst* sum = nullptr;
      for (u32 i = 0; i < 4; i++) {
        Inst* ex = f->newInst(Op::VExtract, IT_F64, b, IRFunc::zeroLoc, doubled);
        ex->imm = i;
        ex->size = 8;
        b->insts.push(ex);
        sum = sum ? (b->insts.push(f->newInst(Op::FAdd, IT_F64, b, IRFunc::zeroLoc, sum, ex)), b->insts.back()) : ex;
      }
      b->insts.push(f->newInst(Op::Ret, IT_VOID, b, IRFunc::zeroLoc, sum));
    }

    // Per-function contract override: fma_on (contract=1) vs fma_off (contract=0)
    auto addFma = [&](const char* name, i8 contract) {
      IRFunc* f = addFunc(M, name, IT_F64, {IT_F64, IT_F64, IT_F64}, true);
      f->contract = contract;
      Block* b = f->newBlock(nullptr);
      Inst* x = f->newInst(Op::Arg, IT_F64, b);
      x->imm = 0;
      b->insts.push(x);
      Inst* y = f->newInst(Op::Arg, IT_F64, b);
      y->imm = 1;
      b->insts.push(y);
      Inst* z = f->newInst(Op::Arg, IT_F64, b);
      z->imm = 2;
      b->insts.push(z);
      Inst* p = f->newInst(Op::FMul, IT_F64, b, IRFunc::zeroLoc, x, y);
      b->insts.push(p);
      Inst* s = f->newInst(Op::FAdd, IT_F64, b, IRFunc::zeroLoc, p, z);
      b->insts.push(s);
      b->insts.push(f->newInst(Op::Ret, IT_VOID, b, IRFunc::zeroLoc, s));
    };
    addFma("fma_on", 1);
    addFma("fma_off", 0);

    CompileOptions opt;
    opt.optLevel = 2;
    opt.contract = false;  // module default OFF; fma_on overrides ON
    JitImage img;
    Obj o;
    StrBuf err;
    if (!jitCompileIR(M, *Tw, opt, img, o, &err))
      return fprintf(stderr, "testJitFeatures(vpack4/contract) failed: %s\n", err.c_str()), false;
    if (has4f64) {
      auto fn = (double (*)(double, double, double, double))img.lookup(o, "vpack4_sum");
      double got = fn ? fn(1.5, 2.25, -4.0, 10.75) : 0.0;
      if (!fn || std::fabs(got - 21.0) > 1e-12)
        return fprintf(stderr, "testJitFeatures(vpack4): got %.12f want 21.0\n", got), false;
    }
    auto fnOn = (double (*)(double, double, double))img.lookup(o, "fma_on");
    auto fnOff = (double (*)(double, double, double))img.lookup(o, "fma_off");
    if (!fnOn || !fnOff)
      return fprintf(stderr, "testJitFeatures(contract): missing fma_on/fma_off\n"), false;
    double a = 1.0 + 1e-10, b = 1.0 - 1e-10, c = -1.0;
    double rOff = fnOff(a, b, c), rOn = fnOn(a, b, c);
    // Unfused (a*b) rounds to 1.0 - 1e-20 == 1.0, so rOff == 0.0; fused FMA preserves -1e-20!
    if (rOff != 0.0)
      return fprintf(stderr, "testJitFeatures(fma_off): got %.17g want 0.0\n", rOff), false;
    if ((Tw->features & FT_FMA) && std::fabs(rOn - (-1e-20)) > 1e-25)
      return fprintf(stderr, "testJitFeatures(fma_on): got %.17g want -1e-20\n", rOn), false;
  }
  return true;
}

// --- Phase 2 structural JIT tests ---

#if defined(__x86_64__) && !defined(_WIN32)
static int64_t ccJitHelper(int64_t a, int64_t b) {
  // Exercise XMM aligned stack access to verify RSP 16-byte alignment on entry.
  volatile double x = (double)a * 1.5 + (double)b;
  return a * 3 + b + (int64_t)(x - x);
}

static int64_t callCCJit8(void* fn, const int64_t args[8]) {
  int64_t ret;
  // C->JIT trampoline contract on x86-64:
  // Saves/restores rbp, rbx, r12..r15 (CC_JIT may allocate rbp), passes args[0..7]
  // in rdi, rsi, rdx, rcx, r8, r9, r10, r11, and calls fn with RSP % 16 == 8 at entry.
  __asm__ volatile(
      "pushq %%rbp\n\t"
      "pushq %%rbx\n\t"
      "pushq %%r12\n\t"
      "pushq %%r13\n\t"
      "pushq %%r14\n\t"
      "pushq %%r15\n\t"  // 6 pushes = 48 bytes -> RSP 16-byte aligned before call
      "movq %1, %%rax\n\t"
      "movq %2, %%r15\n\t"
      "movq 0(%%r15), %%rdi\n\t"
      "movq 8(%%r15), %%rsi\n\t"
      "movq 16(%%r15), %%rdx\n\t"
      "movq 24(%%r15), %%rcx\n\t"
      "movq 32(%%r15), %%r8\n\t"
      "movq 40(%%r15), %%r9\n\t"
      "movq 48(%%r15), %%r10\n\t"
      "movq 56(%%r15), %%r11\n\t"
      "callq *%%rax\n\t"
      "popq %%r15\n\t"
      "popq %%r14\n\t"
      "popq %%r13\n\t"
      "popq %%r12\n\t"
      "popq %%rbx\n\t"
      "popq %%rbp\n\t"
      : "=&a"(ret)
      : "r"(fn), "r"(args)
      : "rdi", "rsi", "rdx", "rcx", "r8", "r9", "r10", "r11", "memory", "cc",
        "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7",
        "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15");
  return ret;
}

static bool testPhase2CCJit(Target& T) {
  if (T.elfMachine != EM_X86_64)
    return true;
  IRModule M;
  M.wordBits = T.wordBits();
  M.ptrBits = T.ptrBits();
  M.cc = T.cc;

  // Normal SysV C helper: int64_t cc_jit_helper(int64_t, int64_t)
  IRFunc* helper = addFunc(M, "cc_jit_helper", IT_W, {IT_W, IT_W}, false);

  // Leaf CC_JIT callee: takes 8 args in rdi,rsi,rdx,rcx,r8,r9,r10,r11, zero frame.
  IRFunc* f2 = addFunc(M, "jit_leaf8", IT_W, {IT_W, IT_W, IT_W, IT_W, IT_W, IT_W, IT_W, IT_W}, true);
  f2->abi.cc = CC_JIT;
  {
    Block* b = f2->newBlock(nullptr);
    Inst* a[8];
    for (u32 k = 0; k < 8; k++) {
      a[k] = f2->emitEnd(b, Op::Arg, IT_W);
      a[k]->imm = k;
    }
    // Weighted sum: sum_{k=0..7} (k+1) * a[k]
    Inst* acc = a[0];
    for (u32 k = 1; k < 8; k++) {
      Inst* c = f2->emitConstEnd(b, (i64)(k + 1), IT_W);
      Inst* p = f2->emitEnd(b, Op::Mul, IT_W, IRFunc::zeroLoc, a[k], c);
      acc = f2->emitEnd(b, Op::Add, IT_W, IRFunc::zeroLoc, acc, p);
    }
    f2->emitEnd(b, Op::Ret, IT_VOID, IRFunc::zeroLoc, acc);
  }

  // CC_JIT caller: calls C helper(a0, a7) while keeping a0..a7 live, then CALL_TAIL -> f2!
  IRFunc* f1 = addFunc(M, "jit_chain8", IT_W, {IT_W, IT_W, IT_W, IT_W, IT_W, IT_W, IT_W, IT_W}, true);
  f1->abi.cc = CC_JIT;
  {
    Block* b = f1->newBlock(nullptr);
    Inst* a[8];
    for (u32 k = 0; k < 8; k++) {
      a[k] = f1->emitEnd(b, Op::Arg, IT_W);
      a[k]->imm = k;
    }
    Inst* h = f1->emitEnd(b, Op::Call, IT_W, IRFunc::zeroLoc, a[0], a[7]);
    h->imm = helper->index;
    Inst* targs[8];
    for (u32 k = 0; k < 7; k++) {
      Inst* c = f1->emitConstEnd(b, (i64)(k + 1), IT_W);
      targs[k] = f1->emitEnd(b, Op::Add, IT_W, IRFunc::zeroLoc, a[k], c);
    }
    targs[7] = h;
    Inst* tail = f1->emitEnd(b, Op::Call, IT_W);
    tail->imm = f2->index;
    tail->aux = CALL_TAIL;
    for (u32 k = 0; k < 8; k++)
      addArg(tail, targs[k]);
    f1->emitEnd(b, Op::Ret, IT_VOID, IRFunc::zeroLoc, tail);
  }

  // Zero-frame CC_JIT -> CC_JIT direct tail-call chain (must emit bare E9 jmp, no push/pop)
  IRFunc* f0 = addFunc(M, "jit_zeroframe_tail", IT_W, {IT_W, IT_W, IT_W, IT_W, IT_W, IT_W, IT_W, IT_W}, true);
  f0->abi.cc = CC_JIT;
  {
    Block* b = f0->newBlock(nullptr);
    Inst* a[8];
    for (u32 k = 0; k < 8; k++) {
      a[k] = f0->emitEnd(b, Op::Arg, IT_W);
      a[k]->imm = k;
    }
    Inst* tail = f0->emitEnd(b, Op::Call, IT_W);
    tail->imm = f2->index;
    tail->aux = CALL_TAIL;
    for (u32 k = 0; k < 8; k++)
      addArg(tail, a[k]);
    f0->emitEnd(b, Op::Ret, IT_VOID, IRFunc::zeroLoc, tail);
  }

  Vec<JitSym> syms;
  syms.push(JitSym{"cc_jit_helper", (void*)ccJitHelper});
  CompileOptions opt;
  opt.optLevel = 2;
  opt.noInline = true;
  JitImage img;
  Obj o;
  StrBuf err;
  if (!jitCompileIR(M, T, opt, img, o, &err, &syms)) {
    fprintf(stderr, "testPhase2CCJit compile failed: %s\n", err.c_str());
    return false;
  }
  // Verify f0 has zero frame and ends with bare 5-byte E9 jmp (<= 8 bytes total)
  const ObjFunc& of0 = o.funcs[f0->index];
  if (of0.size != 5 || o.text[of0.off] != 0xE9) {
    fprintf(stderr, "testPhase2CCJit: expected bare 5-byte E9 tail jmp for jit_zeroframe_tail, got size=%u op=0x%02x\n",
            of0.size, of0.size ? o.text[of0.off] : 0u);
    return false;
  }

  void* fnChain = img.lookup(o, "jit_chain8");
  void* fnZero = img.lookup(o, "jit_zeroframe_tail");
  if (!fnChain || !fnZero)
    return fprintf(stderr, "testPhase2CCJit: lookup failed\n"), false;

  int64_t in[8] = {10, 20, 30, 40, 50, 60, 70, 80};
  int64_t hres = ccJitHelper(in[0], in[7]);
  int64_t wantChain = 1 * (in[0] + 1) + 2 * (in[1] + 2) + 3 * (in[2] + 3) + 4 * (in[3] + 4) +
                      5 * (in[4] + 5) + 6 * (in[5] + 6) + 7 * (in[6] + 7) + 8 * hres;
  int64_t gotChain = callCCJit8(fnChain, in);
  if (gotChain != wantChain) {
    fprintf(stderr, "testPhase2CCJit(chain8): got %lld want %lld\n", (long long)gotChain, (long long)wantChain);
    return false;
  }
  int64_t wantZero = 1 * in[0] + 2 * in[1] + 3 * in[2] + 4 * in[3] + 5 * in[4] + 6 * in[5] + 7 * in[6] + 8 * in[7];
  int64_t gotZero = callCCJit8(fnZero, in);
  if (gotZero != wantZero) {
    fprintf(stderr, "testPhase2CCJit(zeroframe): got %lld want %lld\n", (long long)gotZero, (long long)wantZero);
    return false;
  }

  // Also verify ARM64 CC_JIT 10-arg codegen compiles cleanly (cross-target)
  if (std::unique_ptr<Target> Tarm{targetByName("arm64")}) {
    IRModule Ma;
    Ma.wordBits = 64;
    Ma.ptrBits = 64;
    Ma.cc = Tarm->cc;
    IRFunc* fa = addFunc(Ma, "arm_jit10", IT_W,
                         {IT_W, IT_W, IT_W, IT_W, IT_W, IT_W, IT_W, IT_W, IT_W, IT_W}, true);
    fa->abi.cc = CC_JIT;
    Block* ba = fa->newBlock(nullptr);
    Inst* sum = nullptr;
    for (u32 k = 0; k < 10; k++) {
      Inst* p = fa->emitEnd(ba, Op::Arg, IT_W);
      p->imm = k;
      sum = sum ? fa->emitEnd(ba, Op::Add, IT_W, IRFunc::zeroLoc, sum, p) : p;
    }
    fa->emitEnd(ba, Op::Ret, IT_VOID, IRFunc::zeroLoc, sum);
    Obj oa;
    if (!jitCompileFunc(Ma, fa, *Tarm, oa, 2) || !oa.funcs[fa->index].emitted) {
      fprintf(stderr, "testPhase2CCJit(arm64 10-arg): compile failed\n");
      return false;
    }
  }
  return true;
}
#endif

static bool testPhase2FastCompileFunc(Target& T) {
  static const int levels[] = {-1, 0, 1, 2};
  for (int lvl : levels) {
    IRModule M;
    M.wordBits = T.wordBits();
    M.ptrBits = T.ptrBits();
    M.cc = T.cc;
    IRFunc* f = addFunc(M, "sum_loop", IT_W, {IT_W}, true);
    Block* entry = f->newBlock(nullptr);
    Block* loop = f->newBlock(nullptr);
    Block* done = f->newBlock(nullptr);
    Inst* n = f->emitEnd(entry, Op::Arg, IT_W);
    n->imm = 0;
    Inst* z = f->emitConstEnd(entry, 0, IT_W);
    irEmitBr(f, entry, loop, IRFunc::zeroLoc);

    Inst* iv = f->emitEnd(loop, Op::Phi, IT_W);
    Inst* acc = f->emitEnd(loop, Op::Phi, IT_W);
    Inst* one = f->emitConstEnd(loop, 1, IT_W);
    Inst* acc2 = f->emitEnd(loop, Op::Add, IT_W, IRFunc::zeroLoc, acc, iv);
    Inst* iv2 = f->emitEnd(loop, Op::Add, IT_W, IRFunc::zeroLoc, iv, one);
    Inst* cmp = f->emitEnd(loop, Op::LtS, IT_W, IRFunc::zeroLoc, iv2, n);
    irEmitCondBr(f, loop, cmp, loop, done, IRFunc::zeroLoc);
    addArg(iv, z);
    addArg(iv, iv2);
    addArg(acc, z);
    addArg(acc, acc2);

    f->emitEnd(done, Op::Ret, IT_VOID, IRFunc::zeroLoc, acc2);

    Obj o;
    if (!jitCompileFunc(M, f, T, o, lvl)) {
      fprintf(stderr, "testPhase2FastCompileFunc(level=%d) failed\n", lvl);
      return false;
    }
    JitImage img;
    img.load(o, T, false);
    auto fn = (intptr_t (*)(intptr_t))img.lookup(o, "sum_loop");
    intptr_t got = fn ? fn(100) : -1;
    if (got != 4950) {
      fprintf(stderr, "testPhase2FastCompileFunc(level=%d): got %lld want 4950\n", lvl, (long long)got);
      return false;
    }
  }
  return true;
}

// a module of T's with one function, whose body build makes, compiled and loaded into img; null on failure
template <class F>
static void* jitOne(Target& T, IRModule& M, JitImage& img, Obj& o, int lvl, u8 ret, std::initializer_list<u8> params, F build,
                    const Vec<JitSym>* syms = nullptr) {
  M.wordBits = T.wordBits();
  M.ptrBits = T.ptrBits();
  M.cc = T.cc;
  IRFunc* f = addFunc(M, "one", ret, params, true);
  Block* b = f->newBlock(nullptr);
  Vec<Inst*> args;
  for (u8 ty : params) {
    Inst* x = f->emitEnd(b, Op::Arg, ty);
    x->imm = args.n;
    args.push(x);
  }
  Inst* r = build(f, b, args);
  f->emitEnd(b, Op::Ret, IT_VOID, IRFunc::zeroLoc, r);
  if (!jitCompileFunc(M, f, T, o, lvl))
    return nullptr;
  img.load(o, T, false, nullptr, syms);
  return img.lookup(o, "one");
}

// what the target lacks: calls of this process's helpers
static bool testHostHelpers(Target& T) {
  const u8 I64 = T.wordBits() == 64 ? (u8)IT_W : (u8)IT_I64;
  const u64 all = T.features;
  T.features &= ~(u64)(FT_DIV | FT_REM | FT_FSQRT | FT_FMA | FT_FMAF | FT_MADD | FT_FROUND | FT_FDIV | FT_F16 | FT_F16CVT);
  const Loc& L = IRFunc::zeroLoc;
  const char* bad = nullptr;
  for (int lvl : {-1, 0, 2}) {
    {
      IRModule M;
      JitImage img;
      Obj o;
      auto fn = (double (*)(i64, i64))jitOne(T, M, img, o, lvl, IT_F64, {I64, I64}, [&](IRFunc* f, Block* b, Vec<Inst*>& x) {
        Inst* d = f->emitEnd(b, Op::IToF, IT_F64, L, f->emitEnd(b, Op::DivS, I64, L, x[0], x[1]));
        d->sign = true;
        return f->emitEnd(b, Op::FSqrt, IT_F64, L, d);
      });
      if (!fn || fn(-((i64)6 << 40), -((i64)3 << 37)) != 4)
        bad = "a root and a quotient";
    }
    for (Op div : {Op::DivS, Op::DivU}) {
      IRModule M;
      JitImage img;
      Obj o;
      auto fn = (i64 (*)(i64, i64))jitOne(T, M, img, o, lvl, I64, {I64, I64}, [&](IRFunc* f, Block* b, Vec<Inst*>& x) {
        Inst* q = f->emitEnd(b, div, I64, L, x[0], x[1]);
        return f->emitEnd(b, Op::Xor, I64, L, q, f->emitEnd(b, div == Op::DivS ? Op::RemS : Op::RemU, I64, L, x[0], x[1]));
      });
      const i64 n = ((i64)5 << 40) + 7, d = ((i64)1 << 33) + 1;
      if (!fn || fn(n, d) != ((n / d) ^ (n % d)))
        bad = "a quotient and its remainder";
    }
    for (u32 mode = 0; mode < FR_COUNT; mode++) {
      static const double want[FR_COUNT] = {2 - 2, 2 - 3, 3 - 2, 3 - 3, 2 - 2};  // of 2.5 and -2.5
      IRModule M;
      JitImage img;
      Obj o;
      auto fn = (double (*)(double, float))jitOne(T, M, img, o, lvl, IT_F64, {IT_F64, IT_F32}, [&](IRFunc* f, Block* b, Vec<Inst*>& x) {
        Inst *r = f->emitEnd(b, Op::FRound, IT_F64, L, x[0]), *s = f->emitEnd(b, Op::FRound, IT_F32, L, x[1]);
        r->imm = s->imm = mode;
        return f->emitEnd(b, Op::FAdd, IT_F64, L, r, f->emitEnd(b, Op::FConv, IT_F64, L, s));
      });
      if (!fn || fn(2.5, -2.5f) != want[mode])
        bad = "FRound";
    }
    {
      IRModule M;
      JitImage img;
      Obj o;
      auto fn = (double (*)(double, double, double))jitOne(T, M, img, o, lvl, IT_F64, {IT_F64, IT_F64, IT_F64}, [&](IRFunc* f, Block* b, Vec<Inst*>& x) {
        return f->emitEnd(b, Op::FDiv, IT_F64, L, f->emitEnd(b, Op::FMA, IT_F64, L, x[0], x[1], x[2]), x[2]);
      });
      const double e = 1.0 / (1 << 30);
      if (!fn || fn(1 + e, 1 - e, -1) != e * e)  // the product is not rounded
        bad = "FMA";
    }
    {
      IRModule M;
      JitImage img;
      Obj o;
      auto fn = (float (*)(float))jitOne(T, M, img, o, lvl, IT_F32, {IT_F32}, [&](IRFunc* f, Block* b, Vec<Inst*>& x) {
        Inst* h = f->emitEnd(b, Op::FConv, IT_F16, L, x[0]);
        return f->emitEnd(b, Op::FConv, IT_F32, L, f->emitEnd(b, Op::FAdd, IT_F16, L, h, h));
      });
      if (!fn || fn(1 + 1.0f / 4096) != 2)
        bad = "f16";
    }
  }
  T.features = all;
  if (bad)
    fprintf(stderr, "testHostHelpers: %s failed\n", bad);
  return !bad;
}

// floats where the default signature has integer registers, as parameters and as arguments
static bool testFloatsInWords(Target& T) {
  const Loc& L = IRFunc::zeroLoc;
  for (int lvl : {-1, 0, 2}) {
    IRModule M, N, W;
    JitImage img, outer, mixed;
    Obj o, p, q;
    using Ten = double (*)(double, double, double, double, double, double, double, double, double, float);
    const std::initializer_list<u8> ten = {IT_F64, IT_F64, IT_F64, IT_F64, IT_F64, IT_F64, IT_F64, IT_F64, IT_F64, IT_F32};
    auto fn = (Ten)jitOne(T, M, img, o, lvl, IT_F64, ten, [&](IRFunc* f, Block* b, Vec<Inst*>& x) {
      return f->emitEnd(b, Op::FSub, IT_F64, L, x[8], f->emitEnd(b, Op::FConv, IT_F64, L, x[9]));
    });
    if (!fn || fn(1, 2, 3, 4, 5, 6, 7, 8, 90, 100) != -10) {
      fprintf(stderr, "testFloatsInWords: parameters failed\n");
      return false;
    }
    auto two = (double (*)(int, double, float))jitOne(T, W, mixed, q, lvl, IT_F64, {IT_W, IT_F64, IT_F32}, [&](IRFunc* f, Block* b, Vec<Inst*>& x) {
      return f->emitEnd(b, Op::FSub, IT_F64, L, x[1], f->emitEnd(b, Op::FConv, IT_F64, L, x[2]));
    });
    if (!two || two(1, 90, 100) != -10) {
      fprintf(stderr, "testFloatsInWords: after an integer failed\n");
      return false;
    }
    IRFunc* g = addFunc(N, "ten", IT_F64, ten, false);
    g->imported = true;
    Vec<JitSym> syms;
    syms.push(JitSym{"ten", (void*)fn});
    auto call = (double (*)(double, float))jitOne(T, N, outer, p, lvl, IT_F64, {IT_F64, IT_F32}, [&](IRFunc* f, Block* b, Vec<Inst*>& x) {
      Inst* c = f->emitEnd(b, Op::Call, IT_F64, L);
      c->imm = g->index;
      for (u32 k = 0; k < 10; k++)
        addArg(c, x[k == 9]);
      return c; }, &syms);
    if (!call || call(3, 5) != -2) {
      fprintf(stderr, "testFloatsInWords: arguments failed\n");
      return false;
    }
  }
  return true;
}

#if defined(__x86_64__) && defined(__linux__)
static const JitImage* gTrapImg = nullptr;
static const Obj* gTrapObj = nullptr;
static void trapSigHandler(int, siginfo_t*, void* uctx) {
  ucontext_t* uc = (ucontext_t*)uctx;
  void* pc = (void*)(uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
  if (gTrapImg && gTrapObj) {
    if (const TrapSite* ts = gTrapImg->lookupTrap(*gTrapObj, pc)) {
      uc->uc_mcontext.gregs[REG_RIP] = (greg_t)(gTrapImg->L.textVA + ts->handlerOff);
      return;
    }
  }
  _exit(139);
}
#endif

static bool testPhase2PatchAndTrap(Target& T) {
  // 1. Op::PatchJmp + Obj::patchSites + jitPatchBranch
  if (T.elfMachine == EM_X86_64 || T.elfMachine == EM_AARCH64) {
    IRModule M;
    M.wordBits = T.wordBits();
    M.ptrBits = T.ptrBits();
    M.cc = T.cc;

    IRFunc* fast = addFunc(M, "fast_target", IT_W, {}, true);
    {
      Block* b = fast->newBlock(nullptr);
      fast->emitEnd(b, Op::Ret, IT_VOID, IRFunc::zeroLoc, fast->emitConstEnd(b, 999, IT_W));
    }
    IRFunc* disp = addFunc(M, "patch_dispatch", IT_W, {}, true);
    {
      Block* entry = disp->newBlock(nullptr);
      Block* fb = disp->newBlock(nullptr);
      irEmitPatchJmp(disp, entry, fb, 0x1234u);
      disp->emitEnd(fb, Op::Ret, IT_VOID, IRFunc::zeroLoc, disp->emitConstEnd(fb, 100, IT_W));
    }

    CompileOptions opt;
    opt.optLevel = 2;
    JitCodeCache cache;
    JitImage img;
    Obj o;
    StrBuf err;
    if (!jitCompileIR(M, T, opt, img, o, &err, nullptr, nullptr, &cache)) {
      fprintf(stderr, "testPhase2PatchAndTrap(PatchJmp) compile failed: %s\n", err.c_str());
      return false;
    }
    if (o.patchSites.n != 1 || o.patchSites[0].tag != 0x1234u) {
      fprintf(stderr, "testPhase2PatchAndTrap: expected 1 patchSite tag=0x1234, got n=%u\n", o.patchSites.n);
      return false;
    }
    auto fnDisp = (intptr_t (*)())img.lookup(o, "patch_dispatch");
    void* fnFast = img.lookup(o, "fast_target");
    if (!fnDisp || !fnFast)
      return fprintf(stderr, "testPhase2PatchAndTrap: lookup failed\n"), false;
    if (fnDisp() != 100) {
      fprintf(stderr, "testPhase2PatchAndTrap: before patch got %lld want 100\n", (long long)fnDisp());
      return false;
    }
    u8* site = (u8*)(uintptr_t)(img.L.textVA + o.patchSites[0].codeOff);
    if (!jitPatchBranch(site, site, fnFast)) {
      fprintf(stderr, "testPhase2PatchAndTrap: jitPatchBranch failed\n");
      return false;
    }
    if (fnDisp() != 999) {
      fprintf(stderr, "testPhase2PatchAndTrap: after patch got %lld want 999\n", (long long)fnDisp());
      return false;
    }
  }

  // 2. Op::LoadTrap / Op::StoreTrap + Obj::trapTable + live SIGSEGV recovery on x86-64 Linux
  if (T.elfMachine == EM_X86_64 || T.elfMachine == EM_AARCH64) {
    static const int levels[] = {-1, 2};
    for (int lvl : levels) {
      IRModule M;
      M.wordBits = T.wordBits();
      M.ptrBits = T.ptrBits();
      M.cc = T.cc;

      IRFunc* f = addFunc(M, "load_or_trap", IT_W, {IT_W, IT_W}, true);
      Block* entry = f->newBlock(nullptr);
      Block* trap = f->newBlock(nullptr);
      Inst* ptr = f->emitEnd(entry, Op::Arg, IT_W);
      ptr->imm = 0;
      Inst* fb = f->emitEnd(entry, Op::Arg, IT_W);
      fb->imm = 1;
      Inst* ld = f->emitEnd(entry, Op::LoadTrap, IT_W, IRFunc::zeroLoc, ptr);
      ld->size = 8;
      ld->tgt[0] = trap;
      f->emitEnd(entry, Op::Ret, IT_VOID, IRFunc::zeroLoc, ld);

      Inst* c7 = f->emitConstEnd(trap, 7, IT_W);
      Inst* res = f->emitEnd(trap, Op::Add, IT_W, IRFunc::zeroLoc, fb, c7);
      f->emitEnd(trap, Op::Ret, IT_VOID, IRFunc::zeroLoc, res);

      Obj o;
      if (!jitCompileFunc(M, f, T, o, lvl)) {
        fprintf(stderr, "testPhase2PatchAndTrap(LoadTrap lvl=%d) compile failed\n", lvl);
        return false;
      }
      if (o.trapTable.n != 1) {
        fprintf(stderr, "testPhase2PatchAndTrap(LoadTrap lvl=%d): trapTable.n=%u want 1\n", lvl, o.trapTable.n);
        return false;
      }
      JitImage img;
      img.load(o, T, false);
      auto fn = (intptr_t (*)(const int64_t*, intptr_t))img.lookup(o, "load_or_trap");
      if (!fn)
        return false;
      int64_t val = 123456;
      if (fn(&val, 42) != 123456) {
        fprintf(stderr, "testPhase2PatchAndTrap(LoadTrap lvl=%d): valid load failed\n", lvl);
        return false;
      }
      const TrapSite* ts = img.lookupTrap(o, (void*)(uintptr_t)(img.L.textVA + o.trapTable[0].faultOff));
      if (!ts || ts->handlerOff != o.trapTable[0].handlerOff) {
        fprintf(stderr, "testPhase2PatchAndTrap(LoadTrap lvl=%d): lookupTrap failed\n", lvl);
        return false;
      }
#if defined(__x86_64__) && defined(__linux__)
      gTrapImg = &img;
      gTrapObj = &o;
      struct sigaction sa = {}, oldSa = {};
      sa.sa_sigaction = trapSigHandler;
      sa.sa_flags = SA_SIGINFO;
      sigaction(SIGSEGV, &sa, &oldSa);
      intptr_t got = fn(nullptr, 42);
      sigaction(SIGSEGV, &oldSa, nullptr);
      gTrapImg = nullptr;
      gTrapObj = nullptr;
      if (got != 49) {
        fprintf(stderr, "testPhase2PatchAndTrap(LoadTrap SIGSEGV lvl=%d): got %lld want 49\n", lvl, (long long)got);
        return false;
      }
#endif
      // byte stores on both sides of it stay there, constants' and copied ones
      for (bool copied : {false, true}) {
        IRModule M2;
        JitImage img2;
        Obj o2;
        auto fn2 = (intptr_t (*)(u8*, const u8*))jitOne(T, M2, img2, o2, lvl, IT_W, {IT_W, IT_W}, [&](IRFunc* f2, Block* b, Vec<Inst*>& x) {
          Inst* mid = nullptr;
          Block* end = f2->newBlock(nullptr);
          for (i64 k = 0; k < 4; k++) {
            auto at = [&](Inst* base) { return f2->emitEnd(b, Op::Add, IT_W, IRFunc::zeroLoc, base, f2->emitConstEnd(b, k, IT_W)); };
            Inst* v = copied ? f2->emitEnd(b, Op::Load, IT_W, IRFunc::zeroLoc, at(x[1])) : f2->emitConstEnd(b, k + 1, IT_W);
            if (copied)
              v->size = 1;
            f2->emitEnd(b, Op::Store, IT_VOID, IRFunc::zeroLoc, at(x[0]), v)->size = 1;
            if (k == 1) {
              mid = f2->emitEnd(b, Op::LoadTrap, IT_W, IRFunc::zeroLoc, x[0]);
              mid->size = 1;
              mid->tgt[0] = end;
            }
          }
          f2->emitEnd(end, Op::Ret, IT_VOID, IRFunc::zeroLoc, x[0]);
          return mid;
        });
        u8 to[4] = {9, 9, 9, 9};
        const u8 from[4] = {1, 2, 3, 4};
        if (!fn2 || fn2(to, from) != 1 || memcmp(to, from, 4)) {
          fprintf(stderr, "testPhase2PatchAndTrap(LoadTrap lvl=%d): stores moved over it\n", lvl);
          return false;
        }
      }
    }
  }
  return true;
}

// operations on 16-byte vectors, those of a unit and those made of permutes and words, against lanes in memory
struct VecCase {
  Op op;
  u8 ty;  // of the operands' lanes
  i64 imm = 0;
  u8 to = 0;    // the result's type, 0: ty
  u8 size = 0;  // VInsertLane, VExtract
};
template <class T>
static T laneOf(const u8* v, u32 l) {
  T x;
  memcpy(&x, v + l * sizeof(T), sizeof(T));
  return x;
}
template <class S>
static void vecModel(const VecCase& c, const u8* a, const u8* b, u8* out) {
  using U = std::make_unsigned_t<S>;
  const u32 n = 16 / sizeof(S), bitsOf = 8 * sizeof(S);
  u64 bits = 0;
  for (u32 l = 0; l < n; l++) {
    const S x = laneOf<S>(a, l), y = laneOf<S>(b, l);
    const U ux = (U)x, uy = (U)y;
    U r = 0;
    switch (c.op) {
    case Op::Add: r = (U)(ux + uy); break;
    case Op::Sub: r = (U)(ux - uy); break;
    case Op::Mul: r = (U)((u64)ux * uy); break;
    case Op::Neg: r = (U)(0 - ux); break;
    case Op::Not: r = (U)~ux; break;
    case Op::And: r = ux & uy; break;
    case Op::Or: r = ux | uy; break;
    case Op::Xor: r = ux ^ uy; break;
    case Op::Select: r = (U)(x < y ? ux : uy); break;
    case Op::Eq: r = (U) - (x == y); break;
    case Op::Ne: r = (U) - (x != y); break;
    case Op::LtS: r = (U) - (x < y); break;
    case Op::LtU: r = (U) - (ux < uy); break;
    case Op::SMin: r = (U)(x < y ? x : y); break;
    case Op::SMax: r = (U)(x < y ? y : x); break;
    case Op::UMin: r = ux < uy ? ux : uy; break;
    case Op::UMax: r = ux < uy ? uy : ux; break;
    case Op::MulHU: r = (U)((u64)ux * uy >> bitsOf % 64); break;
    case Op::MulHS: r = (U)((i64)x * y >> bitsOf % 64); break;
    case Op::MulHRS: r = (U)(((i64)x * y + 0x4000) >> 15); break;
    case Op::UAvg: r = (U)(((u64)ux + uy + 1) >> 1); break;
    case Op::UAbd: r = ux < uy ? (U)(uy - ux) : (U)(ux - uy); break;
    case Op::UAddSat: r = (U)(ux + uy) < ux ? (U)-1 : (U)(ux + uy); break;
    case Op::RotL: r = (U)((u64)ux << c.imm | (u64)ux >> (bitsOf - c.imm)); break;
    case Op::RotR: r = (U)((u64)ux >> c.imm | (u64)ux << (bitsOf - c.imm)); break;
    case Op::VLoad: r = laneOf<U>(l < n / 2 ? a : b, l); break;
    case Op::VStore: r = laneOf<U>(a, l ^ n / 2); break;
    case Op::Shl: r = (U)(ux << c.imm); break;
    case Op::ShrL: r = (U)(ux >> c.imm); break;
    case Op::ShrA: r = (U)(x >> c.imm); break;
    case Op::VSplat: r = (U)0x1122334455667788ull; break;
    case Op::VReverse: r = laneOf<U>(a, n - 1 - l); break;
    case Op::VSwap: r = laneOf<U>(a, l ^ n / 2); break;
    case Op::Bswap:
      for (u32 b = 0; b < sizeof(U); b++)
        r = (U)((u64)r << 8 | (u8)(ux >> 8 * b));
      break;
    case Op::VShuffle: r = laneOf<U>(a, (u32)(c.imm >> 2 * l) & 3); break;
    case Op::VZip: r = c.imm < 2 ? laneOf<U>(l & 1 ? b : a, l / 2 + (u32)c.imm * n / 2) : laneOf<U>(l < n / 2 ? a : b, 2 * (l % (n / 2)) + ((u32)c.imm & 1)); break;
    case Op::VByteShiftL: r = l < (u64)c.imm ? 0 : laneOf<U>(a, l - (u32)c.imm); break;
    case Op::VByteShiftR: r = l + c.imm < n ? laneOf<U>(a, l + (u32)c.imm) : 0; break;
    case Op::VPerm: r = uy & 0x80 ? 0 : laneOf<U>(a, uy & 15); break;
    case Op::VMask: bits |= (u64)(x < 0) << (c.imm ? n - 1 - l : l); continue;
    default: break;
    }
    memcpy(out + l * sizeof(S), &r, sizeof(S));
  }
  if (c.op == Op::VMask)
    memcpy(out, &bits, 8);
  if (c.op == Op::VInsertLane) {
    memcpy(out, a, 16);
    const U v = (U)0x1122334455667788ull;
    memcpy(out + c.imm * sizeof(S), &v, sizeof(S));
  }
  if (c.op == Op::VExtract) {
    bits = laneOf<U>(a, (u32)c.imm);
    memcpy(out, &bits, 8);
  }
}
template <class F, class I>
static void floatModel(const VecCase& c, const u8* a, const u8* b, u8* out) {
  for (u32 l = 0; l < 16 / sizeof(F); l++) {
    const F x = laneOf<F>(a, l), y = laneOf<F>(b, l);
    F r = 0;
    I m = 0;
    bool mask = true;
    switch (c.op) {
    case Op::FEq: m = -(x == y); break;
    case Op::FNe: m = -(x != y); break;
    case Op::FLt: m = -(x < y); break;
    case Op::FLe: m = -(x <= y); break;
    case Op::FToI: m = (I)x; break;
    default: mask = false;
    }
    switch (c.op) {
    case Op::FAdd: r = x + y; break;
    case Op::FSub: r = x - y; break;
    case Op::FMul: r = x * y; break;
    case Op::FDiv: r = x / y; break;
    case Op::FSqrt: r = (F)sqrt((double)x); break;
    case Op::FNeg: r = -x; break;
    case Op::FMin: r = x < y ? x : y; break;
    case Op::FMax: r = x > y ? x : y; break;
    case Op::Select:
      if (c.imm < 2)
        r = (x < y) == !c.imm ? x : y;
      else if (c.imm == 2)
        r = x <= y ? -x : x - y;
      else
        r = laneOf<I>(a, l) < laneOf<I>(b, l) ? -x : y;
      break;
    case Op::IToF: r = (F)laneOf<I>(a, l); break;
    case Op::Phi: r = x + x; break;
    case Op::VPack: r = laneOf<F>(l ? b : a, 0); break;
    case Op::VInsertLane: r = l == c.imm ? laneOf<F>(b, 0) : x; break;
    default: break;
    }
    memcpy(out + l * sizeof(F), mask ? (void*)&m : (void*)&r, sizeof(F));
  }
}

static bool testVec16(Target& T, const char* unit) {
  const u8 I64 = T.wordBits() == 64 ? (u8)IT_W : (u8)IT_I64;
  const Loc& L = IRFunc::zeroLoc;
  Vec<VecCase> cases;
  for (u8 ty : {IT_V8, IT_V16, IT_V32, IT_V64}) {
    for (Op op : {Op::Add, Op::Sub, Op::Mul, Op::Neg, Op::Not, Op::And, Op::Or, Op::Xor, Op::Select, Op::Eq, Op::Ne, Op::LtS, Op::LtU,
                  Op::SMin, Op::SMax, Op::UMin, Op::UMax, Op::VSplat, Op::VReverse, Op::VSwap, Op::VMask})
      cases.push(VecCase{op, ty});
    cases.push(VecCase{Op::VMask, ty, 1});
    if (ty != IT_V8)
      cases.push(VecCase{Op::Bswap, ty, (i64)8 * laneBytes(ty)});
    for (Op op : {Op::Shl, Op::ShrL, Op::ShrA})
      for (i64 k : {(i64)0, (i64)1, (i64)8 * laneBytes(ty) - 1})
        cases.push(VecCase{op, ty, k});
    for (Op op : {Op::RotL, Op::RotR})
      for (i64 k : {(i64)3, (i64)8 * laneBytes(ty) - 1})
        cases.push(VecCase{op, ty, k});
    if (ty != IT_V64)
      for (Op op : {Op::MulHU, Op::MulHS, Op::UAbd, Op::UAddSat})
        cases.push(VecCase{op, ty, op == Op::UAddSat ? (i64)8 * laneBytes(ty) : 0});
    for (Op op : {Op::VLoad, Op::VStore})  // the halves a pitch apart
      cases.push(VecCase{op, ty, 0, 0, (u8)laneBytes(ty)});
    for (i64 k = 0; k < 4; k++)
      cases.push(VecCase{Op::VZip, ty, k});
    for (i64 k : {(i64)0, (i64)16 / laneBytes(ty) - 1}) {
      cases.push(VecCase{Op::VInsertLane, ty, k, 0, (u8)laneBytes(ty)});
      cases.push(VecCase{Op::VExtract, ty, k, 0, (u8)laneBytes(ty)});
    }
  }
  for (i64 k : {0x00, 0x1b, 0x4e, 0xe4, 0x50, 0xfa, 0x93})
    cases.push(VecCase{Op::VShuffle, IT_V32, k});
  for (i64 k : {0, 1, 4, 8, 13, 16}) {
    cases.push(VecCase{Op::VByteShiftL, IT_V8, k});
    cases.push(VecCase{Op::VByteShiftR, IT_V8, k});
  }
  cases.push(VecCase{Op::VPerm, IT_V8});
  cases.push(VecCase{Op::MulHRS, IT_V16});
  cases.push(VecCase{Op::UAvg, IT_V8});
  cases.push(VecCase{Op::UAvg, IT_V16});
  cases.push(VecCase{Op::VPack, IT_VF64});
  for (u8 ty : {IT_VF32, IT_VF64})
    cases.push(VecCase{Op::VInsertLane, ty, 1, 0, (u8)laneBytes(ty)});
  for (u8 ty : {IT_VF32, IT_VF64})
    for (Op op : {Op::FAdd, Op::FSub, Op::FMul, Op::FDiv, Op::FSqrt, Op::FNeg, Op::FMin, Op::FMax, Op::FEq, Op::FNe, Op::FLt, Op::FLe})
      cases.push(VecCase{op, ty});
  for (u8 ty : {IT_VF32, IT_VF64})
    for (i64 k : {0, 1, 2, 3})
      cases.push(VecCase{Op::Select, ty, k});
  cases.push(VecCase{Op::Phi, IT_VF32});
  cases.push(VecCase{Op::IToF, IT_V32, 0, IT_VF32});
  cases.push(VecCase{Op::FToI, IT_VF32, 0, IT_V32});

  // the operands at odd addresses
  u8 in[6 * 16 + 1], *ints = in + 1, *f32s = ints + 32, *f64s = f32s + 32;
  for (u32 k = 0; k < 32; k++)
    ints[k] = (u8)(k * 0x3b + (k >> 2 & 3) * 0x51 + 0x7a);
  memcpy(ints + 20, ints + 4, 5);  // equal lanes
  const float fa[8] = {9, -2.25f, 1e6f, 0.25f, -3, -2.25f, 4, 0.5f};
  const double da[4] = {2.25, 1e10, -4, 1e10};
  memcpy(f32s, fa, 32), memcpy(f64s, da, 32);
  std::unique_ptr<u8[][16]> out(new u8[cases.n][16]);
  for (int lvl : {-2, -1, 0, 1, 2}) {
    IRModule M;
    M.wordBits = T.wordBits();
    M.ptrBits = T.ptrBits();
    M.cc = T.cc;
    Obj o;
    JitImage img;
    IRFunc* f = addFunc(M, "vec16", IT_VOID, {IT_W, IT_W}, true);
    Block* b = f->newBlock(nullptr);
    Inst *src = f->emitEnd(b, Op::Arg, IT_W), *dst = f->emitEnd(b, Op::Arg, IT_W);
    dst->imm = 1;
    auto con = [&](i64 v, u8 ty = IT_W) { return f->emitConstEnd(b, v, ty); };
    auto load = [&](u8 ty, u32 at) {
      Inst* p = f->emitEnd(b, Op::Add, IT_W, L, src, con(at));
      Inst* v = f->emitEnd(b, Op::VLoad, ty, L, p, con(16 / laneBytes(ty)));
      v->size = (u8)laneBytes(ty);
      return v;
    };
    for (u32 k = 0; k < cases.n; k++) {
      const VecCase& c = cases[k];
      const u32 at = c.ty == IT_VF32 ? 32 : c.ty == IT_VF64 ? 64
                                                            : 0;
      Inst *x = load(c.ty, at), *y = load(c.ty, at + 16), *r;
      const u8 to = c.to ? c.to : c.ty;
      Inst* p = f->emitEnd(b, Op::Add, IT_W, L, dst, con(16 * k));
      const bool scalar = c.op == Op::VMask || c.op == Op::VExtract, pitch = c.op == Op::VLoad || c.op == Op::VStore;
      const bool shift = c.op == Op::Shl || c.op == Op::ShrL || c.op == Op::ShrA || c.op == Op::RotL || c.op == Op::RotR;
      if (c.op == Op::VLoad) {
        r = f->emitEnd(b, c.op, to, L, src, con(24));
        r->aux = 5;
      } else if (c.op == Op::VStore) {
        r = x;
        p = f->emitEnd(b, Op::Add, IT_W, L, p, con(8));
      } else if (isVecFloat(c.ty) && (c.op == Op::VPack || c.op == Op::VInsertLane)) {
        Inst* s[2];
        for (u32 j = 0; j < 2; j++) {
          s[j] = f->emitEnd(b, Op::Load, floatTy(8 * laneBytes(c.ty)), L, f->emitEnd(b, Op::Add, IT_W, L, src, con(at + 16 * j)));
          s[j]->size = (u8)laneBytes(c.ty), s[j]->aux = 1;
        }
        r = f->emitEnd(b, c.op, to, L, c.op == Op::VPack ? s[0] : x, s[1]);
      } else if (c.op == Op::Phi) {  // integers shifted by 0 or others, then used as floats
        Block *t = f->newBlock(nullptr), *e = f->newBlock(nullptr), *j = f->newBlock(nullptr);
        Inst* ints[2];
        for (u32 n = 0; n < 2; n++)
          ints[n] = f->emitEnd(b, Op::Bitcast, IT_V32, L, n ? y : x);
        irEmitCondBr(f, b, src, t, e, L);
        ints[0] = f->emitEnd(t, Op::Shl, IT_V32, L, ints[0], f->emitConstEnd(t, 0, IT_W));
        irEmitBr(f, t, j, L);
        irEmitBr(f, e, j, L);
        b = j;
        Inst* v = f->emitEnd(b, Op::Phi, IT_V32, L, ints[0], ints[1]);
        p = f->emitEnd(b, Op::Add, IT_W, L, dst, con(16 * k));
        r = f->emitEnd(b, Op::Bitcast, to, L, v);
        r = f->emitEnd(b, Op::FAdd, to, L, r, f->emitEnd(b, Op::Bitcast, to, L, v));
      } else if (c.op == Op::VSplat || c.op == Op::VInsertLane) {
        const u8 ty = c.ty == IT_V64 ? I64 : (u8)IT_W;
        Inst* v = con(ty == IT_W && T.wordBits() == 32 ? 0x55667788 : 0x1122334455667788ll, ty);
        r = c.op == Op::VSplat ? f->emitEnd(b, c.op, to, L, v) : f->emitEnd(b, c.op, to, L, x, v);
      } else if (c.op == Op::Select && isVecFloat(c.ty)) {  // minimum, maximum, other operands, the mask of integers
        const u8 ints = c.ty == IT_VF32 ? IT_V32 : IT_V64;
        auto asInts = [&](Inst* v) { return f->emitEnd(b, Op::Bitcast, ints, L, v); };
        Inst *m, *t = c.imm == 1 ? y : x, *e = c.imm == 1 ? x : y;
        if (c.imm == 3)
          m = f->emitEnd(b, Op::LtS, ints, L, asInts(x), asInts(y));
        else
          m = f->emitEnd(b, c.imm == 2 ? Op::FLe : Op::FLt, c.ty, L, x, y);
        if (c.imm >= 2)
          t = f->emitEnd(b, Op::FNeg, c.ty, L, x);
        if (c.imm == 2)
          e = f->emitEnd(b, Op::FSub, c.ty, L, x, y);
        r = f->emitEnd(b, c.op, to, L, m, t);
        addArg(r, e);
      } else if (c.op == Op::Select) {
        r = f->emitEnd(b, c.op, to, L, f->emitEnd(b, Op::LtS, to, L, x, y), x);
        addArg(r, y);
      } else if (shift) {
        r = f->emitEnd(b, c.op, to, L, x, con(c.imm));
      } else if (c.op == Op::VPerm) {  // the control of 0 to 15, or 0x90 and more
        auto bytes = [&](Op op, Inst* v, i64 by) { return f->emitEnd(b, op, IT_V8, L, v, op == Op::ShrL ? con(by) : f->emitEnd(b, Op::VSplat, IT_V8, L, con(by))); };
        y = bytes(Op::And, y, 0x8f);
        r = f->emitEnd(b, c.op, to, L, x, f->emitEnd(b, Op::Or, IT_V8, L, y, bytes(Op::ShrL, bytes(Op::And, y, 0x80), 3)));
      } else if (c.op == Op::VZip || isCmp(c.op) || (c.op >= Op::FEq && c.op <= Op::FLe) || isLaneOp(c.op) ||
                 (c.op >= Op::SMin && c.op <= Op::UMax) || c.op == Op::MulHU || c.op == Op::MulHS || c.op == Op::MulHRS || c.op == Op::UAvg ||
                 c.op == Op::UAbd || c.op == Op::UAddSat) {
        r = c.op == Op::FSqrt ? f->emitEnd(b, c.op, to, L, x) : f->emitEnd(b, c.op, to, L, x, y);
      } else {
        r = f->emitEnd(b, c.op, scalar ? c.ty == IT_V64 && c.op == Op::VExtract ? I64 : (u8)IT_W : to, L, x);
      }
      if (!shift && !pitch && c.op != Op::Select)
        r->imm = c.imm;
      if (c.op != Op::VStore)
        r->size = c.size;
      r->sign = c.op == Op::IToF || c.op == Op::FToI;
      Inst* st = f->emitEnd(b, scalar ? Op::Store : Op::VStore, IT_VOID, L, p, r);
      if (!scalar)
        addArg(st, con(c.op == Op::VStore ? -8 : 16 / (i64)laneBytes(to)));
      st->aux = c.op == Op::VStore ? 5 : 0;
      st->size = scalar ? r->ty == IT_W ? T.wordBits() / 8 : 8 : (u8)laneBytes(to);
    }
    f->emitEnd(b, Op::Ret, IT_VOID);
    if (!jitCompileFunc(M, f, T, o, lvl))
      return fprintf(stderr, "testVec16(%s, level %d): no code\n", unit, lvl), false;
    img.load(o, T, false);
    auto fn = (void (*)(const u8*, u8*))img.lookup(o, "vec16");
    memset(out.get(), 0, 16 * cases.n);
    fn(ints, out[0]);
    for (u32 k = 0; k < cases.n; k++) {
      const VecCase& c = cases[k];
      u8 want[16] = {};
      switch (c.to == IT_VF32 ? (u8)IT_VF32 : c.ty) {
      case IT_V8: vecModel<i8>(c, ints, ints + 16, want); break;
      case IT_V16: vecModel<i16>(c, ints, ints + 16, want); break;
      case IT_V32: vecModel<i32>(c, ints, ints + 16, want); break;
      case IT_V64: vecModel<i64>(c, ints, ints + 16, want); break;
      case IT_VF32: floatModel<float, i32>(c, c.op == Op::IToF ? ints : f32s, f32s + 16, want); break;
      default: floatModel<double, i64>(c, f64s, f64s + 16, want);
      }
      if ((c.op == Op::VMask || c.op == Op::VExtract) && T.wordBits() == 32 && (c.ty != IT_V64 || c.op == Op::VMask) && T.bigEndian)
        memcpy(want, want + 4, 4), memset(want + 4, 0, 4);
      if (!std::equal(want, want + 16, out[k])) {
        fprintf(stderr, "testVec16(%s, level %d): '%s' of %u-byte%s lanes, %lld:\n", unit, lvl, opName(c.op), laneBytes(c.ty), isVecFloat(c.ty) ? " float" : "", (long long)c.imm);
        for (const u8* v : {(const u8*)want, (const u8*)out[k]}) {
          for (u32 j = 0; j < 16; j++)
            fprintf(stderr, " %02x", v[j]);
          fprintf(stderr, "\n");
        }
        return false;
      }
    }
  }
  return true;
}
// edge cases in Vec16 word lowering: sub-word variable shifts, mismatched-mask select, unreachable phi pred
static bool testVec16WordsEdge(Target& T) {
  IRModule M;
  M.wordBits = T.wordBits();
  M.ptrBits = T.ptrBits();
  M.cc = T.cc;
  Obj o;
  JitImage img;
  IRFunc* f = addFunc(M, "vec16_edge", IT_VOID, {IT_W, IT_W, IT_W}, true);
  Block* entry = f->newBlock(nullptr);
  Block* dead = f->newBlock(nullptr);
  Block* join = f->newBlock(nullptr);
  const Loc L = IRFunc::zeroLoc;
  Inst* src = f->emitEnd(entry, Op::Arg, IT_W);
  Inst* dst = f->emitEnd(entry, Op::Arg, IT_W);
  dst->imm = 1;
  Inst* sh = f->emitEnd(entry, Op::Arg, IT_W);
  sh->imm = 2;
  auto con = [&](Block* blk, i64 v) { return f->emitConstEnd(blk, v, IT_W); };
  Inst* va = f->emitEnd(entry, Op::VLoad, IT_V8, L, src, con(entry, 16));
  va->size = 1;
  Inst* vb = f->emitEnd(entry, Op::VLoad, IT_V8, L, f->emitEnd(entry, Op::Add, IT_W, L, src, con(entry, 16)), con(entry, 16));
  vb->size = 1;
  irEmitBr(f, entry, join, L);
  Inst* deadV = f->emitEnd(dead, Op::VSplat, IT_V8, L, con(dead, 0));
  irEmitBr(f, dead, join, L);
  Inst* phi = f->emitEnd(join, Op::Phi, IT_V8, L, va, deadV);
  // 1: variable scalar shift >= 8 on IT_V8 (must mask modulo 8)
  Inst* s1 = f->emitEnd(join, Op::Shl, IT_V8, L, phi, sh);
  // 2: per-lane vector ShrA with MSB-set counts on IT_V8 (must zero-extend & mask modulo 8)
  Inst* s2 = f->emitEnd(join, Op::ShrA, IT_V8, L, phi, vb);
  // 3: Select with IT_V8 mask choosing IT_V32 lanes
  Inst* m8 = f->emitEnd(join, Op::LtS, IT_V8, L, phi, vb);
  Inst* a32 = f->emitEnd(join, Op::Bitcast, IT_V32, L, phi);
  Inst* b32 = f->emitEnd(join, Op::Bitcast, IT_V32, L, vb);
  Inst* s3 = f->emitEnd(join, Op::Select, IT_V32, L, m8, a32);
  addArg(s3, b32);
  auto store = [&](Inst* v, u32 off, u8 sz) {
    Inst* p = f->emitEnd(join, Op::Add, IT_W, L, dst, con(join, off));
    Inst* st = f->emitEnd(join, Op::VStore, IT_VOID, L, p, v);
    addArg(st, con(join, 16 / sz));
    st->size = sz;
  };
  store(s1, 0, 1);
  store(s2, 16, 1);
  store(s3, 32, 4);
  f->emitEnd(join, Op::Ret, IT_VOID);
  if (!jitCompileFunc(M, f, T, o, 2))
    return fprintf(stderr, "testVec16WordsEdge: compile failed\n"), false;
  img.load(o, T, false);
  auto fn = (void (*)(const u8*, u8*, intptr_t))img.lookup(o, "vec16_edge");
  u8 in[32], out[48] = {};
  for (u32 k = 0; k < 16; k++) {
    in[k] = (u8)(0x81u + k * 9u);
    in[16 + k] = (u8)(0x80u + k);  // MSB set, count >= 8
  }
  fn(in, out, 9);  // 9 & 7 == 1
  for (u32 k = 0; k < 16; k++) {
    const u8 w1 = (u8)(in[k] << 1);
    const u8 w2 = (u8)((i8)in[k] >> (in[16 + k] & 7));
    const u8 w3 = (i8)in[k] < (i8)in[16 + k] ? in[k] : in[16 + k];
    if (out[k] != w1 || out[16 + k] != w2 || out[32 + k] != w3) {
      fprintf(stderr, "testVec16WordsEdge: lane %u got (%02x,%02x,%02x) want (%02x,%02x,%02x)\n", k, out[k], out[16 + k], out[32 + k], w1, w2, w3);
      return false;
    }
  }
  return true;
}

// without vectors, with those of the baseline, and with all that the host has
static bool testVec16s() {
  for (const char* unit : {"words", "baseline", "host"}) {
    std::unique_ptr<Target> T(targetByName(hostTarget()));
    if (*unit == 'h')
      enableHostExts(*T, false);
    if (*unit == 'w')
      T->features &= ~(u64)FT_VEC;
    if (!testVec16(*T, unit))
      return false;
    if (*unit == 'w' && !testVec16WordsEdge(*T))
      return false;
  }
  return true;
}

#ifndef _WIN32
struct ParallelWorkerArg {
  u32 tid;
  bool ok;
};
static void* parallelCompileWorker(void* p) {
  ParallelWorkerArg* wa = (ParallelWorkerArg*)p;
  wa->ok = true;
  std::unique_ptr<Target> T(targetByName(hostTarget()));
  if (!T) {
    wa->ok = false;
    return nullptr;
  }
  for (u32 iter = 0; iter < 24; iter++) {
    char nm[64];
    snprintf(nm, sizeof nm, "par_fn_%u_%u", wa->tid, iter);
    IRModule M;
    M.wordBits = T->wordBits();
    M.ptrBits = T->ptrBits();
    M.cc = T->cc;
    IRFunc* f = addFunc(M, nm, IT_W, {IT_W, IT_W}, true);
    Block* b = f->newBlock(nullptr);
    Inst* a = f->emitEnd(b, Op::Arg, IT_W);
    a->imm = 0;
    Inst* bp = f->emitEnd(b, Op::Arg, IT_W);
    bp->imm = 1;
    Inst* k = f->emitConstEnd(b, (i64)(wa->tid * 100 + iter + 1), IT_W);
    Inst* m = f->emitEnd(b, Op::Mul, IT_W, IRFunc::zeroLoc, a, bp);
    Inst* s = f->emitEnd(b, Op::Add, IT_W, IRFunc::zeroLoc, m, k);
    f->emitEnd(b, Op::Ret, IT_VOID, IRFunc::zeroLoc, s);

    Obj o;
    JitImage img;
    if ((iter & 1) == 0) {
      CompileOptions opt;
      opt.optLevel = 2;
      if (!jitCompileIR(M, *T, opt, img, o)) {
        wa->ok = false;
        return nullptr;
      }
    } else {
      if (!jitCompileFunc(M, f, *T, o, (iter & 2) ? -1 : 2)) {
        wa->ok = false;
        return nullptr;
      }
      img.load(o, *T, false);
    }
    auto fn = (intptr_t (*)(intptr_t, intptr_t))img.lookup(o, nm);
    intptr_t want = 7 * 9 + (intptr_t)(wa->tid * 100 + iter + 1);
    if (!fn || fn(7, 9) != want) {
      wa->ok = false;
      return nullptr;
    }
  }
  return nullptr;
}

static bool testPhase2ParallelCompile() {
  constexpr u32 NTH = 4;
  pthread_t th[NTH];
  ParallelWorkerArg args[NTH];
  for (u32 i = 0; i < NTH; i++) {
    args[i] = {i, false};
    if (pthread_create(&th[i], nullptr, parallelCompileWorker, &args[i]) != 0)
      return false;
  }
  bool ok = true;
  for (u32 i = 0; i < NTH; i++) {
    pthread_join(th[i], nullptr);
    ok &= args[i].ok;
  }
  if (!ok)
    fprintf(stderr, "testPhase2ParallelCompile failed\n");
  return ok;
}
#endif

static bool testMixedSlotPromote(Target& T) {
  IRModule M;
  M.wordBits = T.wordBits();
  M.ptrBits = T.ptrBits();
  M.bigEndian = T.bigEndian;
  M.cc = T.cc;
  const bool w64 = (M.wordBits == 64);
  const u8 fTy = w64 ? IT_F64 : IT_F32;
  const u8 sz = w64 ? 8 : 4;

  // word mix_slot(word flag, word w, float_or_double x):
  // slot s; if (flag) store fTy s, x else store IT_W s, w;
  // load fTy, load IT_W, and verify bit-exact promotion.
  IRFunc* f = addFunc(M, "mix_slot", IT_W, {IT_W, IT_W, fTy}, true);
  Block* b0 = f->newBlock(nullptr);
  Block* bT = f->newBlock(nullptr);
  Block* bF = f->newBlock(nullptr);
  Block* bM = f->newBlock(nullptr);
  Inst* flag = f->emitEnd(b0, Op::Arg, IT_W);
  flag->imm = 0;
  Inst* w = f->emitEnd(b0, Op::Arg, IT_W);
  w->imm = 1;
  Inst* x = f->emitEnd(b0, Op::Arg, fTy);
  x->imm = 2;
  Inst* sl = f->emitEnd(b0, Op::Slot, IT_W);
  sl->imm = f->slots.n;
  f->slots.push(Slot{sz, sz});
  irEmitCondBr(f, b0, flag, bT, bF, IRFunc::zeroLoc);

  Inst* stF = f->emitEnd(bT, Op::Store, IT_VOID, IRFunc::zeroLoc, sl, x);
  stF->size = sz;
  irEmitBr(f, bT, bM, IRFunc::zeroLoc);

  Inst* stW = f->emitEnd(bF, Op::Store, IT_VOID, IRFunc::zeroLoc, sl, w);
  stW->size = sz;
  irEmitBr(f, bF, bM, IRFunc::zeroLoc);

  Inst* ldF = f->emitEnd(bM, Op::Load, fTy, IRFunc::zeroLoc, sl);
  ldF->size = sz;
  Inst* bcW = f->emitEnd(bM, Op::Bitcast, IT_W, IRFunc::zeroLoc, ldF);
  Inst* ldW = f->emitEnd(bM, Op::Load, IT_W, IRFunc::zeroLoc, sl);
  ldW->size = sz;
  Inst* eq = f->emitEnd(bM, Op::Eq, IT_W, IRFunc::zeroLoc, bcW, ldW);
  Inst* res = f->emitEnd(bM, Op::Select, IT_W, IRFunc::zeroLoc, eq, ldW, flag);
  f->emitEnd(bM, Op::Ret, IT_VOID, IRFunc::zeroLoc, res);

  CompileOptions opt;
  opt.optLevel = 2;
  opt.verifyIr = true;
  JitImage img;
  Obj o;
  StrBuf err;
  if (!jitCompileIR(M, T, opt, img, o, &err)) {
    fprintf(stderr, "testMixedSlotPromote compile failed: %s\n", err.c_str());
    return false;
  }
  if (w64) {
    auto fn = (uint64_t (*)(uint64_t, uint64_t, double))img.lookup(o, "mix_slot");
    double dv = 3.25;
    uint64_t dbits = 0;
    std::memcpy(&dbits, &dv, sizeof(dbits));
    uint64_t tag = 0xfff9000000000001ULL;
    if (!fn || fn(1, tag, dv) != dbits || fn(0, tag, dv) != tag) {
      fprintf(stderr, "testMixedSlotPromote(64) wrong result\n");
      return false;
    }
  } else {
    auto fn = (uint32_t (*)(uint32_t, uint32_t, float))img.lookup(o, "mix_slot");
    float fv = 3.25f;
    uint32_t fbits = 0;
    std::memcpy(&fbits, &fv, sizeof(fbits));
    uint32_t tag = 0x7fc00001U;
    if (!fn || fn(1, tag, fv) != fbits || fn(0, tag, fv) != tag) {
      fprintf(stderr, "testMixedSlotPromote(32) wrong result\n");
      return false;
    }
  }
  return true;
}

static bool testTierFast(Target& T) {
  auto buildSum = [&](IRModule& M) -> IRFunc* {
    M.wordBits = T.wordBits();
    M.cc = T.cc;
    const u32 W = M.wordBits / 8;
    IRFunc* f = addFunc(M, "sum_slots", IT_W, {IT_W}, true);
    f->slots.push(Slot{W, W});  // slot 0: sum
    f->slots.push(Slot{W, W});  // slot 1: i
    Block *b0 = f->newBlock(nullptr), *bHdr = f->newBlock(nullptr), *bBody = f->newBlock(nullptr),
          *bExit = f->newBlock(nullptr);
    Inst* n = f->emitEnd(b0, Op::Arg, IT_W);
    n->imm = 0;
    Inst* sSum = f->emitEnd(b0, Op::Slot, IT_W);
    sSum->imm = 0;
    Inst* sI = f->emitEnd(b0, Op::Slot, IT_W);
    sI->imm = 1;
    Inst* z = f->emitEnd(b0, Op::Const, IT_W);
    z->imm = 0;
    Inst* st0 = f->emitEnd(b0, Op::Store, IT_VOID, IRFunc::zeroLoc, sSum, z);
    st0->size = (u8)W;
    Inst* st1 = f->emitEnd(b0, Op::Store, IT_VOID, IRFunc::zeroLoc, sI, z);
    st1->size = (u8)W;
    f->emitEnd(b0, Op::Br, IT_VOID)->tgt[0] = bHdr;
    b0->succs.push(bHdr);
    bHdr->preds.push(b0);

    Inst* iv = f->emitEnd(bHdr, Op::Load, IT_W, IRFunc::zeroLoc, sI);
    iv->size = (u8)W;
    Inst* cmp = f->emitEnd(bHdr, Op::LtS, IT_W, IRFunc::zeroLoc, iv, n);
    Inst* cbr = f->emitEnd(bHdr, Op::CondBr, IT_VOID, IRFunc::zeroLoc, cmp);
    cbr->tgt[0] = bBody;
    cbr->tgt[1] = bExit;
    bHdr->succs.push(bBody);
    bHdr->succs.push(bExit);
    bBody->preds.push(bHdr);
    bExit->preds.push(bHdr);

    Inst* curS = f->emitEnd(bBody, Op::Load, IT_W, IRFunc::zeroLoc, sSum);
    curS->size = (u8)W;
    Inst* nxtS = f->emitEnd(bBody, Op::Add, IT_W, IRFunc::zeroLoc, curS, iv);
    Inst* stS = f->emitEnd(bBody, Op::Store, IT_VOID, IRFunc::zeroLoc, sSum, nxtS);
    stS->size = (u8)W;
    Inst* one = f->emitEnd(bBody, Op::Const, IT_W);
    one->imm = 1;
    Inst* nxtI = f->emitEnd(bBody, Op::Add, IT_W, IRFunc::zeroLoc, iv, one);
    Inst* stI = f->emitEnd(bBody, Op::Store, IT_VOID, IRFunc::zeroLoc, sI, nxtI);
    stI->size = (u8)W;
    f->emitEnd(bBody, Op::Br, IT_VOID)->tgt[0] = bHdr;
    bBody->succs.push(bHdr);
    bHdr->preds.push(bBody);

    Inst* res = f->emitEnd(bExit, Op::Load, IT_W, IRFunc::zeroLoc, sSum);
    res->size = (u8)W;
    f->emitEnd(bExit, Op::Ret, IT_VOID, IRFunc::zeroLoc, res);
    return f;
  };
  {
    IRModule M;
    buildSum(M);
    CompileOptions opt;
    opt.optLevel = 1;
    opt.tierFast = true;
    opt.verifyIr = true;
    JitImage img;
    Obj o;
    StrBuf err;
    if (!jitCompileIR(M, T, opt, img, o, &err)) {
      fprintf(stderr, "testTierFast compileIR failed: %s\n", err.c_str());
      return false;
    }
    auto fn = (intptr_t (*)(intptr_t))img.lookup(o, "sum_slots");
    if (!fn || fn(100) != 4950) {
      fprintf(stderr, "testTierFast compileIR wrong result\n");
      return false;
    }
  }
  {
    IRModule M;
    IRFunc* f = buildSum(M);
    Obj o;
    if (!jitCompileFunc(M, f, T, o, -2)) {
      fprintf(stderr, "testTierFast jitCompileFunc(-2) failed\n");
      return false;
    }
    JitImage img;
    img.load(o, T, false);
    auto fn = (intptr_t (*)(intptr_t))img.lookup(o, "sum_slots");
    if (!fn || fn(100) != 4950) {
      fprintf(stderr, "testTierFast jitCompileFunc(-2) wrong result\n");
      return false;
    }
  }
  return true;
}

// Verify dynamic-codegen SSA and backend optimizations:
// 1) Existing-phi load availability across join blocks
// 2) Known-bits / tristate dominated guard elimination & bitwise-subset bounds
// 3) Multi-user cross-block high-tag shift fusion (F_TAGM on x86-64)
// 4) Deopt-aware cold block propagation (Block::isDeopt -> MBlock::isDeopt)
static bool testDynamicCodegenOpts(Target& T) {
  IRModule M;
  M.wordBits = T.wordBits();
  M.cc = T.cc;
  const u8 ptrSz = (u8)(T.ptrBits() / 8);
  auto linkEdge = [](Block* a, Block* b) {
    a->succs.push(b);
    b->preds.push(a);
  };

  // 1) phi_load_avail(ptr, cond): load *ptr on both arms, merge via Phi, then
  // reload *ptr and return (phi + reloaded).
  {
    IRFunc* f = addFunc(M, "phi_load_avail", IT_W, {IT_W, IT_W}, true);
    Block* b0 = f->newBlock(nullptr);
    Block* b1 = f->newBlock(nullptr);
    Block* b2 = f->newBlock(nullptr);
    Block* b3 = f->newBlock(nullptr);
    Block* b4 = f->newBlock(nullptr);
    Inst* p = f->newInst(Op::Arg, IT_W, b0);
    p->imm = 0;
    b0->insts.push(p);
    Inst* c = f->newInst(Op::Arg, IT_W, b0);
    c->imm = 1;
    b0->insts.push(c);
    Inst* z = f->newConst(0, IT_W, b0);
    b0->insts.push(z);
    Inst* nz = f->newInst(Op::Ne, IT_W, b0, IRFunc::zeroLoc, c, z);
    b0->insts.push(nz);
    Inst* br0 = f->newInst(Op::CondBr, IT_VOID, b0, IRFunc::zeroLoc, nz);
    br0->tgt[0] = b1;
    br0->tgt[1] = b2;
    b0->insts.push(br0);
    linkEdge(b0, b1);
    linkEdge(b0, b2);

    Inst* l1 = f->newInst(Op::Load, IT_W, b1, IRFunc::zeroLoc, p);
    l1->size = ptrSz;
    b1->insts.push(l1);
    Inst* j1 = f->newInst(Op::Br, IT_VOID, b1);
    j1->tgt[0] = b3;
    b1->insts.push(j1);
    linkEdge(b1, b3);

    Inst* l2 = f->newInst(Op::Load, IT_W, b2, IRFunc::zeroLoc, p);
    l2->size = ptrSz;
    b2->insts.push(l2);
    Inst* j2 = f->newInst(Op::Br, IT_VOID, b2);
    j2->tgt[0] = b3;
    b2->insts.push(j2);
    linkEdge(b2, b3);

    Inst* phi = f->newInst(Op::Phi, IT_W, b3, IRFunc::zeroLoc, l1, l2);
    b3->insts.push(phi);
    Inst* j3 = f->newInst(Op::Br, IT_VOID, b3);
    j3->tgt[0] = b4;
    b3->insts.push(j3);
    linkEdge(b3, b4);

    Inst* l3 = f->newInst(Op::Load, IT_W, b4, IRFunc::zeroLoc, p);
    l3->size = ptrSz;
    b4->insts.push(l3);
    Inst* sum = f->newInst(Op::Add, IT_W, b4, IRFunc::zeroLoc, phi, l3);
    b4->insts.push(sum);
    b4->insts.push(f->newInst(Op::Ret, IT_VOID, b4, IRFunc::zeroLoc, sum));
  }

  // 2) tag_dispatch(val, idx, len): exercises known-bits dominated guard elimination,
  // bitwise-subset unsigned bounds, multi-user cross-block high-tag shift (F_TAGM),
  // and Block::isDeopt cold exit placement.
  {
    IRFunc* f = addFunc(M, "tag_dispatch", IT_W, {IT_W, IT_W, IT_W}, true);
    Block* b0 = f->newBlock(nullptr);
    Block* b1 = f->newBlock(nullptr);
    Block* b2 = f->newBlock(nullptr);
    Block* b3 = f->newBlock(nullptr);
    Block* bObj = f->newBlock(nullptr);
    Block* bStr = f->newBlock(nullptr);
    Block* bFun = f->newBlock(nullptr);
    Block* bDeopt = f->newBlock(nullptr);
    bDeopt->isDeopt = true;

    const bool w64 = T.wordBits() == 64;
    const i64 maskV = w64 ? (i64)0xffff000000000000ull : (i64)0xffff0000u;
    const i64 tagObj = w64 ? (i64)0xfffa000000000000ull : (i64)0xfffa0000u;
    const i64 tagStr = w64 ? (i64)0xfffb000000000000ull : (i64)0xfffb0000u;
    const i64 tagFun = w64 ? (i64)0xfffc000000000000ull : (i64)0xfffc0000u;
    const i64 nullV = w64 ? (i64)0xfff9000000000001ull : (i64)0xfff90001u;

    Inst* val = f->newInst(Op::Arg, IT_W, b0);
    val->imm = 0;
    b0->insts.push(val);
    Inst* idx = f->newInst(Op::Arg, IT_W, b0);
    idx->imm = 1;
    b0->insts.push(idx);
    Inst* len = f->newInst(Op::Arg, IT_W, b0);
    len->imm = 2;
    b0->insts.push(len);

    Inst* cMask = f->newConst(maskV, IT_W, b0);
    b0->insts.push(cMask);
    Inst* tag = f->newInst(Op::And, IT_W, b0, IRFunc::zeroLoc, val, cMask);
    b0->insts.push(tag);
    Inst* cObj = f->newConst(tagObj, IT_W, b0);
    b0->insts.push(cObj);
    Inst* isObj = f->newInst(Op::Eq, IT_W, b0, IRFunc::zeroLoc, tag, cObj);
    b0->insts.push(isObj);
    Inst* br0 = f->newInst(Op::CondBr, IT_VOID, b0, IRFunc::zeroLoc, isObj);
    br0->tgt[0] = bObj;
    br0->tgt[1] = b1;
    b0->insts.push(br0);
    linkEdge(b0, bObj);
    linkEdge(b0, b1);

    Inst* cNull = f->newConst(nullV, IT_W, bObj);
    bObj->insts.push(cNull);
    Inst* isNull = f->newInst(Op::Eq, IT_W, bObj, IRFunc::zeroLoc, val, cNull);
    bObj->insts.push(isNull);
    Inst* brNull = f->newInst(Op::CondBr, IT_VOID, bObj, IRFunc::zeroLoc, isNull);
    brNull->tgt[0] = bDeopt;
    brNull->tgt[1] = b3;
    bObj->insts.push(brNull);
    linkEdge(bObj, bDeopt);
    linkEdge(bObj, b3);

    Inst* lt = f->newInst(Op::LtU, IT_W, b3, IRFunc::zeroLoc, idx, len);
    b3->insts.push(lt);
    Block* bIn = f->newBlock(nullptr);
    Inst* brIn = f->newInst(Op::CondBr, IT_VOID, b3, IRFunc::zeroLoc, lt);
    brIn->tgt[0] = bIn;
    brIn->tgt[1] = bDeopt;
    b3->insts.push(brIn);
    linkEdge(b3, bIn);
    linkEdge(b3, bDeopt);

    Inst* c7 = f->newConst(7, IT_W, bIn);
    bIn->insts.push(c7);
    Inst* masked = f->newInst(Op::And, IT_W, bIn, IRFunc::zeroLoc, idx, c7);
    bIn->insts.push(masked);
    Inst* subLt = f->newInst(Op::LtU, IT_W, bIn, IRFunc::zeroLoc, masked, len);
    bIn->insts.push(subLt);
    Inst* c10 = f->newConst(10, IT_W, bIn);
    bIn->insts.push(c10);
    Inst* rObj = f->newInst(Op::Add, IT_W, bIn, IRFunc::zeroLoc, subLt, c10);
    bIn->insts.push(rObj);
    bIn->insts.push(f->newInst(Op::Ret, IT_VOID, bIn, IRFunc::zeroLoc, rObj));

    Inst* cStr = f->newConst(tagStr, IT_W, b1);
    b1->insts.push(cStr);
    Inst* isStr = f->newInst(Op::Eq, IT_W, b1, IRFunc::zeroLoc, tag, cStr);
    b1->insts.push(isStr);
    Inst* br1 = f->newInst(Op::CondBr, IT_VOID, b1, IRFunc::zeroLoc, isStr);
    br1->tgt[0] = bStr;
    br1->tgt[1] = b2;
    b1->insts.push(br1);
    linkEdge(b1, bStr);
    linkEdge(b1, b2);

    Inst* c20 = f->newConst(20, IT_W, bStr);
    bStr->insts.push(c20);
    bStr->insts.push(f->newInst(Op::Ret, IT_VOID, bStr, IRFunc::zeroLoc, c20));

    Inst* cFun = f->newConst(tagFun, IT_W, b2);
    b2->insts.push(cFun);
    Inst* isFun = f->newInst(Op::Eq, IT_W, b2, IRFunc::zeroLoc, tag, cFun);
    b2->insts.push(isFun);
    Inst* br2 = f->newInst(Op::CondBr, IT_VOID, b2, IRFunc::zeroLoc, isFun);
    br2->tgt[0] = bFun;
    br2->tgt[1] = bDeopt;
    b2->insts.push(br2);
    linkEdge(b2, bFun);
    linkEdge(b2, bDeopt);

    Inst* c30 = f->newConst(30, IT_W, bFun);
    bFun->insts.push(c30);
    bFun->insts.push(f->newInst(Op::Ret, IT_VOID, bFun, IRFunc::zeroLoc, c30));

    Inst* cNeg = f->newConst(-1, IT_W, bDeopt);
    bDeopt->insts.push(cNeg);
    bDeopt->insts.push(f->newInst(Op::Ret, IT_VOID, bDeopt, IRFunc::zeroLoc, cNeg));
  }

  CompileOptions opt;
  opt.optLevel = 2;
  opt.verifyIr = true;
  JitImage img;
  Obj o;
  StrBuf err;
  if (!jitCompileIR(M, T, opt, img, o, &err)) {
    fprintf(stderr, "testDynamicCodegenOpts compile failed: %s\n", err.c_str());
    return false;
  }
  auto phiFn = (intptr_t (*)(intptr_t*, intptr_t))img.lookup(o, "phi_load_avail");
  auto tagFn = (intptr_t (*)(uintptr_t, uintptr_t, uintptr_t))img.lookup(o, "tag_dispatch");
  if (!phiFn || !tagFn) {
    fprintf(stderr, "testDynamicCodegenOpts missing symbol\n");
    return false;
  }
  intptr_t cell = 42;
  if (phiFn(&cell, 0) != 84 || phiFn(&cell, 1) != 84) {
    fprintf(stderr, "testDynamicCodegenOpts phi_load_avail failed\n");
    return false;
  }
  const uintptr_t objV = sizeof(uintptr_t) == 8 ? (uintptr_t)0xfffa000000001234ull : (uintptr_t)0xfffa1234u;
  const uintptr_t strV = sizeof(uintptr_t) == 8 ? (uintptr_t)0xfffb000000005678ull : (uintptr_t)0xfffb5678u;
  const uintptr_t funV = sizeof(uintptr_t) == 8 ? (uintptr_t)0xfffc000000009abcu : (uintptr_t)0xfffc9abcu;
  const uintptr_t badV = sizeof(uintptr_t) == 8 ? (uintptr_t)0xfff9000000000001ull : (uintptr_t)0xfff90001u;
  if (tagFn(objV, 5, 16) != 11 || tagFn(objV, 20, 16) != -1 ||
      tagFn(strV, 0, 1) != 20 || tagFn(funV, 0, 1) != 30 || tagFn(badV, 0, 1) != -1) {
    fprintf(stderr, "testDynamicCodegenOpts tag_dispatch failed\n");
    return false;
  }
  return true;
}

static bool testBackendAndLoopOpts(Target& T) {
  IRModule M;
  M.wordBits = T.wordBits();
  M.ptrBits = T.ptrBits();
  M.cc = T.cc;

  auto linkEdge = [](Block* a, Block* b) {
    a->succs.push(b);
    b->preds.push(a);
  };

  // 1. Signed narrow (8/16-bit) memory-operand compare folding & sign-mismatch safety
  {
    IRFunc* f = addFunc(M, "cmp_narrow_mem", IT_W, {IT_W, IT_W, IT_W, IT_W}, true);
    Block* b0 = f->newBlock(nullptr);
    Inst* p8 = f->emitEnd(b0, Op::Arg, IT_W);
    p8->imm = 0;
    Inst* q8 = f->emitEnd(b0, Op::Arg, IT_W);
    q8->imm = 1;
    Inst* p16 = f->emitEnd(b0, Op::Arg, IT_W);
    p16->imm = 2;
    Inst* q16 = f->emitEnd(b0, Op::Arg, IT_W);
    q16->imm = 3;

    Inst* a8 = f->emitEnd(b0, Op::Load, IT_W, IRFunc::zeroLoc, p8);
    a8->size = 1;
    a8->sign = true;
    Inst* b8 = f->emitEnd(b0, Op::Load, IT_W, IRFunc::zeroLoc, q8);
    b8->size = 1;
    b8->sign = true;
    Inst* eqS = f->emitEnd(b0, Op::Eq, IT_W, IRFunc::zeroLoc, a8, b8);

    Inst* a8b = f->emitEnd(b0, Op::Load, IT_W, IRFunc::zeroLoc, p8);
    a8b->size = 1;
    a8b->sign = true;
    Inst* b8b = f->emitEnd(b0, Op::Load, IT_W, IRFunc::zeroLoc, q8);
    b8b->size = 1;
    b8b->sign = true;
    Inst* ltS = f->emitEnd(b0, Op::LtS, IT_W, IRFunc::zeroLoc, a8b, b8b);

    Inst* a8c = f->emitEnd(b0, Op::Load, IT_W, IRFunc::zeroLoc, p8);
    a8c->size = 1;
    a8c->sign = true;
    Inst* b8u = f->emitEnd(b0, Op::Load, IT_W, IRFunc::zeroLoc, q8);
    b8u->size = 1;
    b8u->sign = false;
    Inst* eqMix = f->emitEnd(b0, Op::Eq, IT_W, IRFunc::zeroLoc, a8c, b8u);

    Inst* a16 = f->emitEnd(b0, Op::Load, IT_W, IRFunc::zeroLoc, p16);
    a16->size = 2;
    a16->sign = true;
    Inst* b16 = f->emitEnd(b0, Op::Load, IT_W, IRFunc::zeroLoc, q16);
    b16->size = 2;
    b16->sign = true;
    Inst* lt16 = f->emitEnd(b0, Op::LtS, IT_W, IRFunc::zeroLoc, a16, b16);

    Inst* c1 = f->emitConstEnd(b0, 1, IT_W);
    Inst* c2 = f->emitConstEnd(b0, 2, IT_W);
    Inst* c3 = f->emitConstEnd(b0, 3, IT_W);
    Inst* r1 = f->emitEnd(b0, Op::Or, IT_W, IRFunc::zeroLoc, eqS, f->emitEnd(b0, Op::Shl, IT_W, IRFunc::zeroLoc, ltS, c1));
    Inst* r2 = f->emitEnd(b0, Op::Or, IT_W, IRFunc::zeroLoc, r1, f->emitEnd(b0, Op::Shl, IT_W, IRFunc::zeroLoc, eqMix, c2));
    Inst* r3 = f->emitEnd(b0, Op::Or, IT_W, IRFunc::zeroLoc, r2, f->emitEnd(b0, Op::Shl, IT_W, IRFunc::zeroLoc, lt16, c3));
    f->emitEnd(b0, Op::Ret, IT_VOID, IRFunc::zeroLoc, r3);
  }

  // 2. Dominated unsigned range check SExt -> ZExt + cross-block narrow32 + anchor-shared constant base
  static i8 heapBuf[32];
  for (int i = 0; i < 32; i++)
    heapBuf[i] = (i8)(i - 10);
  {
    IRFunc* f = addFunc(M, "guarded_sext_anchor", IT_W, {IT_W, IT_W}, true);
    Block* b0 = f->newBlock(nullptr);
    Block* bHit = f->newBlock(nullptr);
    Block* bMiss = f->newBlock(nullptr);
    Inst* a = f->emitEnd(b0, Op::Arg, IT_W);
    a->imm = 0;
    Inst* b = f->emitEnd(b0, Op::Arg, IT_W);
    b->imm = 1;
    Inst* sum = f->emitEnd(b0, Op::Add, IT_W, IRFunc::zeroLoc, a, b);
    Inst* lim = f->emitConstEnd(b0, 24, IT_W);
    Inst* ok = f->emitEnd(b0, Op::LtU, IT_W, IRFunc::zeroLoc, sum, lim);
    if (M.wordBits == 64)
      ok->imm = 32;
    Inst* br = f->emitEnd(b0, Op::CondBr, IT_VOID, IRFunc::zeroLoc, ok);
    br->tgt[0] = bHit;
    br->tgt[1] = bMiss;
    linkEdge(b0, bHit);
    linkEdge(b0, bMiss);

    Inst* idx = sum;
    if (M.wordBits == 64) {
      idx = f->emitEnd(bHit, Op::SExt, IT_W, IRFunc::zeroLoc, sum);
      idx->imm = 32;
    }
    uintptr_t baseAddr = (uintptr_t)heapBuf;
    Inst* acc = f->emitConstEnd(bHit, 0, IT_W);
    for (int off = 0; off < 4; off++) {
      Inst* cBase = f->emitConstEnd(bHit, (i64)(baseAddr + (uintptr_t)off), IT_W);
      Inst* ptr = f->emitEnd(bHit, Op::Add, IT_W, IRFunc::zeroLoc, idx, cBase);
      Inst* ld = f->emitEnd(bHit, Op::Load, IT_W, IRFunc::zeroLoc, ptr);
      ld->size = 1;
      ld->sign = true;
      acc = f->emitEnd(bHit, Op::Add, IT_W, IRFunc::zeroLoc, acc, ld);
    }
    f->emitEnd(bHit, Op::Ret, IT_VOID, IRFunc::zeroLoc, acc);

    f->emitEnd(bMiss, Op::Ret, IT_VOID, IRFunc::zeroLoc, f->emitConstEnd(bMiss, -999, IT_W));
  }

  // 3. Exact IEEE-754 IToF simplifications: ne(bitcast(itof.s(x)), -0.0),
  //    feq(itof.s(sext32(ftoi.s(itof.s(x)))), itof.s(x)), and dominated ftoi.s(itof.s(x)) -> x
  if (M.wordBits == 64) {
    IRFunc* f = addFunc(M, "itof_exact_rules", IT_W, {IT_W}, true);
    Block* b0 = f->newBlock(nullptr);
    Block* bIn = f->newBlock(nullptr);
    Block* bOut = f->newBlock(nullptr);
    Inst* x = f->emitEnd(b0, Op::Arg, IT_W);
    x->imm = 0;
    Inst* dx = f->emitEnd(b0, Op::IToF, IT_F64, IRFunc::zeroLoc, x);
    dx->sign = true;
    Inst* bits = f->emitEnd(b0, Op::Bitcast, IT_W, IRFunc::zeroLoc, dx);
    Inst* negZero = f->emitConstEnd(b0, (i64)0x8000000000000000ull, IT_W);
    Inst* notNegZero = f->emitEnd(b0, Op::Ne, IT_W, IRFunc::zeroLoc, bits, negZero);
    Inst* fti = f->emitEnd(b0, Op::FToI, IT_W, IRFunc::zeroLoc, dx);
    fti->sign = true;
    Inst* sx = f->emitEnd(b0, Op::SExt, IT_W, IRFunc::zeroLoc, fti);
    sx->imm = 32;
    Inst* dsx = f->emitEnd(b0, Op::IToF, IT_F64, IRFunc::zeroLoc, sx);
    dsx->sign = true;
    Inst* isI32 = f->emitEnd(b0, Op::FEq, IT_W, IRFunc::zeroLoc, dsx, dx);
    Inst* both = f->emitEnd(b0, Op::And, IT_W, IRFunc::zeroLoc, notNegZero, isI32);
    Inst* br = f->emitEnd(b0, Op::CondBr, IT_VOID, IRFunc::zeroLoc, both);
    br->tgt[0] = bIn;
    br->tgt[1] = bOut;
    linkEdge(b0, bIn);
    linkEdge(b0, bOut);

    Inst* c1 = f->emitConstEnd(bIn, 1, IT_W);
    Inst* res = f->emitEnd(bIn, Op::Add, IT_W, IRFunc::zeroLoc, fti, c1);
    f->emitEnd(bIn, Op::Ret, IT_VOID, IRFunc::zeroLoc, res);

    f->emitEnd(bOut, Op::Ret, IT_VOID, IRFunc::zeroLoc, f->emitConstEnd(bOut, -777, IT_W));
  }

  // 4. Countdown LeS exit-on-true loop with 32-bit guard + sext32 IV (Opt::guarded + Opt::lftr)
  //    plus a cold isDeopt exit carrying live values (deopt register-pressure relief).
  {
    IRFunc* f = addFunc(M, "lftr_countdown_deopt", IT_W, {IT_W, IT_W, IT_W}, true);
    Block* b0 = f->newBlock(nullptr);
    Block* bPre = f->newBlock(nullptr);
    Block* bLoop = f->newBlock(nullptr);
    Block* bLatch = f->newBlock(nullptr);
    Block* bExit = f->newBlock(nullptr);
    Block* bDeopt = f->newBlock(nullptr);
    bDeopt->isDeopt = true;

    Inst* arr = f->emitEnd(b0, Op::Arg, IT_W);
    arr->imm = 0;
    Inst* nArg = f->emitEnd(b0, Op::Arg, IT_W);
    nArg->imm = 1;
    Inst* tag = f->emitEnd(b0, Op::Arg, IT_W);
    tag->imm = 2;
    Inst* c0 = f->emitConstEnd(b0, 0, IT_W);
    Inst* le0 = f->emitEnd(b0, Op::LeS, IT_W, IRFunc::zeroLoc, nArg, c0);
    if (M.wordBits == 64)
      le0->imm = 32;
    Inst* br0 = f->emitEnd(b0, Op::CondBr, IT_VOID, IRFunc::zeroLoc, le0);
    br0->tgt[0] = bExit;
    br0->tgt[1] = bPre;
    linkEdge(b0, bExit);
    linkEdge(b0, bPre);

    Inst* nExt = nArg;
    if (M.wordBits == 64) {
      nExt = f->emitEnd(bPre, Op::SExt, IT_W, IRFunc::zeroLoc, nArg);
      nExt->imm = 32;
    }
    Inst* cBad = f->emitConstEnd(bPre, 12345, IT_W);
    Inst* isBad = f->emitEnd(bPre, Op::Eq, IT_W, IRFunc::zeroLoc, tag, cBad);
    Inst* brPre = f->emitEnd(bPre, Op::CondBr, IT_VOID, IRFunc::zeroLoc, isBad);
    brPre->tgt[0] = bDeopt;
    brPre->tgt[1] = bLoop;
    linkEdge(bPre, bDeopt);
    linkEdge(bPre, bLoop);

    Inst* pPhi = f->newInst(Op::Phi, IT_W, bLoop);
    Inst* cPhi = f->newInst(Op::Phi, IT_W, bLoop);
    Inst* sPhi = f->newInst(Op::Phi, IT_W, bLoop);
    bLoop->insts.push(pPhi);
    bLoop->insts.push(cPhi);
    bLoop->insts.push(sPhi);
    Inst* elem = f->emitEnd(bLoop, Op::Load, IT_W, IRFunc::zeroLoc, pPhi);
    elem->size = 4;
    elem->sign = true;
    Inst* sNext = f->emitEnd(bLoop, Op::Add, IT_W, IRFunc::zeroLoc, sPhi, elem);
    Inst* c4 = f->emitConstEnd(bLoop, 4, IT_W);
    Inst* pNext = f->emitEnd(bLoop, Op::Add, IT_W, IRFunc::zeroLoc, pPhi, c4);
    Inst* cm1 = f->emitConstEnd(bLoop, -1, IT_W);
    Inst* cNext = f->emitEnd(bLoop, Op::Add, IT_W, IRFunc::zeroLoc, cPhi, cm1);
    Inst* done = f->emitEnd(bLoop, Op::LeS, IT_W, IRFunc::zeroLoc, cNext, c0);
    Inst* brL = f->emitEnd(bLoop, Op::CondBr, IT_VOID, IRFunc::zeroLoc, done);
    brL->tgt[0] = bExit;
    brL->tgt[1] = bLatch;
    linkEdge(bLoop, bExit);
    linkEdge(bLoop, bLatch);

    Inst* brLatch = f->emitEnd(bLatch, Op::Br, IT_VOID, IRFunc::zeroLoc);
    brLatch->tgt[0] = bLoop;
    linkEdge(bLatch, bLoop);

    addArg(pPhi, arr);
    addArg(pPhi, pNext);
    addArg(cPhi, nExt);
    addArg(cPhi, cNext);
    addArg(sPhi, c0);
    addArg(sPhi, sNext);

    Inst* rPhi = f->newInst(Op::Phi, IT_W, bExit);
    bExit->insts.push(rPhi);
    addArg(rPhi, c0);
    addArg(rPhi, sNext);
    f->emitEnd(bExit, Op::Ret, IT_VOID, IRFunc::zeroLoc, rPhi);

    Inst* dSum = f->emitEnd(bDeopt, Op::Add, IT_W, IRFunc::zeroLoc, nExt, tag);
    f->emitEnd(bDeopt, Op::Ret, IT_VOID, IRFunc::zeroLoc, dSum);
  }

  CompileOptions opt;
  opt.optLevel = 2;
  opt.verifyIr = true;
  opt.verifyMir = true;
  JitImage img;
  Obj o;
  StrBuf err;
  if (!jitCompileIR(M, T, opt, img, o, &err)) {
    fprintf(stderr, "testBackendAndLoopOpts compile failed: %s\n", err.c_str());
    return false;
  }

  auto cmpFn = (intptr_t (*)(const i8*, const i8*, const i16*, const i16*))img.lookup(o, "cmp_narrow_mem");
  auto extFn = (intptr_t (*)(intptr_t, intptr_t))img.lookup(o, "guarded_sext_anchor");
  auto lftrFn = (intptr_t (*)(const i32*, intptr_t, intptr_t))img.lookup(o, "lftr_countdown_deopt");
  if (!cmpFn || !extFn || !lftrFn) {
    fprintf(stderr, "testBackendAndLoopOpts missing symbol\n");
    return false;
  }

  {
    i8 a = -1, b = -1, c = 1, d = -128;
    i16 h1 = -300, h2 = 50;
    if (cmpFn(&a, &b, &h1, &h2) != 9 || cmpFn(&d, &c, &h2, &h1) != 2 || cmpFn(&c, &c, &h1, &h1) != 5) {
      fprintf(stderr, "testBackendAndLoopOpts cmp_narrow_mem failed\n");
      return false;
    }
  }
  if (extFn(2, 3) != -14 || extFn(12, 8) != 46 || extFn(-1, 0) != -999 || extFn(24, 0) != -999) {
    fprintf(stderr, "testBackendAndLoopOpts guarded_sext_anchor failed\n");
    return false;
  }
  if (M.wordBits == 64) {
    auto itofFn = (i64 (*)(i64))img.lookup(o, "itof_exact_rules");
    if (!itofFn || itofFn(0) != 1 || itofFn(-1) != 0 || itofFn(INT32_MIN) != (i64)INT32_MIN + 1 ||
        itofFn(INT32_MAX) != (i64)INT32_MAX + 1 || itofFn((i64)INT32_MAX + 1) != -777 ||
        itofFn((i64)INT32_MIN - 1) != -777 || itofFn(INT64_MIN) != -777 || itofFn(INT64_MAX) != -777) {
      fprintf(stderr, "testBackendAndLoopOpts itof_exact_rules failed\n");
      return false;
    }
  }
  {
    const i32 vals[] = {3, -5, 11, 20, -4, 7};
    if (lftrFn(vals, 0, 0) != 0 || lftrFn(vals, -3, 0) != 0 || lftrFn(vals, 1, 0) != 3 ||
        lftrFn(vals, 6, 0) != 32 || lftrFn(vals, 4, 12345) != 12349) {
      fprintf(stderr, "testBackendAndLoopOpts lftr_countdown_deopt failed\n");
      return false;
    }
  }
  return true;
}

// Verify late narrowLoads (Load.u32 + SExt32 -> Load.s32), x86-64 generalized
// multi-compare & float-compare F_COND branch fusion (including NaN), u32Mask
// TESTMI, cross-block SETCC, and general invariant-pointer sinkLoopStores.
static bool testUltraCodegenOpts(Target& T) {
  IRModule M;
  M.wordBits = T.wordBits();
  M.cc = T.cc;
  const u8 wordSz = (u8)(M.wordBits / 8);
  auto linkEdge = [](Block* a, Block* b) {
    a->succs.push(b);
    b->preds.push(a);
  };

  // 1. Late narrowLoads: u32 load used by (x & 0x3fff) and SExt32(x) >> 14
  //    (with a second s32 load forwarded from the first by forwardLoads).
  {
    IRFunc* f = addFunc(M, "late_narrow_load_sext", IT_W, {IT_W, IT_W}, true);
    Block* b0 = f->newBlock(nullptr);
    Block* b1 = f->newBlock(nullptr);
    Inst* p = f->emitEnd(b0, Op::Arg, IT_W);
    p->imm = 0;
    Inst* q = f->emitEnd(b0, Op::Arg, IT_W);
    q->imm = 1;
    Inst* lu = f->emitEnd(b0, Op::Load, IT_W, IRFunc::zeroLoc, p);
    lu->size = 4;
    lu->sign = false;
    lu->tc = TC_INT + 2;
    Inst* cMask = f->emitConstEnd(b0, 0x3fff, IT_W);
    Inst* lo = f->emitEnd(b0, Op::And, IT_W, IRFunc::zeroLoc, lu, cMask);
    Inst* st = f->emitEnd(b0, Op::Store, IT_VOID, IRFunc::zeroLoc, q, lo);
    st->size = wordSz;
    st->tc = TC_FLOAT + 3;  // disjoint TBAA class so forwardLoads merges ls with lu
    Inst* j0 = f->emitEnd(b0, Op::Br, IT_VOID);
    j0->tgt[0] = b1;
    linkEdge(b0, b1);

    Inst* ls = f->emitEnd(b1, Op::Load, IT_W, IRFunc::zeroLoc, p);
    ls->size = 4;
    ls->sign = true;
    ls->tc = TC_INT + 2;
    Inst* c14 = f->emitConstEnd(b1, 14, IT_W);
    Inst* hi = f->emitEnd(b1, Op::ShrA, IT_W, IRFunc::zeroLoc, ls, c14);
    Inst* sum = f->emitEnd(b1, Op::Add, IT_W, IRFunc::zeroLoc, lo, hi);
    f->emitEnd(b1, Op::Ret, IT_VOID, IRFunc::zeroLoc, sum);
  }

  // 2. Biased 3-way And guard mixing integer LtU + float FEq + float FLt (NaN-safe).
  {
    IRFunc* f = addFunc(M, "cond_tree_and_fp", IT_W, {IT_W, IT_W, IT_F64, IT_F64}, true);
    Block* b0 = f->newBlock(nullptr);
    Block* bOk = f->newBlock(nullptr);
    Block* bDeopt = f->newBlock(nullptr);
    bDeopt->isDeopt = true;

    Inst* idx = f->emitEnd(b0, Op::Arg, IT_W);
    idx->imm = 0;
    Inst* len = f->emitEnd(b0, Op::Arg, IT_W);
    len->imm = 1;
    Inst* d = f->emitEnd(b0, Op::Arg, IT_F64);
    d->imm = 2;
    Inst* lim = f->emitEnd(b0, Op::Arg, IT_F64);
    lim->imm = 3;

    Inst* c1 = f->emitEnd(b0, Op::LtU, IT_W, IRFunc::zeroLoc, idx, len);
    Inst* di = f->emitEnd(b0, Op::FToI, IT_W, IRFunc::zeroLoc, d);
    di->sign = true;
    Inst* df = f->emitEnd(b0, Op::IToF, IT_F64, IRFunc::zeroLoc, di);
    df->sign = true;
    Inst* c2 = f->emitEnd(b0, Op::FEq, IT_W, IRFunc::zeroLoc, df, d);
    Inst* c3 = f->emitEnd(b0, Op::FLt, IT_W, IRFunc::zeroLoc, d, lim);
    Inst* a12 = f->emitEnd(b0, Op::And, IT_W, IRFunc::zeroLoc, c1, c2);
    Inst* all = f->emitEnd(b0, Op::And, IT_W, IRFunc::zeroLoc, a12, c3);
    Inst* br = f->emitEnd(b0, Op::CondBr, IT_VOID, IRFunc::zeroLoc, all);
    br->aux = 995;
    br->tgt[0] = bOk;
    br->tgt[1] = bDeopt;
    linkEdge(b0, bOk);
    linkEdge(b0, bDeopt);

    f->emitEnd(bOk, Op::Ret, IT_VOID, IRFunc::zeroLoc, f->emitConstEnd(bOk, 1, IT_W));
    f->emitEnd(bDeopt, Op::Ret, IT_VOID, IRFunc::zeroLoc, f->emitConstEnd(bDeopt, 0, IT_W));
  }

  // 3. Biased 3-way Or with FNe + 2-way And with FNe in first slot (swap-to-last + NaN).
  {
    IRFunc* f = addFunc(M, "cond_tree_or_fne", IT_W, {IT_W, IT_W, IT_F64, IT_F64}, true);
    Block* b0 = f->newBlock(nullptr);
    Block* bT = f->newBlock(nullptr);
    Block* bF = f->newBlock(nullptr);
    Inst* a = f->emitEnd(b0, Op::Arg, IT_W);
    a->imm = 0;
    Inst* b = f->emitEnd(b0, Op::Arg, IT_W);
    b->imm = 1;
    Inst* x = f->emitEnd(b0, Op::Arg, IT_F64);
    x->imm = 2;
    Inst* y = f->emitEnd(b0, Op::Arg, IT_F64);
    y->imm = 3;
    Inst* z = f->emitConstEnd(b0, 0, IT_W);
    Inst* c1 = f->emitEnd(b0, Op::Eq, IT_W, IRFunc::zeroLoc, a, z);
    Inst* c2 = f->emitEnd(b0, Op::FNe, IT_W, IRFunc::zeroLoc, x, y);
    Inst* c3 = f->emitEnd(b0, Op::LtS, IT_W, IRFunc::zeroLoc, b, z);
    Inst* o12 = f->emitEnd(b0, Op::Or, IT_W, IRFunc::zeroLoc, c1, c2);
    Inst* any = f->emitEnd(b0, Op::Or, IT_W, IRFunc::zeroLoc, o12, c3);
    Inst* br = f->emitEnd(b0, Op::CondBr, IT_VOID, IRFunc::zeroLoc, any);
    br->aux = 950;
    br->tgt[0] = bT;
    br->tgt[1] = bF;
    linkEdge(b0, bT);
    linkEdge(b0, bF);
    f->emitEnd(bT, Op::Ret, IT_VOID, IRFunc::zeroLoc, f->emitConstEnd(bT, 1, IT_W));
    f->emitEnd(bF, Op::Ret, IT_VOID, IRFunc::zeroLoc, f->emitConstEnd(bF, 0, IT_W));
  }
  {
    IRFunc* f = addFunc(M, "cond_tree_and_fne", IT_W, {IT_W, IT_W, IT_F64, IT_F64}, true);
    Block* b0 = f->newBlock(nullptr);
    Block* bT = f->newBlock(nullptr);
    Block* bF = f->newBlock(nullptr);
    Inst* a = f->emitEnd(b0, Op::Arg, IT_W);
    a->imm = 0;
    Inst* b = f->emitEnd(b0, Op::Arg, IT_W);
    b->imm = 1;
    Inst* x = f->emitEnd(b0, Op::Arg, IT_F64);
    x->imm = 2;
    Inst* y = f->emitEnd(b0, Op::Arg, IT_F64);
    y->imm = 3;
    Inst* c1 = f->emitEnd(b0, Op::FNe, IT_W, IRFunc::zeroLoc, x, y);
    Inst* c2 = f->emitEnd(b0, Op::LtU, IT_W, IRFunc::zeroLoc, a, b);
    Inst* both = f->emitEnd(b0, Op::And, IT_W, IRFunc::zeroLoc, c1, c2);
    Inst* br = f->emitEnd(b0, Op::CondBr, IT_VOID, IRFunc::zeroLoc, both);
    br->tgt[0] = bT;
    br->tgt[1] = bF;
    linkEdge(b0, bT);
    linkEdge(b0, bF);
    f->emitEnd(bT, Op::Ret, IT_VOID, IRFunc::zeroLoc, f->emitConstEnd(bT, 1, IT_W));
    f->emitEnd(bF, Op::Ret, IT_VOID, IRFunc::zeroLoc, f->emitConstEnd(bF, 0, IT_W));
  }

  // 4. u32Mask TESTMI on memory load (0x80010000u) + cross-block SETCC value.
  {
    IRFunc* f = addFunc(M, "testmi_u32mask", IT_W, {IT_W, IT_W}, true);
    Block* b0 = f->newBlock(nullptr);
    Block* b1 = f->newBlock(nullptr);
    Block* b2 = f->newBlock(nullptr);
    Inst* p = f->emitEnd(b0, Op::Arg, IT_W);
    p->imm = 0;
    Inst* k = f->emitEnd(b0, Op::Arg, IT_W);
    k->imm = 1;
    Inst* c7 = f->emitConstEnd(b0, 7, IT_W);
    Inst* eq7 = f->emitEnd(b0, Op::Eq, IT_W, IRFunc::zeroLoc, k, c7);
    Inst* ld = f->emitEnd(b0, Op::Load, IT_W, IRFunc::zeroLoc, p);
    ld->size = wordSz;
    Inst* mask = f->emitConstEnd(b0, (i64)0x80010000u, IT_W);
    Inst* masked = f->emitEnd(b0, Op::And, IT_W, IRFunc::zeroLoc, ld, mask);
    Inst* z = f->emitConstEnd(b0, 0, IT_W);
    Inst* nz = f->emitEnd(b0, Op::Ne, IT_W, IRFunc::zeroLoc, masked, z);
    Inst* br = f->emitEnd(b0, Op::CondBr, IT_VOID, IRFunc::zeroLoc, nz);
    br->tgt[0] = b1;
    br->tgt[1] = b2;
    linkEdge(b0, b1);
    linkEdge(b0, b2);
    Inst* r1 = f->emitEnd(b1, Op::Add, IT_W, IRFunc::zeroLoc, eq7, f->emitConstEnd(b1, 10, IT_W));
    f->emitEnd(b1, Op::Ret, IT_VOID, IRFunc::zeroLoc, r1);
    f->emitEnd(b2, Op::Ret, IT_VOID, IRFunc::zeroLoc, eq7);
  }

  // 5. General invariant-pointer sinkLoopStores:
  //    (a) unconditional store in header H (with cold isDeopt exit flushing acc)
  //    (b) dominating store in preheader L.P with conditional store inside loop
  {
    IRFunc* f = addFunc(M, "sink_ptr_hdr", IT_VOID, {IT_W, IT_W, IT_W}, true);
    Block* b0 = f->newBlock(nullptr);
    Block* bH = f->newBlock(nullptr);
    Block* bDeopt = f->newBlock(nullptr);
    Block* bExit = f->newBlock(nullptr);
    bDeopt->isDeopt = true;

    Inst* acc = f->emitEnd(b0, Op::Arg, IT_W);
    acc->imm = 0;
    Inst* arr = f->emitEnd(b0, Op::Arg, IT_W);
    arr->imm = 1;
    Inst* n = f->emitEnd(b0, Op::Arg, IT_W);
    n->imm = 2;
    Inst* c0 = f->emitConstEnd(b0, 0, IT_W);
    Inst* gt0 = f->emitEnd(b0, Op::LtS, IT_W, IRFunc::zeroLoc, c0, n);
    Inst* br0 = f->emitEnd(b0, Op::CondBr, IT_VOID, IRFunc::zeroLoc, gt0);
    br0->tgt[0] = bH;
    br0->tgt[1] = bExit;
    linkEdge(b0, bH);
    linkEdge(b0, bExit);

    Inst* iPhi = f->newInst(Op::Phi, IT_W, bH);
    bH->insts.push(iPhi);
    const u8 tcWord = (u8)(TC_INT + (wordSz == 8 ? 3 : 2));
    Inst* cur = f->emitEnd(bH, Op::Load, IT_W, IRFunc::zeroLoc, acc);
    cur->size = wordSz;
    cur->tc = tcWord;
    Inst* c1 = f->emitConstEnd(bH, 1, IT_W);
    Inst* nxt = f->emitEnd(bH, Op::Add, IT_W, IRFunc::zeroLoc, cur, c1);
    Inst* st = f->emitEnd(bH, Op::Store, IT_VOID, IRFunc::zeroLoc, acc, nxt);
    st->size = wordSz;
    st->tc = tcWord;
    Inst* off = f->emitEnd(bH, Op::Shl, IT_W, IRFunc::zeroLoc, iPhi, f->emitConstEnd(bH, 2, IT_W));
    Inst* elem = f->emitEnd(bH, Op::Load, IT_W, IRFunc::zeroLoc, f->emitEnd(bH, Op::Add, IT_W, IRFunc::zeroLoc, arr, off));
    elem->size = 4;
    elem->sign = true;
    elem->tc = TC_FLOAT + 2;
    Inst* neg = f->emitEnd(bH, Op::LtS, IT_W, IRFunc::zeroLoc, elem, c0);
    Block* bStep = f->newBlock(nullptr);
    Inst* brD = f->emitEnd(bH, Op::CondBr, IT_VOID, IRFunc::zeroLoc, neg);
    brD->tgt[0] = bDeopt;
    brD->tgt[1] = bStep;
    linkEdge(bH, bDeopt);
    linkEdge(bH, bStep);

    Inst* cur2 = f->emitEnd(bStep, Op::Load, IT_W, IRFunc::zeroLoc, acc);
    cur2->size = wordSz;
    cur2->tc = tcWord;
    Inst* nxt2 = f->emitEnd(bStep, Op::Add, IT_W, IRFunc::zeroLoc, cur2, elem);
    Inst* st2 = f->emitEnd(bStep, Op::Store, IT_VOID, IRFunc::zeroLoc, acc, nxt2);
    st2->size = wordSz;
    st2->tc = tcWord;
    Inst* iNext = f->emitEnd(bStep, Op::Add, IT_W, IRFunc::zeroLoc, iPhi, c1);
    Inst* more = f->emitEnd(bStep, Op::LtS, IT_W, IRFunc::zeroLoc, iNext, n);
    Inst* brL = f->emitEnd(bStep, Op::CondBr, IT_VOID, IRFunc::zeroLoc, more);
    brL->tgt[0] = bH;
    brL->tgt[1] = bExit;
    linkEdge(bStep, bH);
    linkEdge(bStep, bExit);

    addArg(iPhi, c0);
    addArg(iPhi, iNext);
    f->emitEnd(bDeopt, Op::Ret, IT_VOID);
    f->emitEnd(bExit, Op::Ret, IT_VOID);
  }
  {
    IRFunc* f = addFunc(M, "sink_ptr_pre", IT_VOID, {IT_W, IT_W, IT_W}, true);
    Block* b0 = f->newBlock(nullptr);
    Block* bH = f->newBlock(nullptr);
    Block* bAdd = f->newBlock(nullptr);
    Block* bStep = f->newBlock(nullptr);
    Block* bExit = f->newBlock(nullptr);

    Inst* acc = f->emitEnd(b0, Op::Arg, IT_W);
    acc->imm = 0;
    Inst* arr = f->emitEnd(b0, Op::Arg, IT_W);
    arr->imm = 1;
    Inst* n = f->emitEnd(b0, Op::Arg, IT_W);
    n->imm = 2;
    const u8 tcWord = (u8)(TC_INT + (wordSz == 8 ? 3 : 2));
    Inst* c0 = f->emitConstEnd(b0, 0, IT_W);
    Inst* st0 = f->emitEnd(b0, Op::Store, IT_VOID, IRFunc::zeroLoc, acc, c0);
    st0->size = wordSz;
    st0->tc = tcWord;
    Inst* gt0 = f->emitEnd(b0, Op::LtS, IT_W, IRFunc::zeroLoc, c0, n);
    Inst* br0 = f->emitEnd(b0, Op::CondBr, IT_VOID, IRFunc::zeroLoc, gt0);
    br0->tgt[0] = bH;
    br0->tgt[1] = bExit;
    linkEdge(b0, bH);
    linkEdge(b0, bExit);

    Inst* iPhi = f->newInst(Op::Phi, IT_W, bH);
    bH->insts.push(iPhi);
    Inst* off = f->emitEnd(bH, Op::Shl, IT_W, IRFunc::zeroLoc, iPhi, f->emitConstEnd(bH, 2, IT_W));
    Inst* elem = f->emitEnd(bH, Op::Load, IT_W, IRFunc::zeroLoc, f->emitEnd(bH, Op::Add, IT_W, IRFunc::zeroLoc, arr, off));
    elem->size = 4;
    elem->sign = true;
    elem->tc = TC_FLOAT + 2;
    Inst* pos = f->emitEnd(bH, Op::LtS, IT_W, IRFunc::zeroLoc, c0, elem);
    Inst* brP = f->emitEnd(bH, Op::CondBr, IT_VOID, IRFunc::zeroLoc, pos);
    brP->tgt[0] = bAdd;
    brP->tgt[1] = bStep;
    linkEdge(bH, bAdd);
    linkEdge(bH, bStep);

    Inst* cur = f->emitEnd(bAdd, Op::Load, IT_W, IRFunc::zeroLoc, acc);
    cur->size = wordSz;
    cur->tc = tcWord;
    Inst* nxt = f->emitEnd(bAdd, Op::Add, IT_W, IRFunc::zeroLoc, cur, elem);
    Inst* st = f->emitEnd(bAdd, Op::Store, IT_VOID, IRFunc::zeroLoc, acc, nxt);
    st->size = wordSz;
    st->tc = tcWord;
    Inst* jA = f->emitEnd(bAdd, Op::Br, IT_VOID);
    jA->tgt[0] = bStep;
    linkEdge(bAdd, bStep);

    Inst* iNext = f->emitEnd(bStep, Op::Add, IT_W, IRFunc::zeroLoc, iPhi, f->emitConstEnd(bStep, 1, IT_W));
    Inst* more = f->emitEnd(bStep, Op::LtS, IT_W, IRFunc::zeroLoc, iNext, n);
    Inst* brL = f->emitEnd(bStep, Op::CondBr, IT_VOID, IRFunc::zeroLoc, more);
    brL->tgt[0] = bH;
    brL->tgt[1] = bExit;
    linkEdge(bStep, bH);
    linkEdge(bStep, bExit);

    addArg(iPhi, c0);
    addArg(iPhi, iNext);
    f->emitEnd(bExit, Op::Ret, IT_VOID);
  }

  CompileOptions opt;
  opt.optLevel = 2;
  opt.verifyIr = true;
  opt.verifyMir = true;
  JitImage img;
  Obj o;
  StrBuf err;
  if (!jitCompileIR(M, T, opt, img, o, &err)) {
    fprintf(stderr, "testUltraCodegenOpts compile failed: %s\n", err.c_str());
    return false;
  }

  auto narrowFn = (intptr_t (*)(const i32*, intptr_t*))img.lookup(o, "late_narrow_load_sext");
  auto andFpFn = (intptr_t (*)(uintptr_t, uintptr_t, double, double))img.lookup(o, "cond_tree_and_fp");
  auto orFneFn = (intptr_t (*)(intptr_t, intptr_t, double, double))img.lookup(o, "cond_tree_or_fne");
  auto andFneFn = (intptr_t (*)(uintptr_t, uintptr_t, double, double))img.lookup(o, "cond_tree_and_fne");
  auto testmiFn = (intptr_t (*)(const uintptr_t*, intptr_t))img.lookup(o, "testmi_u32mask");
  auto sinkHdrFn = (void (*)(intptr_t*, const i32*, intptr_t))img.lookup(o, "sink_ptr_hdr");
  auto sinkPreFn = (void (*)(intptr_t*, const i32*, intptr_t))img.lookup(o, "sink_ptr_pre");
  if (!narrowFn || !andFpFn || !orFneFn || !andFneFn || !testmiFn || !sinkHdrFn || !sinkPreFn) {
    fprintf(stderr, "testUltraCodegenOpts missing symbol\n");
    return false;
  }

  {
    intptr_t sink = 0;
    i32 vPos = (123 << 14) | 456, vNeg = (i32)((u32)-32768 | 7u);
    if (narrowFn(&vPos, &sink) != (456 + 123) || sink != 456 ||
        narrowFn(&vNeg, &sink) != (7 + (vNeg >> 14)) || sink != 7) {
      fprintf(stderr, "testUltraCodegenOpts late_narrow_load_sext failed\n");
      return false;
    }
  }
  {
    volatile double z = 0.0;
    double nan = z / z;
    if (andFpFn(2, 5, 3.0, 10.0) != 1 || andFpFn(5, 5, 3.0, 10.0) != 0 ||
        andFpFn(2, 5, 3.5, 10.0) != 0 || andFpFn(2, 5, nan, 10.0) != 0 ||
        andFpFn(2, 5, 10.0, 10.0) != 0 || andFpFn(2, 5, 3.0, nan) != 0) {
      fprintf(stderr, "testUltraCodegenOpts cond_tree_and_fp failed\n");
      return false;
    }
    if (orFneFn(1, 2, 3.0, 3.0) != 0 || orFneFn(0, 2, 3.0, 3.0) != 1 ||
        orFneFn(1, -1, 3.0, 3.0) != 1 || orFneFn(1, 2, 3.0, 4.0) != 1 ||
        orFneFn(1, 2, nan, 3.0) != 1 || orFneFn(1, 2, nan, nan) != 1) {
      fprintf(stderr, "testUltraCodegenOpts cond_tree_or_fne failed\n");
      return false;
    }
    if (andFneFn(1, 5, 2.0, 3.0) != 1 || andFneFn(1, 5, 2.0, 2.0) != 0 ||
        andFneFn(5, 5, 2.0, 3.0) != 0 || andFneFn(1, 5, nan, 2.0) != 1 ||
        andFneFn(5, 5, nan, 2.0) != 0) {
      fprintf(stderr, "testUltraCodegenOpts cond_tree_and_fne failed\n");
      return false;
    }
  }
  {
    uintptr_t hi = (uintptr_t)0x80000000u, lo = (uintptr_t)0x0000ffffu;
    if (testmiFn(&hi, 7) != 11 || testmiFn(&hi, 3) != 10 || testmiFn(&lo, 7) != 1 || testmiFn(&lo, 3) != 0) {
      fprintf(stderr, "testUltraCodegenOpts testmi_u32mask failed\n");
      return false;
    }
  }
  {
    const i32 a1[] = {3, 5, 7, 9};
    const i32 a2[] = {3, 5, -1, 9};
    intptr_t acc = 10;
    sinkHdrFn(&acc, a1, 4);
    if (acc != 10 + 4 + (3 + 5 + 7 + 9)) {
      fprintf(stderr, "testUltraCodegenOpts sink_ptr_hdr full failed (%lld)\n", (long long)acc);
      return false;
    }
    acc = 10;
    sinkHdrFn(&acc, a2, 4);
    if (acc != 21) {
      fprintf(stderr, "testUltraCodegenOpts sink_ptr_hdr deopt flush failed (%lld)\n", (long long)acc);
      return false;
    }
    const i32 a3[] = {-2, 4, 0, 7, -5, 11};
    acc = 999;
    sinkPreFn(&acc, a3, 6);
    if (acc != 22) {
      fprintf(stderr, "testUltraCodegenOpts sink_ptr_pre failed (%lld)\n", (long long)acc);
      return false;
    }
  }
  return true;
}

#ifndef _WIN32
static bool testStrTabConcurrent() {
  struct Ctx {
    std::atomic<bool> start{false};
    std::atomic<bool> failed{false};
    Sym sharedBase = 0;
  };
  struct Arg {
    Ctx* ctx;
    int tid;
  };
  Ctx ctx;
  ctx.sharedBase = strtab.intern("strtab_hot_shared_0");
  auto fn = [](void* p) -> void* {
    Arg* a = (Arg*)p;
    Ctx* c = a->ctx;
    int tid = a->tid;
    while (!c->start.load(std::memory_order_acquire)) {
    }
    char buf[64];
    for (int i = 0; i < 2000; i++) {
      Sym s0 = strtab.intern("strtab_hot_shared_0");
      if (s0 != c->sharedBase) {
        c->failed.store(true, std::memory_order_relaxed);
        return nullptr;
      }
      int n = snprintf(buf, sizeof buf, "strtab_shared_%d", i & 255);
      Sym s1 = strtab.intern(buf, (u32)n);
      if (std::string_view(S(s1)) != std::string_view(buf, (size_t)n)) {
        c->failed.store(true, std::memory_order_relaxed);
        return nullptr;
      }
      n = snprintf(buf, sizeof buf, "strtab_t%d_u%d", tid, i);
      Sym s2 = strtab.intern(buf, (u32)n);
      if (std::string_view(S(s2)) != std::string_view(buf, (size_t)n) || strtab.intern(buf, (u32)n) != s2) {
        c->failed.store(true, std::memory_order_relaxed);
        return nullptr;
      }
    }
    return nullptr;
  };
  pthread_t th[4];
  Arg args[4];
  for (int t = 0; t < 4; t++) {
    args[t] = Arg{&ctx, t};
    if (pthread_create(&th[t], nullptr, fn, &args[t]) != 0)
      return false;
  }
  ctx.start.store(true, std::memory_order_release);
  for (int t = 0; t < 4; t++)
    pthread_join(th[t], nullptr);
  if (ctx.failed.load()) {
    fprintf(stderr, "testStrTabConcurrent failed\n");
    return false;
  }
  return true;
}
#endif

static intptr_t symTabHelperA(intptr_t x) { return x * 3 + 1; }
static intptr_t symTabHelperB(intptr_t x) { return x * 5 + 2; }
static intptr_t symTabHelperC(intptr_t x) { return x + 99; }

static bool testJitSymTableAndReclaim(Target& T) {
  JitSymTable symTab;
  char nameBuf[64][32];
  for (int i = 0; i < 64; i++) {
    snprintf(nameBuf[i], sizeof nameBuf[i], "dummy_host_sym_%d", i);
    symTab.add(nameBuf[i], (void*)&symTabHelperA, true);
  }
  symTab.add("symtab_fn", (void*)&symTabHelperA, true);
  symTab.add("symtab_fn", (void*)&symTabHelperB, true);  // duplicate: first wins
  symTab.add("symtab_ovr", (void*)&symTabHelperA, true);

  JitCodeCache cache;
  cache.chunkBytes = 256ull << 10;
  CompileOptions opt;
  opt.optLevel = 2;
  opt.jitFast = true;

  auto compileAndRun = [&](intptr_t arg, const Vec<JitSym>* overrides, intptr_t want, std::unique_ptr<JitImage>& outImg,
                           Obj& outObj) -> bool {
    IRModule M;
    M.wordBits = T.wordBits();
    M.ptrBits = T.ptrBits();
    M.bigEndian = T.bigEndian;
    M.cc = T.cc;
    IRFunc* e1 = addFunc(M, "symtab_fn", IT_W, {IT_W}, false);
    IRFunc* e2 = addFunc(M, "symtab_ovr", IT_W, {IT_W}, false);
    IRFunc* f = addFunc(M, "caller", IT_W, {IT_W}, true);
    Block* b = f->newBlock(nullptr);
    Inst* x = f->emitEnd(b, Op::Arg, IT_W);
    x->imm = 0;
    Inst* c1 = f->emitEnd(b, Op::Call, IT_W, IRFunc::zeroLoc, x);
    c1->imm = e1->index;
    Inst* c2 = f->emitEnd(b, Op::Call, IT_W, IRFunc::zeroLoc, c1);
    c2->imm = e2->index;
    f->emitEnd(b, Op::Ret, IT_VOID, IRFunc::zeroLoc, c2);
    outImg = std::make_unique<JitImage>();
    StrBuf err;
    if (!jitCompileIR(M, T, opt, *outImg, outObj, &err, overrides, nullptr, &cache, &symTab)) {
      fprintf(stderr, "testJitSymTableAndReclaim compile failed: %s\n", err.c_str());
      return false;
    }
    auto fn = (intptr_t (*)(intptr_t))outImg->lookup(outObj, "caller");
    if (!fn || fn(arg) != want) {
      fprintf(stderr, "testJitSymTableAndReclaim got %lld want %lld\n", fn ? (long long)fn(arg) : -1ll, (long long)want);
      return false;
    }
    return true;
  };

  {
    std::unique_ptr<JitImage> img;
    Obj o;
    if (!compileAndRun(10, nullptr, 94, img, o))
      return false;
    Vec<JitSym> ovr;
    ovr.push(JitSym{"symtab_ovr", (void*)&symTabHelperC, true});
    std::unique_ptr<JitImage> img2;
    Obj o2;
    if (!compileAndRun(10, &ovr, 130, img2, o2))
      return false;
  }

  std::unique_ptr<JitImage> ring[8];
  Obj ringObj[8];
  for (int i = 0; i < 300; i++) {
    int slot = i & 7;
    ring[slot].reset();
    if (!compileAndRun(i & 31, nullptr, ((i & 31) * 3 + 1) * 3 + 1, ring[slot], ringObj[slot]))
      return false;
  }
  for (int i = 0; i < 8; i++)
    ring[i].reset();
#if !defined(_WIN32) && !(defined(__APPLE__) && defined(__aarch64__))
  if (cache.chunks.n > 1) {
    fprintf(stderr, "testJitSymTableAndReclaim: cache leaked chunks (%u)\n", cache.chunks.n);
    return false;
  }
  if (cache.chunks.n == 1 && (cache.chunks[0].used != 0 || cache.freeList.n != 0)) {
    fprintf(stderr, "testJitSymTableAndReclaim: incomplete reclamation (used=%llu free=%u)\n",
            (unsigned long long)cache.chunks[0].used, cache.freeList.n);
    return false;
  }
#endif
  return true;
}

static bool testBaselineRegallocMultiArch(Target& hostT) {
  auto buildStressModule = [](IRModule& M, Target& T) {
    M.wordBits = T.wordBits();
    M.ptrBits = T.ptrBits();
    M.bigEndian = T.bigEndian;
    M.cc = T.cc;
    IRFunc* helper = addFunc(M, "base_helper", IT_W, {IT_W, IT_W}, false);
    IRFunc* f = addFunc(M, "base_stress", IT_W, {IT_W, IT_W, IT_F64}, true);
    Block* entry = f->newBlock(nullptr);
    Block* loop = f->newBlock(nullptr);
    Block* body = f->newBlock(nullptr);
    Block* done = f->newBlock(nullptr);
    Inst* n = f->emitEnd(entry, Op::Arg, IT_W);
    n->imm = 0;
    Inst* seed = f->emitEnd(entry, Op::Arg, IT_W);
    seed->imm = 1;
    Inst* fseed = f->emitEnd(entry, Op::Arg, IT_F64);
    fseed->imm = 2;
    Inst* c0 = f->emitConstEnd(entry, 0, IT_W);
    Inst* cross[12];
    for (int k = 0; k < 12; k++)
      cross[k] = f->emitEnd(entry, Op::Add, IT_W, IRFunc::zeroLoc, seed, f->emitConstEnd(entry, k + 1, IT_W));
    irEmitBr(f, entry, loop, IRFunc::zeroLoc);

    Inst* phiI = f->emitEnd(loop, Op::Phi, IT_W);
    Inst* phiAcc = f->emitEnd(loop, Op::Phi, IT_W);
    Inst* phiF = f->emitEnd(loop, Op::Phi, IT_F64);
    addArg(phiI, c0);
    addArg(phiAcc, c0);
    addArg(phiF, fseed);
    Inst* cmp = f->emitEnd(loop, Op::LtS, IT_W, IRFunc::zeroLoc, phiI, n);
    irEmitCondBr(f, loop, cmp, body, done, IRFunc::zeroLoc);

    Inst* loc[18];
    for (int k = 0; k < 18; k++)
      loc[k] = f->emitEnd(body, Op::Add, IT_W, IRFunc::zeroLoc, phiI, cross[k % 12]);
    Inst* call = f->emitEnd(body, Op::Call, IT_W, IRFunc::zeroLoc, loc[0], loc[1]);
    call->imm = helper->index;
    Inst* sum = call;
    for (int k = 0; k < 18; k++)
      sum = f->emitEnd(body, Op::Add, IT_W, IRFunc::zeroLoc, sum, loc[k]);
    Inst* nextAcc = f->emitEnd(body, Op::Add, IT_W, IRFunc::zeroLoc, phiAcc, sum);
    Inst* nextF = f->emitEnd(body, Op::FAdd, IT_F64, IRFunc::zeroLoc, phiF, fseed);
    Inst* nextI = f->emitEnd(body, Op::Add, IT_W, IRFunc::zeroLoc, phiI, f->emitConstEnd(body, 1, IT_W));
    irEmitBr(f, body, loop, IRFunc::zeroLoc);
    addArg(phiI, nextI);
    addArg(phiAcc, nextAcc);
    addArg(phiF, nextF);

    Inst* fi = f->emitEnd(done, Op::FToI, IT_W, IRFunc::zeroLoc, phiF);
    fi->sign = true;
    Inst* res = f->emitEnd(done, Op::Add, IT_W, IRFunc::zeroLoc, phiAcc, fi);
    for (int k = 0; k < 12; k++)
      res = f->emitEnd(done, Op::Add, IT_W, IRFunc::zeroLoc, res, cross[k]);
    f->emitEnd(done, Op::Ret, IT_VOID, IRFunc::zeroLoc, res);
  };

  const char* archs[] = {"x86-64", "arm64", "ppc", "rv64"};
  for (const char* name : archs) {
    Target* T = targetByName(name);
    if (!T)
      continue;
    IRModule M;
    buildStressModule(M, *T);
    CompileOptions opt;
    opt.optLevel = 0;
    opt.baseline = true;
    opt.verifyIr = true;
    opt.verifyMir = true;
    Obj o;
    compileIR(M, *T, opt, o, false);
    if (!o.text.n) {
      fprintf(stderr, "testBaselineRegallocMultiArch(%s): empty text\n", name);
      return false;
    }
  }

  IRModule M;
  buildStressModule(M, hostT);
  CompileOptions opt;
  opt.optLevel = 0;
  opt.baseline = true;
  opt.verifyIr = true;
  opt.verifyMir = true;
  Vec<JitSym> syms;
  syms.push(JitSym{"base_helper", (void*)+[](intptr_t a, intptr_t b) -> intptr_t { return a ^ b; }, true});
  JitCodeCache cache;
  JitImage img;
  Obj o;
  StrBuf err;
  if (!jitCompileIR(M, hostT, opt, img, o, &err, &syms, nullptr, &cache)) {
    fprintf(stderr, "testBaselineRegallocMultiArch(host) failed: %s\n", err.c_str());
    return false;
  }
  auto fn = (intptr_t (*)(intptr_t, intptr_t, double))img.lookup(o, "base_stress");
  if (!fn)
    return false;
  intptr_t n = 10, seed = 7;
  double fseed = 1.5;
  intptr_t want = 0;
  double fsum = fseed;
  for (intptr_t i = 0; i < n; i++) {
    intptr_t l0 = i + seed + 1, l1 = i + seed + 2;
    intptr_t s = l0 ^ l1;
    for (int k = 0; k < 18; k++)
      s += i + seed + (k % 12) + 1;
    want += s;
    fsum += fseed;
  }
  want += (intptr_t)fsum;
  for (int k = 0; k < 12; k++)
    want += seed + k + 1;
  intptr_t got = fn(n, seed, fseed);
  if (got != want) {
    fprintf(stderr, "testBaselineRegallocMultiArch(host): got %lld want %lld\n", (long long)got, (long long)want);
    return false;
  }
  return true;
}

static VmSafepointRegistry* gNovelSpReg = nullptr;
static VmSafepointAnchor* gNovelSpTop = nullptr;
static std::vector<uint64_t> gNovelSpSeen;
static uint64_t novelGcProbe(uint64_t a0, uint64_t a1, uint64_t, uint64_t) {
  gNovelSpSeen.clear();
  if (gNovelSpReg)
    gNovelSpReg->walkAnchorChain(gNovelSpTop, [](uint64_t v) { gNovelSpSeen.push_back(v); });
  return a0 + a1;
}
static intptr_t novelHybridStackProbe(uintptr_t spTop) {
  VmCpuRegs regs;
  vmCaptureCalleeSavedRegs(regs);
  volatile int anchor = 0;
  uintptr_t lo = (uintptr_t)&anchor;
  uintptr_t hi = spTop;
  gNovelSpSeen.clear();
  if (gNovelSpReg && lo < hi)
    gNovelSpReg->scanStackHybrid(
        lo, hi, regs,
        [](uint64_t v) { gNovelSpSeen.push_back(v); },
        [](uintptr_t) {});
  return (intptr_t)gNovelSpSeen.size();
}
static intptr_t novelDiskHostAdd(intptr_t a, intptr_t b) { return a * 11 + b; }

static bool testNovelJitTechniques(Target& T) {
  // 1. Multi-frame precise Op::Safepoint stackmaps (VmSafepointRegistry + vmSafepointCall4 + CFI unwind + hybrid scan)
  if (vmSafepointBridgeSupported() && T.elfMachine == EM_X86_64) {
    IRModule M;
    M.wordBits = T.wordBits();
    M.ptrBits = T.ptrBits();
    M.bigEndian = T.bigEndian;
    M.cc = T.cc;

    IRFunc* spCall4 = addFunc(M, "vm_sp_call4", IT_W, {IT_W, IT_W, IT_W, IT_W, IT_W, IT_W}, false);
    IRFunc* hybridProbe = addFunc(M, "hybrid_probe", IT_W, {IT_W}, false);

    // inner(a0..a5): holds 8 live values across vmSafepointCall4(novelGcProbe) -> Op::Safepoint(202)
    IRFunc* inner = addFunc(M, "sp_inner", IT_W, {IT_W, IT_W, IT_W, IT_W, IT_W, IT_W}, true);
    inner->noinline = true;
    {
      Block* b = inner->newBlock(nullptr);
      Inst* a[6];
      for (u32 i = 0; i < 6; i++) {
        a[i] = inner->emitEnd(b, Op::Arg, IT_W);
        a[i]->imm = i;
      }
      Inst* d0 = inner->emitEnd(b, Op::Add, IT_W, IRFunc::zeroLoc, a[0], a[1]);
      Inst* d1 = inner->emitEnd(b, Op::Add, IT_W, IRFunc::zeroLoc, a[2], a[3]);
      Inst* c = inner->emitEnd(b, Op::Call, IT_W);
      c->imm = spCall4->index;
      addArg(c, a[0]);
      addArg(c, a[1]);
      addArg(c, inner->emitConstEnd(b, 0, IT_W));
      addArg(c, inner->emitConstEnd(b, 0, IT_W));
      addArg(c, inner->emitConstEnd(b, (i64)(uintptr_t)&novelGcProbe, IT_W));
      addArg(c, inner->emitConstEnd(b, (i64)(uintptr_t)&gNovelSpTop, IT_W));
      Inst* sp = inner->emitEnd(b, Op::Safepoint, IT_VOID);
      sp->imm = 202;
      for (u32 i = 0; i < 6; i++)
        addArg(sp, a[i]);
      addArg(sp, d0);
      addArg(sp, d1);
      Inst* sum = c;
      for (u32 i = 0; i < 6; i++)
        sum = inner->emitEnd(b, Op::Add, IT_W, IRFunc::zeroLoc, sum, a[i]);
      sum = inner->emitEnd(b, Op::Add, IT_W, IRFunc::zeroLoc, sum, d0);
      sum = inner->emitEnd(b, Op::Add, IT_W, IRFunc::zeroLoc, sum, d1);
      inner->emitEnd(b, Op::Ret, IT_VOID, IRFunc::zeroLoc, sum);
    }

    // outer(x0..x5): holds 8 distinct roots across Call(inner) -> Op::Safepoint(101)
    IRFunc* outer = addFunc(M, "sp_outer", IT_W, {IT_W, IT_W, IT_W, IT_W, IT_W, IT_W}, true);
    {
      Block* b = outer->newBlock(nullptr);
      Inst* x[6];
      for (u32 i = 0; i < 6; i++) {
        x[i] = outer->emitEnd(b, Op::Arg, IT_W);
        x[i]->imm = i;
      }
      Inst* y0 = outer->emitEnd(b, Op::Add, IT_W, IRFunc::zeroLoc, x[0], outer->emitConstEnd(b, 1000, IT_W));
      Inst* y1 = outer->emitEnd(b, Op::Add, IT_W, IRFunc::zeroLoc, x[1], outer->emitConstEnd(b, 2000, IT_W));
      Inst* c = outer->emitEnd(b, Op::Call, IT_W);
      c->imm = inner->index;
      for (u32 i = 0; i < 6; i++)
        addArg(c, outer->emitConstEnd(b, (i64)(5000 + i), IT_W));
      Inst* sp = outer->emitEnd(b, Op::Safepoint, IT_VOID);
      sp->imm = 101;
      for (u32 i = 0; i < 6; i++)
        addArg(sp, x[i]);
      addArg(sp, y0);
      addArg(sp, y1);
      Inst* sum = c;
      for (u32 i = 0; i < 6; i++)
        sum = outer->emitEnd(b, Op::Add, IT_W, IRFunc::zeroLoc, sum, x[i]);
      sum = outer->emitEnd(b, Op::Add, IT_W, IRFunc::zeroLoc, sum, y0);
      sum = outer->emitEnd(b, Op::Add, IT_W, IRFunc::zeroLoc, sum, y1);
      outer->emitEnd(b, Op::Ret, IT_VOID, IRFunc::zeroLoc, sum);
    }

    // hybrid_fn(spTop, v0..v4): tests JVM-style hybrid scanStackHybrid
    IRFunc* hfn = addFunc(M, "sp_hybrid", IT_W, {IT_W, IT_W, IT_W, IT_W, IT_W, IT_W}, true);
    {
      Block* b = hfn->newBlock(nullptr);
      Inst* a[6];
      for (u32 i = 0; i < 6; i++) {
        a[i] = hfn->emitEnd(b, Op::Arg, IT_W);
        a[i]->imm = i;
      }
      Inst* s0 = hfn->emitEnd(b, Op::Add, IT_W, IRFunc::zeroLoc, a[1], a[2]);
      Inst* s1 = hfn->emitEnd(b, Op::Add, IT_W, IRFunc::zeroLoc, a[3], a[4]);
      Inst* s2 = hfn->emitEnd(b, Op::Add, IT_W, IRFunc::zeroLoc, a[4], a[5]);
      Inst* c = hfn->emitEnd(b, Op::Call, IT_W, IRFunc::zeroLoc, a[0]);
      c->imm = hybridProbe->index;
      Inst* sp = hfn->emitEnd(b, Op::Safepoint, IT_VOID);
      sp->imm = 303;
      for (u32 i = 1; i < 6; i++)
        addArg(sp, a[i]);
      addArg(sp, s0);
      addArg(sp, s1);
      addArg(sp, s2);
      Inst* sum = c;
      for (u32 i = 1; i < 6; i++)
        sum = hfn->emitEnd(b, Op::Add, IT_W, IRFunc::zeroLoc, sum, a[i]);
      sum = hfn->emitEnd(b, Op::Add, IT_W, IRFunc::zeroLoc, sum, s0);
      sum = hfn->emitEnd(b, Op::Add, IT_W, IRFunc::zeroLoc, sum, s1);
      sum = hfn->emitEnd(b, Op::Add, IT_W, IRFunc::zeroLoc, sum, s2);
      hfn->emitEnd(b, Op::Ret, IT_VOID, IRFunc::zeroLoc, sum);
    }

    Vec<JitSym> syms;
    syms.push(JitSym{"vm_sp_call4", (void*)&vmSafepointCall4, true});
    syms.push(JitSym{"hybrid_probe", (void*)&novelHybridStackProbe, true});
    CompileOptions opt;
    opt.optLevel = 2;
    JitImage img;
    Obj o;
    StrBuf err;
    if (!jitCompileIR(M, T, opt, img, o, &err, &syms))
      return fprintf(stderr, "testNovelJitTechniques(safepoint) compile failed: %s\n", err.c_str()), false;

    VmSafepointRegistry reg;
    reg.registerImage(img, o);
    gNovelSpReg = &reg;
    gNovelSpTop = nullptr;

    auto fnOuter = (intptr_t (*)(intptr_t, intptr_t, intptr_t, intptr_t, intptr_t, intptr_t))img.lookup(o, "sp_outer");
    if (!fnOuter)
      return fprintf(stderr, "testNovelJitTechniques: missing sp_outer\n"), false;
    fnOuter(11, 22, 33, 44, 55, 66);
    if (gNovelSpTop != nullptr || reg.stats.preciseFrames != 2 || gNovelSpSeen.size() != 16 ||
        reg.stats.preciseRegRoots == 0 || reg.stats.preciseSlotRoots == 0) {
      gNovelSpReg = nullptr;
      return fprintf(stderr, "testNovelJitTechniques(safepoint): frames=%llu seen=%zu regs=%llu slots=%llu\n",
                     (unsigned long long)reg.stats.preciseFrames, gNovelSpSeen.size(),
                     (unsigned long long)reg.stats.preciseRegRoots, (unsigned long long)reg.stats.preciseSlotRoots),
             false;
    }
    const uint64_t expected[16] = {5000, 5001, 5002, 5003, 5004, 5005, 10001, 10005,
                                   11, 22, 33, 44, 55, 66, 1011, 2022};
    for (uint64_t want : expected) {
      bool found = false;
      for (uint64_t got : gNovelSpSeen)
        if (got == want) {
          found = true;
          break;
        }
      if (!found) {
        gNovelSpReg = nullptr;
        return fprintf(stderr, "testNovelJitTechniques(safepoint): missing exact root %llu\n",
                       (unsigned long long)want),
               false;
      }
    }

    // Verify JVM-style hybrid scanStackHybrid skips JIT spill frames and visits precise roots.
    volatile int stackTopAnchor = 0;
    uint64_t framesBefore = reg.stats.preciseFrames;
    auto fnHybrid = (intptr_t (*)(uintptr_t, intptr_t, intptr_t, intptr_t, intptr_t, intptr_t))img.lookup(o, "sp_hybrid");
    if (!fnHybrid) {
      gNovelSpReg = nullptr;
      return false;
    }
    fnHybrid((uintptr_t)&stackTopAnchor, 701, 702, 703, 704, 705);
    gNovelSpReg = nullptr;
    if (reg.stats.preciseFrames <= framesBefore || reg.stats.bytesSkippedConservative == 0)
      return fprintf(stderr, "testNovelJitTechniques(hybrid): frames=%llu skipped=%llu\n",
                     (unsigned long long)(reg.stats.preciseFrames - framesBefore),
                     (unsigned long long)reg.stats.bytesSkippedConservative),
             false;
  }

  // 2. Zero-branch VmWatchPage & VmWatchEpoch guard pages via Op::LoadTrap + SIGSEGV recovery
  if (VmWatchPage::supported() && (T.elfMachine == EM_X86_64 || T.elfMachine == EM_AARCH64)) {
    VmWatchEpoch watchEpoch;
    VmWatchPage resetPage;
    if (!resetPage.init())
      return fprintf(stderr, "testNovelJitTechniques(watch): resetPage.init failed\n"), false;
    const void* epAddr = watchEpoch.currentAddr();
    if (!epAddr)
      return fprintf(stderr, "testNovelJitTechniques(watch): currentAddr null\n"), false;

    IRModule M;
    M.wordBits = T.wordBits();
    M.ptrBits = T.ptrBits();
    M.bigEndian = T.bigEndian;
    M.cc = T.cc;

    // watch_epoch_fn(n): returns n*10 on fast path, traps to n*100 + 7 on watchEpoch.invalidate()
    {
      IRFunc* f = addFunc(M, "watch_epoch_fn", IT_W, {IT_W}, true);
      Block* entry = f->newBlock(nullptr);
      Block* slow = f->newBlock(nullptr);
      slow->isDeopt = true;
      Inst* n = f->emitEnd(entry, Op::Arg, IT_W);
      n->imm = 0;
      vmEmitWatchGuard(f, entry, epAddr, slow);
      Inst* fast = f->emitEnd(entry, Op::Mul, IT_W, IRFunc::zeroLoc, n, f->emitConstEnd(entry, 10, IT_W));
      f->emitEnd(entry, Op::Ret, IT_VOID, IRFunc::zeroLoc, fast);
      Inst* s1 = f->emitEnd(slow, Op::Mul, IT_W, IRFunc::zeroLoc, n, f->emitConstEnd(slow, 100, IT_W));
      Inst* s2 = f->emitEnd(slow, Op::Add, IT_W, IRFunc::zeroLoc, s1, f->emitConstEnd(slow, 7, IT_W));
      f->emitEnd(slow, Op::Ret, IT_VOID, IRFunc::zeroLoc, s2);
    }
    // watch_reset_fn(n): tests resettable trip() -> arm() cycle
    {
      IRFunc* f = addFunc(M, "watch_reset_fn", IT_W, {IT_W}, true);
      Block* entry = f->newBlock(nullptr);
      Block* slow = f->newBlock(nullptr);
      slow->isDeopt = true;
      Inst* n = f->emitEnd(entry, Op::Arg, IT_W);
      n->imm = 0;
      vmEmitWatchGuard(f, entry, resetPage.addr(), slow);
      Inst* fast = f->emitEnd(entry, Op::Add, IT_W, IRFunc::zeroLoc, n, f->emitConstEnd(entry, 1, IT_W));
      f->emitEnd(entry, Op::Ret, IT_VOID, IRFunc::zeroLoc, fast);
      Inst* s = f->emitEnd(slow, Op::Add, IT_W, IRFunc::zeroLoc, n, f->emitConstEnd(slow, 999, IT_W));
      f->emitEnd(slow, Op::Ret, IT_VOID, IRFunc::zeroLoc, s);
    }

    CompileOptions opt;
    opt.optLevel = 2;
    JitImage img;
    Obj o;
    StrBuf err;
    if (!jitCompileIR(M, T, opt, img, o, &err))
      return fprintf(stderr, "testNovelJitTechniques(watch) compile failed: %s\n", err.c_str()), false;
    VmTrapScope trapScope;
    trapScope.registerImage(img, o);
    auto fnEp = (intptr_t (*)(intptr_t))img.lookup(o, "watch_epoch_fn");
    auto fnRs = (intptr_t (*)(intptr_t))img.lookup(o, "watch_reset_fn");
    if (!fnEp || !fnRs)
      return false;
    uint64_t hits0 = VmTrapRegistry::instance().trapHits();
    if (fnEp(5) != 50 || VmTrapRegistry::instance().trapHits() != hits0)
      return fprintf(stderr, "testNovelJitTechniques(watch): armed fast path failed\n"), false;
    watchEpoch.invalidate();
    if (fnEp(5) != 507 || VmTrapRegistry::instance().trapHits() != hits0 + 1)
      return fprintf(stderr, "testNovelJitTechniques(watch): invalidated trap failed\n"), false;
    if (fnRs(10) != 11)
      return fprintf(stderr, "testNovelJitTechniques(watch): resetPage armed failed\n"), false;
    resetPage.trip();
    if (fnRs(10) != 1009)
      return fprintf(stderr, "testNovelJitTechniques(watch): resetPage tripped failed\n"), false;
    resetPage.arm();
    if (fnRs(10) != 11)
      return fprintf(stderr, "testNovelJitTechniques(watch): resetPage re-armed failed\n"), false;
  }

  // 3. FX!32 persistent relocatable Obj (.opt) & Profile (.prf) disk cache round-trip
  {
    char cacheDir[] = "tmp/jit-diskcache-test-XXXXXX";
#ifndef _WIN32
    if (!mkdtemp(cacheDir))
      return fprintf(stderr, "testNovelJitTechniques(diskcache): mkdtemp failed\n"), false;
#endif
    auto buildMod = [&](IRModule& M, Vec<JitSym>& syms) {
      M.wordBits = T.wordBits();
      M.ptrBits = T.ptrBits();
      M.bigEndian = T.bigEndian;
      M.cc = T.cc;
      IRFunc* ext = addFunc(M, "novel_disk_add", IT_W, {IT_W, IT_W}, false);
      syms.push(JitSym{"novel_disk_add", (void*)&novelDiskHostAdd, true});
      IRFunc* f = addFunc(M, "disk_kernel", IT_W, {IT_W, IT_W}, true);
      Block* b = f->newBlock(nullptr);
      Inst* a = f->emitEnd(b, Op::Arg, IT_W);
      a->imm = 0;
      Inst* bp = f->emitEnd(b, Op::Arg, IT_W);
      bp->imm = 1;
      Inst* c = f->emitEnd(b, Op::Call, IT_W, IRFunc::zeroLoc, a, bp);
      c->imm = ext->index;
      Inst* sp = f->emitEnd(b, Op::Safepoint, IT_VOID);
      sp->imm = 77;
      addArg(sp, a);
      addArg(sp, bp);
      Inst* out = f->emitEnd(b, Op::Add, IT_W, IRFunc::zeroLoc, c, a);
      f->emitEnd(b, Op::Ret, IT_VOID, IRFunc::zeroLoc, out);
    };

    CompileOptions opt;
    opt.optLevel = 2;
    std::unordered_set<Sym> safeSyms = {strtab.intern("novel_disk_add")};
    intptr_t coldRes = 0, warmRes = 0;
    u32 coldSpCnt = 0, warmSpCnt = 0;
    {
      VmDiskCache dcCold;
      dcCold.setDir(cacheDir);
      IRModule M;
      Vec<JitSym> syms;
      buildMod(M, syms);
      if (!VmDiskCache::isModuleRelocatable(M, safeSyms))
        return fprintf(stderr, "testNovelJitTechniques(diskcache): module unexpectedly non-relocatable\n"), false;
      uint64_t kh = VmDiskCache::hashIRModule(M, T, opt, &syms);
      JitImage img;
      Obj o;
      StrBuf err;
      if (!dcCold.compileOrLoad("test", kh, M, T, opt, img, o, &err, &syms))
        return fprintf(stderr, "testNovelJitTechniques(diskcache): cold compile failed: %s\n", err.c_str()), false;
      if (dcCold.objMisses != 1 || dcCold.objStores != 1 || dcCold.objHits != 0)
        return fprintf(stderr, "testNovelJitTechniques(diskcache): bad cold stats\n"), false;
      coldSpCnt = o.safepoints.n;
      auto fn = (intptr_t (*)(intptr_t, intptr_t))img.lookup(o, "disk_kernel");
      coldRes = fn ? fn(7, 5) : -1;

      VmProfile prof;
      auto& pe = prof.getOrAdd(0xdeadbeef1234ull);
      pe.callCount = 4096;
      pe.loopHits = 100000;
      pe.tier = 3;
      pe.flags = 1;
      pe.observedShapes = {17, 42, 99};
      if (!dcCold.saveProfile("test", 0xfeedfaceull, prof))
        return fprintf(stderr, "testNovelJitTechniques(diskcache): saveProfile failed\n"), false;
    }
    {
      // Warm start: brand new VmDiskCache, JitImage, Obj -> must hit disk with zero compileIR!
      VmDiskCache dcWarm;
      dcWarm.setDir(cacheDir);
      IRModule M;
      Vec<JitSym> syms;
      buildMod(M, syms);
      uint64_t kh = VmDiskCache::hashIRModule(M, T, opt, &syms);
      JitImage img;
      Obj o;
      StrBuf err;
      if (!dcWarm.compileOrLoad("test", kh, M, T, opt, img, o, &err, &syms))
        return fprintf(stderr, "testNovelJitTechniques(diskcache): warm load failed: %s\n", err.c_str()), false;
      if (dcWarm.objHits != 1 || dcWarm.objMisses != 0)
        return fprintf(stderr, "testNovelJitTechniques(diskcache): warm start missed cache\n"), false;
      warmSpCnt = o.safepoints.n;
      auto fn = (intptr_t (*)(intptr_t, intptr_t))img.lookup(o, "disk_kernel");
      warmRes = fn ? fn(7, 5) : -2;

      VmProfile prof2;
      if (!dcWarm.loadProfile("test", 0xfeedfaceull, prof2))
        return fprintf(stderr, "testNovelJitTechniques(diskcache): loadProfile failed\n"), false;
      const VmProfileEntry* pe2 = prof2.find(0xdeadbeef1234ull);
      if (!pe2 || pe2->callCount != 4096 || pe2->loopHits != 100000 || pe2->tier != 3 ||
          pe2->observedShapes.size() != 3 || pe2->observedShapes[1] != 42)
        return fprintf(stderr, "testNovelJitTechniques(diskcache): profile round-trip mismatch\n"), false;
    }
#ifndef _WIN32
    std::string rmCmd = std::string("rm -rf ") + cacheDir;
    (void)std::system(rmCmd.c_str());
#endif
    if (coldRes != 89 || warmRes != 89 || coldSpCnt == 0 || warmSpCnt != coldSpCnt)
      return fprintf(stderr, "testNovelJitTechniques(diskcache): cold=%lld warm=%lld sp=%u/%u\n",
                     (long long)coldRes, (long long)warmRes, coldSpCnt, warmSpCnt),
             false;
  }
  return true;
}

#ifdef __linux__
// Exercise the single-mapping fallback even on hosts with memfd_create.
static bool testSingleMapping() {
  const long page = sysconf(_SC_PAGESIZE);
  if (page <= 0)
    return false;
  const u64 size = 3 * (u64)page;
  void* mem = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (mem == MAP_FAILED)
    return false;
  JitCodeCache cache;
  cache.chunks.push(JitCodeCache::Chunk{(u8*)mem, nullptr, size, 0});
  for (int i = 0; i < 3; ++i) {
    if (cache.reserve(16) != (u8*)mem + i * page)
      return false;
    cache.commit(16);
  }
  return true;
}
#endif

int main() {
#ifdef __linux__
  if (!testSingleMapping()) {
    fprintf(stderr, "jit_api: single-mapping page isolation failed\n");
    return 1;
  }
#endif
  if (!testArmPlt() || !testIa64Plt())
    return 1;
  const char* host = hostTarget();
  if (!host) {
    printf("jit_api: host target not supported for JIT, skipping\n");
    return 0;
  }
  Target* T = targetByName(host);
  if (!T) {
    fprintf(stderr, "jit_api: targetByName(%s) failed\n", host);
    return 1;
  }
  T->machineOption("ieee");  // Alpha: NaNs do not trap
  if (!testScalarAndVec(*T))
    return 1;
  if (!testDynamicCodegenOpts(*T))
    return 1;
  if (!testBackendAndLoopOpts(*T))
    return 1;
  if (!testUltraCodegenOpts(*T))
    return 1;
  if (!testTierFast(*T))
    return 1;
  if (!testMixedSlotPromote(*T))
    return 1;
  if (!testJitFeatures(*T))
    return 1;
  if (!testFMinMaxModes(*T))
    return 1;
  if (!testHostCallbacks(*T))
    return 1;
#ifndef _WIN32
  if (!T->pe && !testThreadLocal(*T))
    return 1;
#endif
  if (!testNonFatalError(*T))
    return 1;
  if (!testIrTargetRoundTrip(*T))
    return 1;
  // Verify a subsequent valid compile still works after error recovery.
  if (!testScalarAndVec(*T))
    return 1;
#if defined(__x86_64__) && !defined(_WIN32)
  if (!testPhase2CCJit(*T))
    return 1;
#endif
  if (!testPhase2FastCompileFunc(*T))
    return 1;
  if (!testHostHelpers(*T) || !testFloatsInWords(*T))
    return 1;
  if (!testPhase2PatchAndTrap(*T))
    return 1;
  if (!testNovelJitTechniques(*T))
    return 1;
  if (!testVec16s())
    return 1;
#ifndef _WIN32
  if (!testStrTabConcurrent())
    return 1;
  if (!testPhase2ParallelCompile())
    return 1;
#endif
  if (!testJitSymTableAndReclaim(*T))
    return 1;
  if (!testBaselineRegallocMultiArch(*T))
    return 1;
  printf("jit_api: OK (%s)\n", host);
  return 0;
}
