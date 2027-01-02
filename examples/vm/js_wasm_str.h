// rivr - the strings of JavaScript for WebAssembly: the builtins "js-string" and imported string constants
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Compiled code calls these functions directly. They run no script and throw nothing of JavaScript: what they refuse is
// a trap. References that they were called with are on the stack, where a collection finds them, strings are rooted.
#pragma once

static JSVal hostStrSliceAscii(JSRuntime* rt, const char* p, uintptr_t n, JSVal of);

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

static JSVal valueOf(JSRuntime* rt, uint64_t ref) {
  return rivr_wasm::isHostRef(ref) ? wasmValueRefToJs(rt, ref) : JS_NULL;
}

static JSString* stringOf(WasmCtx* ctx, void* ud, uint64_t ref) {
  const JSVal v = valueOf(static_cast<JSRuntime*>(ud), ref);
  if (!isTag(v, TAG_STR))
    rivr_wasm_trap(ctx, rivr_wasm::TRAP_CAST);
  return asPtr<JSString>(v);
}

// May begin a collection, after which there are fewer handles
static uint64_t refOf(JSRuntime* rt, JSString* s) {
  JSVal v = fromPtr(TAG_STR, s);
  GcFrame gf{rt->gcTop, &v, 1};
  rt->gcTop = &gf;
  wasmLimitHandles(rt);
  const uint64_t ref = wasmJsToExternRef(rt, v);
  rt->gcTop = gf.prev;
  return ref;
}

static GcObject* charsOf(WasmCtx* ctx, uint64_t ref) {
  if (ref == REF_NULL)
    rivr_wasm_trap(ctx, rivr_wasm::TRAP_NULL_REF);
  return rivr_wasm::gcObject(ref);
}

static uint64_t cast(WasmCtx* ctx, void* ud, uint64_t ref) {
  stringOf(ctx, ud, ref);
  return ref;
}

static int32_t test(WasmCtx*, void* ud, uint64_t ref) { return isTag(valueOf(static_cast<JSRuntime*>(ud), ref), TAG_STR); }

static int32_t length(WasmCtx* ctx, void* ud, uint64_t ref) {
  return (int32_t)static_cast<JSRuntime*>(ud)->strU16Len(stringOf(ctx, ud, ref));
}

static int32_t charCodeAt(WasmCtx* ctx, void* ud, uint64_t ref, uint32_t at) {
  JSString* s = stringOf(ctx, ud, ref);
  const int32_t c = static_cast<JSRuntime*>(ud)->strU16CharCodeAt(s, at);
  if (c < 0)
    rivr_wasm_trap(ctx, rivr_wasm::TRAP_OOB_STRING);
  return c;
}

static int32_t codePointAt(WasmCtx* ctx, void* ud, uint64_t ref, uint32_t at) {
  const int32_t c = charCodeAt(ctx, ud, ref, at);
  if ((c & 0xFC00) != 0xD800)
    return c;
  const int32_t low = static_cast<JSRuntime*>(ud)->strU16CharCodeAt(stringOf(ctx, ud, ref), (int64_t)at + 1);
  return low >= 0 && (low & 0xFC00) == 0xDC00 ? 0x10000 + ((c & 0x3FF) << 10) + (low & 0x3FF) : c;
}

static uint64_t concat(WasmCtx* ctx, void* ud, uint64_t a, uint64_t b) {
  auto* rt = static_cast<JSRuntime*>(ud);
  JSString* sa = stringOf(ctx, ud, a);
  JSString* sb = stringOf(ctx, ud, b);
  if (!sa->len || !sb->len)
    return sa->len ? a : b;
  if ((size_t)sa->len + sb->len > kMaxStrLen)
    rivr_wasm_trap(ctx, rivr_wasm::TRAP_NO_MEMORY);
  return refOf(rt, rt->newStringRope(sa, sb, nullptr, fromPtr(TAG_STR, sa), fromPtr(TAG_STR, sb), JS_UNDEF));
}

static uint64_t substring(WasmCtx* ctx, void* ud, uint64_t ref, uint32_t start, uint32_t end) {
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

static int32_t equals(WasmCtx* ctx, void* ud, uint64_t a, uint64_t b) {
  JSString* sa = a == REF_NULL ? nullptr : stringOf(ctx, ud, a);
  JSString* sb = b == REF_NULL ? nullptr : stringOf(ctx, ud, b);
  return sa == sb || (sa && sb && sa->len == sb->len && strView(sa) == strView(sb));
}

static int32_t compare(WasmCtx* ctx, void* ud, uint64_t a, uint64_t b) {
  const int c = utf16Compare(strView(stringOf(ctx, ud, a)), strView(stringOf(ctx, ud, b)));
  return (c > 0) - (c < 0);
}

static uint64_t fromCharCodeArray(WasmCtx* ctx, void* ud, uint64_t array, uint32_t start, uint32_t end) {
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

static int32_t intoCharCodeArray(WasmCtx* ctx, void* ud, uint64_t ref, uint64_t array, uint32_t start) {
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

static uint64_t fromCodePoint(WasmCtx* ctx, void* ud, uint32_t c) {
  if (c > 0x10FFFFu)
    rivr_wasm_trap(ctx, rivr_wasm::TRAP_OOB_STRING);
  std::string text;
  utf8::append(text, c);
  return refOf(static_cast<JSRuntime*>(ud), static_cast<JSRuntime*>(ud)->newString(text));
}

static uint64_t fromCharCode(WasmCtx* ctx, void* ud, uint32_t c) { return fromCodePoint(ctx, ud, c & 0xFFFFu); }

struct Builtin {
  const char* name;
  void* fn;
  const char* type;  // of the result, then of the parameters: i32, externref, (Result ref extern), (Chars) array or null
};
static const Builtin kBuiltins[] = {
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
static constexpr uint16_t kStringConstant = UINT16_MAX;

static rivr_wasm::FuncType typeOf(const Builtin& b) {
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
static bool resolve(rivr_wasm::Module& mod, const WasmCompileOptions& options, std::string& err) {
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
static void provide(JSRuntime* rt, const rivr_wasm::Module& mod, rivr_wasm::HostImports& to) {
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

}  // namespace wasm_str
