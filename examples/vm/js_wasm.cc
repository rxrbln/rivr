// rivr - WebAssembly for JavaScript
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "examples/vm/jsjit.h"

#if defined(RIVR_JS_WASM)
void markWasmRoots(JSRuntime* rt, bool minor) {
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

void sweepWasmExternRefs(JSRuntime* rt) {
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

void markWasmNativeObj(JSRuntime* rt, JSObject* o) {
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

void destroyWasmNativeObj(JSObject& o) {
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

JSVal makeWasmErrorObj(JSRuntime* rt, JSVal th, JSObject* proto, const char* nm, const JSVal* a, u32 n) {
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

[[noreturn, gnu::noinline, gnu::cold]] void wasmThrowCompileError(JSRuntime* rt, std::string_view msg) {
  rt->throwVal(newWasmError(rt, rt->wasmCompileErrProto, "CompileError", msg));
}

[[noreturn, gnu::noinline, gnu::cold]] void wasmThrowLinkError(JSRuntime* rt, std::string_view msg) {
  rt->throwVal(newWasmError(rt, rt->wasmLinkErrProto, "LinkError", msg));
}

[[noreturn, gnu::noinline, gnu::cold]] void wasmThrowRuntimeError(JSRuntime* rt, std::string_view msg) {
  rt->throwVal(newWasmError(rt, rt->wasmRuntimeErrProto, "RuntimeError", msg));
}

// --- Conversion & BufferSource Helpers ---

bool wasmExtractBufferSource(JSVal v, const uint8_t*& outPtr, size_t& outLen) {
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

// ToBigInt of a value that is none
static VmBigInt wasmToBigInt(JSRuntime* rt, JSVal v) {
  if (isObjectLike(v))
    v = rt->toPrimitive(v, "number");
  if (isBigInt(v))
    return bigFromVal(v);
  if (v == JS_TRUE || v == JS_FALSE)
    return VmBigInt::fromU64(v == JS_TRUE);
  if (!isTag(v, TAG_STR))
    rt->throwTypeError("Cannot convert value to a BigInt");
  bool ok = false;
  if (VmBigInt bn = VmBigInt::fromStr(strView(asPtr<JSString>(v)), 0, &ok); ok)
    return bn;
  rt->throwSyntaxError("Cannot convert string to a BigInt");
}

int64_t wasmToBigInt64(JSRuntime* rt, JSVal v) { return isBigInt(v) ? bigFromVal(v).toI64() : wasmToBigInt(rt, v).toI64(); }

uint64_t wasmToAddress(JSRuntime* rt, JSVal v, bool is64, const char* what) {
  if (!is64)
    return wasmToEnforceUint32(rt, v, what);
  bool fits = false;
  uint64_t n = 0;
  {
    const VmBigInt bn = wasmToBigInt(rt, v);
    fits = !bn.neg && bn.d.size() <= 2;
    n = fits ? (uint64_t)bn.toI64() : 0;
  }
  if (!fits)
    rt->throwTypeError(std::string(what) + " out of uint64 range");
  return n;
}

// WebAssembly JavaScript Interface 9: what makes a module a CompileError although it is valid
const char* wasmOverLimit(const rivr_wasm::Module& mod, size_t bytes) {
  const size_t imports = mod.imports.size();
  if (bytes > 1u << 30)
    return "the module is too large";
  if (std::max({mod.types.size(), imports, mod.exports.size(), mod.numImportedFuncs + mod.funcs.size(),
                mod.numImportedGlobals + mod.globals.size(), (size_t)mod.totalTags()}) > 1000000)
    return "too many definitions";
  if (mod.datas.size() > 100000 || mod.totalTables() > 100000 || mod.totalMems() > 100)
    return "too many data segments, tables or memories";
  const auto isOver = [](const rivr_wasm::Limits& lim, uint64_t most) { return lim.min > most || (lim.hasMax && lim.max > most); };
  constexpr uint64_t kMaxPages64 = (1ull << 37) - 1;
  for (const auto& imp : mod.imports)
    if (imp.kind == 1 && imp.tableLimits.min > rivr_wasm::Table::MAX_SIZE)
      return "initial size of a table is over the limit";
    else if (imp.kind == 2 && isOver(imp.memLimits, kMaxPages64))
      return "a memory is over the limit";
  for (const auto& t : mod.tables)
    if (t.limits.min > rivr_wasm::Table::MAX_SIZE)
      return "initial size of a table is over the limit";
  for (const auto& m : mod.memories)
    if (isOver(m.limits, kMaxPages64))
      return "a memory is over the limit";
  for (const auto& seg : mod.elems)
    if (std::max(seg.funcIndices.size(), seg.elemExprs.size()) > 10000000)
      return "too many elements in a segment";
  for (const rivr_wasm::Rtt* t : mod.rtts) {
    if (t->supers.size() > 64)
      return "too many supertypes";
    if (std::max(t->func.params.size(), t->func.results.size()) > 1000)
      return "too many parameters or results";
    if (t->fields.size() > 10000)
      return "too many fields";
  }
  for (const auto& fb : mod.funcs)
    if (fb.size > 7654321 || fb.locals.size() + mod.types[fb.typeIdx].params.size() > 50000)
      return "a function is too large";
  return nullptr;
}

uint64_t wasmJsToExternRef(JSRuntime* rt, JSVal v) {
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

// Of the hierarchies of extern and any. Never begins a collection
JSVal wasmValueRefToJs(JSRuntime* rt, uint64_t ref) {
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

// Whether JavaScript can pass this value where a reference of the type is wanted
bool wasmIsValueOf(JSRuntime* rt, JSVal v, rivr_wasm::ValType t) {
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

rivr_wasm::Val wasmJsToVal(JSRuntime* rt, JSVal v, rivr_wasm::ValType t) {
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

JSVal wasmValToJs(JSRuntime* rt, const rivr_wasm::Val& v) {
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

bool wasmParseValType(std::string_view s, rivr_wasm::ValType& out) {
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

// --- Memory Wrapper ---

// A new buffer for a memory: of fixed length, or one that follows it
JSObject* wasmNewMemoryBuffer(JSRuntime* rt, JSWasmMemory* wm, bool follows) {
  if (wm->mem->byteSize() > UINT32_MAX)
    rt->throwRangeError("WebAssembly.Memory.buffer: memory exceeds ArrayBuffer limit");
  const bool shared = wm->mem->isShared();
  if (shared && !rt->sabProto)
    rt->initLazyGlobal("SharedArrayBuffer", rt->internGlobal("SharedArrayBuffer"));
  const WasmRealm in(rt, wm->state->realm);
  const u32 len = (u32)wm->mem->byteSize();
  const u32 max = follows ? (u32)std::min<uint64_t>(UINT32_MAX, wm->mem->growLimit() * rivr_wasm::Memory::PAGE_SIZE) : len;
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

JSObject* wasmWrapMemory(JSRuntime* rt, std::shared_ptr<rivr_wasm::Memory> mem) {
  mem->limitPages(WASM_JS_MAX_PAGES);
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

// The "address" of a descriptor, and its "initial" and "maximum" by it
struct WasmLimitsArg {
  bool is64 = false, hasMax = false;
  uint64_t initial = 0, maximum = UINT64_MAX;
};

static WasmLimitsArg wasmToLimits(JSRuntime* rt, JSVal desc) {
  WasmLimitsArg lim;
  if (const JSVal address = rt->getProp(desc, rt->internProp("address")); address != JS_UNDEF) {
    const std::string type = rt->toString(address);
    lim.is64 = type == "i64";
    if (!lim.is64 && type != "i32")
      rt->throwTypeError("WebAssembly: invalid address type: " + type);
  }
  const JSVal initial = rt->getProp(desc, rt->internProp("initial"));
  if (initial == JS_UNDEF)
    rt->throwTypeError("WebAssembly: descriptor.initial is required");
  lim.initial = wasmToAddress(rt, initial, lim.is64, "initial");
  if (const JSVal maximum = rt->getProp(desc, rt->internProp("maximum")); maximum != JS_UNDEF) {
    lim.hasMax = true;
    lim.maximum = wasmToAddress(rt, maximum, lim.is64, "maximum");
  }
  return lim;
}

JSVal natWasmMemoryCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 1 || !isObjectLike(a[0]))
    rt->throwTypeError("WebAssembly.Memory(): descriptor must be an object");
  const WasmLimitsArg lim = wasmToLimits(rt, a[0]);
  const bool shared = isTruthy(rt->getProp(a[0], rt->internProp("shared")));
  const uint64_t most = lim.is64 ? rivr_wasm::Memory::MAX_DECLARED_PAGES_64 : rivr_wasm::Memory::MAX_PAGES;
  if (lim.initial > most || (lim.hasMax && lim.maximum > most))
    rt->throwRangeError("WebAssembly.Memory(): more pages than can be addressed");
  if (lim.hasMax && lim.maximum < lim.initial)
    rt->throwRangeError("WebAssembly.Memory(): maximum must be >= initial");
  if (shared && !lim.hasMax)
    rt->throwTypeError("WebAssembly.Memory(): shared memory must specify maximum");
  auto mem = std::make_shared<rivr_wasm::Memory>();
  mem->limitPages(WASM_JS_MAX_PAGES);
  if (!mem->init(lim.initial, std::min(lim.maximum, most), lim.hasMax, shared, lim.is64))
    rt->throwRangeError("WebAssembly.Memory(): failed to allocate memory");
  return fromPtr(TAG_OBJ, wasmWrapMemory(rt, std::move(mem)));
}

JSVal natWasmMemoryGrow(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* wm = asNativeVal<JSWasmMemory, NK_WASM_MEMORY>(th);
  if (!wm)
    rt->throwTypeError("WebAssembly.Memory.prototype.grow requires a WebAssembly.Memory");
  if (n < 1)
    rt->throwTypeError("WebAssembly.Memory.grow(): delta argument is required");
  const bool is64 = wm->mem->is64();
  const int64_t oldPages = wm->mem->grow(wasmToAddress(rt, a[0], is64, "delta"));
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
  return wasmFromAddress(rt, (uint64_t)oldPages, is64);
}

// --- Table Wrapper ---

// The value of an argument, or the default of the type of the elements without it
static rivr_wasm::TableEntry wasmToEntry(JSRuntime* rt, const JSVal* a, u32 n, u32 at, rivr_wasm::ValType type) {
  const JSVal none = type == rivr_wasm::ValType::ExternRef ? JS_UNDEF : JS_NULL;
  return wasmJsToTableEntry(rt, n > at ? a[at] : none, type);
}

JSVal natWasmTableCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 1 || !isObjectLike(a[0]))
    rt->throwTypeError("WebAssembly.Table(): descriptor must be an object");
  const std::string elem = rt->toString(rt->getProp(a[0], rt->internProp("element")));
  rivr_wasm::ValType elemType;
  if (!wasmParseValType(elem, elemType) || !rivr_wasm::isRefType(elemType) || elem == "funcref" || elem == "exnref")
    rt->throwTypeError("WebAssembly.Table(): invalid element type: " + elem);
  const WasmLimitsArg lim = wasmToLimits(rt, a[0]);
  if (lim.hasMax && lim.maximum < lim.initial)
    rt->throwRangeError("WebAssembly.Table(): maximum must be >= initial");
  const rivr_wasm::TableEntry init = wasmToEntry(rt, a, n, 1, elemType);
  if (lim.initial > rivr_wasm::Table::MAX_SIZE)
    rt->throwRangeError("WebAssembly.Table(): initial size is over the limit");
  const uint32_t size = (uint32_t)lim.initial;
  auto tbl = std::make_shared<rivr_wasm::Table>(elemType, size, lim.maximum, lim.hasMax, lim.is64);
  tbl->fill(0, init, size);
  return fromPtr(TAG_OBJ, wasmWrapTable(rt, std::move(tbl)));
}

JSVal natWasmTableSet(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* wt = asNativeVal<JSWasmTable, NK_WASM_TABLE>(th);
  if (!wt)
    rt->throwTypeError("WebAssembly.Table.prototype.set requires a WebAssembly.Table");
  if (n < 1)
    rt->throwTypeError("WebAssembly.Table.set(): index argument is required");
  const uint64_t idx = wasmToAddress(rt, a[0], wt->table->is64(), "index");
  const rivr_wasm::TableEntry ent = wasmToEntry(rt, a, n, 1, wt->table->elemType());
  if (idx >= wt->table->size() || !wt->table->set((uint32_t)idx, ent))
    rt->throwRangeError("WebAssembly.Table.set(): index out of range");
  ObjSlabPool::writeBarrier(asPtr<JSObject>(th));
  return JS_UNDEF;
}

JSVal natWasmTableGrow(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* wt = asNativeVal<JSWasmTable, NK_WASM_TABLE>(th);
  if (!wt)
    rt->throwTypeError("WebAssembly.Table.prototype.grow requires a WebAssembly.Table");
  if (n < 1)
    rt->throwTypeError("WebAssembly.Table.grow(): delta argument is required");
  const bool is64 = wt->table->is64();
  const uint64_t delta = wasmToAddress(rt, a[0], is64, "delta");
  const rivr_wasm::TableEntry ent = wasmToEntry(rt, a, n, 1, wt->table->elemType());
  const int32_t oldLen = delta > rivr_wasm::Table::MAX_SIZE ? -1 : wt->table->grow((uint32_t)delta, ent);
  if (oldLen < 0)
    rt->throwRangeError("WebAssembly.Table.grow(): unable to grow table");
  ObjSlabPool::writeBarrier(asPtr<JSObject>(th));
  return wasmFromAddress(rt, (uint64_t)oldLen, is64);
}

// --- Global Wrapper ---

JSVal natWasmGlobalCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

// --- Tag & Exception Wrappers ---

JSVal natWasmTagCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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
  auto tag = std::make_shared<rivr_wasm::Tag>(rivr_wasm::plainFuncType(std::move(ft)));
  return fromPtr(TAG_OBJ, wasmWrapTag(rt, std::move(tag)));
}

// The error that a host function ended with goes to a handler of the code that called it, if there is one. The end of
// the time and traps of other code are no exceptions
void wasmHostThrew(JSRuntime* rt, rivr_wasm::Instance* inst) {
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

JSVal natWasmExceptionCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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
  items.push_back(JS_UNDEF);  // for the object
  GcFrame gf{rt->gcTop, items.data(), items.size()};
  rt->gcTop = &gf;
  auto ex = std::make_shared<rivr_wasm::WasmException>();
  ex->tag = std::move(tagPtr);
  ex->payload.resize(params.size());
  JSObject* exObj = wasmWrapException(rt, ex);
  items.back() = fromPtr(TAG_OBJ, exObj);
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

JSVal natWasmExceptionGetArg(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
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

WasmCompileOptions wasmToOptions(JSRuntime* rt, JSVal v) {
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

JSVal natWasmModuleExports(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal natWasmModuleImports(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal natWasmModuleCustomSections(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

[[noreturn, gnu::noinline, gnu::cold]] void wasmThrowTrap(JSRuntime* rt, const std::string& err) {
  JSWasmState* st = rt->wasmState;
  if (err == rivr_wasm::trapMessage(rivr_wasm::TRAP_STACK_OVERFLOW))  // the same as in JavaScript
    st->lastTrap = rt->newErrorObj("RangeError", "Maximum call stack size exceeded");
  else
    st->lastTrap = newWasmError(rt, rt->wasmRuntimeErrProto, "RuntimeError", err.empty() ? "WebAssembly trap" : err);
  rt->throwVal(st->lastTrap);
}

[[noreturn, gnu::noinline, gnu::cold]] void wasmThrowCallFailure(JSRuntime* rt, rivr_wasm::Instance* inst,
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

[[noreturn, gnu::noinline, gnu::cold]] void wasmLeaveByTrap(void* host, rivr_wasm::Instance* inst, int32_t trap) {
  auto* rt = static_cast<JSRuntime*>(host);
  rt->wasmState->wasmCallDepth--;
  OnFrame<std::string> err(rt);
  err.assign(rivr_wasm::trapMessage(trap));
  wasmThrowCallFailure(rt, inst, err);
}

// Calls a function that has its code, with numbers only. False if it must be called in the general way
bool wasmCallPlain(JSRuntime* rt, JSClosure* cl, const JSVal* a, u32 n, JSVal& out) {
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

JSVal natWasmExportedFunc(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

[[gnu::noinline, gnu::cold]] int32_t wasmFastHostI32Exn(rivr_wasm::WasmCtx* ctx, JSWasmFastHostCtx* fh,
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

[[gnu::noinline, gnu::cold]] double wasmFastHostF64Exn(rivr_wasm::WasmCtx* ctx, JSWasmFastHostCtx* fh,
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

[[gnu::noinline, gnu::cold]] int32_t wasmF64ToI32Slow(double d) { return vmToInt32(d); }

[[gnu::noinline, gnu::cold]] int32_t wasmJsRetToI32Slow(JSRuntime* rt, JSVal ret) { return wasmJsRetToI32(rt, ret); }

[[gnu::noinline, gnu::cold]] double wasmJsRetToF64Slow(JSRuntime* rt, JSVal ret) {
  return isNum(ret) ? asNum(ret) : rt->toNumberVal(ret);
}

int32_t wasmFastHostI32_1(rivr_wasm::WasmCtx* ctx, void* ud, int32_t a0) {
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

int32_t wasmFastHostI32_2(rivr_wasm::WasmCtx* ctx, void* ud, int32_t a0, int32_t a1) {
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

double wasmFastHostF64_1(rivr_wasm::WasmCtx* ctx, void* ud, double a0) {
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

double wasmFastHostF64_2(rivr_wasm::WasmCtx* ctx, void* ud, double a0, double a1) {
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

JSVal wasmGetOrCreateFuncWrapper(JSRuntime* rt, JSObject* instObj, uint32_t funcIdx) {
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
  cl->nativeName = rt->builtinAccNames.emplace(std::to_string(funcIdx)).first->c_str();  // by the standard
  JSVal fnVal = fromPtr(TAG_FUNC, cl);
  wi->funcWrappers[funcIdx] = fnVal;
  ObjSlabPool::writeBarrier(instObj);
  rt->gcTop = gf.prev;
  return fnVal;
}

// --- Instance ---

JSObject* wasmInstantiateModule(JSRuntime* rt, JSObject* modObj, JSVal importObj) {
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
      if (const char* why = wt->table->mismatch(imp.tableElemType, imp.tableLimits))
        wasmThrowLinkError(rt, "Import table '" + key + "': " + why);
      hostImports.tables[number] = wt->table;
      importedTableObjs.push_back(asPtr<JSObject>(val));
    } else if (imp.kind == 2) {
      auto* wmem = asNativeVal<JSWasmMemory, NK_WASM_MEMORY>(val);
      if (!wmem || !wmem->mem)
        wasmThrowLinkError(rt, "Import '" + key + "' is not a WebAssembly.Memory");
      if (const char* why = wmem->mem->mismatch(imp.memLimits))
        wasmThrowLinkError(rt, "Import memory '" + key + "': " + why);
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
      if (imp.typeIdx >= mod->types.size() || wt->tag->rtt != mod->rtts[imp.typeIdx])
        wasmThrowLinkError(rt, "Import tag '" + key + "' type mismatch");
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
    switch (inst->failure()) {
    case rivr_wasm::Instance::Failure::Link: wasmThrowLinkError(rt, err);
    case rivr_wasm::Instance::Failure::Memory: rt->throwRangeError("WebAssembly.Instance(): " + err);
    case rivr_wasm::Instance::Failure::Compile: wasmThrowCompileError(rt, err);
    case rivr_wasm::Instance::Failure::Trap: wasmThrowTrap(rt, err);
    }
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

// --- Async Promise APIs (compile, instantiate, compileStreaming, instantiateStreaming) ---

JSVal wasmInstantiateParsedModuleResult(JSRuntime* rt, JSObject* modObj, JSVal importObj) {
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

void drainWasmAsyncJobs(JSRuntime* rt) {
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

bool wasmTryScheduleAsyncCompile(JSRuntime* rt, JSObject* outP, const uint8_t* ptr, size_t len,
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

JSVal natWasmCompile(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal wasmInstantiateIntoResult(JSRuntime* rt, JSVal firstArg, JSVal importObj,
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

JSVal natWasmInstantiate(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

bool wasmIsThenable(JSRuntime* rt, JSVal v, JSVal& outThen) {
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

void wasmFinishStreamingBytes(JSRuntime* rt, JSObject* outP, JSVal bytesVal, bool isInstantiate, JSVal importObj,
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

void wasmHandleStreamResponse(JSRuntime* rt, JSObject* outP, JSVal respVal, bool isInstantiate, JSVal importObj,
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

JSVal wasmStartStreaming(JSRuntime* rt, const JSVal* a, u32 n, bool isInstantiate) {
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

// --- WebAssembly Global Initialization ---

// What the realms share
void initWasmState(JSRuntime* rt) {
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
  st->jsTag = std::make_shared<rivr_wasm::Tag>(rivr_wasm::plainFuncType(std::move(jsTagType)));
}

// The WebAssembly object of the running realm
void initWebAssemblyGlobal(JSRuntime* rt) {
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
bool runWasmHostHookTests(bool verifyIr) {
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
bool runWasmFirstCallTests(bool verifyIr) {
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

#endif

#if (defined(RIVR_JS_WASM)) && (!defined(RIVR_JS_EMBED))
int runWasmJsTests(bool verifyIr) {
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

      // 8b. Tables and memories with 64-bit addresses, and the limits of descriptors and modules; as Chrome has them
      const T = (o, ...v) => new WebAssembly.Table(o, ...v), M = (o) => new WebAssembly.Memory(o), big = { element: "anyfunc", address: "i64" };
      check("tbl64_len", T({ ...big, initial: 1n }).length === 1n && T({ ...big, initial: "2" }).length === 2n);
      check("tbl64_type", catches(() => T({ ...big, initial: 1 }), TypeError) && catches(() => T({ ...big, initial: -1n }), TypeError) &&
        catches(() => T({ ...big, initial: 1n << 64n }), TypeError) && catches(() => T({ element: "anyfunc", initial: 1n }), TypeError) &&
        catches(() => T({ element: "anyfunc", address: null, initial: 1 }), TypeError));
      check("tbl64_range", catches(() => T({ ...big, initial: 10000001n }), RangeError) && catches(() => T({ ...big, initial: 2n, maximum: 1n }), RangeError));
      check("tbl64_grow", T({ ...big, initial: 1n, maximum: (1n << 64n) - 1n }).grow(3n) === 1n);
      const x64 = T({ element: "externref", address: "i64", initial: 2n }, "x");
      check("tbl64_get", x64.get(1n) === "x" && catches(() => x64.get(1), TypeError) && catches(() => x64.get(2n), RangeError) && catches(() => x64.get(1n << 63n), RangeError));
      check("tbl64_set", x64.set(0n, 5) === undefined && x64.get(0n) === 5 && (x64.set(0n), x64.get(0n)) === undefined);
      check("tbl64_more", x64.grow(2n, "y") === 2n && x64.get(3n) === "y" && x64.grow(1n) === 4n && x64.get(4n) === undefined && catches(() => x64.grow(1n << 40n), RangeError));
      check("tbl_elem", T({ element: "anyref", initial: 1 }).get(0) === null && T({ element: "externref", initial: 1 }).get(0) === undefined &&
        ["funcref", "exnref", "i32"].every((element) => catches(() => T({ element, initial: 1 }), TypeError)));
      const asked = [], spy = (o) => new Proxy(o, { get(t, k) { asked.push(k); return t[k]; } });
      T(spy({ element: "anyfunc", initial: 1 })), M(spy({ initial: 1 }));
      check("limits_order", asked.join() === "element,address,initial,maximum,address,initial,maximum,shared");
      check("mem64_grow", M({ address: "i64", initial: 1n }).grow(1n) === 1n && catches(() => M({ address: "i64", initial: 1n }).grow(1), TypeError));
      check("mem64_range", catches(() => M({ address: "i64", initial: 1n, maximum: (1n << 48n) + 1n }), RangeError) && catches(() => M({ address: "i64", initial: 1n << 37n }), RangeError));
      check("mem_max", M({ initial: 0, maximum: 65536 }).grow(1) === 0 && catches(() => M({ initial: 0, maximum: 65537 }), RangeError) &&
        M({ initial: 0, maximum: 65536, shared: true }).grow(1) === 0);
      const ofTable = (...lim) => new Uint8Array([0, 0x61, 0x73, 0x6d, 1, 0, 0, 0, 4, lim.length + 2, 1, 0x70, ...lim]);
      check("mod_limits", new WebAssembly.Module(ofTable(0, 0x80, 0xad, 0xe2, 4)) && new WebAssembly.Module(ofTable(1, 0, 0x81, 0xad, 0xe2, 4)) &&
        catches(() => new WebAssembly.Module(ofTable(0, 0x81, 0xad, 0xe2, 4)), WebAssembly.CompileError) && !WebAssembly.validate(ofTable(0, 0x81, 0xad, 0xe2, 4)));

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

#if defined(RIVR_JS_WASM)
uint64_t wasm_str::substring(WasmCtx* ctx, void* ud, uint64_t ref, uint32_t start, uint32_t end) {
  auto* rt = static_cast<JSRuntime*>(ud);
  JSString* s = stringOf(ctx, ud, ref);
  const uint32_t len = rt->strU16Len(s);
  end = std::min(end, len);
  if (start >= end)
    return refOf(rt, rt->emptyStr);
  if (start == 0 && end == len)
    return ref;
  JSVal v = fromPtr(TAG_STR, s);
  GcFrame gf{rt->gcTop, &v, 1};
  rt->gcTop = &gf;
  const std::string_view text = strView(s);
  JSString* part = (s->flags & STR_ASCII) ? asPtr<JSString>(hostStrSliceAscii(rt, text.data() + start, end - start, fromPtr(TAG_STR, s)))
                                          : rt->newString(rt->strU16Slice(s, start, end));
  rt->gcTop = gf.prev;
  return refOf(rt, part);
}

uint64_t wasm_str::fromCharCodeArray(WasmCtx* ctx, void* ud, uint64_t array, uint32_t start, uint32_t end) {
  auto* rt = static_cast<JSRuntime*>(ud);
  GcObject* o = charsOf(ctx, array);
  if (start > end || end > o->length)
    rivr_wasm_trap(ctx, rivr_wasm::TRAP_OOB_ARRAY);
  const auto* units = reinterpret_cast<const uint16_t*>(o->data()) + start;
  const size_t n = end - start;
  std::string text;
  text.reserve(n);
  for (size_t i = 0; i < n; i++) {
    uint32_t c = units[i];
    if ((c & 0xFC00u) == 0xD800u && i + 1 < n && (units[i + 1] & 0xFC00u) == 0xDC00u)
      c = 0x10000u + ((c & 0x3FFu) << 10) + (units[++i] & 0x3FFu);
    utf8::append(text, c);
  }
  if (text.size() > kMaxStrLen)
    rivr_wasm_trap(ctx, rivr_wasm::TRAP_NO_MEMORY);
  return refOf(rt, rt->newString(text));
}

int32_t wasm_str::intoCharCodeArray(WasmCtx* ctx, void* ud, uint64_t ref, uint64_t array, uint32_t start) {
  auto* rt = static_cast<JSRuntime*>(ud);
  JSString* s = stringOf(ctx, ud, ref);
  GcObject* o = charsOf(ctx, array);
  const uint32_t n = rt->strU16Len(s);
  if ((uint64_t)start + n > o->length)
    rivr_wasm_trap(ctx, rivr_wasm::TRAP_OOB_ARRAY);
  auto* units = reinterpret_cast<uint16_t*>(o->data()) + start;
  const std::string_view text = strView(s);
  if (s->flags & STR_ASCII) {
    std::copy(text.begin(), text.end(), units);
  } else {
    int32_t c;
    for (VmUtf16Pos at; (c = utf16UnitAt(text, at, &at)) >= 0;)
      *units++ = (uint16_t)c;
  }
  return (int32_t)n;
}

rivr_wasm::FuncType wasm_str::typeOf(const Builtin& b) {
  static const ValType chars = [] {  // (ref null (array (mut i16)))
    std::vector<rivr_wasm::TypeDef> group(1);
    group[0].kind = rivr_wasm::Rtt::Array;
    group[0].fields.push_back({ValType::I16, true, 0});
    std::vector<const rivr_wasm::Rtt*> rtts;
    rivr_wasm::addTypeGroup(group, rtts);
    return rivr_wasm::refTo(rtts[0], true);
  }();
  auto typeOfLetter = [](char c) {
    return c == 'i' ? ValType::I32 : c == 'c' ? chars : c == 'r' ? rivr_wasm::asNonNull(ValType::ExternRef) : ValType::ExternRef;
  };
  rivr_wasm::FuncType t;
  t.results.push_back(typeOfLetter(b.type[0]));
  for (const char* p = b.type + 1; *p; p++)
    t.params.push_back(typeOfLetter(*p));
  return t;
}

// Marks the imports that the options of the compilation give, or says why they do not fit
bool wasm_str::resolve(rivr_wasm::Module& mod, const WasmCompileOptions& options, std::string& err) {
  if (!options.jsString && !options.hasStrings)
    return true;
  mod.directFuncs.assign(mod.numImportedFuncs, 0);
  uint32_t func = 0;
  for (rivr_wasm::Import& imp : mod.imports) {
    const uint32_t idx = func;
    func += imp.kind == 0;
    if (options.hasStrings && imp.module == options.strings) {
      if (imp.kind != 3 || imp.globalMut || !rivr_wasm::isSubtype(rivr_wasm::asNonNull(ValType::ExternRef), imp.globalType)) {
        err = "Import '" + imp.module + "." + imp.name + "' has to be an immutable global of type externref";
        return false;
      }
      imp.builtin = kStringConstant;
    } else if (options.jsString && imp.module == "wasm:js-string") {
      for (const Builtin& b : kBuiltins) {
        if (imp.name != b.name)
          continue;
        if (imp.kind != 0 || !(typeOf(b) == mod.rtts[imp.typeIdx]->func)) {
          err = "Import '" + imp.module + "." + imp.name + "' has not the type of this builtin";
          return false;
        }
        imp.builtin = (uint16_t)(&b - kBuiltins + 1);
        imp.isDirect = true;
        mod.directFuncs[idx] = 1;
      }
    }
  }
  return true;
}

// Gives the imports that resolve() marked. Strings are only kept once the instance has them
void wasm_str::provide(JSRuntime* rt, const rivr_wasm::Module& mod, rivr_wasm::HostImports& to) {
  const bool isEnabled = std::exchange(rt->gcEnabled, false);
  for (size_t i = 0; i < mod.imports.size(); i++) {
    const rivr_wasm::Import& imp = mod.imports[i];
    if (!imp.builtin)
      continue;
    const std::string key = to.key(mod, i);
    if (imp.builtin != kStringConstant) {
      to.fastFuncs[key] = rivr_wasm::FastHost{kBuiltins[imp.builtin - 1].fn, rt};
      continue;
    }
    const uint64_t ref = wasmJsToExternRef(rt, fromPtr(TAG_STR, rt->newString(imp.name)));
    to.globals[key] = std::make_shared<rivr_wasm::Global>(imp.globalType, false,
                                                          rivr_wasm::Val::fromRawSlot(imp.globalType, ref));
  }
  rt->gcEnabled = isEnabled;
}

#endif
