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

inline JSClosure* wasmNewFunc(JSRuntime* rt, JSNativeFn fn, u32 numUpvals) {
  JSClosure* cl = rt->newClosure(nullptr, fn, numUpvals);
  cl->realm = rt->curRealm;
  return cl;
}

inline void destroyWasmState(JSWasmState* st) {
  if (st && st->asyncQueue) {
    std::lock_guard<std::mutex> lk(st->asyncQueue->mu);
    st->asyncQueue->alive = false;
    st->asyncQueue->completed.clear();
    st->asyncQueue->hasReady.store(false, std::memory_order_release);
  }
  delete st;
}

inline u32 wasmGetCallDepth(const JSWasmState* st) {
  return st ? st->wasmCallDepth : 0;
}

inline void wasmSetCallDepth(JSWasmState* st, u32 d) {
  if (st)
    st->wasmCallDepth = d;
}

inline void wasmMarkHostRef(JSRuntime* rt, uint64_t ref) {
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
inline bool wasmIsValueRef(rivr_wasm::ValType t) {
  return rivr_wasm::topOf(t) == rivr_wasm::ValType::ExternRef || rivr_wasm::topOf(t) == rivr_wasm::ValType::AnyRef;
}

inline void wasmMarkInstance(JSRuntime* rt, const void* ownerCtx) {
  const auto* ctx = static_cast<const rivr_wasm::WasmCtx*>(ownerCtx);
  if (!ctx || !ctx->inst || !rt->wasmState)
    return;
  const auto& im = rt->wasmState->instMap;
  if (auto it = im.find(ctx->inst); it != im.end() && it->second)
    rt->markObj(it->second);
}

// What a reference keeps: a value of JavaScript or the instance of a function
inline void wasmMarkRef(JSRuntime* rt, const rivr_wasm::Val& v) {
  if (wasmIsValueRef(v.type) && rt->wasmState)
    rt->wasmState->heap->markWord(v.u.raw);
  else if (rivr_wasm::isFuncRef(v.type) && v.u.raw != rivr_wasm::REF_NULL)
    wasmMarkInstance(rt, rivr_wasm::funcCell(v.u.raw)->ownerCtx);
}

inline void wasmMarkException(JSRuntime* rt, const rivr_wasm::WasmException& ex) {
  for (const rivr_wasm::Val& v : ex.payload)
    wasmMarkRef(rt, v);
  wasmMarkHostRef(rt, ex.host);
}

inline void wasmMarkTable(JSRuntime* rt, const rivr_wasm::Table* tbl) {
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

void markWasmRoots(JSRuntime* rt, bool minor);

void sweepWasmExternRefs(JSRuntime* rt);

void markWasmNativeObj(JSRuntime* rt, JSObject* o);

void destroyWasmNativeObj(JSObject& o);

// --- Error Helpers ---

JSVal makeWasmErrorObj(JSRuntime* rt, JSVal th, JSObject* proto, const char* nm, const JSVal* a, u32 n);

inline JSVal newWasmError(JSRuntime* rt, JSObject* proto, const char* nm, std::string_view msg) {
  JSVal msgVal = fromPtr(TAG_STR, rt->newString(msg));
  GcFrame gf{rt->gcTop, &msgVal, 1};
  rt->gcTop = &gf;
  JSVal err = makeWasmErrorObj(rt, JS_UNDEF, proto, nm, &msgVal, 1);
  rt->gcTop = gf.prev;
  return err;
}

[[noreturn, gnu::noinline, gnu::cold]] void wasmThrowCompileError(JSRuntime* rt, std::string_view msg);
[[noreturn, gnu::noinline, gnu::cold]] void wasmThrowLinkError(JSRuntime* rt, std::string_view msg);
[[noreturn, gnu::noinline, gnu::cold]] void wasmThrowRuntimeError(JSRuntime* rt, std::string_view msg);

inline JSVal natWasmCompileErrCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return makeWasmErrorObj(rt, th, rt->wasmCompileErrProto, "CompileError", a, n);
}
inline JSVal natWasmLinkErrCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return makeWasmErrorObj(rt, th, rt->wasmLinkErrProto, "LinkError", a, n);
}
inline JSVal natWasmRuntimeErrCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return makeWasmErrorObj(rt, th, rt->wasmRuntimeErrProto, "RuntimeError", a, n);
}

// --- Conversion & BufferSource Helpers ---

bool wasmExtractBufferSource(JSVal v, const uint8_t*& outPtr, size_t& outLen);

inline uint32_t wasmToEnforceUint32(JSRuntime* rt, JSVal v, const char* what) {
  double d = rt->toNumberVal(v);
  if (!std::isfinite(d))
    rt->throwTypeError(std::string(what) + " must be a finite integer");
  double t = std::trunc(d);
  if (t < 0.0 || t > 4294967295.0)
    rt->throwTypeError(std::string(what) + " out of uint32 range");
  return (uint32_t)t;
}

// An address, a size or a count of a memory or table: a number for 32 bits, a BigInt for 64
uint64_t wasmToAddress(JSRuntime* rt, JSVal v, bool is64, const char* what);
inline JSVal wasmFromAddress(JSRuntime* rt, uint64_t v, bool is64) {
  return is64 ? rt->newBigInt(VmBigInt::fromU64(v)) : fromNum((double)v);
}

int64_t wasmToBigInt64(JSRuntime* rt, JSVal v);

uint64_t wasmJsToExternRef(JSRuntime* rt, JSVal v);

// Collects if there are many handles, as these do not count as memory. For callers whose values are rooted
inline void wasmLimitHandles(JSRuntime* rt) {
  const JSWasmState* st = rt->wasmState;
  if (__builtin_expect(st->externRefFreeList.empty() && st->externRefs.size() >= st->handleLimit, 0))
    rt->collectGC(true);
}

JSVal wasmValueRefToJs(JSRuntime* rt, uint64_t ref);

#include "examples/vm/js_wasm_str.h"

JSVal natWasmExportedFunc(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal wasmGetOrCreateFuncWrapper(JSRuntime* rt, JSObject* instObj, uint32_t funcIdx);

inline JSWasmFunc* asWasmFuncVal(JSVal v) {
  if (!isTag(v, TAG_FUNC))
    return nullptr;
  JSClosure* cl = asPtr<JSClosure>(v);
  if (cl->native != natWasmExportedFunc || cl->nupvals < 1 || !cl->upvals[0])
    return nullptr;
  return asNativeVal<JSWasmFunc, NK_WASM_FUNC>(cl->upvals[0]->val);
}

inline JSVal wasmFuncRefToJs(JSRuntime* rt, uint64_t ref) {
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

bool wasmIsValueOf(JSRuntime* rt, JSVal v, rivr_wasm::ValType t);

rivr_wasm::Val wasmJsToVal(JSRuntime* rt, JSVal v, rivr_wasm::ValType t);

inline rivr_wasm::TableEntry wasmJsToTableEntry(JSRuntime* rt, JSVal v, rivr_wasm::ValType elemType) {
  return rivr_wasm::tableEntry(elemType, wasmJsToVal(rt, v, elemType).u.raw);
}

JSVal wasmValToJs(JSRuntime* rt, const rivr_wasm::Val& v);

bool wasmParseValType(std::string_view s, rivr_wasm::ValType& out);

inline const char* wasmKindStr(uint8_t kind) {
  switch (kind) {
  case 0: return "function";
  case 1: return "table";
  case 2: return "memory";
  case 3: return "global";
  case 4: return "tag";
  default: return "unknown";
  }
}

inline bool wasmFuncTypeHasV128(const rivr_wasm::FuncType& ft) {
  for (auto t : ft.params)
    if (t == rivr_wasm::ValType::V128)
      return true;
  for (auto t : ft.results)
    if (t == rivr_wasm::ValType::V128)
      return true;
  return false;
}

// --- Memory Wrapper ---

inline constexpr uint64_t WASM_JS_MAX_PAGES = UINT32_MAX / rivr_wasm::Memory::PAGE_SIZE;

JSObject* wasmNewMemoryBuffer(JSRuntime* rt, JSWasmMemory* wm, bool follows);
// WebAssembly JS API, refresh the memory buffer: shared memory that has grown has a new buffer, the old one stays as it is
inline JSObject* wasmEnsureMemoryBuffer(JSRuntime* rt, JSWasmMemory* wm) {
  JSObject* now = wm->state->bufferObj;
  const auto* ab = now ? asNative<JSArrayBuffer, NK_ARRAYBUFFER>(now) : nullptr;
  if (ab && (ab->resizable || ab->byteLen == wm->mem->byteSize()))
    return now;
  return wasmNewMemoryBuffer(rt, wm, false);
}

JSObject* wasmWrapMemory(JSRuntime* rt, std::shared_ptr<rivr_wasm::Memory> mem);

JSVal natWasmMemoryCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

inline JSVal natWasmMemoryBuffer(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  auto* wm = asNativeVal<JSWasmMemory, NK_WASM_MEMORY>(th);
  if (!wm)
    rt->throwTypeError("WebAssembly.Memory.prototype.buffer requires a WebAssembly.Memory");
  JSObject* buf = wasmEnsureMemoryBuffer(rt, wm);
  ObjSlabPool::writeBarrier(asPtr<JSObject>(th));
  return fromPtr(TAG_OBJ, buf);
}

// toFixedLengthBuffer() and toResizableBuffer()
template <bool Follows>
JSVal natWasmMemoryTo(JSRuntime* rt, JSVal th, const JSVal*, u32) {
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

JSVal natWasmMemoryGrow(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

// --- Table Wrapper ---

inline JSObject* wasmWrapTable(JSRuntime* rt, std::shared_ptr<rivr_wasm::Table> tbl) {
  JSObject* o = rt->newObject(0, rt->wasmTableProto);
  attachNative<JSWasmTable, NK_WASM_TABLE>(o, JSWasmTable{std::move(tbl)});
  return o;
}

JSVal natWasmTableCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

inline JSVal natWasmTableLength(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  auto* wt = asNativeVal<JSWasmTable, NK_WASM_TABLE>(th);
  if (!wt)
    rt->throwTypeError("WebAssembly.Table.prototype.length requires a WebAssembly.Table");
  return wasmFromAddress(rt, wt->table->size(), wt->table->is64());
}

inline JSVal natWasmTableGet(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* wt = asNativeVal<JSWasmTable, NK_WASM_TABLE>(th);
  if (!wt)
    rt->throwTypeError("WebAssembly.Table.prototype.get requires a WebAssembly.Table");
  if (n < 1)
    rt->throwTypeError("WebAssembly.Table.get(): index argument is required");
  const uint64_t idx = wasmToAddress(rt, a[0], wt->table->is64(), "index");
  rivr_wasm::TableEntry ent;
  if (idx >= wt->table->size() || !wt->table->get((uint32_t)idx, ent))
    rt->throwRangeError("WebAssembly.Table.get(): index out of range");
  return wasmValToJs(rt, rivr_wasm::Val::fromRawSlot(wt->table->elemType(), ent.rawRef));
}

JSVal natWasmTableSet(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

JSVal natWasmTableGrow(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

// --- Global Wrapper ---

inline JSObject* wasmWrapGlobal(JSRuntime* rt, std::shared_ptr<rivr_wasm::Global> glob) {
  JSObject* o = rt->newObject(0, rt->wasmGlobalProto);
  attachNative<JSWasmGlobal, NK_WASM_GLOBAL>(o, JSWasmGlobal{std::move(glob)});
  return o;
}

JSVal natWasmGlobalCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

inline JSVal natWasmGlobalGetValue(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  auto* wg = asNativeVal<JSWasmGlobal, NK_WASM_GLOBAL>(th);
  if (!wg)
    rt->throwTypeError("WebAssembly.Global.prototype.value requires a WebAssembly.Global");
  return wasmValToJs(rt, wg->global->getVal());
}

inline JSVal natWasmGlobalSetValue(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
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

inline JSObject* wasmWrapTag(JSRuntime* rt, std::shared_ptr<rivr_wasm::Tag> tag) {
  JSObject* o = rt->newObject(0, rt->wasmTagProto);
  attachNative<JSWasmTag, NK_WASM_TAG>(o, JSWasmTag{std::move(tag)});
  return o;
}

JSVal natWasmTagCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

inline JSObject* wasmWrapException(JSRuntime* rt, std::shared_ptr<rivr_wasm::WasmException> ex) {
  const bool isEnabled = std::exchange(rt->gcEnabled, false);  // only the new object will keep what it refers to
  JSObject* o = rt->newObject(0, rt->wasmExceptionProto);
  rt->gcEnabled = isEnabled;
  ex->host = wasmJsToExternRef(rt, fromPtr(TAG_OBJ, o));
  attachNative<JSWasmException, NK_WASM_EXCEPTION>(o, JSWasmException{std::move(ex)});
  return o;
}

// What JavaScript sees of an exception that no code took
inline JSVal wasmExceptionToJs(JSRuntime* rt, std::shared_ptr<rivr_wasm::WasmException> ex) {
  if (ex->tag == rt->wasmState->jsTag && !ex->payload.empty())
    return wasmValToJs(rt, ex->payload[0]);
  if (ex->host != rivr_wasm::REF_NULL)
    return wasmValueRefToJs(rt, ex->host);
  return fromPtr(TAG_OBJ, wasmWrapException(rt, std::move(ex)));
}

void wasmHostThrew(JSRuntime* rt, rivr_wasm::Instance* inst);

JSVal natWasmExceptionCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

inline JSVal natWasmExceptionIs(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* we = asNativeVal<JSWasmException, NK_WASM_EXCEPTION>(th);
  if (!we || !we->ex)
    rt->throwTypeError("WebAssembly.Exception.prototype.is requires a WebAssembly.Exception");
  auto* wt = n > 0 ? asNativeVal<JSWasmTag, NK_WASM_TAG>(a[0]) : nullptr;
  if (!wt || !wt->tag)
    rt->throwTypeError("WebAssembly.Exception.prototype.is(): argument must be a WebAssembly.Tag");
  return (we->ex->tag.get() == wt->tag.get()) ? JS_TRUE : JS_FALSE;
}

JSVal natWasmExceptionGetArg(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

// --- Module ---

inline void wasmCheckAllowed(JSRuntime* rt) {
  if (rt->hostAllowsWasm && !rt->hostAllowsWasm(rt))
    wasmThrowCompileError(rt, "WebAssembly code generation disallowed for this context");
}

// Runs without the engine, on any thread
const char* wasmOverLimit(const rivr_wasm::Module& mod, size_t bytes);

inline bool wasmParse(const uint8_t* ptr, size_t len, const WasmCompileOptions& options, rivr_wasm::Module& mod,
                      std::string& err) {
  if (!rivr_wasm::parseModule(ptr, len, mod, &err) || !rivr_wasm::validateModule(mod, &err))
    return false;
  if (const char* why = wasmOverLimit(mod, len))
    return err = why, false;
  return wasm_str::resolve(mod, options, err);
}

WasmCompileOptions wasmToOptions(JSRuntime* rt, JSVal v);

inline JSObject* wasmCompileModuleBytes(JSRuntime* rt, const uint8_t* ptr, size_t len, const WasmCompileOptions& options) {
  wasmCheckAllowed(rt);
  auto mod = std::make_shared<rivr_wasm::Module>();
  std::string err;
  if (!wasmParse(ptr, len, options, *mod, err))
    wasmThrowCompileError(rt, err.empty() ? "Invalid WebAssembly module" : err);
  JSObject* o = rt->newObject(0, rt->wasmModuleProto);
  attachNative<JSWasmModule, NK_WASM_MODULE>(o, JSWasmModule{std::move(mod)});
  return o;
}

inline JSVal natWasmValidate(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

inline JSVal natWasmModuleCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal natWasmModuleExports(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

JSVal natWasmModuleImports(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

JSVal natWasmModuleCustomSections(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

// --- Exported Function Wrapper ---

[[noreturn, gnu::noinline, gnu::cold]] void wasmThrowTrap(JSRuntime* rt, const std::string& err);

[[noreturn, gnu::noinline, gnu::cold]] void wasmThrowCallFailure(JSRuntime* rt, rivr_wasm::Instance* inst,
                                                                        const std::string& err);

[[noreturn, gnu::noinline, gnu::cold]] void wasmLeaveByTrap(void* host, rivr_wasm::Instance* inst, int32_t trap);

inline constexpr size_t kPlainParams = 8;
void wasmMakeCall(JSRuntime* rt, JSWasmFunc* wf);

bool wasmCallPlain(JSRuntime* rt, JSClosure* cl, const JSVal* a, u32 n, JSVal& out);

JSVal natWasmExportedFunc(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

inline JSVal wasmI32ToJsNum(int32_t v) {
  double d = (double)v;
  JSVal out;
  std::memcpy(&out, &d, 8);
  return out;
}

inline int32_t wasmJsRetToI32(JSRuntime* rt, JSVal ret) {
  if (__builtin_expect(isNum(ret), 1)) {
    double d = asNum(ret);
    int32_t r = (int32_t)d;
    if (__builtin_expect((double)r == d, 1))
      return r;
    return vmToInt32(d);
  }
  return vmToInt32(rt->toNumberVal(ret));
}

[[gnu::noinline, gnu::cold]] int32_t wasmFastHostI32Exn(rivr_wasm::WasmCtx* ctx, JSWasmFastHostCtx* fh,
                                                               const JSVal* ca, u32 n);

[[gnu::noinline, gnu::cold]] double wasmFastHostF64Exn(rivr_wasm::WasmCtx* ctx, JSWasmFastHostCtx* fh,
                                                              const JSVal* ca, u32 n);

[[gnu::noinline, gnu::cold]] int32_t wasmF64ToI32Slow(double d);
[[gnu::noinline, gnu::cold]] int32_t wasmJsRetToI32Slow(JSRuntime* rt, JSVal ret);
[[gnu::noinline, gnu::cold]] double wasmJsRetToF64Slow(JSRuntime* rt, JSVal ret);
void* jsCompileWasmPureHost(JSRuntime* rt, JSProto* p, uint8_t fastKind);
void* jsGetWasmDirectThunk(JSRuntime* rt, uint8_t fastKind);

inline bool wasmCallsDirectly(const JSWasmFastHostCtx* fh, u32 numArgs) {
  const JSProto* p = fh->cl ? fh->cl->proto : nullptr;
  return p && p->jitFastFixed && p->nparams == numArgs && !p->isCtor && !p->isGen && !p->isAsync &&
         !fh->rt->isOtherScope(fh->cl, fh->rt->curScope);
}

int32_t wasmFastHostI32_1(rivr_wasm::WasmCtx* ctx, void* ud, int32_t a0);

int32_t wasmFastHostI32_2(rivr_wasm::WasmCtx* ctx, void* ud, int32_t a0, int32_t a1);

double wasmFastHostF64_1(rivr_wasm::WasmCtx* ctx, void* ud, double a0);

double wasmFastHostF64_2(rivr_wasm::WasmCtx* ctx, void* ud, double a0, double a1);

JSVal wasmGetOrCreateFuncWrapper(JSRuntime* rt, JSObject* instObj, uint32_t funcIdx);

// --- Instance ---

JSObject* wasmInstantiateModule(JSRuntime* rt, JSObject* modObj, JSVal importObj);

inline JSVal natWasmInstanceCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 1 || !asNativeVal<JSWasmModule, NK_WASM_MODULE>(a[0]))
    rt->throwTypeError("WebAssembly.Instance(): first argument must be a WebAssembly.Module");
  JSVal imp = n >= 2 ? a[1] : JS_UNDEF;
  return fromPtr(TAG_OBJ, wasmInstantiateModule(rt, asPtr<JSObject>(a[0]), imp));
}

inline JSVal natWasmInstanceExports(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  auto* wi = asNativeVal<JSWasmInstance, NK_WASM_INSTANCE>(th);
  if (!wi)
    rt->throwTypeError("WebAssembly.Instance.prototype.exports requires a WebAssembly.Instance");
  return fromPtr(TAG_OBJ, wi->exportsObj);
}

// --- Async Promise APIs (compile, instantiate, compileStreaming, instantiateStreaming) ---

inline JSObject* wasmWrapParsedModule(JSRuntime* rt, std::shared_ptr<rivr_wasm::Module> mod) {
  JSObject* o = rt->newObject(0, rt->wasmModuleProto);
  attachNative<JSWasmModule, NK_WASM_MODULE>(o, JSWasmModule{std::move(mod)});
  return o;
}

JSVal wasmInstantiateParsedModuleResult(JSRuntime* rt, JSObject* modObj, JSVal importObj);

void drainWasmAsyncJobs(JSRuntime* rt);

inline bool wasmHasReadyAsync(const JSRuntime* rt) {
  const JSWasmState* st = rt ? rt->wasmState : nullptr;
  return st && st->asyncQueue && st->asyncQueue->hasReady.load(std::memory_order_acquire);
}

inline bool wasmHasPendingAsync(const JSRuntime* rt) {
  const JSWasmState* st = rt ? rt->wasmState : nullptr;
  return st && st->asyncQueue &&
         (st->asyncQueue->pendingCount.load(std::memory_order_acquire) > 0 ||
          st->asyncQueue->hasReady.load(std::memory_order_acquire));
}

bool wasmTryScheduleAsyncCompile(JSRuntime* rt, JSObject* outP, const uint8_t* ptr, size_t len,
                                        const WasmCompileOptions& options, bool isInstantiate, JSVal importObj);

JSVal natWasmCompile(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

JSVal wasmInstantiateIntoResult(JSRuntime* rt, JSVal firstArg, JSVal importObj,
                                       const WasmCompileOptions& options);

JSVal natWasmInstantiate(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

bool wasmIsThenable(JSRuntime* rt, JSVal v, JSVal& outThen);

void wasmFinishStreamingBytes(JSRuntime* rt, JSObject* outP, JSVal bytesVal, bool isInstantiate, JSVal importObj,
                                     JSVal optionsObj);

inline JSVal natWasmStreamReject(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSClosure* cl = rt->curNativeCl;
  rt->rejectPromise(asPtr<JSObject>(cl->upvals[0]->val), n > 0 ? a[0] : JS_UNDEF);
  return JS_UNDEF;
}

inline JSVal natWasmStreamOnBytes(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSClosure* cl = rt->curNativeCl;
  JSObject* outP = asPtr<JSObject>(cl->upvals[0]->val);
  bool isInst = (cl->upvals[1]->val == JS_TRUE);
  JSVal impObj = cl->upvals[2]->val;
  wasmFinishStreamingBytes(rt, outP, n > 0 ? a[0] : JS_UNDEF, isInst, impObj, cl->upvals[3]->val);
  return JS_UNDEF;
}

void wasmHandleStreamResponse(JSRuntime* rt, JSObject* outP, JSVal respVal, bool isInstantiate, JSVal importObj,
                                     JSVal optionsObj);

inline JSVal natWasmStreamOnResponse(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSClosure* cl = rt->curNativeCl;
  JSObject* outP = asPtr<JSObject>(cl->upvals[0]->val);
  bool isInst = (cl->upvals[1]->val == JS_TRUE);
  JSVal impObj = cl->upvals[2]->val;
  wasmHandleStreamResponse(rt, outP, n > 0 ? a[0] : JS_UNDEF, isInst, impObj, cl->upvals[3]->val);
  return JS_UNDEF;
}

JSVal wasmStartStreaming(JSRuntime* rt, const JSVal* a, u32 n, bool isInstantiate);

inline JSVal natWasmCompileStreaming(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return wasmStartStreaming(rt, a, n, false);
}

inline JSVal natWasmInstantiateStreaming(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return wasmStartStreaming(rt, a, n, true);
}

// --- WebAssembly Global Initialization ---

void initWasmState(JSRuntime* rt);

void initWebAssemblyGlobal(JSRuntime* rt);

bool runWasmHostHookTests(bool verifyIr);

bool runWasmFirstCallTests(bool verifyIr);

#ifndef RIVR_JS_EMBED
int runWasmJsTests(bool verifyIr);
#endif
