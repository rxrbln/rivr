// rivr - JavaScript WebAssembly API (WebAssembly.*) bridge for jsjit
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include "examples/vm/wasm/wasm_gc.h"

struct JSWasmState {
  JSVal pendingHostErr = JS_UNDEF;
  bool hasPendingHostErr = false;
  JSVal lastTrap = JS_UNDEF;  // the error of a trap, which no handler in WebAssembly may take
  std::shared_ptr<rivr_wasm::Tag> jsTag;  // WebAssembly.JSTag: any other value that JavaScript throws
  struct ExternRefSlot {
    JSVal val = JS_UNDEF;
    bool alive = false;
    bool marked = false;
  };
  std::vector<ExternRefSlot> externRefs;
  std::vector<uint32_t> externRefFreeList;
  // Finds the handle of a value that was passed lately, a value can have several of them
  struct HandleOf {
    JSVal val = JS_UNDEF;
    uint64_t ref = 0;
  };
  std::array<HandleOf, 1024> handleOf{};
  static constexpr size_t kMinHandles = 64 * 1024;
  size_t handleLimit = kMinHandles;
  std::shared_ptr<rivr_wasm::GcHeap> heap;
  std::unordered_map<uint64_t, JSObject*> gcWrappers;  // what JavaScript has of objects of WebAssembly GC
  uint32_t wasmCallDepth = 0;
  std::unordered_map<rivr_wasm::Instance*, JSObject*> instMap;

  struct AsyncDone {
    uint64_t jobId = 0;
    bool ok = false;
    std::shared_ptr<rivr_wasm::Module> mod;
    std::string err;
  };
  struct AsyncQueue {
    std::mutex mu;
    bool alive = true;
    std::atomic<bool> hasReady{false};
    std::atomic<uint32_t> pendingCount{0};
    std::vector<AsyncDone> completed;
  };
  struct PendingJob {
    JSObject* promiseObj = nullptr;
    JSVal importObj = JS_UNDEF;
    bool isInstantiate = false;
    u32 realm = 0;
  };
  std::shared_ptr<AsyncQueue> asyncQueue;
  std::unordered_map<uint64_t, PendingJob> pendingJobs;
  uint64_t nextJobId = 1;
  std::vector<std::unique_ptr<JitBundle>> wasmBridgeBundles;
  std::unordered_map<uint64_t, void*> wasmPureHostCache;
  void* wasmDirectThunk[5] = {};
  std::unordered_map<std::string, void*> plainCalls;  // JSWasmFunc::call by the types of the signature
};

struct JSWasmModule {
  std::shared_ptr<rivr_wasm::Module> mod;
};

struct JSWasmMemoryState {
  JSRuntime* rt = nullptr;
  JSObject* bufferObj = nullptr;
  bool alive = true;
  JSObject* self = nullptr;
  u32 realm = 0;  // where the next buffer belongs
  std::thread::id thread = std::this_thread::get_id();  // the one that runs `rt`
};

struct JSWasmMemory {
  std::shared_ptr<rivr_wasm::Memory> mem;
  std::shared_ptr<JSWasmMemoryState> state;
};

struct JSWasmTable {
  std::shared_ptr<rivr_wasm::Table> table;
};

struct JSWasmGlobal {
  std::shared_ptr<rivr_wasm::Global> global;
};

struct JSWasmTag {
  std::shared_ptr<rivr_wasm::Tag> tag;
};

struct JSWasmException {
  std::shared_ptr<rivr_wasm::WasmException> ex;
};

struct JSWasmFastHostCtx {
  JSRuntime* rt = nullptr;
  JSVal fnVal = JS_UNDEF;
  JSClosure* cl = nullptr;
  void* const* jitFastPtr = nullptr;
  const bool* jitFastFixedPtr = nullptr;
  u32 callScope = 0;
  u32 realm = 0;  // of the instance
};
static_assert(std::is_standard_layout_v<JSWasmFastHostCtx>, "JSWasmFastHostCtx must be standard layout");

struct JSWasmInstance {
  JSRuntime* rt = nullptr;
  u32 realm = 0;
  std::shared_ptr<rivr_wasm::Instance> inst;
  JSObject* exportsObj = nullptr;
  std::vector<JSVal> hostFuncRoots;
  std::deque<JSWasmFastHostCtx> fastHostCtxs;
  std::vector<JSVal> funcWrappers;
  std::vector<JSObject*> memWrappers;
  std::vector<JSObject*> tableWrappers;
  std::vector<JSObject*> globalWrappers;
  std::vector<JSObject*> tagWrappers;
};

struct JSWasmFunc {
  JSObject* instObj = nullptr;
  std::shared_ptr<rivr_wasm::Instance> inst;
  uint32_t funcIdx = 0;
  rivr_wasm::FuncType type;
  void* const* directFn = nullptr;  // where the code of the best tier is
  uint8_t fastKind = 0;
  bool noTrap = false;
  bool hasV128 = false;
  bool isPlain = false;  // numbers without BigInt, few of them, and at most one result
  rivr_wasm::EntryFn entry = nullptr;
  // Once the optimized code is there: a compiled call, which returns JS_HOLE if the general way must be taken
  using Call = JSVal (*)(JSRuntime* rt, JSWasmFunc* wf, JSVal callee, const JSVal* args, uintptr_t argc);
  Call call = nullptr;
  rivr_wasm::WasmCtx* ctx = nullptr;
  const std::atomic<bool>* hasReady = nullptr;
};

// Runs what follows in a realm, for code that WebAssembly or the event loop called
struct WasmRealm : JSRuntime::ScopeSwitch {
  WasmRealm(JSRuntime* rt, u32 realm)
      : ScopeSwitch(rt, realm == rt->curRealm ? rt->curScope : realm ? rt->realms[realm]->scope : 0) {}
};

static JSClosure* wasmNewFunc(JSRuntime* rt, JSNativeFn fn, u32 numUpvals) {
  JSClosure* cl = rt->newClosure(nullptr, fn, numUpvals);
  cl->realm = rt->curRealm;
  return cl;
}

static void destroyWasmState(JSWasmState* st) {
  if (st && st->asyncQueue) {
    std::lock_guard<std::mutex> lk(st->asyncQueue->mu);
    st->asyncQueue->alive = false;
    st->asyncQueue->completed.clear();
    st->asyncQueue->hasReady.store(false, std::memory_order_release);
  }
  delete st;
}

static u32 wasmGetCallDepth(const JSWasmState* st) {
  return st ? st->wasmCallDepth : 0;
}

static void wasmSetCallDepth(JSWasmState* st, u32 d) {
  if (st)
    st->wasmCallDepth = d;
}

static inline void wasmMarkHostRef(JSRuntime* rt, uint64_t ref) {
  if (!rivr_wasm::isHostRef(ref) || !rt->wasmState)
    return;
  auto& refs = rt->wasmState->externRefs;
  size_t idx = (size_t)rivr_wasm::hostRefIdx(ref);
  if (idx < refs.size() && refs[idx].alive && !refs[idx].marked) {
    refs[idx].marked = true;
    rt->markVal(refs[idx].val);
  }
}

// Of a type whose values are made from and into those of JavaScript without a collection
static bool wasmIsValueRef(rivr_wasm::ValType t) {
  return rivr_wasm::topOf(t) == rivr_wasm::ValType::ExternRef || rivr_wasm::topOf(t) == rivr_wasm::ValType::AnyRef;
}

static void wasmMarkInstance(JSRuntime* rt, const void* ownerCtx) {
  const auto* ctx = static_cast<const rivr_wasm::WasmCtx*>(ownerCtx);
  if (!ctx || !ctx->inst || !rt->wasmState)
    return;
  const auto& im = rt->wasmState->instMap;
  if (auto it = im.find(ctx->inst); it != im.end() && it->second)
    rt->markObj(it->second);
}

// What a reference keeps: a value of JavaScript or the instance of a function
static void wasmMarkRef(JSRuntime* rt, const rivr_wasm::Val& v) {
  if (wasmIsValueRef(v.type) && rt->wasmState)
    rt->wasmState->heap->markWord(v.u.raw);
  else if (rivr_wasm::isFuncRef(v.type) && v.u.raw != rivr_wasm::REF_NULL)
    wasmMarkInstance(rt, rivr_wasm::funcCell(v.u.raw)->ownerCtx);
}

static void wasmMarkException(JSRuntime* rt, const rivr_wasm::WasmException& ex) {
  for (const rivr_wasm::Val& v : ex.payload)
    wasmMarkRef(rt, v);
  wasmMarkHostRef(rt, ex.host);
}

static void wasmMarkTable(JSRuntime* rt, const rivr_wasm::Table* tbl) {
  if (!tbl)
    return;
  const auto* ents = tbl->data();
  uint32_t sz = tbl->size();
  if (rivr_wasm::isFuncRef(tbl->elemType()))
    for (uint32_t i = 0; i < sz; i++)
      wasmMarkInstance(rt, ents[i].ownerCtx);
  else
    for (uint32_t i = 0; i < sz; i++)
      wasmMarkRef(rt, rivr_wasm::Val::fromRawSlot(tbl->elemType(), ents[i].rawRef));
}

static void markWasmRoots(JSRuntime* rt, bool minor) {
  JSWasmState* st = rt->wasmState;
  if (!st)
    return;
  if (!st->wasmCallDepth)
    st->lastTrap = JS_UNDEF;
  rt->markVal(st->pendingHostErr);
  rt->markVal(st->lastTrap);
  for (const auto& kv : st->pendingJobs) {
    rt->markObj(kv.second.promiseObj);
    rt->markVal(kv.second.importObj);
    rt->markRealm(kv.second.realm);
  }
  if ((minor || st->wasmCallDepth > 0) && !st->instMap.empty()) {
    // Keep live Wasm instances rooted during minor GC (JIT table.set / cross-instance element
    // segments do not emit JS generational write barriers) and during major GC while Wasm JIT
    // frames (including call_indirect targets) are active on the C stack.
    for (const auto& kv : st->instMap)
      rt->markObj(kv.second);
  }
  if (!minor) {
    for (auto& slot : st->externRefs)
      slot.marked = false;
    st->heap->begin();
    if (rivr_wasm::outermostCall()) {
      for (const rivr_wasm::Instance* i : st->heap->instances)
        i->markRoots(*st->heap);
      for (uint64_t ref : st->heap->held)
        st->heap->markWord(ref);
      st->heap->markStack();
    }
  } else {
    for (const auto& kv : st->gcWrappers)
      rt->markObj(kv.second);
    for (const auto& slot : st->externRefs)
      if (slot.alive)
        rt->markVal(slot.val);
  }
}

static void sweepWasmExternRefs(JSRuntime* rt) {
  JSWasmState* st = rt->wasmState;
  if (!st)
    return;
  st->heap->finish();
  for (auto it = st->gcWrappers.begin(); it != st->gcWrappers.end();)
    it = ObjSlabPool::isMarkedBit(it->second) ? std::next(it) : st->gcWrappers.erase(it);
  if (st->externRefs.empty())
    return;
  st->handleOf = {};
  size_t live = 0;
  for (size_t i = 0; i < st->externRefs.size(); i++) {
    auto& slot = st->externRefs[i];
    live += slot.marked;
    if (slot.alive && !slot.marked) {
      slot = {};
      st->externRefFreeList.push_back((uint32_t)i);
    }
  }
  st->handleLimit = std::max(JSWasmState::kMinHandles, 2 * live);
  if (!live) {
    st->externRefs.clear();
    st->externRefFreeList.clear();
  }
}

static void markWasmNativeObj(JSRuntime* rt, JSObject* o) {
  switch ((NativeKind)o->nativeKind) {
  case NK_WASM_MEMORY: {
    auto* wm = static_cast<JSWasmMemory*>(o->nativeData);
    if (wm && wm->state) {
      rt->markObj(wm->state->bufferObj);
      rt->markRealm(wm->state->realm);
    }
    break;
  }
  case NK_WASM_TABLE: {
    auto* wt = static_cast<JSWasmTable*>(o->nativeData);
    if (wt && wt->table)
      wasmMarkTable(rt, wt->table.get());
    break;
  }
  case NK_WASM_GLOBAL: {
    auto* wg = static_cast<JSWasmGlobal*>(o->nativeData);
    if (wg) {
      if (wg->global)
        wasmMarkRef(rt, wg->global->getVal());
    }
    break;
  }
  case NK_WASM_EXCEPTION: {
    auto* we = static_cast<JSWasmException*>(o->nativeData);
    if (we && we->ex)
      wasmMarkException(rt, *we->ex);
    break;
  }
  case NK_WASM_INSTANCE: {
    auto* wi = static_cast<JSWasmInstance*>(o->nativeData);
    if (wi) {
      rt->markObj(wi->exportsObj);
      rt->markRealm(wi->realm);
      for (JSVal v : wi->hostFuncRoots)
        rt->markVal(v);
      for (JSVal v : wi->funcWrappers)
        rt->markVal(v);
      for (JSObject* mo : wi->memWrappers)
        rt->markObj(mo);
      for (JSObject* to : wi->tableWrappers)
        rt->markObj(to);
      for (JSObject* go : wi->globalWrappers)
        rt->markObj(go);
      for (JSObject* tago : wi->tagWrappers)
        rt->markObj(tago);
      if (wi->inst && wi->inst->module()) {
        auto mod = wi->inst->module();
        uint32_t nTables = mod->totalTables();
        for (uint32_t ti = 0; ti < nTables; ti++) {
          auto tbl = wi->inst->table(ti);
          if (tbl)
            wasmMarkTable(rt, tbl.get());
        }
        uint32_t nGlobals = mod->numImportedGlobals + (uint32_t)mod->globals.size();
        for (uint32_t gi = 0; gi < nGlobals; gi++) {
          auto gl = wi->inst->global(gi);
          if (gl)
            wasmMarkRef(rt, gl->getVal());
        }
        for (const auto& ex : wi->inst->heldExceptions())
          wasmMarkException(rt, *ex);
        if (rt->wasmState)
          wi->inst->markRoots(*rt->wasmState->heap);
      }
    }
    break;
  }
  case NK_WASM_GC:
    if (rt->wasmState)
      rt->wasmState->heap->markWord(rivr_wasm::gcRef(static_cast<rivr_wasm::GcObject*>(o->nativeData)));
    break;
  case NK_WASM_FUNC: {
    auto* wf = static_cast<JSWasmFunc*>(o->nativeData);
    if (wf)
      rt->markObj(wf->instObj);
    break;
  }
  default: break;
  }
}

static void destroyWasmNativeObj(JSObject& o) {
  switch ((NativeKind)o.nativeKind) {
  case NK_WASM_MODULE: delete static_cast<JSWasmModule*>(o.nativeData); break;
  case NK_WASM_INSTANCE: {
    auto* wi = static_cast<JSWasmInstance*>(o.nativeData);
    if (wi && wi->rt && wi->rt->wasmState && wi->inst)
      wi->rt->wasmState->instMap.erase(wi->inst.get());
    delete wi;
    break;
  }
  case NK_WASM_MEMORY: {
    auto* wm = static_cast<JSWasmMemory*>(o.nativeData);
    if (wm && wm->state) {
      wm->state->alive = false;
      wm->state->bufferObj = nullptr;
    }
    delete wm;
    break;
  }
  case NK_WASM_TABLE: delete static_cast<JSWasmTable*>(o.nativeData); break;
  case NK_WASM_GLOBAL: delete static_cast<JSWasmGlobal*>(o.nativeData); break;
  case NK_WASM_FUNC: delete static_cast<JSWasmFunc*>(o.nativeData); break;
  case NK_WASM_TAG: delete static_cast<JSWasmTag*>(o.nativeData); break;
  case NK_WASM_EXCEPTION: delete static_cast<JSWasmException*>(o.nativeData); break;
  default: break;
  }
}

// --- Error Helpers ---

static JSVal makeWasmErrorObj(JSRuntime* rt, JSVal th, JSObject* proto, const char* nm, const JSVal* a, u32 n) {
  JSObject* o = (isTag(th, TAG_OBJ) && isErrorProtoChain(rt, asPtr<JSObject>(th))) ? asPtr<JSObject>(th)
                                                                                   : rt->newObject(0, proto);
  o->flags |= OBJ_ERROR;
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  std::string msg = (n > 0 && a[0] != JS_UNDEF) ? rt->toString(a[0]) : "";
  rt->setErrorName(o, nm);
  rt->setHiddenProp(o, rt->propMessage, fromPtr(TAG_STR, rt->newString(msg)));
  captureErrorStackTier1(rt, o);
  if (n > 1 && isTag(a[1], TAG_OBJ)) {
    JSObject* opt = asPtr<JSObject>(a[1]);
    if (rt->evalBin(B_IN, fromPtr(TAG_STR, rt->propStrs[rt->propCause]), a[1]) == JS_TRUE)
      rt->setHiddenProp(o, rt->propCause, rt->getObjProp(opt, rt->propCause));
  }
  rt->gcTop = gf.prev;
  return ov;
}

static JSVal newWasmError(JSRuntime* rt, JSObject* proto, const char* nm, std::string_view msg) {
  JSVal msgVal = fromPtr(TAG_STR, rt->newString(msg));
  GcFrame gf{rt->gcTop, &msgVal, 1};
  rt->gcTop = &gf;
  JSVal err = makeWasmErrorObj(rt, JS_UNDEF, proto, nm, &msgVal, 1);
  rt->gcTop = gf.prev;
  return err;
}

[[noreturn, gnu::noinline, gnu::cold]] static void wasmThrowCompileError(JSRuntime* rt, std::string_view msg) {
  rt->throwVal(newWasmError(rt, rt->wasmCompileErrProto, "CompileError", msg));
}
[[noreturn, gnu::noinline, gnu::cold]] static void wasmThrowLinkError(JSRuntime* rt, std::string_view msg) {
  rt->throwVal(newWasmError(rt, rt->wasmLinkErrProto, "LinkError", msg));
}
[[noreturn, gnu::noinline, gnu::cold]] static void wasmThrowRuntimeError(JSRuntime* rt, std::string_view msg) {
  rt->throwVal(newWasmError(rt, rt->wasmRuntimeErrProto, "RuntimeError", msg));
}

static JSVal natWasmCompileErrCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return makeWasmErrorObj(rt, th, rt->wasmCompileErrProto, "CompileError", a, n);
}
static JSVal natWasmLinkErrCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return makeWasmErrorObj(rt, th, rt->wasmLinkErrProto, "LinkError", a, n);
}
static JSVal natWasmRuntimeErrCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return makeWasmErrorObj(rt, th, rt->wasmRuntimeErrProto, "RuntimeError", a, n);
}

// --- Conversion & BufferSource Helpers ---

static bool wasmExtractBufferSource(JSVal v, const uint8_t*& outPtr, size_t& outLen) {
  if (isTag(v, TAG_TYPED)) {
    JSTypedArray* t = asPtr<JSTypedArray>(v);
    if (t->bufferObj) {
      auto* ab = asNative<JSArrayBuffer, NK_ARRAYBUFFER>(t->bufferObj);
      if (ab && ab->detached) {
        outPtr = nullptr;
        outLen = 0;
        return true;
      }
    }
    outPtr = (const uint8_t*)t->data;
    outLen = (size_t)t->len * taElemSize(t->kind);
    return true;
  }
  if (auto* ab = asNativeVal<JSArrayBuffer, NK_ARRAYBUFFER>(v)) {
    if (ab->detached) {
      outPtr = nullptr;
      outLen = 0;
      return true;
    }
    outPtr = ab->data;
    outLen = ab->byteLen;
    return true;
  }
  if (auto* dv = asNativeVal<JSDataView, NK_DATAVIEW>(v)) {
    auto* ab = asNative<JSArrayBuffer, NK_ARRAYBUFFER>(dv->bufferObj);
    if (!ab || ab->detached) {
      outPtr = nullptr;
      outLen = 0;
      return true;
    }
    outPtr = ab->data + dv->byteOffset;
    outLen = dv->byteLen;
    return true;
  }
  return false;
}

static uint32_t wasmToEnforceUint32(JSRuntime* rt, JSVal v, const char* what) {
  double d = rt->toNumberVal(v);
  if (!std::isfinite(d))
    rt->throwTypeError(std::string(what) + " must be a finite integer");
  double t = std::trunc(d);
  if (t < 0.0 || t > 4294967295.0)
    rt->throwTypeError(std::string(what) + " out of uint32 range");
  return (uint32_t)t;
}

static uint64_t wasmToEnforceUint64(JSRuntime* rt, JSVal v, const char* what) {
  if (isObjectLike(v))
    v = rt->toPrimitive(v, "number");
  if (!isBigInt(v))
    rt->throwTypeError(std::string(what) + " must be a BigInt");
  const VmBigInt& bn = bigFromVal(v);
  if (bn.neg || bn.d.size() > 2)
    rt->throwTypeError(std::string(what) + " out of uint64 range");
  return (uint64_t)bn.toI64();
}

static int64_t wasmToBigInt64(JSRuntime* rt, JSVal v) {
  if (isObjectLike(v))
    v = rt->toPrimitive(v, "number");
  if (isBigInt(v))
    return bigFromVal(v).toI64();
  if (v == JS_TRUE)
    return 1;
  if (v == JS_FALSE)
    return 0;
  if (isTag(v, TAG_STR)) {
    bool ok = false;
    VmBigInt bn = VmBigInt::fromStr(strView(asPtr<JSString>(v)), 0, &ok);
    if (!ok)
      rt->throwSyntaxError("Cannot convert string to a BigInt");
    return bn.toI64();
  }
  rt->throwTypeError("Cannot convert value to a BigInt");
}

static uint64_t wasmJsToExternRef(JSRuntime* rt, JSVal v) {
  if (v == JS_NULL)
    return rivr_wasm::REF_NULL;
  if (isTag(v, TAG_OBJ) && asPtr<JSObject>(v)->nativeKind == NK_WASM_GC)
    return rivr_wasm::gcRef(static_cast<rivr_wasm::GcObject*>(asPtr<JSObject>(v)->nativeData));
  if (isNum(v)) {  // extern is any without a conversion, where small integers have no object
    const double d = asNum(v);
    if (d >= -0x1p30 && d < 0x1p30 && d == (int32_t)d && !(d == 0 && std::signbit(d)))
      return rivr_wasm::makeI31((uint32_t)(int32_t)d);
  }
  JSWasmState* st = rt->wasmState;
  auto& known = st->handleOf[(v ^ v >> 14 ^ v >> 4) % st->handleOf.size()];
  if (known.ref && known.val == v)
    return known.ref;
  uint32_t idx = 0;
  if (!st->externRefFreeList.empty()) {
    idx = st->externRefFreeList.back();
    st->externRefFreeList.pop_back();
    st->externRefs[idx] = JSWasmState::ExternRefSlot{v, true, false};
  } else {
    idx = (uint32_t)st->externRefs.size();
    st->externRefs.push_back(JSWasmState::ExternRefSlot{v, true, false});
  }
  known = {v, rivr_wasm::makeHostRef(idx)};
  return known.ref;
}

// Collects if there are many handles, as these do not count as memory. For callers whose values are rooted
static void wasmLimitHandles(JSRuntime* rt) {
  const JSWasmState* st = rt->wasmState;
  if (__builtin_expect(st->externRefFreeList.empty() && st->externRefs.size() >= st->handleLimit, 0))
    rt->collectGC(true);
}

// Of the hierarchies of extern and any. Never begins a collection
static JSVal wasmValueRefToJs(JSRuntime* rt, uint64_t ref) {
  if (ref == rivr_wasm::REF_NULL)
    return JS_NULL;
  if (rivr_wasm::isI31(ref))
    return fromNum(rivr_wasm::i31Value(ref));
  if (!rivr_wasm::isHostRef(ref)) {
    JSObject*& wrapper = rt->wasmState->gcWrappers[ref];
    if (!wrapper) {
      const bool isEnabled = std::exchange(rt->gcEnabled, false);
      wrapper = rt->newObject(0, rt->objProto);
      rt->gcEnabled = isEnabled;
      wrapper->proto = nullptr;
      wrapper->nativeKind = NK_WASM_GC;
      wrapper->nativeData = rivr_wasm::gcObject(ref);
      wrapper->flags |= OBJ_NATIVE | OBJ_NONEXT;
      ObjSlabPool::markSlow(wrapper);
      rivr_wasm::gcObject(ref)->isWrapped = 1;
    }
    return fromPtr(TAG_OBJ, wrapper);
  }
  const auto& refs = rt->wasmState->externRefs;
  size_t idx = (size_t)rivr_wasm::hostRefIdx(ref);
  return (idx < refs.size() && refs[idx].alive) ? refs[idx].val : JS_NULL;
}

#include "examples/vm/js_wasm_str.h"

static JSVal natWasmExportedFunc(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
static JSVal wasmGetOrCreateFuncWrapper(JSRuntime* rt, JSObject* instObj, uint32_t funcIdx);

static JSWasmFunc* asWasmFuncVal(JSVal v) {
  if (!isTag(v, TAG_FUNC))
    return nullptr;
  JSClosure* cl = asPtr<JSClosure>(v);
  if (cl->native != natWasmExportedFunc || cl->nupvals < 1 || !cl->upvals[0])
    return nullptr;
  return asNativeVal<JSWasmFunc, NK_WASM_FUNC>(cl->upvals[0]->val);
}

static JSVal wasmFuncRefToJs(JSRuntime* rt, uint64_t ref) {
  if (ref == rivr_wasm::REF_NULL)
    return JS_NULL;
  const rivr_wasm::FuncCell* cell = rivr_wasm::funcCell(ref);
  auto* ctx = static_cast<rivr_wasm::WasmCtx*>(cell->ownerCtx);
  if (!ctx->inst)
    return JS_NULL;
  auto it = rt->wasmState->instMap.find(ctx->inst);
  if (it == rt->wasmState->instMap.end() || !it->second)
    return JS_NULL;
  return wasmGetOrCreateFuncWrapper(rt, it->second, cell->func);
}

// Whether JavaScript can pass this value where a reference of the type is wanted
static bool wasmIsValueOf(JSRuntime* rt, JSVal v, rivr_wasm::ValType t) {
  if (v == JS_NULL)
    return rivr_wasm::isNullable(t);
  const bool isTop = rivr_wasm::refKind(t) == rivr_wasm::RefKind::Top;
  switch (rivr_wasm::topOf(t)) {
  case rivr_wasm::ValType::ExternRef: return isTop;
  case rivr_wasm::ValType::AnyRef: return isTop || rivr_wasm::isRefOf(wasmJsToExternRef(rt, v), t);
  case rivr_wasm::ValType::FuncRef: {
    const JSWasmFunc* wf = asWasmFuncVal(v);
    if (!wf || !wf->inst)
      return false;
    return isTop || rivr_wasm::isSubtype(rivr_wasm::refTo(wf->inst->funcRtt(wf->funcIdx), false), t);
  }
  case rivr_wasm::ValType::ExnRef: {
    auto* we = asNativeVal<JSWasmException, NK_WASM_EXCEPTION>(v);
    return isTop && we && we->ex;
  }
  default: return false;
  }
}

static rivr_wasm::Val wasmJsToVal(JSRuntime* rt, JSVal v, rivr_wasm::ValType t) {
  switch (t) {
  case rivr_wasm::ValType::I32: return rivr_wasm::Val::makeI32(toInt32(fromNum(rt->toNumberVal(v))));
  case rivr_wasm::ValType::I64: return rivr_wasm::Val::makeI64(wasmToBigInt64(rt, v));
  case rivr_wasm::ValType::F32: return rivr_wasm::Val::makeF32((float)rt->toNumberVal(v));
  case rivr_wasm::ValType::F64: return rivr_wasm::Val::makeF64(rt->toNumberVal(v));
  case rivr_wasm::ValType::V128: rt->throwTypeError("v128 values cannot be converted from JavaScript");
  default: break;
  }
  uint64_t ref = rivr_wasm::REF_NULL;
  if (!wasmIsValueOf(rt, v, t))
    rt->throwTypeError(rivr_wasm::isFuncRef(t) ? "Value must be null or an exported WebAssembly function of the type"
                                               : "Value has not the reference type that WebAssembly wants");
  if (v != JS_NULL) {
    if (wasmIsValueRef(t))
      ref = wasmJsToExternRef(rt, v);
    else if (rivr_wasm::isFuncRef(t))
      ref = asWasmFuncVal(v)->inst->funcRef(asWasmFuncVal(v)->funcIdx);
    else
      ref = (uint64_t)(uintptr_t)asNativeVal<JSWasmException, NK_WASM_EXCEPTION>(v)->ex.get();
  }
  return rivr_wasm::Val::fromRawSlot(t, ref);
}

static rivr_wasm::TableEntry wasmJsToTableEntry(JSRuntime* rt, JSVal v, rivr_wasm::ValType elemType) {
  return rivr_wasm::tableEntry(elemType, wasmJsToVal(rt, v, elemType).u.raw);
}

static JSVal wasmValToJs(JSRuntime* rt, const rivr_wasm::Val& v) {
  switch (rivr_wasm::topOf(v.type)) {
  case rivr_wasm::ValType::I32: return fromNum((double)v.u.i32);
  case rivr_wasm::ValType::I64: return rt->newBigInt(VmBigInt::fromI64(v.u.i64));
  case rivr_wasm::ValType::F32: return fromNum((double)v.u.f32);
  case rivr_wasm::ValType::F64: return fromNum(v.u.f64);
  case rivr_wasm::ValType::AnyRef:
  case rivr_wasm::ValType::ExternRef: return wasmValueRefToJs(rt, v.u.raw);
  case rivr_wasm::ValType::FuncRef: return wasmFuncRefToJs(rt, v.u.raw);
  case rivr_wasm::ValType::V128: rt->throwTypeError("v128 values cannot be converted to JavaScript");
  default: return JS_NULL;
  }
}

static bool wasmParseValType(std::string_view s, rivr_wasm::ValType& out) {
  if (s == "i32") {
    out = rivr_wasm::ValType::I32;
    return true;
  }
  if (s == "i64") {
    out = rivr_wasm::ValType::I64;
    return true;
  }
  if (s == "f32") {
    out = rivr_wasm::ValType::F32;
    return true;
  }
  if (s == "f64") {
    out = rivr_wasm::ValType::F64;
    return true;
  }
  if (s == "anyfunc" || s == "funcref") {
    out = rivr_wasm::ValType::FuncRef;
    return true;
  }
  if (s == "externref") {
    out = rivr_wasm::ValType::ExternRef;
    return true;
  }
  static constexpr std::pair<const char*, rivr_wasm::RefKind> kOfAny[] = {
      {"anyref", rivr_wasm::RefKind::Top},       {"eqref", rivr_wasm::RefKind::Eq},
      {"i31ref", rivr_wasm::RefKind::I31},       {"structref", rivr_wasm::RefKind::Struct},
      {"arrayref", rivr_wasm::RefKind::Array}};
  for (const auto& [name, kind] : kOfAny)
    if (s == name) {
      out = rivr_wasm::makeRef(rivr_wasm::ValType::AnyRef, kind);
      return true;
    }
  if (s == "exnref") {
    out = rivr_wasm::ValType::ExnRef;
    return true;
  }
  return false;
}

static const char* wasmKindStr(uint8_t kind) {
  switch (kind) {
  case 0: return "function";
  case 1: return "table";
  case 2: return "memory";
  case 3: return "global";
  case 4: return "tag";
  default: return "unknown";
  }
}

static bool wasmFuncTypeHasV128(const rivr_wasm::FuncType& ft) {
  for (auto t : ft.params)
    if (t == rivr_wasm::ValType::V128)
      return true;
  for (auto t : ft.results)
    if (t == rivr_wasm::ValType::V128)
      return true;
  return false;
}

// --- Memory Wrapper ---

static constexpr uint64_t WASM_JS_MAX_PAGES = UINT32_MAX / rivr_wasm::Memory::PAGE_SIZE;

// A new buffer for a memory: of fixed length, or one that follows it
static JSObject* wasmNewMemoryBuffer(JSRuntime* rt, JSWasmMemory* wm, bool follows) {
  if (wm->mem->byteSize() > UINT32_MAX)
    rt->throwRangeError("WebAssembly.Memory.buffer: memory exceeds ArrayBuffer limit");
  const bool shared = wm->mem->isShared();
  if (shared && !rt->sabProto)
    rt->initLazyGlobal("SharedArrayBuffer", rt->internGlobal("SharedArrayBuffer"));
  const WasmRealm in(rt, wm->state->realm);
  const u32 len = (u32)wm->mem->byteSize();
  const u32 max = follows ? (u32)std::min<uint64_t>(UINT32_MAX, wm->mem->maxPages() * rivr_wasm::Memory::PAGE_SIZE) : len;
  JSObject* abObj = rt->newObject(0, shared ? rt->sabProto : rt->abProto);
  auto* ab = attachNative<JSArrayBuffer, NK_ARRAYBUFFER>(abObj, JSArrayBuffer{wm->mem->data(), len, shared, max, follows, false, true});
  ab->owner = wm->state->self;
  ObjSlabPool::writeBarrier(abObj);
  if (follows) {
    rivr_wasm::Memory* mem = wm->mem.get();
    ab->hostResize = [mem](u32 to) {
      const size_t now = mem->byteSize();
      return to >= now && to % rivr_wasm::Memory::PAGE_SIZE == 0 && mem->grow((to - now) / rivr_wasm::Memory::PAGE_SIZE) >= 0;
    };
    if (shared) {
      ab->hostLength = [mem] { return (u32)mem->byteSize(); };
      ab->hostSized = &rt->hostSized;
      rt->hostSized.push_back(ab);
    }
  }
  wm->state->bufferObj = abObj;
  ObjSlabPool::writeBarrier(wm->state->self);
  if (shared) {
    const JSVal v = fromPtr(TAG_OBJ, abObj);
    natObjectFreeze(rt, JS_UNDEF, &v, 1);
  }
  return abObj;
}
// WebAssembly JS API, refresh the memory buffer: shared memory that has grown has a new buffer, the old one stays as it is
static JSObject* wasmEnsureMemoryBuffer(JSRuntime* rt, JSWasmMemory* wm) {
  JSObject* now = wm->state->bufferObj;
  const auto* ab = now ? asNative<JSArrayBuffer, NK_ARRAYBUFFER>(now) : nullptr;
  if (ab && (ab->resizable || ab->byteLen == wm->mem->byteSize()))
    return now;
  return wasmNewMemoryBuffer(rt, wm, false);
}

static JSObject* wasmWrapMemory(JSRuntime* rt, std::shared_ptr<rivr_wasm::Memory> mem) {
  mem->limitMaxPages(WASM_JS_MAX_PAGES);
  JSObject* o = rt->newObject(0, rt->wasmMemoryProto);
  auto st = std::make_shared<JSWasmMemoryState>();
  st->rt = rt;
  st->self = o;
  st->realm = rt->curRealm;
  attachNative<JSWasmMemory, NK_WASM_MEMORY>(o, JSWasmMemory{mem, st});
  mem->addGrowCallback([st](uint8_t* newBase, size_t newBytes, bool shared) {
    // Other threads see that shared memory has grown in syncHostLengths()
    if (!st->alive || (shared && st->thread != std::this_thread::get_id()))
      return;
    if (!shared) {
      st->realm = st->rt->curRealm;
      ObjSlabPool::writeBarrier(st->self);
    }
    auto* ab = st->bufferObj ? asNative<JSArrayBuffer, NK_ARRAYBUFFER>(st->bufferObj) : nullptr;
    if (!ab)
      return;
    if (ab->resizable) {
      ab->data = newBase;
      st->rt->setBufferLength(*ab, (u32)std::min<size_t>(newBytes, UINT32_MAX));
    } else {
      if (!shared)
        st->rt->detachArrayBuffer(st->bufferObj);
      st->bufferObj = nullptr;
    }
  });
  return o;
}

static JSVal natWasmMemoryCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 1 || !isObjectLike(a[0]))
    rt->throwTypeError("WebAssembly.Memory(): descriptor must be an object");
  JSVal desc = a[0];
  JSVal addrV = rt->getProp(desc, rt->internProp("address"));
  bool is64 = false;
  if (addrV != JS_UNDEF) {
    std::string addrStr = rt->toString(addrV);
    if (addrStr == "i64")
      is64 = true;
    else if (addrStr != "i32")
      rt->throwTypeError("WebAssembly.Memory(): invalid address type: " + addrStr);
  }
  uint64_t maxLimit = is64 ? rivr_wasm::Memory::MAX_PAGES_64 : rivr_wasm::Memory::MAX_PAGES;
  JSVal initV = rt->getProp(desc, rt->internProp("initial"));
  if (initV == JS_UNDEF)
    rt->throwTypeError("WebAssembly.Memory(): descriptor.initial is required");
  uint64_t initial = is64 ? wasmToEnforceUint64(rt, initV, "initial") : wasmToEnforceUint32(rt, initV, "initial");
  if (initial > maxLimit)
    rt->throwRangeError("WebAssembly.Memory(): initial pages exceed maximum");
  if (initial > WASM_JS_MAX_PAGES)
    rt->throwRangeError("WebAssembly.Memory(): initial exceeds ArrayBuffer limit");
  JSVal maxV = rt->getProp(desc, rt->internProp("maximum"));
  bool hasMax = (maxV != JS_UNDEF);
  uint64_t maximum = maxLimit;
  if (hasMax) {
    maximum = is64 ? wasmToEnforceUint64(rt, maxV, "maximum") : wasmToEnforceUint32(rt, maxV, "maximum");
    if (maximum > maxLimit)
      rt->throwRangeError("WebAssembly.Memory(): maximum pages exceed limit");
    if (maximum < initial)
      rt->throwRangeError("WebAssembly.Memory(): maximum must be >= initial");
  }
  JSVal shV = rt->getProp(desc, rt->internProp("shared"));
  bool shared = (shV != JS_UNDEF) && isTruthy(shV);
  if (shared && !hasMax)
    rt->throwTypeError("WebAssembly.Memory(): shared memory must specify maximum");
  auto mem = std::make_shared<rivr_wasm::Memory>();
  uint64_t allocMax = maximum > WASM_JS_MAX_PAGES ? WASM_JS_MAX_PAGES : maximum;
  if (!mem->init(initial, allocMax, hasMax, shared, is64))
    rt->throwRangeError("WebAssembly.Memory(): failed to allocate memory");
  return fromPtr(TAG_OBJ, wasmWrapMemory(rt, std::move(mem)));
}

static JSVal natWasmMemoryBuffer(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  auto* wm = asNativeVal<JSWasmMemory, NK_WASM_MEMORY>(th);
  if (!wm)
    rt->throwTypeError("WebAssembly.Memory.prototype.buffer requires a WebAssembly.Memory");
  JSObject* buf = wasmEnsureMemoryBuffer(rt, wm);
  ObjSlabPool::writeBarrier(asPtr<JSObject>(th));
  return fromPtr(TAG_OBJ, buf);
}

// toFixedLengthBuffer() and toResizableBuffer()
template <bool Follows>
static JSVal natWasmMemoryTo(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  auto* wm = asNativeVal<JSWasmMemory, NK_WASM_MEMORY>(th);
  if (!wm)
    rt->throwTypeError("The receiver is not a WebAssembly.Memory");
  JSObject* old = wasmEnsureMemoryBuffer(rt, wm);
  const auto* ab = asNative<JSArrayBuffer, NK_ARRAYBUFFER>(old);
  if (ab->resizable == Follows)
    return fromPtr(TAG_OBJ, old);
  if (Follows && !wm->mem->hasMax())
    rt->throwTypeError("WebAssembly.Memory.toResizableBuffer(): the memory has no maximum");
  JSVal root = fromPtr(TAG_OBJ, old);
  GcFrame gf{rt->gcTop, &root, 1};
  rt->gcTop = &gf;
  JSObject* made = wasmNewMemoryBuffer(rt, wm, Follows);
  rt->gcTop = gf.prev;
  if (!ab->shared)
    rt->detachArrayBuffer(old);
  return fromPtr(TAG_OBJ, made);
}

static JSVal natWasmMemoryGrow(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* wm = asNativeVal<JSWasmMemory, NK_WASM_MEMORY>(th);
  if (!wm)
    rt->throwTypeError("WebAssembly.Memory.prototype.grow requires a WebAssembly.Memory");
  if (n < 1)
    rt->throwTypeError("WebAssembly.Memory.grow(): delta argument is required");
  bool is64 = wm->mem->is64();
  uint64_t delta = is64 ? wasmToEnforceUint64(rt, a[0], "delta") : wasmToEnforceUint32(rt, a[0], "delta");
  int64_t oldPages = wm->mem->grow(delta);
  if (oldPages < 0)
    rt->throwRangeError("WebAssembly.Memory.grow(): unable to grow memory");
  if (!wm->mem->isShared()) {
    JSVal selfV = th;
    GcFrame gf{rt->gcTop, &selfV, 1};
    rt->gcTop = &gf;
    wasmEnsureMemoryBuffer(rt, wm);
    ObjSlabPool::writeBarrier(asPtr<JSObject>(th));
    rt->gcTop = gf.prev;
  }
  return is64 ? rt->newBigInt(VmBigInt::fromU64((uint64_t)oldPages)) : fromNum((double)oldPages);
}

// --- Table Wrapper ---

static JSObject* wasmWrapTable(JSRuntime* rt, std::shared_ptr<rivr_wasm::Table> tbl) {
  JSObject* o = rt->newObject(0, rt->wasmTableProto);
  attachNative<JSWasmTable, NK_WASM_TABLE>(o, JSWasmTable{std::move(tbl)});
  return o;
}

static JSVal natWasmTableCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 1 || !isObjectLike(a[0]))
    rt->throwTypeError("WebAssembly.Table(): descriptor must be an object");
  JSVal desc = a[0];
  JSVal elemV = rt->getProp(desc, rt->internProp("element"));
  std::string elemStr = rt->toString(elemV);
  rivr_wasm::ValType elemType;
  if (elemStr == "anyfunc" || elemStr == "funcref")
    elemType = rivr_wasm::ValType::FuncRef;
  else if (elemStr == "externref")
    elemType = rivr_wasm::ValType::ExternRef;
  else
    rt->throwTypeError("WebAssembly.Table(): invalid element type: " + elemStr);
  JSVal initV = rt->getProp(desc, rt->internProp("initial"));
  if (initV == JS_UNDEF)
    rt->throwTypeError("WebAssembly.Table(): descriptor.initial is required");
  uint32_t initial = wasmToEnforceUint32(rt, initV, "initial");
  JSVal maxV = rt->getProp(desc, rt->internProp("maximum"));
  bool hasMax = (maxV != JS_UNDEF);
  uint32_t maximum = 0xFFFFFFFFu;
  if (hasMax) {
    maximum = wasmToEnforceUint32(rt, maxV, "maximum");
    if (maximum < initial)
      rt->throwRangeError("WebAssembly.Table(): maximum must be >= initial");
  }
  auto tbl = std::make_shared<rivr_wasm::Table>(elemType, initial, maximum, hasMax);
  JSObject* tblObj = wasmWrapTable(rt, tbl);
  JSVal roots[2] = {fromPtr(TAG_OBJ, tblObj), n >= 2 ? a[1] : JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  if (n >= 2) {
    rivr_wasm::TableEntry initEnt = wasmJsToTableEntry(rt, roots[1], elemType);
    if (initial > 0)
      tbl->fill(0, initEnt, initial);
  }
  rt->gcTop = gf.prev;
  return roots[0];
}

static JSVal natWasmTableLength(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  auto* wt = asNativeVal<JSWasmTable, NK_WASM_TABLE>(th);
  if (!wt)
    rt->throwTypeError("WebAssembly.Table.prototype.length requires a WebAssembly.Table");
  return fromNum((double)wt->table->size());
}

static JSVal natWasmTableGet(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* wt = asNativeVal<JSWasmTable, NK_WASM_TABLE>(th);
  if (!wt)
    rt->throwTypeError("WebAssembly.Table.prototype.get requires a WebAssembly.Table");
  if (n < 1)
    rt->throwTypeError("WebAssembly.Table.get(): index argument is required");
  uint32_t idx = wasmToEnforceUint32(rt, a[0], "index");
  rivr_wasm::TableEntry ent;
  if (!wt->table->get(idx, ent))
    rt->throwRangeError("WebAssembly.Table.get(): index out of range");
  return wasmValToJs(rt, rivr_wasm::Val::fromRawSlot(wt->table->elemType(), ent.rawRef));
}

static JSVal natWasmTableSet(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* wt = asNativeVal<JSWasmTable, NK_WASM_TABLE>(th);
  if (!wt)
    rt->throwTypeError("WebAssembly.Table.prototype.set requires a WebAssembly.Table");
  if (n < 1)
    rt->throwTypeError("WebAssembly.Table.set(): index argument is required");
  uint32_t idx = wasmToEnforceUint32(rt, a[0], "index");
  rivr_wasm::TableEntry ent;
  if (n >= 2)
    ent = wasmJsToTableEntry(rt, a[1], wt->table->elemType());
  if (!wt->table->set(idx, ent))
    rt->throwRangeError("WebAssembly.Table.set(): index out of range");
  ObjSlabPool::writeBarrier(asPtr<JSObject>(th));
  return JS_UNDEF;
}

static JSVal natWasmTableGrow(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* wt = asNativeVal<JSWasmTable, NK_WASM_TABLE>(th);
  if (!wt)
    rt->throwTypeError("WebAssembly.Table.prototype.grow requires a WebAssembly.Table");
  if (n < 1)
    rt->throwTypeError("WebAssembly.Table.grow(): delta argument is required");
  uint32_t delta = wasmToEnforceUint32(rt, a[0], "delta");
  rivr_wasm::TableEntry ent;
  if (n >= 2)
    ent = wasmJsToTableEntry(rt, a[1], wt->table->elemType());
  int32_t oldLen = wt->table->grow(delta, ent);
  if (oldLen < 0)
    rt->throwRangeError("WebAssembly.Table.grow(): unable to grow table");
  ObjSlabPool::writeBarrier(asPtr<JSObject>(th));
  return fromNum((double)oldLen);
}

// --- Global Wrapper ---

static JSObject* wasmWrapGlobal(JSRuntime* rt, std::shared_ptr<rivr_wasm::Global> glob) {
  JSObject* o = rt->newObject(0, rt->wasmGlobalProto);
  attachNative<JSWasmGlobal, NK_WASM_GLOBAL>(o, JSWasmGlobal{std::move(glob)});
  return o;
}

static JSVal natWasmGlobalCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 1 || !isObjectLike(a[0]))
    rt->throwTypeError("WebAssembly.Global(): descriptor must be an object");
  JSVal desc = a[0];
  JSVal vtV = rt->getProp(desc, rt->internProp("value"));
  std::string vtStr = rt->toString(vtV);
  rivr_wasm::ValType vt;
  if (!wasmParseValType(vtStr, vt))
    rt->throwTypeError("WebAssembly.Global(): invalid value type: " + vtStr);
  JSVal mutV = rt->getProp(desc, rt->internProp("mutable"));
  bool mut_ = (mutV != JS_UNDEF) && isTruthy(mutV);
  rivr_wasm::Val initVal = rivr_wasm::Val::zeroOf(vt);
  auto glob = std::make_shared<rivr_wasm::Global>(vt, mut_, initVal);
  JSObject* globObj = wasmWrapGlobal(rt, glob);
  JSVal roots[2] = {fromPtr(TAG_OBJ, globObj), n >= 2 ? a[1] : JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  if (n >= 2 && (roots[1] != JS_UNDEF || rivr_wasm::topOf(vt) == rivr_wasm::ValType::ExternRef))
    glob->setVal(wasmJsToVal(rt, roots[1], vt));
  rt->gcTop = gf.prev;
  return roots[0];
}

static JSVal natWasmGlobalGetValue(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  auto* wg = asNativeVal<JSWasmGlobal, NK_WASM_GLOBAL>(th);
  if (!wg)
    rt->throwTypeError("WebAssembly.Global.prototype.value requires a WebAssembly.Global");
  return wasmValToJs(rt, wg->global->getVal());
}

static JSVal natWasmGlobalSetValue(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* wg = asNativeVal<JSWasmGlobal, NK_WASM_GLOBAL>(th);
  if (!wg)
    rt->throwTypeError("WebAssembly.Global.prototype.value requires a WebAssembly.Global");
  if (!wg->global->mut_)
    rt->throwTypeError("WebAssembly.Global: cannot set immutable global");
  JSVal v = n > 0 ? a[0] : JS_UNDEF;
  rivr_wasm::Val wv = wasmJsToVal(rt, v, wg->global->type);
  wg->global->setVal(wv);
  ObjSlabPool::writeBarrier(asPtr<JSObject>(th));
  return JS_UNDEF;
}

// --- Tag & Exception Wrappers ---

static JSObject* wasmWrapTag(JSRuntime* rt, std::shared_ptr<rivr_wasm::Tag> tag) {
  JSObject* o = rt->newObject(0, rt->wasmTagProto);
  attachNative<JSWasmTag, NK_WASM_TAG>(o, JSWasmTag{std::move(tag)});
  return o;
}

static JSVal natWasmTagCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 1 || !isObjectLike(a[0]))
    rt->throwTypeError("WebAssembly.Tag(): descriptor must be an object");
  JSVal paramsV = rt->getProp(a[0], rt->internProp("parameters"));
  if (!isObjectLike(paramsV))
    rt->throwTypeError("WebAssembly.Tag(): descriptor.parameters must be an iterable");
  auto items = rt->iterableToVec(paramsV);
  GcFrame gf{rt->gcTop, items.data(), items.size()};
  if (!items.empty())
    rt->gcTop = &gf;
  rivr_wasm::FuncType ft;
  ft.params.reserve(items.size());
  for (size_t i = 0; i < items.size(); i++) {
    std::string vtStr = rt->toString(items[i]);
    rivr_wasm::ValType vt;
    if (!wasmParseValType(vtStr, vt)) {
      if (!items.empty())
        rt->gcTop = gf.prev;
      rt->throwTypeError("WebAssembly.Tag(): invalid parameter type: " + vtStr);
    }
    ft.params.push_back(vt);
  }
  if (!items.empty())
    rt->gcTop = gf.prev;
  auto tag = std::make_shared<rivr_wasm::Tag>(std::move(ft));
  return fromPtr(TAG_OBJ, wasmWrapTag(rt, std::move(tag)));
}

static JSObject* wasmWrapException(JSRuntime* rt, std::shared_ptr<rivr_wasm::WasmException> ex) {
  const bool isEnabled = std::exchange(rt->gcEnabled, false);  // only the new object will keep what it refers to
  JSObject* o = rt->newObject(0, rt->wasmExceptionProto);
  rt->gcEnabled = isEnabled;
  ex->host = wasmJsToExternRef(rt, fromPtr(TAG_OBJ, o));
  attachNative<JSWasmException, NK_WASM_EXCEPTION>(o, JSWasmException{std::move(ex)});
  return o;
}

// What JavaScript sees of an exception that no code took
static JSVal wasmExceptionToJs(JSRuntime* rt, std::shared_ptr<rivr_wasm::WasmException> ex) {
  if (ex->tag == rt->wasmState->jsTag && !ex->payload.empty())
    return wasmValToJs(rt, ex->payload[0]);
  if (ex->host != rivr_wasm::REF_NULL)
    return wasmValueRefToJs(rt, ex->host);
  return fromPtr(TAG_OBJ, wasmWrapException(rt, std::move(ex)));
}

// The error that a host function ended with goes to a handler of the code that called it, if there is one. The end of
// the time and traps of other code are no exceptions
static void wasmHostThrew(JSRuntime* rt, rivr_wasm::Instance* inst) {
  JSWasmState* st = rt->wasmState;
  const JSVal v = rt->thrownVal;
  if (rivr_wasm::hasHandler() && !rt->execTimedOut && v != st->lastTrap) {
    std::shared_ptr<rivr_wasm::WasmException> ex;
    if (auto* we = asNativeVal<JSWasmException, NK_WASM_EXCEPTION>(v)) {
      ex = we->ex;
    } else {
      ex = std::make_shared<rivr_wasm::WasmException>();
      ex->tag = st->jsTag;
      ex->payload.push_back(rivr_wasm::Val::makeExternRef(wasmJsToExternRef(rt, v)));
    }
    inst->setHostException(std::move(ex));
    rt->thrownVal = JS_UNDEF;
    return;
  }
  st->pendingHostErr = v;
  st->hasPendingHostErr = true;
  rt->thrownVal = JS_UNDEF;
}

static JSVal natWasmExceptionCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto* wt = n > 0 ? asNativeVal<JSWasmTag, NK_WASM_TAG>(a[0]) : nullptr;
  if (!wt || !wt->tag)
    rt->throwTypeError("WebAssembly.Exception(): first argument must be a WebAssembly.Tag");
  if (wt->tag == rt->wasmState->jsTag)
    rt->throwTypeError("WebAssembly.Exception(): WebAssembly.JSTag stands for other values");
  if (n < 2 || !isObjectLike(a[1]))
    rt->throwTypeError("WebAssembly.Exception(): second argument must be an iterable");
  auto tagPtr = wt->tag;
  const auto& params = tagPtr->type.params;
  auto items = rt->iterableToVec(a[1]);
  auto ex = std::make_shared<rivr_wasm::WasmException>();
  ex->tag = std::move(tagPtr);
  ex->payload.resize(params.size());
  JSObject* exObj = wasmWrapException(rt, ex);
  items.push_back(fromPtr(TAG_OBJ, exObj));
  GcFrame gf{rt->gcTop, items.data(), items.size()};
  rt->gcTop = &gf;
  // Convert other values first (may coerce/GC), then ExternRef and AnyRef (non-allocating)
  for (size_t i = 0; i < params.size(); i++) {
    if (!wasmIsValueRef(params[i])) {
      JSVal v = (i + 1 < items.size()) ? items[i] : JS_UNDEF;
      ex->payload[i] = wasmJsToVal(rt, v, params[i]);
    }
  }
  for (size_t i = 0; i < params.size(); i++) {
    if (wasmIsValueRef(params[i])) {
      JSVal v = (i + 1 < items.size()) ? items[i] : JS_UNDEF;
      ex->payload[i] = wasmJsToVal(rt, v, params[i]);
    }
  }
  JSVal res = items.back();
  rt->gcTop = gf.prev;
  return res;
}

static JSVal natWasmExceptionIs(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* we = asNativeVal<JSWasmException, NK_WASM_EXCEPTION>(th);
  if (!we || !we->ex)
    rt->throwTypeError("WebAssembly.Exception.prototype.is requires a WebAssembly.Exception");
  auto* wt = n > 0 ? asNativeVal<JSWasmTag, NK_WASM_TAG>(a[0]) : nullptr;
  if (!wt || !wt->tag)
    rt->throwTypeError("WebAssembly.Exception.prototype.is(): argument must be a WebAssembly.Tag");
  return (we->ex->tag.get() == wt->tag.get()) ? JS_TRUE : JS_FALSE;
}

static JSVal natWasmExceptionGetArg(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* we = asNativeVal<JSWasmException, NK_WASM_EXCEPTION>(th);
  if (!we || !we->ex)
    rt->throwTypeError("WebAssembly.Exception.prototype.getArg requires a WebAssembly.Exception");
  auto* wt = n > 0 ? asNativeVal<JSWasmTag, NK_WASM_TAG>(a[0]) : nullptr;
  if (!wt || !wt->tag)
    rt->throwTypeError("WebAssembly.Exception.prototype.getArg(): first argument must be a WebAssembly.Tag");
  if (we->ex->tag.get() != wt->tag.get())
    rt->throwTypeError("WebAssembly.Exception.prototype.getArg(): exception tag mismatch");
  if (n < 2)
    rt->throwTypeError("WebAssembly.Exception.prototype.getArg(): index argument is required");
  uint32_t idx = wasmToEnforceUint32(rt, a[1], "index");
  if (idx >= we->ex->payload.size())
    rt->throwRangeError("WebAssembly.Exception.prototype.getArg(): index out of range");
  return wasmValToJs(rt, we->ex->payload[idx]);
}

// --- Module ---

static void wasmCheckAllowed(JSRuntime* rt) {
  if (rt->hostAllowsWasm && !rt->hostAllowsWasm(rt))
    wasmThrowCompileError(rt, "WebAssembly code generation disallowed for this context");
}

// Runs without the engine, on any thread
static bool wasmParse(const uint8_t* ptr, size_t len, const WasmCompileOptions& options, rivr_wasm::Module& mod,
                      std::string& err) {
  return rivr_wasm::parseModule(ptr, len, mod, &err) && rivr_wasm::validateModule(mod, &err) &&
         wasm_str::resolve(mod, options, err);
}

static WasmCompileOptions wasmToOptions(JSRuntime* rt, JSVal v) {
  WasmCompileOptions options;
  if (v == JS_UNDEF || v == JS_NULL)
    return options;
  if (!isObjectLike(v))
    rt->throwTypeError("WebAssembly: the options of a compilation must be an object");
  if (const JSVal list = rt->getProp(v, rt->internProp("builtins")); list != JS_UNDEF) {
    auto items = rt->iterableToVec(list);
    GcFrame gf{rt->gcTop, items.data(), items.size()};
    rt->gcTop = &gf;
    for (JSVal item : items)
      options.jsString |= rt->toString(item) == "js-string";
    rt->gcTop = gf.prev;
  }
  const JSVal strings = rt->getProp(v, rt->internProp("importedStringConstants"));
  if ((options.hasStrings = strings != JS_UNDEF && strings != JS_NULL))
    options.strings = rt->toString(strings);
  return options;
}

static JSObject* wasmCompileModuleBytes(JSRuntime* rt, const uint8_t* ptr, size_t len, const WasmCompileOptions& options) {
  wasmCheckAllowed(rt);
  auto mod = std::make_shared<rivr_wasm::Module>();
  std::string err;
  if (!wasmParse(ptr, len, options, *mod, err))
    wasmThrowCompileError(rt, err.empty() ? "Invalid WebAssembly module" : err);
  JSObject* o = rt->newObject(0, rt->wasmModuleProto);
  attachNative<JSWasmModule, NK_WASM_MODULE>(o, JSWasmModule{std::move(mod)});
  return o;
}

static JSVal natWasmValidate(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 1)
    rt->throwTypeError("WebAssembly.validate(): argument must be a BufferSource");
  const uint8_t* ptr = nullptr;
  size_t len = 0;
  if (!wasmExtractBufferSource(a[0], ptr, len))
    rt->throwTypeError("WebAssembly.validate(): argument must be a BufferSource");
  const WasmCompileOptions options = wasmToOptions(rt, n > 1 ? a[1] : JS_UNDEF);
  rivr_wasm::Module mod;
  std::string err;
  return wasmExtractBufferSource(a[0], ptr, len) && wasmParse(ptr, len, options, mod, err) ? JS_TRUE : JS_FALSE;
}

static JSVal natWasmModuleCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 1)
    rt->throwTypeError("WebAssembly.Module(): argument must be a BufferSource");
  const uint8_t* ptr = nullptr;
  size_t len = 0;
  if (!wasmExtractBufferSource(a[0], ptr, len))
    rt->throwTypeError("WebAssembly.Module(): argument must be a BufferSource");
  const WasmCompileOptions options = wasmToOptions(rt, n > 1 ? a[1] : JS_UNDEF);
  wasmExtractBufferSource(a[0], ptr, len);  // the options may have run a script
  return fromPtr(TAG_OBJ, wasmCompileModuleBytes(rt, ptr, len, options));
}

static JSVal natWasmModuleExports(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto* wm = n > 0 ? asNativeVal<JSWasmModule, NK_WASM_MODULE>(a[0]) : nullptr;
  if (!wm)
    rt->throwTypeError("WebAssembly.Module.exports(): argument must be a WebAssembly.Module");
  const auto& exps = wm->mod->exports;
  JSArray* arr = rt->newArray((u32)exps.size());
  JSVal roots[2] = {fromPtr(TAG_ARR, arr), JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  u32 pName = rt->internProp("name");
  u32 pKind = rt->internProp("kind");
  for (size_t i = 0; i < exps.size(); i++) {
    JSObject* item = rt->newObject(0, rt->objProto);
    roots[1] = fromPtr(TAG_OBJ, item);
    rt->setObjProp(item, pName, fromPtr(TAG_STR, rt->newString(exps[i].name)));
    rt->setObjProp(item, pKind, fromPtr(TAG_STR, rt->newString(wasmKindStr(exps[i].kind))));
    arr->data[i] = roots[1];
  }
  rt->gcTop = gf.prev;
  return roots[0];
}

static JSVal natWasmModuleImports(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto* wm = n > 0 ? asNativeVal<JSWasmModule, NK_WASM_MODULE>(a[0]) : nullptr;
  if (!wm)
    rt->throwTypeError("WebAssembly.Module.imports(): argument must be a WebAssembly.Module");
  std::vector<rivr_wasm::Import> imps;
  for (const rivr_wasm::Import& imp : wm->mod->imports)
    if (!imp.builtin)
      imps.push_back(imp);
  JSArray* arr = rt->newArray((u32)imps.size());
  JSVal roots[2] = {fromPtr(TAG_ARR, arr), JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  u32 pMod = rt->internProp("module");
  u32 pName = rt->internProp("name");
  u32 pKind = rt->internProp("kind");
  for (size_t i = 0; i < imps.size(); i++) {
    JSObject* item = rt->newObject(0, rt->objProto);
    roots[1] = fromPtr(TAG_OBJ, item);
    rt->setObjProp(item, pMod, fromPtr(TAG_STR, rt->newString(imps[i].module)));
    rt->setObjProp(item, pName, fromPtr(TAG_STR, rt->newString(imps[i].name)));
    rt->setObjProp(item, pKind, fromPtr(TAG_STR, rt->newString(wasmKindStr(imps[i].kind))));
    arr->data[i] = roots[1];
  }
  rt->gcTop = gf.prev;
  return roots[0];
}

static JSVal natWasmModuleCustomSections(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto* wm = n > 0 ? asNativeVal<JSWasmModule, NK_WASM_MODULE>(a[0]) : nullptr;
  if (!wm)
    rt->throwTypeError("WebAssembly.Module.customSections(): first argument must be a WebAssembly.Module");
  if (n < 2)
    rt->throwTypeError("WebAssembly.Module.customSections(): sectionName argument is required");
  std::string target = rt->toString(a[1]);
  u32 count = 0;
  for (const auto& sec : wm->mod->customSections)
    if (sec.name == target)
      count++;
  JSArray* arr = rt->newArray(count);
  JSVal arrV = fromPtr(TAG_ARR, arr);
  GcFrame gf{rt->gcTop, &arrV, 1};
  rt->gcTop = &gf;
  u32 idx = 0;
  for (const auto& sec : wm->mod->customSections) {
    if (sec.name != target)
      continue;
    JSObject* ab = rt->newArrayBuffer((u32)sec.bytes.size());
    if (!sec.bytes.empty())
      std::memcpy(asNative<JSArrayBuffer, NK_ARRAYBUFFER>(ab)->data, sec.bytes.data(), sec.bytes.size());
    arr->data[idx++] = fromPtr(TAG_OBJ, ab);
  }
  rt->gcTop = gf.prev;
  return arrV;
}

// --- Exported Function Wrapper ---

[[noreturn, gnu::noinline, gnu::cold]] static void wasmThrowTrap(JSRuntime* rt, const std::string& err) {
  JSWasmState* st = rt->wasmState;
  if (err == rivr_wasm::trapMessage(rivr_wasm::TRAP_STACK_OVERFLOW))  // the same as in JavaScript
    st->lastTrap = rt->newErrorObj("RangeError", "Maximum call stack size exceeded");
  else
    st->lastTrap = newWasmError(rt, rt->wasmRuntimeErrProto, "RuntimeError", err.empty() ? "WebAssembly trap" : err);
  rt->throwVal(st->lastTrap);
}

[[noreturn, gnu::noinline, gnu::cold]] static void wasmThrowCallFailure(JSRuntime* rt, rivr_wasm::Instance* inst,
                                                                        const std::string& err) {
  JSWasmState* st = rt->wasmState;
  if (st->hasPendingHostErr) {
    JSVal e = st->pendingHostErr;
    st->hasPendingHostErr = false;
    st->pendingHostErr = JS_UNDEF;
    rt->throwVal(e);
  }
  if (rt->execTimedOut)
    rt->checkExecDeadlineSlow();
  if (auto ex = inst->takeException()) {
    const JSVal e = wasmExceptionToJs(rt, std::move(ex));
    rt->throwVal(e);
  }
  wasmThrowTrap(rt, err);
}

[[noreturn, gnu::noinline, gnu::cold]] static void wasmLeaveByTrap(void* host, rivr_wasm::Instance* inst, int32_t trap) {
  auto* rt = static_cast<JSRuntime*>(host);
  rt->wasmState->wasmCallDepth--;
  OnFrame<std::string> err(rt);
  err.assign(rivr_wasm::trapMessage(trap));
  wasmThrowCallFailure(rt, inst, err);
}

static constexpr size_t kPlainParams = 8;
static void wasmMakeCall(JSRuntime* rt, JSWasmFunc* wf);

// Calls a function that has its code, with numbers only. False if it must be called in the general way
static bool wasmCallPlain(JSRuntime* rt, JSClosure* cl, const JSVal* a, u32 n, JSVal& out) {
  using rivr_wasm::ValType;
  auto* const wf = static_cast<JSWasmFunc*>(asPtr<JSObject>(cl->upvals[0]->val)->nativeData);
  const size_t np = wf->type.params.size();
  if (!wf->entry || n < np || rt->needsRealm(cl))
    return false;
  void* const fn = wf->inst->readyCode(wf->funcIdx);
  if (!fn)
    return false;
  uint64_t args[2 * kPlainParams], res[2];
  const ValType* const types = wf->type.params.data();
  for (size_t i = 0; i < np; i++) {
    if (!isNum(a[i]))
      return false;
    const double d = asNum(a[i]);
    args[2 * i] = 0;
    if (types[i] == ValType::I32) {
      const int32_t v = (int32_t)d;
      args[2 * i] = (uint32_t)((double)v == d ? v : vmToInt32(d));
    } else if (types[i] == ValType::F64) {
      std::memcpy(&args[2 * i], &d, 8);
    } else {
      const float s = (float)d;
      std::memcpy(&args[2 * i], &s, 4);
    }
  }
  JSVal keep = fromPtr(TAG_FUNC, cl);  // and with it the instance
  GcFrame gf{rt->gcTop, &keep, 1};
  rt->gcTop = &gf;
  {
    const JSRuntime::InCompiled in(rt);
    rt->wasmState->wasmCallDepth++;
    wf->inst->enter(wf->entry, fn, args, res, wasmLeaveByTrap, rt);
    rt->wasmState->wasmCallDepth--;
  }
  rt->gcTop = gf.prev;
  if (!wf->call && rt->jitEnabled && wf->inst->isOptimized(wf->funcIdx))
    wasmMakeCall(rt, wf);
  out = wf->type.results.empty() ? JS_UNDEF : wasmValToJs(rt, rivr_wasm::Val::fromRawSlot(wf->type.results[0], res[0]));
  return true;
}

static JSVal natWasmExportedFunc(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  using rivr_wasm::ValType;
  JSClosure* cl = rt->curNativeCl;
  if (!cl || cl->nupvals < 1 || !cl->upvals[0])
    wasmThrowRuntimeError(rt, "Invalid WebAssembly exported function");
  auto* wf = asNativeVal<JSWasmFunc, NK_WASM_FUNC>(cl->upvals[0]->val);
  if (!wf || !wf->inst)
    wasmThrowRuntimeError(rt, "Invalid WebAssembly exported function");
  if (wf->hasV128)
    rt->throwTypeError("Cannot call WebAssembly function with v128 parameter or return type from JavaScript");
  if (JSVal out; wf->isPlain && wasmCallPlain(rt, cl, a, n, out))
    return out;

  // The closure keeps the instance, also when the conversions or imported functions begin a collection
  JSVal keep[2] = {fromPtr(TAG_FUNC, cl), wf->instObj ? fromPtr(TAG_OBJ, wf->instObj) : JS_UNDEF};
  GcFrame gf{rt->gcTop, keep, 2};
  rt->gcTop = &gf;
  rivr_wasm::Instance* inst = wf->inst.get();
  wasmLimitHandles(rt);
  const JSRuntime::InCompiled in(rt);

  // Two words for each argument and result, as compiled code passes them, and the values for an array of results
  const std::vector<ValType>&params = wf->type.params, &results = wf->type.results;
  const size_t words = 2 * (params.size() + results.size()) + (results.size() > 1 ? results.size() : 0);
  uint64_t few[16];
  OnFrame<std::vector<uint64_t>> many(words > 16 ? rt : nullptr);
  uint64_t* args = few;
  if (words > 16) {
    many.resize(words);
    args = many.data();
  } else {
    std::fill_n(few, words, 0);
  }
  uint64_t* const res = args + 2 * params.size();
  const auto number = [&](JSVal v) { return isNum(v) ? asNum(v) : rt->toNumberVal(v); };
  bool hasValueRefs = false;
  for (size_t i = 0; i < params.size(); i++) {
    const JSVal v = i < n ? a[i] : JS_UNDEF;
    switch (params[i]) {
    case ValType::I32: args[2 * i] = (uint32_t)vmToInt32(number(v)); break;
    case ValType::F64: {
      const double d = number(v);
      std::memcpy(&args[2 * i], &d, 8);
      break;
    }
    default:
      if (wasmIsValueRef(params[i]))
        hasValueRefs = true;
      else
        args[2 * i] = wasmJsToVal(rt, v, params[i]).toRawSlot();
    }
  }
  // Handles of values last: the conversions of the others can begin a collection
  for (size_t i = 0; i < params.size() && hasValueRefs; i++)
    if (wasmIsValueRef(params[i]))
      args[2 * i] = wasmJsToVal(rt, i < n ? a[i] : JS_UNDEF, params[i]).toRawSlot();

  OnFrame<std::string> err(rt);
  if (wf->fastKind != 0 && !wf->directFn) {
    wf->directFn = inst->codeOf(wf->funcIdx, err) ? inst->codeSlot(wf->funcIdx) : nullptr;
    wf->noTrap = wf->directFn && inst->fnNoTrap(wf->funcIdx);
  }
  void* const fn = inst->codeOf(wf->funcIdx, err);
  if (fn && !wf->entry)
    wf->entry = inst->entryOf(wf->funcIdx, err);
  if (!fn || !wf->entry)
    wasmThrowCallFailure(rt, inst, err);
  JSWasmState* const st = rt->wasmState;
  st->wasmCallDepth++;
  inst->enter(wf->entry, fn, args, res, wasmLeaveByTrap, rt);
  if (results.size() <= 1) {
    const ValType t = results.empty() ? ValType::I32 : results[0];
    // (references to values are taken before a collection can end them)
    const JSVal ref = wasmIsValueRef(t) ? wasmValueRefToJs(rt, res[0]) : JS_UNDEF;
    st->wasmCallDepth--;
    return results.empty() || wasmIsValueRef(t) ? ref : wasmValToJs(rt, rivr_wasm::Val::fromRawSlot(t, res[0]));
  }
  JSVal* const vals = res + 2 * results.size();
  for (size_t i = 0; i < results.size(); i++)
    vals[i] = wasmIsValueRef(results[i]) ? wasmValueRefToJs(rt, res[2 * i]) : JS_UNDEF;
  st->wasmCallDepth--;
  GcFrame rgf{rt->gcTop, vals, (u32)results.size()};
  rt->gcTop = &rgf;
  for (size_t i = 0; i < results.size(); i++)
    if (!wasmIsValueRef(results[i]))
      vals[i] = wasmValToJs(rt, rivr_wasm::Val::fromRawSlot(results[i], res[2 * i]));
  JSArray* out = rt->newArray((u32)results.size());
  for (size_t i = 0; i < results.size(); i++) {
    out->data[i] = vals[i];
    out->flags |= arrValFlags(vals[i]);
    JSRuntime::wbArrVal(out, vals[i]);
  }
  rt->gcTop = gf.prev;
  return fromPtr(TAG_ARR, out);
}

static inline JSVal wasmI32ToJsNum(int32_t v) {
  double d = (double)v;
  JSVal out;
  std::memcpy(&out, &d, 8);
  return out;
}

static inline int32_t wasmJsRetToI32(JSRuntime* rt, JSVal ret) {
  if (__builtin_expect(isNum(ret), 1)) {
    double d = asNum(ret);
    int32_t r = (int32_t)d;
    if (__builtin_expect((double)r == d, 1))
      return r;
    return vmToInt32(d);
  }
  return vmToInt32(rt->toNumberVal(ret));
}

[[gnu::noinline, gnu::cold]] static int32_t wasmFastHostI32Exn(rivr_wasm::WasmCtx* ctx, JSWasmFastHostCtx* fh,
                                                               const JSVal* ca, u32 n) {
  JSRuntime* rt = fh->rt;
  const WasmRealm in(rt, fh->realm);
  ErrFrame ef;
  rt->pushErrFrame(ef);
  if (setjmp(ef.env) == 0) {
    JSVal ret = rt->call(fh->fnVal, JS_UNDEF, ca, n);
    int32_t r = wasmJsRetToI32(rt, ret);
    rt->errTop = ef.prev;
    return r;
  }
  rt->errTop = ef.prev;
  wasmHostThrew(rt, ctx->inst);
  ctx->inst->raiseHostError();
  return 0;
}

[[gnu::noinline, gnu::cold]] static double wasmFastHostF64Exn(rivr_wasm::WasmCtx* ctx, JSWasmFastHostCtx* fh,
                                                              const JSVal* ca, u32 n) {
  JSRuntime* rt = fh->rt;
  const WasmRealm in(rt, fh->realm);
  ErrFrame ef;
  rt->pushErrFrame(ef);
  if (setjmp(ef.env) == 0) {
    JSVal ret = rt->call(fh->fnVal, JS_UNDEF, ca, n);
    double r = isNum(ret) ? asNum(ret) : rt->toNumberVal(ret);
    rt->errTop = ef.prev;
    return r;
  }
  rt->errTop = ef.prev;
  wasmHostThrew(rt, ctx->inst);
  ctx->inst->raiseHostError();
  return 0.0;
}

[[gnu::noinline, gnu::cold]] static int32_t wasmF64ToI32Slow(double d) { return vmToInt32(d); }
[[gnu::noinline, gnu::cold]] static int32_t wasmJsRetToI32Slow(JSRuntime* rt, JSVal ret) { return wasmJsRetToI32(rt, ret); }
[[gnu::noinline, gnu::cold]] static double wasmJsRetToF64Slow(JSRuntime* rt, JSVal ret) {
  return isNum(ret) ? asNum(ret) : rt->toNumberVal(ret);
}
static void* jsCompileWasmPureHost(JSRuntime* rt, JSProto* p, uint8_t fastKind);
static void* jsGetWasmDirectThunk(JSRuntime* rt, uint8_t fastKind);

static inline bool wasmCallsDirectly(const JSWasmFastHostCtx* fh, u32 numArgs) {
  const JSProto* p = fh->cl ? fh->cl->proto : nullptr;
  return p && p->jitFastFixed && p->nparams == numArgs && !p->isCtor && !p->isGen && !p->isAsync &&
         !fh->rt->isOtherScope(fh->cl, fh->rt->curScope);
}

static int32_t wasmFastHostI32_1(rivr_wasm::WasmCtx* ctx, void* ud, int32_t a0) {
  auto* fh = static_cast<JSWasmFastHostCtx*>(ud);
  JSVal v0 = wasmI32ToJsNum(a0);
  if (__builtin_expect(rivr_wasm::hasHandler(), 0))
    return wasmFastHostI32Exn(ctx, fh, &v0, 1);
  JSClosure* cl = fh->cl;
  const WasmRealm in(fh->rt, fh->realm);
  JSVal ret;
  if (__builtin_expect(wasmCallsDirectly(fh, 1), 1))
    ret = reinterpret_cast<JSVal (*)(JSRuntime*, JSClosure*, JSVal, JSVal)>(cl->proto->jitFast)(fh->rt, cl, JS_UNDEF,
                                                                                                v0);
  else
    ret = fh->rt->call(fh->fnVal, JS_UNDEF, &v0, 1);
  return wasmJsRetToI32(fh->rt, ret);
}

static int32_t wasmFastHostI32_2(rivr_wasm::WasmCtx* ctx, void* ud, int32_t a0, int32_t a1) {
  auto* fh = static_cast<JSWasmFastHostCtx*>(ud);
  JSVal v0 = wasmI32ToJsNum(a0), v1 = wasmI32ToJsNum(a1);
  if (__builtin_expect(rivr_wasm::hasHandler(), 0)) {
    JSVal ca[2] = {v0, v1};
    return wasmFastHostI32Exn(ctx, fh, ca, 2);
  }
  JSClosure* cl = fh->cl;
  const WasmRealm in(fh->rt, fh->realm);
  JSVal ret;
  if (__builtin_expect(wasmCallsDirectly(fh, 2), 1)) {
    ret = reinterpret_cast<JSVal (*)(JSRuntime*, JSClosure*, JSVal, JSVal, JSVal)>(cl->proto->jitFast)(
        fh->rt, cl, JS_UNDEF, v0, v1);
  } else {
    JSVal ca[2] = {v0, v1};
    ret = fh->rt->call(fh->fnVal, JS_UNDEF, ca, 2);
  }
  return wasmJsRetToI32(fh->rt, ret);
}

static double wasmFastHostF64_1(rivr_wasm::WasmCtx* ctx, void* ud, double a0) {
  auto* fh = static_cast<JSWasmFastHostCtx*>(ud);
  JSVal v0 = fromNum(a0);
  if (__builtin_expect(rivr_wasm::hasHandler(), 0))
    return wasmFastHostF64Exn(ctx, fh, &v0, 1);
  JSClosure* cl = fh->cl;
  const WasmRealm in(fh->rt, fh->realm);
  JSVal ret;
  if (__builtin_expect(wasmCallsDirectly(fh, 1), 1))
    ret = reinterpret_cast<JSVal (*)(JSRuntime*, JSClosure*, JSVal, JSVal)>(cl->proto->jitFast)(fh->rt, cl, JS_UNDEF,
                                                                                                v0);
  else
    ret = fh->rt->call(fh->fnVal, JS_UNDEF, &v0, 1);
  return isNum(ret) ? asNum(ret) : fh->rt->toNumberVal(ret);
}

static double wasmFastHostF64_2(rivr_wasm::WasmCtx* ctx, void* ud, double a0, double a1) {
  auto* fh = static_cast<JSWasmFastHostCtx*>(ud);
  JSVal v0 = fromNum(a0), v1 = fromNum(a1);
  if (__builtin_expect(rivr_wasm::hasHandler(), 0)) {
    JSVal ca[2] = {v0, v1};
    return wasmFastHostF64Exn(ctx, fh, ca, 2);
  }
  JSClosure* cl = fh->cl;
  const WasmRealm in(fh->rt, fh->realm);
  JSVal ret;
  if (__builtin_expect(wasmCallsDirectly(fh, 2), 1)) {
    ret = reinterpret_cast<JSVal (*)(JSRuntime*, JSClosure*, JSVal, JSVal, JSVal)>(cl->proto->jitFast)(
        fh->rt, cl, JS_UNDEF, v0, v1);
  } else {
    JSVal ca[2] = {v0, v1};
    ret = fh->rt->call(fh->fnVal, JS_UNDEF, ca, 2);
  }
  return isNum(ret) ? asNum(ret) : fh->rt->toNumberVal(ret);
}

static JSVal wasmGetOrCreateFuncWrapper(JSRuntime* rt, JSObject* instObj, uint32_t funcIdx) {
  auto* wi = asNative<JSWasmInstance, NK_WASM_INSTANCE>(instObj);
  if (!wi || !wi->inst)
    return JS_NULL;
  auto mod = wi->inst->module();
  uint32_t totalFuncs = mod->numImportedFuncs + (uint32_t)mod->funcs.size();
  if (funcIdx >= totalFuncs)
    return JS_NULL;
  if (wi->funcWrappers.size() < totalFuncs)
    wi->funcWrappers.resize(totalFuncs, JS_UNDEF);
  if (wi->funcWrappers[funcIdx] != JS_UNDEF)
    return wi->funcWrappers[funcIdx];

  rivr_wasm::FuncType ft;
  if (funcIdx < mod->numImportedFuncs) {
    uint32_t fCount = 0;
    for (const auto& imp : mod->imports) {
      if (imp.kind == 0) {
        if (fCount == funcIdx) {
          ft = mod->types[imp.typeIdx];
          break;
        }
        fCount++;
      }
    }
  } else {
    ft = mod->types[mod->funcs[funcIdx - mod->numImportedFuncs].typeIdx];
  }

  uint8_t fastKind = 0;
  if (ft.results.size() == 1) {
    if (ft.results[0] == rivr_wasm::ValType::I32) {
      if (ft.params.size() == 1 && ft.params[0] == rivr_wasm::ValType::I32)
        fastKind = 1;
      else if (ft.params.size() == 2 && ft.params[0] == rivr_wasm::ValType::I32 &&
               ft.params[1] == rivr_wasm::ValType::I32)
        fastKind = 2;
    } else if (ft.results[0] == rivr_wasm::ValType::F64) {
      if (ft.params.size() == 1 && ft.params[0] == rivr_wasm::ValType::F64)
        fastKind = 3;
      else if (ft.params.size() == 2 && ft.params[0] == rivr_wasm::ValType::F64 &&
               ft.params[1] == rivr_wasm::ValType::F64)
        fastKind = 4;
    }
  }

  JSVal roots[2] = {fromPtr(TAG_OBJ, instObj), JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  JSObject* meta = rt->newObject(0, rt->objProto);
  roots[1] = fromPtr(TAG_OBJ, meta);
  const auto isNumber = [](rivr_wasm::ValType t) {
    return t == rivr_wasm::ValType::I32 || t == rivr_wasm::ValType::F64 || t == rivr_wasm::ValType::F32;
  };
  const bool isPlain = ft.params.size() <= kPlainParams && ft.results.size() <= 1 &&
                       std::all_of(ft.params.begin(), ft.params.end(), isNumber) &&
                       std::all_of(ft.results.begin(), ft.results.end(), isNumber);
  attachNative<JSWasmFunc, NK_WASM_FUNC>(
      meta, JSWasmFunc{instObj, wi->inst, funcIdx, ft, nullptr, fastKind, false, wasmFuncTypeHasV128(ft), isPlain});
  JSClosure* cl = wasmNewFunc(rt, natWasmExportedFunc, 1);
  cl->upvals[0] = rt->newUpval(roots[1]);
  cl->nativeLen = (int8_t)std::min<size_t>(ft.params.size(), 127);
  cl->props = rt->newObject(0, rt->fnProto);
  rt->setObjProp(cl->props, rt->propName, fromPtr(TAG_STR, rt->newString(std::to_string(funcIdx))));
  JSVal fnVal = fromPtr(TAG_FUNC, cl);
  wi->funcWrappers[funcIdx] = fnVal;
  ObjSlabPool::writeBarrier(instObj);
  rt->gcTop = gf.prev;
  return fnVal;
}

// --- Instance ---

static bool wasmIsRuntimeTrapErr(const std::string& err) {
  return err.find("trap") != std::string::npos || err.find("out of bounds") != std::string::npos ||
         err.find("unreachable") != std::string::npos || err.find("division") != std::string::npos ||
         err.find("overflow") != std::string::npos || err.find("indirect") != std::string::npos ||
         err.find("uninitialized") != std::string::npos || err.find("start") != std::string::npos;
}

static JSObject* wasmInstantiateModule(JSRuntime* rt, JSObject* modObj, JSVal importObj) {
  auto* wm = asNative<JSWasmModule, NK_WASM_MODULE>(modObj);
  if (!wm || !wm->mod)
    rt->throwTypeError("WebAssembly.Instance(): first argument must be a WebAssembly.Module");
  if (importObj != JS_UNDEF && !isObjectLike(importObj))
    rt->throwTypeError("WebAssembly.Instance(): importObject must be an object");

  auto mod = wm->mod;
  JSVal roots[3] = {fromPtr(TAG_OBJ, modObj), importObj, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;

  JSObject* instObj = rt->newObject(0, rt->wasmInstanceProto);
  roots[2] = fromPtr(TAG_OBJ, instObj);
  auto inst = std::make_shared<rivr_wasm::Instance>();
  rivr_wasm::Instance* const self = inst.get();
  auto* wi = attachNative<JSWasmInstance, NK_WASM_INSTANCE>(instObj);
  wi->rt = rt;
  wi->realm = rt->curRealm;
  wi->inst = inst;
  inst->compiled = [rt](double ms) {  // this is not the time of the script
    if (rt->execDeadlineMs > 0.0)
      rt->execDeadlineMs += ms;
  };

  rivr_wasm::HostImports hostImports;
  hostImports.heap = rt->wasmState->heap;
  hostImports.isByNumber = true;
  if (rt->hostPoll || rt->execDeadlineMs > 0.0)
    hostImports.poll = [rt] { return rt->execTimedOut = rt->pastDeadline(); };
  if (!rt->verifyIr && !rt->dumpIr)
    hostImports.helpers = &rt->asyncJit;
  std::vector<JSObject*> importedMemObjs;
  std::vector<JSObject*> importedTableObjs;
  std::vector<JSObject*> importedGlobalObjs;
  std::vector<JSObject*> importedTagObjs;

  uint32_t numFuncs = 0;
  for (size_t at = 0; at < mod->imports.size(); at++) {
    const auto& imp = mod->imports[at];
    const uint32_t funcIdx = numFuncs;
    numFuncs += imp.kind == 0;
    if (imp.builtin) {
      if (imp.kind == 3)
        importedGlobalObjs.push_back(nullptr);
      continue;
    }
    if (importObj == JS_UNDEF)
      rt->throwTypeError("WebAssembly.Instance(): importObject is required for module with imports");
    JSVal modVal = rt->getProp(importObj, rt->internProp(imp.module));
    if (!isObjectLike(modVal))
      rt->throwTypeError("WebAssembly.Instance(): import module '" + imp.module + "' is not an object");
    JSVal val = rt->getProp(modVal, rt->internProp(imp.name));
    const std::string key = imp.module + "." + imp.name, number = hostImports.key(*mod, at);

    if (imp.kind == 0) {
      if (!JSRuntime::isCallableTarget(val))
        wasmThrowLinkError(rt, "Import '" + key + "' is not a function");
      wi->hostFuncRoots.push_back(val);
      if (const JSWasmFunc* wf = asWasmFuncVal(val)) {  // it is the same function here, and called without JavaScript
        const uint64_t ref = wf->inst->funcRef(wf->funcIdx);
        if (!wf->inst->funcRtt(wf->funcIdx)->isA(mod->rtts[imp.typeIdx]))
          wasmThrowLinkError(rt, "Import '" + key + "' is a function of another type");
        hostImports.funcRefs[number] = ref;
        if (wi->funcWrappers.size() <= funcIdx)
          wi->funcWrappers.resize(funcIdx + 1, JS_UNDEF);
        wi->funcWrappers[funcIdx] = val;
        continue;
      }
      rivr_wasm::FuncType ft = mod->types[imp.typeIdx];
      if (ft.results.size() == 1 && !ft.params.empty() && ft.params.size() <= 2) {
        void* ffn = nullptr;
        uint8_t fk = 0;
        if (ft.results[0] == rivr_wasm::ValType::I32) {
          if (ft.params.size() == 1 && ft.params[0] == rivr_wasm::ValType::I32) {
            ffn = (void*)wasmFastHostI32_1;
            fk = 1;
          } else if (ft.params.size() == 2 && ft.params[0] == rivr_wasm::ValType::I32 &&
                     ft.params[1] == rivr_wasm::ValType::I32) {
            ffn = (void*)wasmFastHostI32_2;
            fk = 2;
          }
        } else if (ft.results[0] == rivr_wasm::ValType::F64) {
          if (ft.params.size() == 1 && ft.params[0] == rivr_wasm::ValType::F64) {
            ffn = (void*)wasmFastHostF64_1;
            fk = 3;
          } else if (ft.params.size() == 2 && ft.params[0] == rivr_wasm::ValType::F64 &&
                     ft.params[1] == rivr_wasm::ValType::F64) {
            ffn = (void*)wasmFastHostF64_2;
            fk = 4;
          }
        }
        if (ffn) {
          JSClosure* fcl = isTag(val, TAG_FUNC) ? asPtr<JSClosure>(val) : nullptr;
          JSProto* fp = fcl ? fcl->proto : nullptr;
          if (fp && !fp->isCtor && !fp->isGen && !fp->isAsync && !fp->hasRest && !fp->hasArguments &&
              !fp->usesNewTarget) {
            if (void* pureFn = jsCompileWasmPureHost(rt, fp, fk))
              ffn = pureFn;
            else if (fp->nparams == ft.params.size() && fp->callScope != JSRuntime::kAnyScope &&
                     rt->realmOfScope(fp->callScope) == wi->realm) {
              if (void* thunk = jsGetWasmDirectThunk(rt, fk))
                ffn = thunk;
            }
          }
          wi->fastHostCtxs.push_back(
              JSWasmFastHostCtx{rt, val, fcl, fp ? &fp->jitFast : nullptr, fp ? &fp->jitFastFixed : nullptr,
                                fp ? fp->callScope : 0, wi->realm});
          hostImports.fastFuncs[number] = rivr_wasm::FastHost{ffn, &wi->fastHostCtxs.back()};
        }
      }
      hostImports.funcs[number] = [rt, val, ft, self, realm = wi->realm](const std::vector<rivr_wasm::Val>& args,
                                             std::vector<rivr_wasm::Val>& results) -> bool {
        JSRuntime* const curRt = rt;
        const WasmRealm in(rt, realm);
        const rivr_wasm::FuncType curFt = ft;
        if (wasmFuncTypeHasV128(curFt)) {
          curRt->wasmState->pendingHostErr = curRt->newErrorObj("TypeError", "Cannot pass v128 to JavaScript import");
          curRt->wasmState->hasPendingHostErr = true;
          return false;
        }
        const size_t nArgs = args.size();
        JSVal stackJsArgs[9];
        std::vector<JSVal> heapJsArgs;
        if (nArgs + 1 > 9) {
          heapJsArgs.assign(nArgs + 1, JS_UNDEF);
        } else {
          for (size_t i = 1; i <= nArgs; i++)
            stackJsArgs[i] = JS_UNDEF;
        }
        ErrFrame ef;
        curRt->pushErrFrame(ef);
        if (setjmp(ef.env) == 0) {
          JSVal* jsArgsPtr = (nArgs + 1 > 9) ? heapJsArgs.data() : stackJsArgs;
          jsArgsPtr[0] = val;
          GcFrame hgf{curRt->gcTop, jsArgsPtr, nArgs + 1};
          curRt->gcTop = &hgf;
          for (size_t i = 0; i < nArgs; i++)  // before a collection could begin
            if (wasmIsValueRef(args[i].type))
              jsArgsPtr[i + 1] = wasmValueRefToJs(curRt, args[i].u.raw);
          for (size_t i = 0; i < nArgs; i++)
            if (!wasmIsValueRef(args[i].type))
              jsArgsPtr[i + 1] = wasmValToJs(curRt, args[i]);
          JSVal ret = curRt->call(jsArgsPtr[0], JS_UNDEF, nArgs == 0 ? nullptr : jsArgsPtr + 1, (u32)nArgs);
          results.clear();
          if (curFt.results.size() == 1) {
            results.push_back(wasmJsToVal(curRt, ret, curFt.results[0]));
          } else if (curFt.results.size() > 1) {
            auto items = curRt->iterableToVec(ret);
            if (items.size() != curFt.results.size())
              curRt->throwTypeError("Imported function returned wrong number of values");
            GcFrame igf{curRt->gcTop, items.data(), items.size()};
            curRt->gcTop = &igf;
            results.resize(items.size());
            for (const bool isValueRef : {false, true})
              for (size_t i = 0; i < items.size(); i++)
                if (wasmIsValueRef(curFt.results[i]) == isValueRef)
                  results[i] = wasmJsToVal(curRt, items[i], curFt.results[i]);
          }
          curRt->gcTop = hgf.prev;
          curRt->errTop = ef.prev;
          return true;
        } else {
          curRt->gcTop = ef.savedGcTop;
          curRt->errTop = ef.prev;
          wasmHostThrew(curRt, self);
          return false;
        }
      };
    } else if (imp.kind == 1) {
      auto* wt = asNativeVal<JSWasmTable, NK_WASM_TABLE>(val);
      if (!wt || !wt->table)
        wasmThrowLinkError(rt, "Import '" + key + "' is not a WebAssembly.Table");
      if (wt->table->elemType() != imp.tableElemType)
        wasmThrowLinkError(rt, "Import table '" + key + "' element type mismatch");
      if (wt->table->size() < imp.tableLimits.min)
        wasmThrowLinkError(rt, "Import table '" + key + "' initial size too small");
      if (imp.tableLimits.hasMax && (!wt->table->hasMax() || wt->table->max() > imp.tableLimits.max))
        wasmThrowLinkError(rt, "Import table '" + key + "' maximum size exceeds limit");
      hostImports.tables[number] = wt->table;
      importedTableObjs.push_back(asPtr<JSObject>(val));
    } else if (imp.kind == 2) {
      auto* wmem = asNativeVal<JSWasmMemory, NK_WASM_MEMORY>(val);
      if (!wmem || !wmem->mem)
        wasmThrowLinkError(rt, "Import '" + key + "' is not a WebAssembly.Memory");
      if (wmem->mem->isShared() != imp.memLimits.shared)
        wasmThrowLinkError(rt, "Import memory '" + key + "' shared flag mismatch");
      if (wmem->mem->is64() != imp.memLimits.is64)
        wasmThrowLinkError(rt, "Import memory '" + key + "' address type mismatch");
      if (wmem->mem->pages() < imp.memLimits.min)
        wasmThrowLinkError(rt, "Import memory '" + key + "' initial pages too small");
      if (imp.memLimits.hasMax && (!wmem->mem->hasMax() || wmem->mem->maxPages() > imp.memLimits.max))
        wasmThrowLinkError(rt, "Import memory '" + key + "' maximum pages exceed limit");
      hostImports.memories[number] = wmem->mem;
      importedMemObjs.push_back(asPtr<JSObject>(val));
    } else if (imp.kind == 3) {
      if (auto* wg = asNativeVal<JSWasmGlobal, NK_WASM_GLOBAL>(val)) {
        const rivr_wasm::ValType have = wg->global->type;
        if (wg->global->mut_ != imp.globalMut ||
            (imp.globalMut ? have != imp.globalType : !rivr_wasm::isSubtype(have, imp.globalType)))
          wasmThrowLinkError(rt, "Import global '" + key + "' type or mutability mismatch");
        hostImports.globals[number] = wg->global;
        importedGlobalObjs.push_back(asPtr<JSObject>(val));
      } else if (!imp.globalMut) {
        if (imp.globalType == rivr_wasm::ValType::I64) {
          if (!isBigInt(val))
            wasmThrowLinkError(rt, "Import i64 global '" + key + "' must be a BigInt");
        } else if (imp.globalType == rivr_wasm::ValType::I32 || imp.globalType == rivr_wasm::ValType::F32 ||
                   imp.globalType == rivr_wasm::ValType::F64) {
          if (!isNum(val))
            wasmThrowLinkError(rt, "Import numeric global '" + key + "' must be a Number");
        } else if (rivr_wasm::isRefType(imp.globalType)) {
          if (!wasmIsValueOf(rt, val, imp.globalType))
            wasmThrowLinkError(rt, "Import global '" + key + "' is no value of its reference type");
        } else if (imp.globalType == rivr_wasm::ValType::V128) {
          wasmThrowLinkError(rt, "Import v128 global '" + key + "' cannot be supplied from JS");
        }
        auto g = std::make_shared<rivr_wasm::Global>(imp.globalType, false, rivr_wasm::Val::zeroOf(imp.globalType));
        JSObject* gObj = wasmWrapGlobal(rt, g);
        wi->globalWrappers.push_back(gObj);
        g->setVal(wasmJsToVal(rt, val, imp.globalType));
        hostImports.globals[number] = g;
        importedGlobalObjs.push_back(gObj);
      } else {
        wasmThrowLinkError(rt, "Mutable import global '" + key + "' must be a WebAssembly.Global");
      }
    } else if (imp.kind == 4) {
      auto* wt = asNativeVal<JSWasmTag, NK_WASM_TAG>(val);
      if (!wt || !wt->tag)
        wasmThrowLinkError(rt, "Import '" + key + "' is not a WebAssembly.Tag");
      if (imp.typeIdx >= mod->types.size() || wt->tag->type.params != mod->types[imp.typeIdx].params)
        wasmThrowLinkError(rt, "Import tag '" + key + "' parameter types mismatch");
      hostImports.tags[number] = wt->tag;
      importedTagObjs.push_back(asPtr<JSObject>(val));
    }
  }

  rt->wasmState->instMap[inst.get()] = instObj;
  wasm_str::provide(rt, *mod, hostImports);
  std::string err;
  rt->wasmState->wasmCallDepth++;
  bool instOk;
  {
    const JSRuntime::InCompiled in(rt);
    instOk = inst->instantiate(mod, hostImports, &err);
  }
  rt->wasmState->wasmCallDepth--;
  if (!instOk) {  // instMap keeps it: an imported table may have its functions
    JSWasmState* st = rt->wasmState;
    if (st->hasPendingHostErr) {
      JSVal e = st->pendingHostErr;
      st->hasPendingHostErr = false;
      st->pendingHostErr = JS_UNDEF;
      rt->gcTop = gf.prev;
      rt->throwVal(e);
    }
    if (auto ex = inst->takeException()) {
      const JSVal e = wasmExceptionToJs(rt, std::move(ex));
      rt->gcTop = gf.prev;
      rt->throwVal(e);
    }
    rt->gcTop = gf.prev;
    if (rt->execTimedOut)
      rt->checkExecDeadlineSlow();
    if (wasmIsRuntimeTrapErr(err))
      wasmThrowTrap(rt, err);
    wasmThrowLinkError(rt, err.empty() ? "WebAssembly instantiation failed" : err);
  }

  uint32_t totalMems = mod->numImportedMems + (uint32_t)mod->memories.size();
  wi->memWrappers.resize(totalMems, nullptr);
  for (size_t i = 0; i < importedMemObjs.size() && i < totalMems; i++)
    wi->memWrappers[i] = importedMemObjs[i];

  uint32_t totalTables = mod->numImportedTables + (uint32_t)mod->tables.size();
  wi->tableWrappers.resize(totalTables, nullptr);
  for (size_t i = 0; i < importedTableObjs.size() && i < totalTables; i++)
    wi->tableWrappers[i] = importedTableObjs[i];

  uint32_t totalGlobals = mod->numImportedGlobals + (uint32_t)mod->globals.size();
  wi->globalWrappers.resize(totalGlobals, nullptr);
  for (size_t i = 0; i < importedGlobalObjs.size() && i < totalGlobals; i++)
    wi->globalWrappers[i] = importedGlobalObjs[i];

  uint32_t totalTags = mod->totalTags();
  wi->tagWrappers.resize(totalTags, nullptr);
  for (size_t i = 0; i < importedTagObjs.size() && i < totalTags; i++)
    wi->tagWrappers[i] = importedTagObjs[i];

  JSObject* expObj = rt->newObject(0, nullptr);
  expObj->proto = nullptr;
  wi->exportsObj = expObj;

  for (const auto& exp : mod->exports) {
    JSVal expVal = JS_UNDEF;
    if (exp.kind == 0) {
      expVal = wasmGetOrCreateFuncWrapper(rt, instObj, exp.index);
    } else if (exp.kind == 1) {
      if (exp.index < wi->tableWrappers.size()) {
        if (!wi->tableWrappers[exp.index])
          wi->tableWrappers[exp.index] = wasmWrapTable(rt, inst->table(exp.index));
        expVal = fromPtr(TAG_OBJ, wi->tableWrappers[exp.index]);
      }
    } else if (exp.kind == 2) {
      if (exp.index < wi->memWrappers.size()) {
        if (!wi->memWrappers[exp.index])
          wi->memWrappers[exp.index] = wasmWrapMemory(rt, inst->memory(exp.index));
        expVal = fromPtr(TAG_OBJ, wi->memWrappers[exp.index]);
      }
    } else if (exp.kind == 3) {
      if (exp.index < wi->globalWrappers.size()) {
        if (!wi->globalWrappers[exp.index])
          wi->globalWrappers[exp.index] = wasmWrapGlobal(rt, inst->global(exp.index));
        expVal = fromPtr(TAG_OBJ, wi->globalWrappers[exp.index]);
      }
    } else if (exp.kind == 4) {
      if (exp.index < wi->tagWrappers.size()) {
        if (!wi->tagWrappers[exp.index])
          wi->tagWrappers[exp.index] = wasmWrapTag(rt, inst->tag(exp.index));
        expVal = fromPtr(TAG_OBJ, wi->tagWrappers[exp.index]);
      }
    }
    rt->setObjProp(expObj, rt->internProp(exp.name), expVal);
  }
  rt->setObjSlowFlags(expObj, OBJ_FROZEN | OBJ_SEALED);

  ObjSlabPool::writeBarrier(instObj);
  rt->gcTop = gf.prev;
  return instObj;
}

static JSVal natWasmInstanceCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 1 || !asNativeVal<JSWasmModule, NK_WASM_MODULE>(a[0]))
    rt->throwTypeError("WebAssembly.Instance(): first argument must be a WebAssembly.Module");
  JSVal imp = n >= 2 ? a[1] : JS_UNDEF;
  return fromPtr(TAG_OBJ, wasmInstantiateModule(rt, asPtr<JSObject>(a[0]), imp));
}

static JSVal natWasmInstanceExports(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  auto* wi = asNativeVal<JSWasmInstance, NK_WASM_INSTANCE>(th);
  if (!wi)
    rt->throwTypeError("WebAssembly.Instance.prototype.exports requires a WebAssembly.Instance");
  return fromPtr(TAG_OBJ, wi->exportsObj);
}

// --- Async Promise APIs (compile, instantiate, compileStreaming, instantiateStreaming) ---

static JSObject* wasmWrapParsedModule(JSRuntime* rt, std::shared_ptr<rivr_wasm::Module> mod) {
  JSObject* o = rt->newObject(0, rt->wasmModuleProto);
  attachNative<JSWasmModule, NK_WASM_MODULE>(o, JSWasmModule{std::move(mod)});
  return o;
}

static JSVal wasmInstantiateParsedModuleResult(JSRuntime* rt, JSObject* modObj, JSVal importObj) {
  JSVal roots[3] = {importObj, fromPtr(TAG_OBJ, modObj), JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  JSObject* instObj = wasmInstantiateModule(rt, modObj, roots[0]);
  roots[2] = fromPtr(TAG_OBJ, instObj);
  JSObject* res = rt->newObject(0, rt->objProto);
  JSVal resV = fromPtr(TAG_OBJ, res);
  GcFrame gf2{rt->gcTop, &resV, 1};
  rt->gcTop = &gf2;
  rt->setObjProp(res, rt->internProp("module"), roots[1]);
  rt->setObjProp(res, rt->internProp("instance"), roots[2]);
  rt->gcTop = gf.prev;
  return resV;
}

static void drainWasmAsyncJobs(JSRuntime* rt) {
  JSWasmState* st = rt ? rt->wasmState : nullptr;
  if (!st || !st->asyncQueue || !st->asyncQueue->hasReady.load(std::memory_order_acquire))
    return;
  std::vector<JSWasmState::AsyncDone> ready;
  {
    std::lock_guard<std::mutex> lk(st->asyncQueue->mu);
    ready.swap(st->asyncQueue->completed);
    st->asyncQueue->hasReady.store(false, std::memory_order_release);
  }
  for (auto& done : ready) {
    st->asyncQueue->pendingCount.fetch_sub(1, std::memory_order_relaxed);
    auto jit = st->pendingJobs.find(done.jobId);
    if (jit == st->pendingJobs.end())
      continue;
    JSObject* p = jit->second.promiseObj;
    JSVal impObj = jit->second.importObj;
    bool isInst = jit->second.isInstantiate;
    const WasmRealm in(rt, jit->second.realm);
    st->pendingJobs.erase(jit);

    JSVal roots[2] = {fromPtr(TAG_OBJ, p), impObj};
    GcFrame gf{rt->gcTop, roots, 2};
    rt->gcTop = &gf;
    ErrFrame ef;
    rt->pushErrFrame(ef);
    if (setjmp(ef.env) == 0) {
      if (!done.ok || !done.mod)
        wasmThrowCompileError(rt, done.err.empty() ? "Invalid WebAssembly module" : done.err);
      JSObject* modObj = wasmWrapParsedModule(rt, std::move(done.mod));
      JSVal res = isInst ? wasmInstantiateParsedModuleResult(rt, modObj, roots[1]) : fromPtr(TAG_OBJ, modObj);
      rt->errTop = ef.prev;
      rt->resolvePromise(p, res);
    } else {
      rt->errTop = ef.prev;
      rt->rejectPromise(p, rt->thrownVal);
    }
    rt->gcTop = gf.prev;
  }
}

static inline bool wasmHasReadyAsync(const JSRuntime* rt) {
  const JSWasmState* st = rt ? rt->wasmState : nullptr;
  return st && st->asyncQueue && st->asyncQueue->hasReady.load(std::memory_order_acquire);
}

static inline bool wasmHasPendingAsync(const JSRuntime* rt) {
  const JSWasmState* st = rt ? rt->wasmState : nullptr;
  return st && st->asyncQueue &&
         (st->asyncQueue->pendingCount.load(std::memory_order_acquire) > 0 ||
          st->asyncQueue->hasReady.load(std::memory_order_acquire));
}

static bool wasmTryScheduleAsyncCompile(JSRuntime* rt, JSObject* outP, const uint8_t* ptr, size_t len,
                                        const WasmCompileOptions& options, bool isInstantiate, JSVal importObj) {
  if (!rt->hostScheduleAsync || len < rt->wasmAsyncMinBytes)
    return false;
  wasmCheckAllowed(rt);
  JSWasmState* st = rt->wasmState;
  if (!st->asyncQueue)
    st->asyncQueue = std::make_shared<JSWasmState::AsyncQueue>();
  std::vector<uint8_t> bytes;
  if (ptr && len > 0)
    bytes.assign(ptr, ptr + len);
  uint64_t jobId = st->nextJobId++;
  st->pendingJobs[jobId] = JSWasmState::PendingJob{outP, importObj, isInstantiate, rt->curRealm};
  st->asyncQueue->pendingCount.fetch_add(1, std::memory_order_relaxed);
  auto queue = st->asyncQueue;
  rt->hostScheduleAsync(
      [queue = std::move(queue), jobId, bytes = std::move(bytes), options]() mutable {
        auto mod = std::make_shared<rivr_wasm::Module>();
        std::string err;
        bool ok = wasmParse(bytes.data(), bytes.size(), options, *mod, err);
        std::lock_guard<std::mutex> lk(queue->mu);
        if (queue->alive) {
          queue->completed.push_back(JSWasmState::AsyncDone{jobId, ok, ok ? std::move(mod) : nullptr, std::move(err)});
          queue->hasReady.store(true, std::memory_order_release);
        }
      },
      rt->hostScheduleAsyncData);
  return true;
}

static JSVal natWasmCompile(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSObject* p = rt->newPromise();
  JSVal roots[2] = {fromPtr(TAG_OBJ, p), n > 0 ? a[0] : JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  ErrFrame ef;
  rt->pushErrFrame(ef);
  if (setjmp(ef.env) == 0) {
    const uint8_t* ptr = nullptr;
    size_t len = 0;
    const WasmCompileOptions options = wasmToOptions(rt, n > 1 ? a[1] : JS_UNDEF);
    if (n < 1 || !wasmExtractBufferSource(roots[1], ptr, len))
      rt->throwTypeError("WebAssembly.compile(): argument must be a BufferSource");
    if (wasmTryScheduleAsyncCompile(rt, p, ptr, len, options, false, JS_UNDEF)) {
      rt->errTop = ef.prev;
    } else {
      JSObject* modObj = wasmCompileModuleBytes(rt, ptr, len, options);
      rt->errTop = ef.prev;
      rt->resolvePromise(p, fromPtr(TAG_OBJ, modObj));
    }
  } else {
    rt->errTop = ef.prev;
    rt->rejectPromise(p, rt->thrownVal);
  }
  rt->gcTop = gf.prev;
  return roots[0];
}

static JSVal wasmInstantiateIntoResult(JSRuntime* rt, JSVal firstArg, JSVal importObj,
                                       const WasmCompileOptions& options) {
  if (asNativeVal<JSWasmModule, NK_WASM_MODULE>(firstArg))
    return fromPtr(TAG_OBJ, wasmInstantiateModule(rt, asPtr<JSObject>(firstArg), importObj));
  const uint8_t* ptr = nullptr;
  size_t len = 0;
  if (!wasmExtractBufferSource(firstArg, ptr, len))
    rt->throwTypeError("WebAssembly.instantiate(): first argument must be a BufferSource or WebAssembly.Module");
  JSVal roots[2] = {importObj, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  JSObject* modObj = wasmCompileModuleBytes(rt, ptr, len, options);
  roots[1] = fromPtr(TAG_OBJ, modObj);
  JSVal resV = wasmInstantiateParsedModuleResult(rt, modObj, roots[0]);
  rt->gcTop = gf.prev;
  return resV;
}

static JSVal natWasmInstantiate(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSObject* p = rt->newPromise();
  JSVal roots[3] = {fromPtr(TAG_OBJ, p), n > 0 ? a[0] : JS_UNDEF, n > 1 ? a[1] : JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  ErrFrame ef;
  rt->pushErrFrame(ef);
  if (setjmp(ef.env) == 0) {
    const uint8_t* ptr = nullptr;
    size_t len = 0;
    const WasmCompileOptions options = wasmToOptions(rt, n > 2 ? a[2] : JS_UNDEF);
    if (!asNativeVal<JSWasmModule, NK_WASM_MODULE>(roots[1]) && wasmExtractBufferSource(roots[1], ptr, len) &&
        wasmTryScheduleAsyncCompile(rt, p, ptr, len, options, true, roots[2])) {
      rt->errTop = ef.prev;
    } else {
      JSVal res = wasmInstantiateIntoResult(rt, roots[1], roots[2], options);
      rt->errTop = ef.prev;
      rt->resolvePromise(p, res);
    }
  } else {
    rt->errTop = ef.prev;
    rt->rejectPromise(p, rt->thrownVal);
  }
  rt->gcTop = gf.prev;
  return roots[0];
}

static bool wasmIsThenable(JSRuntime* rt, JSVal v, JSVal& outThen) {
  if (asNativeVal<JSPromise, NK_PROMISE>(v)) {
    outThen = JS_UNDEF;
    return true;
  }
  if (isTag(v, TAG_OBJ) || isTag(v, TAG_FUNC)) {
    JSVal th = rt->getProp(v, rt->propThen);
    if (isTag(th, TAG_FUNC)) {
      outThen = th;
      return true;
    }
  }
  return false;
}

static void wasmFinishStreamingBytes(JSRuntime* rt, JSObject* outP, JSVal bytesVal, bool isInstantiate, JSVal importObj,
                                     JSVal optionsObj) {
  JSVal roots[4] = {fromPtr(TAG_OBJ, outP), bytesVal, importObj, optionsObj};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  ErrFrame ef;
  rt->pushErrFrame(ef);
  if (setjmp(ef.env) == 0) {
    const uint8_t* ptr = nullptr;
    size_t len = 0;
    const WasmCompileOptions options = wasmToOptions(rt, roots[3]);
    if (!wasmExtractBufferSource(roots[1], ptr, len))
      rt->throwTypeError("WebAssembly streaming: expected BufferSource from Response.arrayBuffer()");
    if (wasmTryScheduleAsyncCompile(rt, outP, ptr, len, options, isInstantiate, roots[2])) {
      rt->errTop = ef.prev;
    } else {
      JSVal res = isInstantiate ? wasmInstantiateIntoResult(rt, roots[1], roots[2], options)
                                : fromPtr(TAG_OBJ, wasmCompileModuleBytes(rt, ptr, len, options));
      rt->errTop = ef.prev;
      rt->resolvePromise(outP, res);
    }
  } else {
    rt->errTop = ef.prev;
    rt->rejectPromise(outP, rt->thrownVal);
  }
  rt->gcTop = gf.prev;
}

static JSVal natWasmStreamReject(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSClosure* cl = rt->curNativeCl;
  rt->rejectPromise(asPtr<JSObject>(cl->upvals[0]->val), n > 0 ? a[0] : JS_UNDEF);
  return JS_UNDEF;
}

static JSVal natWasmStreamOnBytes(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSClosure* cl = rt->curNativeCl;
  JSObject* outP = asPtr<JSObject>(cl->upvals[0]->val);
  bool isInst = (cl->upvals[1]->val == JS_TRUE);
  JSVal impObj = cl->upvals[2]->val;
  wasmFinishStreamingBytes(rt, outP, n > 0 ? a[0] : JS_UNDEF, isInst, impObj, cl->upvals[3]->val);
  return JS_UNDEF;
}

static void wasmHandleStreamResponse(JSRuntime* rt, JSObject* outP, JSVal respVal, bool isInstantiate, JSVal importObj,
                                     JSVal optionsObj) {
  JSVal roots[4] = {fromPtr(TAG_OBJ, outP), respVal, importObj, optionsObj};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  const uint8_t* ptr = nullptr;
  size_t len = 0;
  if (!rt->hostResponseBytes && wasmExtractBufferSource(roots[1], ptr, len)) {
    wasmFinishStreamingBytes(rt, outP, roots[1], isInstantiate, roots[2], roots[3]);
    rt->gcTop = gf.prev;
    return;
  }
  if (!rt->hostResponseBytes && !isObjectLike(roots[1])) {
    rt->rejectPromise(outP, rt->newErrorObj("TypeError", "WebAssembly streaming requires a Response or BufferSource"));
    rt->gcTop = gf.prev;
    return;
  }
  ErrFrame ef;
  rt->pushErrFrame(ef);
  if (setjmp(ef.env) == 0) {
    JSVal abRes;
    if (rt->hostResponseBytes) {
      abRes = rt->hostResponseBytes(rt, roots[1]);
    } else {
      JSVal abFn = rt->getProp(roots[1], rt->internProp("arrayBuffer"));
      if (!JSRuntime::isCallableTarget(abFn))
        rt->throwTypeError("WebAssembly streaming: Response object missing arrayBuffer() method");
      abRes = rt->call(abFn, roots[1], nullptr, 0);
    }
    JSVal thenFn = JS_UNDEF;
    if (wasmIsThenable(rt, abRes, thenFn)) {
      JSClosure* onBytes = wasmNewFunc(rt, natWasmStreamOnBytes, 4);
      onBytes->upvals[0] = rt->newUpval(roots[0]);
      onBytes->upvals[1] = rt->newUpval(isInstantiate ? JS_TRUE : JS_FALSE);
      onBytes->upvals[2] = rt->newUpval(roots[2]);
      onBytes->upvals[3] = rt->newUpval(roots[3]);
      JSClosure* onRej = wasmNewFunc(rt, natWasmStreamReject, 1);
      onRej->upvals[0] = rt->newUpval(roots[0]);
      if (asNativeVal<JSPromise, NK_PROMISE>(abRes)) {
        rt->promiseThen(asPtr<JSObject>(abRes), fromPtr(TAG_FUNC, onBytes), fromPtr(TAG_FUNC, onRej));
      } else {
        JSVal args[2] = {fromPtr(TAG_FUNC, onBytes), fromPtr(TAG_FUNC, onRej)};
        rt->call(thenFn, abRes, args, 2);
      }
      rt->errTop = ef.prev;
    } else {
      rt->errTop = ef.prev;
      wasmFinishStreamingBytes(rt, outP, abRes, isInstantiate, roots[2], roots[3]);
    }
  } else {
    rt->errTop = ef.prev;
    rt->rejectPromise(outP, rt->thrownVal);
  }
  rt->gcTop = gf.prev;
}

static JSVal natWasmStreamOnResponse(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSClosure* cl = rt->curNativeCl;
  JSObject* outP = asPtr<JSObject>(cl->upvals[0]->val);
  bool isInst = (cl->upvals[1]->val == JS_TRUE);
  JSVal impObj = cl->upvals[2]->val;
  wasmHandleStreamResponse(rt, outP, n > 0 ? a[0] : JS_UNDEF, isInst, impObj, cl->upvals[3]->val);
  return JS_UNDEF;
}

static JSVal wasmStartStreaming(JSRuntime* rt, const JSVal* a, u32 n, bool isInstantiate) {
  JSObject* outP = rt->newPromise();
  const u32 optionsAt = isInstantiate ? 2 : 1;
  JSVal roots[4] = {fromPtr(TAG_OBJ, outP), n > 0 ? a[0] : JS_UNDEF, (isInstantiate && n > 1) ? a[1] : JS_UNDEF,
                    n > optionsAt ? a[optionsAt] : JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  JSVal thenFn = JS_UNDEF;
  if (wasmIsThenable(rt, roots[1], thenFn)) {
    ErrFrame ef;
    rt->pushErrFrame(ef);
    if (setjmp(ef.env) == 0) {
      JSClosure* onResp = wasmNewFunc(rt, natWasmStreamOnResponse, 4);
      onResp->upvals[0] = rt->newUpval(roots[0]);
      onResp->upvals[1] = rt->newUpval(isInstantiate ? JS_TRUE : JS_FALSE);
      onResp->upvals[2] = rt->newUpval(roots[2]);
      onResp->upvals[3] = rt->newUpval(roots[3]);
      JSClosure* onRej = wasmNewFunc(rt, natWasmStreamReject, 1);
      onRej->upvals[0] = rt->newUpval(roots[0]);
      if (asNativeVal<JSPromise, NK_PROMISE>(roots[1])) {
        rt->promiseThen(asPtr<JSObject>(roots[1]), fromPtr(TAG_FUNC, onResp), fromPtr(TAG_FUNC, onRej));
      } else {
        JSVal args[2] = {fromPtr(TAG_FUNC, onResp), fromPtr(TAG_FUNC, onRej)};
        rt->call(thenFn, roots[1], args, 2);
      }
      rt->errTop = ef.prev;
    } else {
      rt->errTop = ef.prev;
      rt->rejectPromise(outP, rt->thrownVal);
    }
  } else {
    wasmHandleStreamResponse(rt, outP, roots[1], isInstantiate, roots[2], roots[3]);
  }
  rt->gcTop = gf.prev;
  return roots[0];
}

static JSVal natWasmCompileStreaming(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return wasmStartStreaming(rt, a, n, false);
}

static JSVal natWasmInstantiateStreaming(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return wasmStartStreaming(rt, a, n, true);
}

// --- WebAssembly Global Initialization ---

// What the realms share
static void initWasmState(JSRuntime* rt) {
  auto* st = new JSWasmState();
  rt->wasmState = st;
  st->heap = std::make_shared<rivr_wasm::GcHeap>();
  st->heap->collect = [rt] { rt->collectGC(true); };
  st->heap->onHostRef = [rt](uint64_t ref) { wasmMarkHostRef(rt, ref); };
  st->heap->onFunc = [rt](uint64_t ref) { wasmMarkInstance(rt, rivr_wasm::funcCell(ref)->ownerCtx); };
  st->heap->onWrapped = [rt, st](uint64_t ref) {
    if (auto it = st->gcWrappers.find(ref); it != st->gcWrappers.end())
      rt->markObj(it->second);
  };
  rivr_wasm::FuncType jsTagType;
  jsTagType.params.push_back(rivr_wasm::ValType::ExternRef);
  st->jsTag = std::make_shared<rivr_wasm::Tag>(std::move(jsTagType));
}

// The WebAssembly object of the running realm
static void initWebAssemblyGlobal(JSRuntime* rt) {
  if (!rt->wasmState)
    initWasmState(rt);
  JSObject* wa = newBuiltinObjH(rt, rt->objProto, false);
  setBuiltinPropH(rt, wa, rt->propSymToStringTag, fromPtr(TAG_STR, rt->newString("WebAssembly", !rt->curRealm)));

  const auto add = [&](const char* name, JSClosure* ctor) {
    const u32 pid = rt->internProp(name);
    setBuiltinPropH(rt, wa, pid, fromPtr(TAG_FUNC, ctor));
    rt->setObjSlowFlags(wa, OBJ_HAS_META);
    rt->propMeta[wa][pid] = PropMeta{true, false, true};
  };
  const auto addError = [&](const char* name, JSNativeFn fn, JSObject*& proto) {
    proto = newBuiltinObjH(rt, rt->errorProto);
    setBuiltinPropH(rt, proto, rt->propName, fromPtr(TAG_STR, rt->newString(name, !rt->curRealm)));
    setBuiltinPropH(rt, proto, rt->propMessage, fromPtr(TAG_STR, rt->newString("", !rt->curRealm)));
    add(name, mkHiddenCtorH(rt, name, fn, proto));
  };
  addError("CompileError", natWasmCompileErrCtor, rt->wasmCompileErrProto);
  addError("LinkError", natWasmLinkErrCtor, rt->wasmLinkErrProto);
  addError("RuntimeError", natWasmRuntimeErrCtor, rt->wasmRuntimeErrProto);

  const auto addClass = [&](const char* name, JSNativeFn fn, JSObject*& proto) {
    proto = newBuiltinObjH(rt, rt->objProto);
    setBuiltinPropH(rt, proto, rt->propSymToStringTag,
                    fromPtr(TAG_STR, rt->newString(std::string("WebAssembly.") + name, !rt->curRealm)));
    JSClosure* ctor = mkHiddenCtorH(rt, name, fn, proto);
    ctor->flags |= CL_NEW_ONLY;
    add(name, ctor);
    return ctor;
  };
  JSClosure* module = addClass("Module", natWasmModuleCtor, rt->wasmModuleProto);
  addBuiltinMethodsH(rt, module->props,
                     {{"exports", natWasmModuleExports, 1},
                      {"imports", natWasmModuleImports, 1},
                      {"customSections", natWasmModuleCustomSections, 2}});
  addClass("Instance", natWasmInstanceCtor, rt->wasmInstanceProto);
  addBuiltinAccsH(rt, rt->wasmInstanceProto, {{"exports", natWasmInstanceExports, nullptr}});
  addClass("Memory", natWasmMemoryCtor, rt->wasmMemoryProto);
  addBuiltinAccsH(rt, rt->wasmMemoryProto, {{"buffer", natWasmMemoryBuffer, nullptr}});
  addBuiltinMethodsH(rt, rt->wasmMemoryProto, {{"grow", natWasmMemoryGrow, 1}, {"toFixedLengthBuffer", natWasmMemoryTo<false>}, {"toResizableBuffer", natWasmMemoryTo<true>}});
  addClass("Table", natWasmTableCtor, rt->wasmTableProto);
  addBuiltinAccsH(rt, rt->wasmTableProto, {{"length", natWasmTableLength, nullptr}});
  addBuiltinMethodsH(rt, rt->wasmTableProto,
                     {{"get", natWasmTableGet, 1}, {"set", natWasmTableSet, 1}, {"grow", natWasmTableGrow, 1}});
  addClass("Global", natWasmGlobalCtor, rt->wasmGlobalProto);
  addBuiltinAccsH(rt, rt->wasmGlobalProto, {{"value", natWasmGlobalGetValue, natWasmGlobalSetValue}});
  addBuiltinMethodsH(rt, rt->wasmGlobalProto, {{"valueOf", natWasmGlobalGetValue, 0}});
  addClass("Tag", natWasmTagCtor, rt->wasmTagProto);
  addClass("Exception", natWasmExceptionCtor, rt->wasmExceptionProto);
  addBuiltinMethodsH(rt, rt->wasmExceptionProto,
                     {{"is", natWasmExceptionIs, 1}, {"getArg", natWasmExceptionGetArg, 2}});

  setBuiltinPropH(rt, wa, rt->internProp("JSTag"), fromPtr(TAG_OBJ, wasmWrapTag(rt, rt->wasmState->jsTag)));
  addBuiltinMethodsH(rt, wa,
                     {{"validate", natWasmValidate, 1},
                      {"compile", natWasmCompile, 1},
                      {"instantiate", natWasmInstantiate, 1},
                      {"compileStreaming", natWasmCompileStreaming, 1},
                      {"instantiateStreaming", natWasmInstantiateStreaming, 1}});
  rt->setBuiltinGlobal("WebAssembly", fromPtr(TAG_OBJ, wa));
}

// Where hostAllowsWasm is asked, with modules that are compiled at once and in the background
static bool runWasmHostHookTests(bool verifyIr) {
  static const char* const kSrc = R"JS(
    var res = '', allowed;
    (async () => {
      const bytes = new Uint8Array([0, 0x61, 0x73, 0x6d, 1, 0, 0, 0]), made = new WebAssembly.Module(bytes);
      const resp = () => ({ arrayBuffer: () => Promise.resolve(bytes.buffer) });
      const forms = { module: () => new WebAssembly.Module(bytes), compile: () => WebAssembly.compile(bytes), instantiate: () => WebAssembly.instantiate(bytes, {}),
        compileStreaming: () => WebAssembly.compileStreaming(Promise.resolve(resp())), instantiateStreaming: () => WebAssembly.instantiateStreaming(resp(), {}),
        validate: () => WebAssembly.validate(bytes), ofModule: () => WebAssembly.instantiate(made, {}), instance: () => new WebAssembly.Instance(made, {}) };
      for (const allow of [true, false]) {
        allowed = allow;
        for (const n in forms) {
          const asked = count(); let r, now = 'later';
          try { const p = forms[n](); now = p instanceof Promise ? 'promise' : 'value'; r = await p; r = 'ok'; } catch (e) { r = e instanceof WebAssembly.CompileError ? 'refused' : String(e); if (now === 'later') now = 'thrown'; }
          const want = allow || ['validate', 'ofModule', 'instance'].includes(n) ? 'ok' : 'refused', times = ['validate', 'ofModule', 'instance'].includes(n) ? 0 : 1;
          const form = n === 'module' ? (allow ? 'value' : 'thrown') : n === 'validate' || n === 'instance' ? 'value' : 'promise';
          if (r !== want || now !== form || count() - asked !== times) res += `${n} ${allow}: ${r} ${now}, asked ${count() - asked} times;`;
        }
      }
      res += 'end';
    })().catch(e => { res += e; });
  )JS";
  static u32 asked;
  bool ok = true;
  for (int mode = 0; mode < 4; mode++) {
    JSRuntime rt;
    rt.verifyIr = verifyIr;
    rt.jitEnabled = mode & 1;
    *rt.globalSlotAddr(rt.internGlobal("count")) =
        fromPtr(TAG_FUNC, rt.newClosure(nullptr, [](JSRuntime*, JSVal, const JSVal*, u32) { return fromNum(asked); }));
    rt.hostAllowsWasm = [](JSRuntime* r) {
      asked++;
      return *r->globalSlotAddr(r->internGlobal("allowed")) != JS_FALSE;
    };
    if (mode & 2) {
      rt.wasmAsyncMinBytes = 0;
      rt.hostScheduleAsync = [](std::function<void()> job, void*) { job(); };
    }
    rt.evalSource(kSrc, false);
    do  // a host that compiles in the background takes the results
      rt.runEventLoop();
    while (rt.hasReadyWasmAsync());
    const std::string got = rt.toString(*rt.globalSlotAddr(rt.internGlobal("res")));
    if (got != "end") {
      fprintf(stderr, "FAIL hostAllowsWasm (mode=%d): %s\n", mode, got.c_str());
      ok = false;
    }
  }
  return ok;
}

// Functions are compiled at their first call: in recursions, through tables, after the memory grew, with little stack
static bool runWasmFirstCallTests(bool verifyIr) {
  static const char* const kSrc = R"JS(
    const uleb = n => { const r = []; do { const b = n & 127; n >>>= 7; r.push(n ? b | 128 : b); } while (n); return r; };
    const sleb = n => { for (const r = [];;) { const b = n & 127; n >>= 7; if (n === (b & 64 ? -1 : 0)) return [...r, b]; r.push(b | 128); } };
    const vec = a => [...uleb(a.length), ...a.flat()], sec = (id, body) => [id, ...uleb(body.length), ...body];
    const str = s => vec([...s].map(c => [c.charCodeAt(0)])), I = 0x7f, get = [0x20, 0], one = [0x41, 1], dec = [...get, ...one, 0x6b];
    const names = ['fact', 'even', 'odd', 'viaTable', 'other', 'load', 'store', 'grow', 'deep', 'leaf', 'tail', 'growAndLoad', 'once'];
    const call = name => [0x10, names.indexOf(name)], ind = [0x11, 0, 0], ifZero = (yes, no) => [...get, 0x45, 0x04, I, ...yes, 0x05, ...no, 0x0b], num = n => [0x41, ...sleb(n)];
    const code = {
      fact: [...get, ...num(2), 0x48, 0x04, I, ...one, 0x05, ...get, ...dec, ...call('fact'), 0x6c, 0x0b],
      even: ifZero(one, [...dec, ...call('odd')]), odd: ifZero(num(0), [...dec, ...call('even')]),
      viaTable: ifZero(num(7), [...dec, ...get, ...one, 0x71, ...ind]), other: ifZero(num(9), [...dec, ...num(0), ...ind, ...one, 0x6a]),
      load: [...get, 0x2d, 0, 0], store: [...get, ...num(42), 0x3a, 0, 0, ...get], grow: [...get, 0x40, 0],
      deep: ifZero([...get, ...call('leaf')], [...dec, ...call('deep'), ...one, 0x6a]), leaf: [...get, ...one, 0x6a],
      tail: ifZero(num(5), [...dec, ...num(2), 0x13, 0, 0]),
      growAndLoad: [...one, ...call('grow'), 0x1a, ...get, ...call('store'), ...call('load'), ...get, ...num(1), 0x6b, ...call('once'), 0x6a],
      once: [...get, 0x2d, 0, 0, 0x3f, 0, 0x6a],
    };
    const bytes = new Uint8Array([0, 0x61, 0x73, 0x6d, 1, 0, 0, 0, ...sec(1, vec([[0x60, 1, I, 1, I]])), ...sec(3, vec(names.map(() => [0]))), ...sec(4, [1, 0x70, 0, 4]), ...sec(5, [1, 1, 1, 8]),
      ...sec(7, vec([...names.map((n, i) => [...str(n), 0, i]), [...str('table'), 1, 0], [...str('memory'), 2, 0]])), ...sec(9, [1, 0, ...num(0), 0x0b, 3, 3, 4, 10]),
      ...sec(10, vec(names.map(n => { const b = [0, ...code[n], 0x0b]; return [...uleb(b.length), ...b]; })))]);
    const mod = new WebAssembly.Module(bytes), make = () => new WebAssembly.Instance(mod).exports, out = [];
    const a = make(), caught = f => { try { return f(); } catch (e) { return e instanceof Error ? 'error' : typeof e; } };
    out.push(a.fact(10), a.fact(10), a.even(1000), a.odd(7), a.viaTable(10), a.viaTable(11), a.other(3), a.tail(200000));
    out.push(caught(() => a.load(70000)), a.grow(1), a.load(70000), a.store(70000), a.load(70000), a.growAndLoad(150000), a.memory.buffer.byteLength, a.growAndLoad(200000), caught(() => a.load(65536 * 4)));
    const b = make(), f = b.table.get(1); a.table.set(3, f); out.push(f(4), a.table.get(3)(5), a.table.get(3) === f, b.other(5)); a.table.set(0, b.leaf); out.push(a.other(1), a.other(1), b.viaTable(2));
    // the first call of leaf() happens with little of the stack left
    let most = 1, over = 0; for (let n = 1000; !over; n *= 2) caught(() => make().deep(n)) === n + 1 ? most = n : over = n;
    for (; over - most > 16;) { const n = (over + most) >> 1; caught(() => make().deep(n)) === n + 1 ? most = n : over = n; }
    out.push(most > 2000, make().deep(most - 8) === most - 7, caught(() => make().deep(100000000)), a.deep(3));
    let hot = 0; const c = make(); for (let i = 0; i < 20000; i++) hot += c.leaf(i) + c.other(i & 3); out.push(hot);
    // a table that grows behind a try block: block try_table end end, ref.func 1, i32.const 3, table.grow, call_indirect of 2
    const grows = new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0, 1, 5, 1, 96, 0, 1, 127, 3, 3, 2, 0, 0, 4, 4, 1, 112, 0, 1, 7, 9, 2, 1, 97, 0, 0, 1, 98, 0, 1, 10, 32, 2, 24, 0, 2, 64, 31, 64, 1, 2, 0, 11, 11, 210, 1, 65, 3, 252, 15, 0, 26, 65, 2, 17, 0, 0, 11, 5, 0, 65, 205, 0, 11]);
    out.push(new WebAssembly.Instance(new WebAssembly.Module(grows)).exports.a());
    out.join();
  )JS";
  static const char* const kWant = "3628800,3628800,1,1,13,14,10,5,error,1,0,70000,42,45,196608,46,error,11,11,true,11,2,2,9,true,true,error,4,200195000,77";
  bool ok = true;
  for (int mode = 0; mode < 2; mode++) {
    JSRuntime rt;
    rt.verifyIr = verifyIr;
    rt.jitEnabled = mode != 0;
    const std::string got = rt.toString(rt.evalSource(kSrc, true));
    if (got != kWant) {
      fprintf(stderr, "FAIL first calls of WebAssembly functions (jit=%d): %s\n", mode, got.c_str());
      ok = false;
    }
    if (mode)
      continue;
    // the time of the compiler is not the time of the script
    rt.evalSource("const late = new WebAssembly.Instance(new WebAssembly.Module(bytes)).exports;", false);
    const double start = rt.execDeadlineMs = vmNowMs() + 1e7;
    rt.evalSource("late.fact(3);", false);
    const double first = rt.execDeadlineMs;
    rt.evalSource("late.fact(4);", false);
    if (first <= start || rt.execDeadlineMs != first) {
      fprintf(stderr, "FAIL time of the compiler at the first call: %f ms, then %f ms\n", first - start, rt.execDeadlineMs - first);
      ok = false;
    }
  }
  return ok;
}

#ifndef RIVR_JS_EMBED
static int runWasmJsTests(bool verifyIr) {
  static const char* kWasmJsTestSrc = R"JS(
    (async function runWasmJsApiTests() {
      const fails = [];
      const check = (name, cond) => { if (!cond) fails.push(name); };
      const catches = (fn, Ctor) => {
        try { fn(); return false; } catch (e) { return e instanceof Ctor; }
      };

      // Minimal Wasm binary encoder helpers
      const MAGIC = [0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00];
      const I32 = 0x7f, I64 = 0x7e;
      const uleb = (n) => {
        const out = [];
        do { let b = n & 0x7f; n >>>= 7; if (n) b |= 0x80; out.push(b); } while (n);
        return out;
      };
      const str = (s) => {
        const b = [];
        for (let i = 0; i < s.length; i++) b.push(s.charCodeAt(i));
        return [...uleb(b.length), ...b];
      };
      const sec = (id, body) => [id, ...uleb(body.length), ...body];
      const vec = (items) => [...uleb(items.length), ...items.flat()];
      const ftype = (p, r) => [0x60, ...vec(p), ...vec(r)];
      const body = (locals, code) => {
        const b = [...vec(locals), ...code, 0x0b];
        return [...uleb(b.length), ...b];
      };
      const mod = (secs) => new Uint8Array([...MAGIC, ...secs.flat()]);

      // Simple add(i32, i32) -> i32 module
      const addBytes = mod([
        sec(1, vec([ftype([I32, I32], [I32])])),
        sec(3, vec([[0]])),
        sec(7, vec([[...str("add"), 0x00, 0]])),
        sec(10, vec([body([], [0x20, 0, 0x20, 1, 0x6a])])),
      ]);

      // 1. WebAssembly.validate (valid, malformed, invalid operand stack, bad arg)
      const emptyBytes = mod([]);
      const badMagic = new Uint8Array([0x00, 0x61, 0x73, 0x00, 1, 0, 0, 0]);
      const truncBytes = new Uint8Array([0x00, 0x61]);
      const badStackBytes = mod([
        sec(1, vec([ftype([], [I32])])),
        sec(3, vec([[0]])),
        sec(10, vec([body([], [0x41, 1, 0x6a])])), // i32.const 1; i32.add (underflow)
      ]);
      check("val_empty", WebAssembly.validate(emptyBytes) === true);
      check("val_add", WebAssembly.validate(addBytes) === true);
      check("val_magic", WebAssembly.validate(badMagic) === false);
      check("val_trunc", WebAssembly.validate(truncBytes) === false);
      check("val_stack", WebAssembly.validate(badStackBytes) === false);
      check("val_typeerr", catches(() => WebAssembly.validate(123), TypeError));

      // 2. Error subclasses: CompileError, LinkError, RuntimeError
      const ce = new WebAssembly.CompileError("bad wasm");
      const le = new WebAssembly.LinkError("bad link");
      const re = new WebAssembly.RuntimeError("bad trap");
      check("err_ce", ce instanceof WebAssembly.CompileError && ce instanceof Error && ce.name === "CompileError" && ce.message === "bad wasm");
      check("err_le", le instanceof WebAssembly.LinkError && le instanceof Error && le.name === "LinkError" && le.message === "bad link");
      check("err_re", re instanceof WebAssembly.RuntimeError && re instanceof Error && re.name === "RuntimeError" && re.message === "bad trap");
      check("err_compile_throw", catches(() => new WebAssembly.Module(badMagic), WebAssembly.CompileError));
      let bodyErr;
      try { new WebAssembly.Module(badStackBytes); } catch (e) { bodyErr = e; }
      check("err_compile_body", bodyErr instanceof WebAssembly.CompileError && bodyErr.message.endsWith("in function 0"));

      // 3. Comprehensive module for Module/Instance/Memory/Global/Tag/Exception/multi-value/i64/traps
      // Types:
      // 0: (i32, i32) -> (i32)
      // 1: (i32, i32) -> (i32, i32)
      // 2: (i64, i64) -> (i64)
      // 3: () -> (i32)
      // 4: (i32, i32) -> ()
      // 5: (i32) -> (i32)
      // 6: () -> ()
      // 7: (i32, i64) -> ()
      const mainBytes = mod([
        sec(0, [...str("note"), ...str("hello").slice(1)]),
        sec(1, vec([
          ftype([I32, I32], [I32]),
          ftype([I32, I32], [I32, I32]),
          ftype([I64, I64], [I64]),
          ftype([], [I32]),
          ftype([I32, I32], []),
          ftype([I32], [I32]),
          ftype([], []),
          ftype([I32, I64], []),
        ])),
        sec(2, vec([
          [...str("env"), ...str("hostAdd"), 0x00, 0],
          [...str("env"), ...str("mem"), 0x02, 0x00, 1],
          [...str("env"), ...str("g"), 0x03, I32, 0x01],
          [...str("env"), ...str("tag"), 0x04, 0x00, 7],
        ])),
        // Defined functions (indices 1..8):
        // 1: callHost(a, b) => hostAdd(a, b) + 1
        // 2: swap(a, b) => (b, a)
        // 3: add64(a, b) => a + b
        // 4: bumpG() => g = g + 1; return g
        // 5: storeMem(off, val) => i32.store
        // 6: loadMem(off) => i32.load
        // 7: trap() => unreachable
        // 8: divTrap(a, b) => i32.div_s
        // 9: throwIt(a, b) => throw 0
        sec(3, vec([[0], [1], [2], [3], [4], [5], [6], [0], [7]])),
        sec(7, vec([
          [...str("callHost"), 0x00, 1],
          [...str("swap"), 0x00, 2],
          [...str("add64"), 0x00, 3],
          [...str("bumpG"), 0x00, 4],
          [...str("storeMem"), 0x00, 5],
          [...str("loadMem"), 0x00, 6],
          [...str("trap"), 0x00, 7],
          [...str("divTrap"), 0x00, 8],
          [...str("throwIt"), 0x00, 9],
        ])),
        sec(10, vec([
          body([], [0x20, 0, 0x20, 1, 0x10, 0, 0x41, 1, 0x6a]),
          body([], [0x20, 1, 0x20, 0]),
          body([], [0x20, 0, 0x20, 1, 0x7c]),
          body([], [0x23, 0, 0x41, 1, 0x6a, 0x24, 0, 0x23, 0]),
          body([], [0x20, 0, 0x20, 1, 0x36, 0x02, 0x00]),
          body([], [0x20, 0, 0x28, 0x02, 0x00]),
          body([], [0x00]),
          body([], [0x20, 0, 0x20, 1, 0x6d]),
          body([], [0x20, 0, 0x20, 1, 0x08, 0]),
        ])),
        sec(0, [...str("note"), ...str("world").slice(1)]),
        sec(0, [...str("other"), 0x21]),
      ]);

      const mainMod = new WebAssembly.Module(mainBytes);
      check("mod_inst", mainMod instanceof WebAssembly.Module);
      const imps = WebAssembly.Module.imports(mainMod);
      check("mod_imps_len", imps.length === 4);
      check("mod_imps_0", imps[0].module === "env" && imps[0].name === "hostAdd" && imps[0].kind === "function");
      check("mod_imps_1", imps[1].module === "env" && imps[1].name === "mem" && imps[1].kind === "memory");
      check("mod_imps_2", imps[2].module === "env" && imps[2].name === "g" && imps[2].kind === "global");
      check("mod_imps_3", imps[3].module === "env" && imps[3].name === "tag" && imps[3].kind === "tag");
      const exps = WebAssembly.Module.exports(mainMod);
      check("mod_exps_len", exps.length === 9);
      check("mod_exps_0", exps[0].name === "callHost" && exps[0].kind === "function");
      check("mod_exps_8", exps[8].name === "throwIt" && exps[8].kind === "function");
      const notes = WebAssembly.Module.customSections(mainMod, "note");
      const toAscii = (ab) => String.fromCharCode(...new Uint8Array(ab));
      check("mod_csec_len", notes.length === 2 && notes[0] instanceof ArrayBuffer && notes[1] instanceof ArrayBuffer);
      check("mod_csec_val", toAscii(notes[0]) === "hello" && toAscii(notes[1]) === "world");
      check("mod_csec_other", WebAssembly.Module.customSections(mainMod, "other").length === 1);
      check("mod_csec_none", WebAssembly.Module.customSections(mainMod, "none").length === 0);

      // LinkError when import is wrong kind
      check("link_err", catches(() => new WebAssembly.Instance(mainMod, { env: { hostAdd: 42 } }), WebAssembly.LinkError));

      // 4. WebAssembly.Memory (ArrayBuffer + grow detach + SharedArrayBuffer + Memory64)
      const mem = new WebAssembly.Memory({ initial: 1, maximum: 4 });
      const buf1 = mem.buffer;
      check("mem_ab", buf1 instanceof ArrayBuffer && buf1.byteLength === 65536);
      new DataView(buf1).setInt32(0, 0x12345678, true);

      const smem = new WebAssembly.Memory({ initial: 1, maximum: 4, shared: true });
      const sbuf1 = smem.buffer;
      check("smem_sab", sbuf1 instanceof SharedArrayBuffer && sbuf1.byteLength === 65536);
      new Int32Array(sbuf1)[0] = 98765;
      check("smem_grow", smem.grow(1) === 1);
      const sbuf2 = smem.buffer;
      check("smem_new_buffer", sbuf2 !== sbuf1 && sbuf1.byteLength === 65536 && sbuf2.byteLength === 131072 && new Int32Array(sbuf2)[0] === 98765);
      check("smem_nomax", catches(() => new WebAssembly.Memory({ initial: 1, shared: true }), TypeError));

      const m64 = new WebAssembly.Memory({ initial: 1n, maximum: 3n, address: "i64" });
      check("m64_init", m64.buffer.byteLength === 65536);
      new Uint32Array(m64.buffer)[0] = 0xdeadbeef;
      const old64 = m64.grow(2n);
      check("m64_grow", typeof old64 === "bigint" && old64 === 1n && m64.buffer.byteLength === 3 * 65536);
      check("m64_data", new Uint32Array(m64.buffer)[0] === 0xdeadbeef);
      check("m64_oob", catches(() => m64.grow(1n), RangeError));
      check("mem_ab_limit", catches(() => new WebAssembly.Memory({ initial: 65536, maximum: 65536 }), RangeError));
      const abLimit = new WebAssembly.Memory({ initial: 0, maximum: 65536, shared: true });
      check("mem_ab_grow_limit", catches(() => abLimit.grow(65536), RangeError));
      check("mem_ab_grow_unchanged", abLimit.grow(0) === 0 && abLimit.buffer.byteLength === 0);

      // 5. WebAssembly.Global (get/set, valueOf, immutable, shared mutable with instance)
      const glob = new WebAssembly.Global({ value: "i32", mutable: true }, 10);
      check("glob_init", glob.value === 10 && glob.valueOf() === 10 && (glob + 5) === 15);
      glob.value = 42;
      check("glob_set", glob.value === 42);
      const iglob = new WebAssembly.Global({ value: "i64", mutable: false }, 1234567890123n);
      check("iglob_val", iglob.value === 1234567890123n && iglob.valueOf() === 1234567890123n);
      check("iglob_ro", catches(() => { iglob.value = 1n; }, TypeError));

      // 6. WebAssembly.Tag & WebAssembly.Exception
      const tagA = new WebAssembly.Tag({ parameters: ["i32", "i64"] });
      const tagB = new WebAssembly.Tag({ parameters: ["i32", "i64"] });
      const jsEx = new WebAssembly.Exception(tagA, [77, 9007199254740993n]);
      check("ex_inst", jsEx instanceof WebAssembly.Exception);
      check("ex_is", jsEx.is(tagA) === true && jsEx.is(tagB) === false);
      check("ex_arg", jsEx.getArg(tagA, 0) === 77 && jsEx.getArg(tagA, 1) === 9007199254740993n);
      check("ex_mismatch", catches(() => jsEx.getArg(tagB, 0), TypeError));
      check("ex_oob", catches(() => jsEx.getArg(tagA, 2), RangeError));

      // 7. WebAssembly.Instance (host import, live memory/global, multi-value, i64/BigInt, traps, uncaught Wasm exn)
      let shouldThrowHost = false;
      const inst = new WebAssembly.Instance(mainMod, {
        env: {
          hostAdd: (a, b) => {
            if (shouldThrowHost) throw new RangeError("host-boom");
            return a * 10 + b;
          },
          mem,
          g: glob,
          tag: tagA,
        },
      });
      check("inst_cls", inst instanceof WebAssembly.Instance);
      check("inst_host", inst.exports.callHost(3, 7) === 38);
      shouldThrowHost = true;
      check("inst_host_throw", catches(() => inst.exports.callHost(1, 2), RangeError));
      shouldThrowHost = false;

      // Live memory read/write & grow detach (Wasm linear memory is always little-endian)
      check("mem_wasm_read", inst.exports.loadMem(0) === 0x12345678);
      inst.exports.storeMem(4, 0x76543210);
      check("mem_js_read", new DataView(buf1).getInt32(4, true) === 0x76543210);
      check("mem_grow", mem.grow(2) === 1);
      const buf2 = mem.buffer;
      check("mem_detach", buf1 !== buf2 && buf1.byteLength === 0 && buf2.byteLength === 3 * 65536);
      check("mem_preserve", new DataView(buf2).getInt32(0, true) === 0x12345678 && new DataView(buf2).getInt32(4, true) === 0x76543210);
      check("mem_max_err", catches(() => mem.grow(2), RangeError));

      // Live shared mutable global
      check("glob_wasm_bump", inst.exports.bumpG() === 43 && glob.value === 43);
      glob.value = 100;
      check("glob_js_to_wasm", inst.exports.bumpG() === 101 && glob.value === 101);

      // Multi-value return as JS Array
      const swapped = inst.exports.swap(11, 22);
      check("multival", Array.isArray(swapped) && swapped.length === 2 && swapped[0] === 22 && swapped[1] === 11);

      // i64 <-> BigInt
      check("i64_pos", inst.exports.add64(0x100000000n, 42n) === 4294967338n);
      check("i64_neg", inst.exports.add64(-10n, 3n) === -7n);

      // Traps -> WebAssembly.RuntimeError
      check("trap_unreach", catches(() => inst.exports.trap(), WebAssembly.RuntimeError));
      check("trap_div0", catches(() => inst.exports.divTrap(10, 0), WebAssembly.RuntimeError));

      // Uncaught Wasm exception -> caught in JS as WebAssembly.Exception
      let caughtWasmEx = false;
      try {
        inst.exports.throwIt(555, -9876543210n);
      } catch (e) {
        caughtWasmEx = (e instanceof WebAssembly.Exception) && e.is(tagA) && !e.is(tagB) &&
                       e.getArg(tagA, 0) === 555 && e.getArg(tagA, 1) === -9876543210n;
      }
      check("wasm_exn_catch", caughtWasmEx);

      // 8. WebAssembly.Table (.length, .get, .set, .grow)
      const tbl = new WebAssembly.Table({ element: "anyfunc", initial: 2, maximum: 5 });
      check("tbl_init", tbl.length === 2 && tbl.get(0) === null && tbl.get(1) === null);
      tbl.set(0, inst.exports.callHost);
      check("tbl_get_call", tbl.get(0) === inst.exports.callHost && tbl.get(0)(4, 5) === 46);
      check("tbl_grow", tbl.grow(2, inst.exports.add64) === 2 && tbl.length === 4);
      check("tbl_grow_elem", tbl.get(2) === inst.exports.add64 && tbl.get(3)(10n, 20n) === 30n);
      check("tbl_oob", catches(() => tbl.get(4), RangeError) && catches(() => tbl.grow(2), RangeError));

      const etbl = new WebAssembly.Table({ element: "externref", initial: 1, maximum: 3 });
      const sentinel = { k: 1 };
      etbl.set(0, sentinel);
      check("etbl_ops", etbl.get(0) === sentinel && etbl.grow(1, "hi") === 1 && etbl.length === 2 && etbl.get(1) === "hi");

      // 9. Async APIs: compile, instantiate, compileStreaming, instantiateStreaming
      const cm = await WebAssembly.compile(addBytes);
      check("async_compile", cm instanceof WebAssembly.Module);
      let compileRej = false;
      try { await WebAssembly.compile(badMagic); } catch (e) { compileRej = e instanceof WebAssembly.CompileError; }
      check("async_compile_rej", compileRej);
      for (const [name, start] of [["compile", () => WebAssembly.compile(badStackBytes)], ["instantiate", () => WebAssembly.instantiate(badStackBytes, {})]]) {
        let why;
        try { await start(); } catch (e) { why = e; }
        check("async_body_rej_" + name, why instanceof WebAssembly.CompileError);
      }

      const ir1 = await WebAssembly.instantiate(addBytes);
      check("async_inst_bytes", ir1.module instanceof WebAssembly.Module && ir1.instance instanceof WebAssembly.Instance && ir1.instance.exports.add(20, 22) === 42);
      const ir2 = await WebAssembly.instantiate(cm);
      check("async_inst_mod", ir2 instanceof WebAssembly.Instance && ir2.exports.add(100, 23) === 123);

      const makeMockResp = () => ({
        arrayBuffer: () => Promise.resolve(addBytes.buffer.slice(addBytes.byteOffset, addBytes.byteOffset + addBytes.byteLength)),
      });
      const sm = await WebAssembly.compileStreaming(Promise.resolve(makeMockResp()));
      check("async_cstream", sm instanceof WebAssembly.Module);
      const sr = await WebAssembly.instantiateStreaming(Promise.resolve(makeMockResp()));
      check("async_istream", sr.module instanceof WebAssembly.Module && sr.instance instanceof WebAssembly.Instance && sr.instance.exports.add(30, 12) === 42);

      // 10. Direct JS->Wasm zero-allocation fast path (50,000-call loops + trap)
      const F64 = 0x7c;
      const fastBytes = mod([
        sec(1, vec([
          ftype([I32], [I32]),
          ftype([I32, I32], [I32]),
          ftype([F64], [F64]),
          ftype([F64, F64], [F64]),
        ])),
        sec(3, vec([[0], [1], [2], [3], [1]])),
        sec(7, vec([
          [...str("incI32"), 0x00, 0],
          [...str("addI32"), 0x00, 1],
          [...str("negF64"), 0x00, 2],
          [...str("addF64"), 0x00, 3],
          [...str("divI32"), 0x00, 4],
        ])),
        sec(10, vec([
          body([], [0x20, 0, 0x41, 1, 0x6a]),
          body([], [0x20, 0, 0x20, 1, 0x6a]),
          body([], [0x20, 0, 0x9a]),
          body([], [0x20, 0, 0x20, 1, 0xa0]),
          body([], [0x20, 0, 0x20, 1, 0x6d]),
        ])),
      ]);
      const fastInst = new WebAssembly.Instance(new WebAssembly.Module(fastBytes));
      const { incI32, addI32, negF64, addF64, divI32 } = fastInst.exports;
      check("fast_i32_1", incI32(41) === 42);
      check("fast_f64_1", negF64(3.5) === -3.5);
      let s32 = 0;
      for (let i = 0; i < 50000; i++) s32 = addI32(s32, 3);
      check("fast_i32_50k", s32 === 150000);
      let s64 = 0.0;
      for (let i = 0; i < 50000; i++) s64 = addF64(s64, 0.5);
      check("fast_f64_50k", s64 === 25000);
      check("fast_trap", catches(() => divI32(10, 0), WebAssembly.RuntimeError));

      // 11. Cross-instance WebAssembly.Table funcref GC retention + call_indirect across GC & host callback GC
      {
        const sharedTbl = new WebAssembly.Table({ element: "anyfunc", initial: 2 });
        const churnGc = () => {
          let sink = null;
          for (let i = 0; i < 4000; i++) sink = { a: i, b: "str_" + i, c: [i, i + 1] };
          return sink;
        };
        // Module B: imports sharedTbl and hostFn(i32)->i32, defines fn(x) = hostFn(x) + 100, registers fn at slot 0 via active elem
        const modBBytes = mod([
          sec(1, vec([ftype([I32], [I32])])),
          sec(2, vec([
            [...str("e"), ...str("t"), 0x01, 0x70, 0x00, 1],
            [...str("e"), ...str("h"), 0x00, 0],
          ])),
          sec(3, vec([[0]])),
          sec(9, vec([[0x00, 0x41, 0, 0x0b, 1, 1]])),
          sec(10, vec([body([], [0x20, 0, 0x10, 0, 0x41, 0xe4, 0x00, 0x6a])])),
        ]);
        // Module A: imports sharedTbl, exports call0(x) = call_indirect(type 0, tbl 0, x, 0)
        const modABytes = mod([
          sec(1, vec([ftype([I32], [I32])])),
          sec(2, vec([[...str("e"), ...str("t"), 0x01, 0x70, 0x00, 1]])),
          sec(3, vec([[0]])),
          sec(7, vec([[...str("call0"), 0x00, 0]])),
          sec(10, vec([body([], [0x20, 0, 0x41, 0, 0x11, 0, 0])])),
        ]);
        const modA = new WebAssembly.Module(modABytes);
        const modB = new WebAssembly.Module(modBBytes);
        let clearDuringCall = false;
        (() => {
          new WebAssembly.Instance(modB, {
            e: {
              t: sharedTbl,
              h: (x) => {
                if (clearDuringCall) sharedTbl.set(0, null);
                churnGc();
                return x * 2;
              },
            },
          });
        })();
        // Force multiple GC cycles while only sharedTbl retains Module B's instance
        for (let r = 0; r < 6; r++) churnGc();
        const instA = new WebAssembly.Instance(modA, { e: { t: sharedTbl } });
        check("tbl_gc_keep", instA.exports.call0(21) === 142);
        // Even clearing the table entry + triggering GC inside Module B's active host call must not UAF Module B mid-call
        clearDuringCall = true;
        check("tbl_gc_midcall", instA.exports.call0(7) === 114);
        check("tbl_gc_cleared", catches(() => instA.exports.call0(1), WebAssembly.RuntimeError));
      }

      {
        // Instances of one module: the same code, but each with its own memory, global and table
        const add = i => body([], [0x20, 0, 0x41, i, 0x6a, 0x23, 0, 0x6a, 0x24, 0, 0x41, 0, 0x23, 0, 0x36, 2, 0, 0x23, 0]);
        const m = new WebAssembly.Module(mod([sec(1, vec([ftype([I32], [I32]), ftype([I32, I32], [I32])])), sec(3, vec([[0], [0], [1]])),
          sec(4, vec([[0x70, 0, 2]])), sec(5, vec([[0, 1]])), sec(6, vec([[I32, 1, 0x41, 0, 0x0b]])),
          sec(7, vec([[...str("f"), 0, 0], [...str("g"), 0, 1], [...str("t"), 0, 2], [...str("m"), 2, 0], [...str("T"), 1, 0]])),
          sec(9, vec([[0, 0x41, 0, 0x0b, ...vec([[0], [1]])]])),
          sec(10, vec([add(1), add(2), body([], [0x20, 0, 0x20, 1, 0x11, 0, 0])]))]));
        const a = new WebAssembly.Instance(m).exports, first = a.t(5, 1), b = new WebAssembly.Instance(m).exports;
        const got = [first, b.f(10), b.t(1, 1), a.g(1), b.g(1), new Int32Array(a.m.buffer)[0], new Int32Array(b.m.buffer)[0], a.T.get(0) === b.T.get(0), a.T.get(1)(0), b.T.get(1)(0)].join();
        check("instances of a module: " + got, got === "7,11,14,10,17,10,17,false,12,19");
      }
      globalThis.wasmJsTestRes = fails.length === 0 ? "OK" : "FAIL:" + fails.join(",");
    })().catch((e) => {
      globalThis.wasmJsTestRes = "ERR:" + (e && e.stack ? e.stack : String(e));
    });
  )JS";

  bool ok = true;
  for (int mode = 0; mode < 2; mode++) {
    JSRuntime rt;
    rt.verifyIr = verifyIr;
    rt.jitEnabled = (mode == 1);
    rt.evalSource(kWasmJsTestSrc, false);
    rt.runEventLoop();
    std::string got = rt.toString(*rt.globalSlotAddr(rt.internGlobal("wasmJsTestRes")));
    if (got != "OK") {
      fprintf(stderr, "FAIL WebAssembly JS API tests (mode=%d): %s\n", mode, got.c_str());
      ok = false;
    }
  }
  ok &= runWasmHostHookTests(verifyIr);
  ok &= runWasmFirstCallTests(verifyIr);
  printf("WebAssembly JS API (validate/Module/Instance/Memory/SAB/Mem64/Table/Global/Tag/Exception/streaming): %s\n",
         ok ? "OK" : "FAIL");
  return ok ? 0 : 1;
}
#endif
