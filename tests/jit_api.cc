// rivr - standalone in-process IR -> native JIT library (librivr.a) test
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/jit.h"
#include "codegen/link.h"
#include "codegen/target.h"
#include "comp/abi.h"
#include "comp/compile.h"
#include <cmath>
#include <cstdio>
#include <memory>
#ifndef _WIN32
#include <pthread.h>
#endif

static float hostScale(float x, float k) { return x * k + 1.5f; }

static void* gSafepointPc = nullptr;
static void safepointProbe() { gSafepointPc = __builtin_return_address(0); }
static intptr_t patchTargetA(intptr_t x) { return x + 10; }
static intptr_t patchTargetB(intptr_t x) { return x * 3; }
static intptr_t touchSlot(intptr_t* p) { return *p; }
static intptr_t tailCallee(intptr_t a, intptr_t b) { return a * 7 + b; }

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
    intptr_t got = fn(1, 2, 3, 4, 5, 6);
    intptr_t want = (1 + 2 + 3 + 4 + 5 + 6) + (3 + 5 + 7 + 9);
    if (got != want)
      return fprintf(stderr, "testJitFeatures(safepoint): got %lld want %lld\n", (long long)got, (long long)want), false;
    if (!o.safepoints.n || o.safepoints[0].id != 42 || o.safepoints[0].locCnt != 10)
      return fprintf(stderr, "testJitFeatures(safepoint): bad table n=%u\n", o.safepoints.n), false;
    const SafepointEntry* e = img.lookupSafepoint(o, gSafepointPc);
    // On hosts without post-call reloads before OP_SAFEPOINT, gSafepointPc matches exactly;
    // when cold-call/spill reloads sit between call and OP_SAFEPOINT, table still has our id=42 entry.
    if (e && (e->id != 42 || e->locCnt != 10))
      return fprintf(stderr, "testJitFeatures(safepoint): bad lookup id=%u cnt=%u\n", e->id, e->locCnt), false;
    u32 nReg = 0, nSlot = 0;
    for (u32 k = 0; k < o.safepoints[0].locCnt; k++) {
      const SafepointLoc& loc = o.safepointLocs[o.safepoints[0].locOff + k];
      if (loc.kind == 0)
        nReg++;
      else if (loc.kind == 1)
        nSlot++;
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
      syms.push(JitSym{"callee1", fn1Ptr});
      syms.push(JitSym{"patch_fn", (void*)&patchTargetA});
      StrBuf err;
      if (!jitCompileIR(M, T, opt, img2, o2, &err, &syms, nullptr, &cache))
        return fprintf(stderr, "testJitFeatures(cache2) failed: %s\n", err.c_str()), false;
      auto fn2 = (intptr_t (*)(intptr_t))img2.lookup(o2, "caller2");
      if (!fn2 || fn2(5) != 115)
        return fprintf(stderr, "testJitFeatures(cache2): got %lld want 115\n", fn2 ? (long long)fn2(5) : -1ll), false;
      // Live patch patch_fn -> patchTargetB via GOT if PLT/GOT was used, or via jitPatchRel32 if direct rel32 was used.
      if (img2.patchGot("patch_fn", (void*)&patchTargetB)) {
        if (fn2(5) != 315)
          return fprintf(stderr, "testJitFeatures(patchGot): got %lld want 315\n", (long long)fn2(5)), false;
      } else if (T.elfMachine == EM_X86_64) {
        // Direct rel32 call: find 0xE8/0xE9 site in caller2 pointing to patchTargetA and patch in place.
        u8* p = (u8*)fn2;
        bool patched = false;
        for (u32 off = 0; off + 5 <= o2.text.n; off++) {
          if (p[off] == 0xE8 || p[off] == 0xE9) {
            i32 disp = 0;
            memcpy(&disp, p + off + 1, 4);
            if ((uintptr_t)(p + off + 5 + disp) == (uintptr_t)&patchTargetA) {
              patched = jitPatchRel32(p + off, (void*)&patchTargetB);
              break;
            }
          }
        }
        if (!patched || fn2(5) != 315)
          return fprintf(stderr, "testJitFeatures(jitPatchRel32): patched=%d got=%lld\n", (int)patched, (long long)fn2(5)), false;
      }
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

    Vec<JitSym> syms;
    syms.push(JitSym{"touch_slot", (void*)&touchSlot});
    syms.push(JitSym{"tail_callee", (void*)&tailCallee});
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

int main() {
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
  if (!testScalarAndVec(*T))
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
  // Verify a subsequent valid compile still works after error recovery.
  if (!testScalarAndVec(*T))
    return 1;
  printf("jit_api: OK (%s)\n", host);
  return 0;
}
