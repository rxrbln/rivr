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
#ifndef _WIN32
#include <pthread.h>
#endif

static float hostScale(float x, float k) { return x * k + 1.5f; }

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
