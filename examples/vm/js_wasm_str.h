// rivr - the strings of JavaScript for WebAssembly: the builtins "js-string" and imported string constants
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Compiled code calls these functions directly. They run no script and throw nothing of JavaScript: what they refuse is
// a trap. References that they were called with are on the stack, where a collection finds them, strings are rooted.
#pragma once

inline JSVal hostStrSliceAscii(JSRuntime* rt, const char* p, uintptr_t n, JSVal of);

// What a module is compiled with
struct WasmCompileOptions {
  bool jsString = false;
  bool hasStrings = false;
  std::string strings;  // the module whose imported globals are strings with their own names
};

namespace wasm_str {

using rivr_wasm::GcObject;
using rivr_wasm::REF_NULL;
using rivr_wasm::ValType;
using rivr_wasm::WasmCtx;
using rivr_wasm::rivr_wasm_trap;

inline JSVal valueOf(JSRuntime* rt, uint64_t ref) {
  return rivr_wasm::isHostRef(ref) ? wasmValueRefToJs(rt, ref) : JS_NULL;
}

inline JSString* stringOf(WasmCtx* ctx, void* ud, uint64_t ref) {
  const JSVal v = valueOf(static_cast<JSRuntime*>(ud), ref);
  if (!isTag(v, TAG_STR))
    rivr_wasm_trap(ctx, rivr_wasm::TRAP_CAST);
  return asPtr<JSString>(v);
}

// May begin a collection, after which there are fewer handles
inline uint64_t refOf(JSRuntime* rt, JSString* s) {
  JSVal v = fromPtr(TAG_STR, s);
  GcFrame gf{rt->gcTop, &v, 1};
  rt->gcTop = &gf;
  wasmLimitHandles(rt);
  const uint64_t ref = wasmJsToExternRef(rt, v);
  rt->gcTop = gf.prev;
  return ref;
}

inline GcObject* charsOf(WasmCtx* ctx, uint64_t ref) {
  if (ref == REF_NULL)
    rivr_wasm_trap(ctx, rivr_wasm::TRAP_NULL_REF);
  return rivr_wasm::gcObject(ref);
}

inline uint64_t cast(WasmCtx* ctx, void* ud, uint64_t ref) {
  stringOf(ctx, ud, ref);
  return ref;
}

inline int32_t test(WasmCtx*, void* ud, uint64_t ref) { return isTag(valueOf(static_cast<JSRuntime*>(ud), ref), TAG_STR); }

inline int32_t length(WasmCtx* ctx, void* ud, uint64_t ref) {
  return (int32_t)static_cast<JSRuntime*>(ud)->strU16Len(stringOf(ctx, ud, ref));
}

inline int32_t charCodeAt(WasmCtx* ctx, void* ud, uint64_t ref, uint32_t at) {
  JSString* s = stringOf(ctx, ud, ref);
  const int32_t c = static_cast<JSRuntime*>(ud)->strU16CharCodeAt(s, at);
  if (c < 0)
    rivr_wasm_trap(ctx, rivr_wasm::TRAP_OOB_STRING);
  return c;
}

inline int32_t codePointAt(WasmCtx* ctx, void* ud, uint64_t ref, uint32_t at) {
  const int32_t c = charCodeAt(ctx, ud, ref, at);
  if ((c & 0xFC00) != 0xD800)
    return c;
  const int32_t low = static_cast<JSRuntime*>(ud)->strU16CharCodeAt(stringOf(ctx, ud, ref), (int64_t)at + 1);
  return low >= 0 && (low & 0xFC00) == 0xDC00 ? 0x10000 + ((c & 0x3FF) << 10) + (low & 0x3FF) : c;
}

inline uint64_t concat(WasmCtx* ctx, void* ud, uint64_t a, uint64_t b) {
  auto* rt = static_cast<JSRuntime*>(ud);
  JSString* sa = stringOf(ctx, ud, a);
  JSString* sb = stringOf(ctx, ud, b);
  if (!sa->len || !sb->len)
    return sa->len ? a : b;
  if ((size_t)sa->len + sb->len > kMaxStrLen)
    rivr_wasm_trap(ctx, rivr_wasm::TRAP_NO_MEMORY);
  return refOf(rt, rt->newStringRope(sa, sb, nullptr, fromPtr(TAG_STR, sa), fromPtr(TAG_STR, sb), JS_UNDEF));
}

uint64_t substring(WasmCtx* ctx, void* ud, uint64_t ref, uint32_t start, uint32_t end);

inline int32_t equals(WasmCtx* ctx, void* ud, uint64_t a, uint64_t b) {
  JSString* sa = a == REF_NULL ? nullptr : stringOf(ctx, ud, a);
  JSString* sb = b == REF_NULL ? nullptr : stringOf(ctx, ud, b);
  return sa == sb || (sa && sb && sa->len == sb->len && strView(sa) == strView(sb));
}

inline int32_t compare(WasmCtx* ctx, void* ud, uint64_t a, uint64_t b) {
  const int c = utf16Compare(strView(stringOf(ctx, ud, a)), strView(stringOf(ctx, ud, b)));
  return (c > 0) - (c < 0);
}

uint64_t fromCharCodeArray(WasmCtx* ctx, void* ud, uint64_t array, uint32_t start, uint32_t end);

int32_t intoCharCodeArray(WasmCtx* ctx, void* ud, uint64_t ref, uint64_t array, uint32_t start);

inline uint64_t fromCodePoint(WasmCtx* ctx, void* ud, uint32_t c) {
  if (c > 0x10FFFFu)
    rivr_wasm_trap(ctx, rivr_wasm::TRAP_OOB_STRING);
  std::string text;
  utf8::append(text, c);
  return refOf(static_cast<JSRuntime*>(ud), static_cast<JSRuntime*>(ud)->newString(text));
}

inline uint64_t fromCharCode(WasmCtx* ctx, void* ud, uint32_t c) { return fromCodePoint(ctx, ud, c & 0xFFFFu); }

struct Builtin {
  const char* name;
  void* fn;
  const char* type;  // of the result, then of the parameters: i32, externref, (Result ref extern), (Chars) array or null
};
inline const Builtin kBuiltins[] = {
    {"cast", (void*)cast, "re"},
    {"test", (void*)test, "ie"},
    {"length", (void*)length, "ie"},
    {"charCodeAt", (void*)charCodeAt, "iei"},
    {"codePointAt", (void*)codePointAt, "iei"},
    {"concat", (void*)concat, "ree"},
    {"substring", (void*)substring, "reii"},
    {"equals", (void*)equals, "iee"},
    {"compare", (void*)compare, "iee"},
    {"fromCharCodeArray", (void*)fromCharCodeArray, "rcii"},
    {"intoCharCodeArray", (void*)intoCharCodeArray, "ieci"},
    {"fromCharCode", (void*)fromCharCode, "ri"},
    {"fromCodePoint", (void*)fromCodePoint, "ri"},
};
inline constexpr uint16_t kStringConstant = UINT16_MAX;

rivr_wasm::FuncType typeOf(const Builtin& b);

bool resolve(rivr_wasm::Module& mod, const WasmCompileOptions& options, std::string& err);

void provide(JSRuntime* rt, const rivr_wasm::Module& mod, rivr_wasm::HostImports& to);

}  // namespace wasm_str
