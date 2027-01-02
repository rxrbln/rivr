// rivr - ES6-subset JavaScript VM + RIR SSA JIT using librivr.a
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include "codegen/dwarf.h"
#include "codegen/jit.h"
#include "codegen/target.h"
#include "comp/abi.h"
#include "comp/compile.h"
#include "lib/intl/collation.h"
#include "lib/intl/date.h"
#include "lib/intl/duration.h"
#include "lib/intl/names.h"
#include "lib/intl/number.h"
#include "lib/intl/subtags.h"
#include "lib/intl/zone.h"
#ifdef RIVR_JS_WASM
#include "examples/vm/wasm/wasm_calls.h"
#endif
#include "examples/vm/js_regexp.h"
#include "examples/vm/vm_bigint.h"
#include "examples/vm/vm_cacheir.h"
#include "examples/vm/vm_crypto.h"
#include "examples/vm/vm_diskcache.h"
#include "examples/vm/vm_hash.h"
#include "examples/vm/vm_jit.h"
#include "examples/vm/vm_safepoint.h"
#include "examples/vm/vm_slab.h"
#include "examples/vm/vm_vrtl_jit.h"
#include "examples/vm/vm_timezone.h"
#include "examples/vm/vm_whatwg_url.h"
#include "examples/vm/vm_url.h"
#include "examples/vm/vm_watchpoint.h"
#include "examples/vm/vm_zlib.h"
#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cmath>
#include <csetjmp>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <fcntl.h>
#include <filesystem>
#ifdef __linux__
#include <malloc.h>
#endif
#include <map>
#include <memory>
#include <netdb.h>
#include <netinet/in.h>
#include <optional>
#include <poll.h>
#include <functional>
#include <pthread.h>
#include <pwd.h>
#include <random>
#include <signal.h>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/stat.h>
#ifdef __linux__
#include <sys/sysinfo.h>
#endif
#if defined(__APPLE__)
// the POSIX.1-2008 time stamps of struct stat by their macOS names
#define st_atim st_atimespec
#define st_mtim st_mtimespec
#define st_ctim st_ctimespec
#endif
#include <sys/utsname.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <thread>
#include <type_traits>
#include <unistd.h>
#if defined(__GNUC__) && !defined(__rivr__) && !defined(__APPLE__) && (!defined(__STDC_HOSTED__) || __STDC_HOSTED__ != 0)
#include <unwind.h>
#define JS_UNWIND 1
extern "C" void __register_frame(void*);
extern "C" void __deregister_frame(void*);
#endif
#include <unordered_map>
#include <unordered_set>
#include <vector>

extern char** environ;

// --- NaN-boxed 64-bit JSVal, GC Slab Allocator & Hidden Classes (Shapes) ---

using JSVal = uint64_t;
inline constexpr JSVal TAG_MASK = 0xffff000000000000ULL, PTR_MASK = 0x0000ffffffffffffULL;
inline constexpr JSVal TAG_PRIM = 0xfff9000000000000ULL, TAG_OBJ = 0xfffa000000000000ULL;
inline constexpr JSVal TAG_ARR = 0xfffb000000000000ULL, TAG_TYPED = 0xfffc000000000000ULL;
inline constexpr JSVal TAG_STR = 0xfffd000000000000ULL, TAG_FUNC = 0xfffe000000000000ULL;
inline constexpr JSVal TAG_UPVAL = 0xffff000000000000ULL;  // internal boxed cell in captured locals
inline constexpr JSVal JS_UNDEF = TAG_PRIM, JS_NULL = TAG_PRIM | 1, JS_FALSE = TAG_PRIM | 2, JS_BIGINT_ZERO = TAG_PRIM | 3, JS_TRUE = TAG_PRIM | 4, JS_RET_SENTINEL = TAG_PRIM | 5, JS_TDZ = TAG_PRIM | 6, JS_HOLE = TAG_PRIM | 7;
inline constexpr JSVal TAG_SYM_PREFIX = TAG_PRIM | (1ULL << 46), SYM_MASK = 0xffffc00000000000ULL;
inline constexpr JSVal TAG_BIGINT_PREFIX = TAG_PRIM | (1ULL << 47), BIGINT_MASK = 0xffff800000000000ULL, BIGINT_PTR_MASK = 0x00007fffffffffffULL;

inline bool isNum(JSVal v) { return v < TAG_PRIM; }
inline bool isTag(JSVal v, JSVal tag) { return (v & TAG_MASK) == tag; }
inline bool isNullish(JSVal v) { return v == JS_UNDEF || v == JS_NULL; }
inline bool isSym(JSVal v) { return (v & SYM_MASK) == TAG_SYM_PREFIX; }
inline JSVal fromSym(u32 id) { return TAG_SYM_PREFIX | (uint64_t)id; }
inline u32 asSym(JSVal v) { return (u32)(v & 0xffffffffULL); }
inline bool isBigIntPtr(JSVal v) { return (v & BIGINT_MASK) == TAG_BIGINT_PREFIX; }
inline bool isBigInt(JSVal v) { return v == JS_BIGINT_ZERO || isBigIntPtr(v); }
inline bool isObjectLike(JSVal v) { return isTag(v, TAG_OBJ) || isTag(v, TAG_ARR) || isTag(v, TAG_TYPED) || isTag(v, TAG_FUNC); }
// One NaN for all: the bits of others are the tags of objects, for those without the sign once they are negated
inline JSVal fromNum(double d) {
  JSVal u = 0;
  memcpy(&u, &d, 8);
  return d == d ? u : 0x7ff8000000000000ULL;
}
inline double asNum(JSVal v) {
  double d = 0.0;
  memcpy(&d, &v, 8);
  return d;
}
inline JSVal fromPtr(JSVal tag, void* p) { return tag | ((uintptr_t)p & PTR_MASK); }
template <class T>
inline T* asPtr(JSVal v) { return (T*)(uintptr_t)(v & PTR_MASK); }

inline constexpr u32 GC_LIVE = 1, GC_MARK = 2, GC_PIN = 4, OBJ_PROTO = 8, OBJ_HAS_ACC = 16, OBJ_NATIVE = 32;
inline constexpr u32 OBJ_FROZEN = 64, OBJ_PROXY = 128, OBJ_HAS_META = 256, OBJ_SEALED = 512, OBJ_NONEXT = 1024;
inline constexpr u32 OBJ_DICT = 2048, OBJ_EXT_SLOTS = 4096, OBJ_HAS_HEAP = 8192, OBJ_ERROR = 16384, OBJ_ARGS_META = 32768, OBJ_CONST_FOLDED = 65536, OBJ_CONST_TAINTED = 131072, OBJ_EXOTIC_PROTO = 262144, OBJ_POOLED_SLOTS = 524288, OBJ_HOST = 1048576;  // OBJ_HOST: see hostMarkStep
inline constexpr u32 OBJ_CTOR_META = 2097152;                                                                                                                                                                                                               // `constructor` is hidden without an entry in propMeta
inline constexpr u32 OBJ_HOST_KIND = 8388608;  // each realm gets a copy, see hostKinds
inline constexpr u32 OBJ_KEPT_META = 4194304;                                                                                                                                                                                                               // propMeta has entries, all of writable properties; the shape tells which are hidden
// A prototype of a class or function that no lookup went through yet, so that no cache depends on it: OBJ_PROTO follows then
inline constexpr u32 OBJ_NEW_PROTO = 33554432;
// Native with names that are not in its slots, see hasOddNames(): no cache of names takes it
inline constexpr u32 OBJ_ODD = 16777216;
// The places of its own properties hold its promise, which goes elsewhere when it gets the first one: see growSlots()
inline constexpr u32 OBJ_PACKED = 67108864;
static_assert((OBJ_CTOR_META | OBJ_KEPT_META | OBJ_HOST_KIND | OBJ_ODD | OBJ_NEW_PROTO | OBJ_PACKED) == 63u * OBJ_CTOR_META, "flags of objects have bits of their own");
inline constexpr u32 OBJ_SLOW_SET = OBJ_PROTO | OBJ_HAS_ACC | OBJ_FROZEN | OBJ_PROXY | OBJ_HAS_META | OBJ_SEALED | OBJ_NONEXT | OBJ_DICT | OBJ_ARGS_META | OBJ_CONST_FOLDED | OBJ_EXOTIC_PROTO | OBJ_PACKED;
inline constexpr u32 OBJ_MARK_EXTRA = OBJ_HAS_ACC | OBJ_NATIVE | OBJ_EXOTIC_PROTO | OBJ_HOST;  // more to mark than prototype and slots
inline constexpr u32 DICT_THRESHOLD = 32;
inline constexpr u32 ARR_HAS_PROPS = 8, ARR_FROZEN = 16, ARR_SEALED = 32, ARR_NONEXT = 64, ARR_HAS_HEAP = 128, ARR_SPARSE = 256, ARR_VAL_CACHED = 512, ARR_CUSTOM_PROTO = 1024, ARR_BIG_SPARSE = 2048, ARR_LEN_NONWRITABLE = 4096, ARR_HAS_NON_NUM = 8192, ARR_RE_MATCH = 16384, ARR_POOLED_DATA = 32768, ARR_HAS_NON_INT = 65536, ARR_I32 = 131072, ARR_HOST_LIST = 262144, ARR_OBJ_MONO = 524288, ARR_OBJ_POLY = 1048576;  // ARR_HOST_LIST: see arrSetHostList
// Of an array whose objects have one shape: then it has ARR_OBJ_MONO of these
inline constexpr u32 ARR_OBJ_KEPT_MASK = ARR_SPARSE | ARR_BIG_SPARSE | ARR_I32 | ARR_RE_MATCH | ARR_CUSTOM_PROTO | ARR_HAS_PROPS | ARR_FROZEN | ARR_OBJ_MONO;
// Number of the realm of an array or typed array, above its flags; realms with a higher one use ..._CUSTOM_PROTO
inline constexpr u32 ARR_REALM_SHIFT = 21, ARR_REALM_MASK = ~0u << ARR_REALM_SHIFT, ARR_REALMS = 1u << (32 - ARR_REALM_SHIFT);
inline constexpr u32 ARR_MARK_MASK = ARR_HAS_HEAP | ARR_BIG_SPARSE | ARR_HAS_PROPS | ARR_RE_MATCH | ARR_CUSTOM_PROTO | ARR_REALM_MASK;  // more to mark than the array
inline constexpr u32 ARR_NUM_GUARD_MASK = ARR_FROZEN | ARR_SPARSE | ARR_BIG_SPARSE | ARR_HAS_NON_NUM | ARR_VAL_CACHED | ARR_CUSTOM_PROTO | ARR_HAS_PROPS | ARR_RE_MATCH | ARR_I32;
// Elements of an array in one block, those behind are in arrSparse. Holes that a length may add to it, and new Array(n)
inline constexpr u32 kMaxDenseArr = 1u << 27, kMaxDenseHoles = 1u << 22, kMaxNewArr = 1u << 25;
inline constexpr size_t kMaxStrLen = 0x3FFFFFFFu;
inline u32 arrDenyExt(u32 fl) { return fl & (fl & ARR_HOST_LIST ? ARR_SEALED | ARR_NONEXT : ARR_FROZEN | ARR_SEALED | ARR_NONEXT); }
inline bool isHeapVal(JSVal v) { return v >= TAG_OBJ || isBigIntPtr(v); }
inline bool isInt32Val(JSVal v) {
  if (v >= TAG_PRIM || v == 0x8000000000000000ULL)
    return false;
  double d = asNum(v);
  return d >= -2147483648.0 && d <= 2147483647.0 && (double)(int32_t)d == d;
}
[[gnu::noinline]] u32 arrValFlags(JSVal v);
inline constexpr u32 TA_BUFFER = 8, TA_CUSTOM_PROTO = 16, TA_HAS_VIEWS = 32;  // TA_HAS_VIEWS: see newTypedView
// Out of the bounds of its buffer, or this is detached. On a buffer with maxByteLength; its length follows the buffer
inline constexpr u32 TA_OOB = 64, TA_RESIZABLE = 128, TA_TRACKS = 256;
inline constexpr u32 STR_ASCII = 8, STR_HAS_U16 = 16, STR_HAS_HASH = 32, STR_BUF = 64, STR_BUF_TAIL = 128,
                     STR_BUF_SHARED = 256, STR_BKT_SHIFT = 9, STR_ROPE = 4096, STR_ROPE_ASCII = 8192,
                     STR_BUF_OWNED = 16384, STR_LIT_ATOM = 32768,
                     STR_PART = 65536;  // with STR_BUF: begins within the buffer JSString::chunk
inline constexpr u32 CL_CTOR = 256, CL_NEW_ONLY = 512, CL_STACK = 1024, UV_STACK = 2048, CL_STACK_HO = 4096;
inline constexpr u32 CL_OWN_PROPS = 8192;   // name and length are in props like other properties, or deleted
inline constexpr u32 CL_FOLDED = 1u << 20;  // the compiler saw it as the only closure of its function
inline constexpr u32 CL_HOST_KIND = 1u << 21;  // like OBJ_HOST_KIND
inline constexpr u32 INLINE_SLOTS = 7;
inline constexpr u32 MAX_NUM_TRACK_SLOTS = 512;
enum NativeKind : u8 {
  NK_NONE = 0,
  NK_MAP = 1,
  NK_SET = 2,
  NK_REGEXP = 3,
  NK_WEAKMAP = 4,
  NK_WEAKSET = 5,
  NK_ARRAYBUFFER = 6,
  NK_DATAVIEW = 7,
  NK_PROXY = 8,
  NK_PROMISE = 9,
  NK_GEN = 10,
  NK_DATE = 11,
  NK_URL = 12,
  NK_URL_PARAMS = 13,
  NK_TEXT_ENCODER = 14,
  NK_TEXT_DECODER = 15,
  NK_WEAKREF = 16,
  NK_FINALIZATION_REG = 17,
  NK_DISPOSABLE_STACK = 18,
  NK_EVENT_EMITTER = 19,
  NK_EVENT_TARGET = 20,
  NK_ABORT_SIGNAL = 21,
  NK_HASH = 22,
  NK_HMAC = 23,
  NK_INTL_NUM = 24,
  NK_INTL_DT = 25,
  NK_INTL_COL = 26,
  NK_INTL_PLUR = 27,
  NK_INTL_LIST = 28,
  NK_INTL_RTF = 29,
  NK_INTL_SEG = 30,
  NK_PRIM_BOX = 31,
  NK_INTL_DISP = 32,
  NK_INTL_DUR = 33,
  NK_ARGS = 34,
  NK_INTL_LOCALE = 35,
  NK_WASM_MODULE = 36,
  NK_WASM_INSTANCE = 37,
  NK_WASM_MEMORY = 38,
  NK_WASM_TABLE = 39,
  NK_WASM_GLOBAL = 40,
  NK_WASM_FUNC = 41,
  NK_WASM_TAG = 42,
  NK_WASM_EXCEPTION = 43,
  NK_SEQ_ITER = 44,
  NK_HOST_NAMED = 45,  // an object of the host with properties that come and go: see hostNamedProperty
  NK_JSON_SOURCE = 46,
  NK_RAW_JSON = 47,  // made by JSON.rawJSON(), has no nativeData
  NK_INTL_SEGMENTS = 48,
  NK_WASM_GC = 49,  // nativeData: an object of WebAssembly GC, which the heap of these owns
  NK_ITER_STATE = 50,
  NK_ITER_HELPER = 51,
  NK_TEMPORAL = 52,
};
// Arguments, named objects of the host, the units of String objects, lastIndex
constexpr bool hasOddNames(NativeKind k) { return k == NK_ARGS || k == NK_HOST_NAMED || k == NK_PRIM_BOX || k == NK_REGEXP || k == NK_PROXY; }
enum SeqIterKind : u8 {
  SIK_ARRAY = 0,
  SIK_STRING = 1,
  SIK_MAP = 2,
  SIK_SET = 3,
  SIK_PARAMS = 4,  // URLSearchParams
};
// Where the values of a JSON text came from, in the order of the text, for the reviver of JSON.parse()
struct JSJsonSource {
  static constexpr u32 kNone = ~0u;
  struct Rec {
    JSVal val = JS_UNDEF;
    u32 pid = kNone;         // of a member of an object
    u32 start = 0, len = 0;  // the text of the value
    u32 next = 0;            // the first one behind the value and all in it
  };
  std::vector<Rec> recs;
  std::unordered_map<u64, u32> byKey;  // (object, property id), of objects whose keys are not in the order of the text
  bool complete = false;               // until then the values are held by what is parsed
};
struct TableCursor {  // place of an iterator in an ordered table, valid also when entries move up over deleted ones
  u64 serial = 0, epoch = 0;
  u32 idx = 0;
};
struct JSSeqIter {
  JSVal src = JS_UNDEF;
  u32 idx = 0;
  u8 mode = 0;  // 0 values, 1 keys, 2 both
  u8 kind = SIK_ARRAY;
  bool plain = false;  // a for-of steps it without its next()
  TableCursor at{};    // of a Map or Set
};
struct Upval;
struct JSMappedArgs {
  std::vector<Upval*> cells;
};
enum TypedKind : u32 {
  TA_F64 = 0,
  TA_I32 = 1,
  TA_U8 = 2,
  TA_F32 = 3,
  TA_U32 = 4,
  TA_I16 = 5,
  TA_U16 = 6,
  TA_I8 = 7,
  TA_I64 = 8,
  TA_U64 = 9,
  TA_F16 = 10,
  TA_U8C = 11
};
inline uint8_t f64ToU8Clamp(double d) {
  if (!(d > 0.0))
    return 0;
  if (d >= 255.0)
    return 255;
  double f = std::floor(d);
  double r = d - f;
  if (r < 0.5)
    return (uint8_t)f;
  if (r > 0.5)
    return (uint8_t)(f + 1.0);
  return ((int)f & 1) ? (uint8_t)(f + 1.0) : (uint8_t)f;
}
inline u32 taElemSize(u32 k) {
  return (k == TA_F64 || k == TA_I64 || k == TA_U64) ? 8 : (k == TA_I32 || k == TA_F32 || k == TA_U32) ? 4
                                                       : (k == TA_I16 || k == TA_U16 || k == TA_F16)   ? 2
                                                                                                       : 1;
}

struct JSRuntime;
struct JSProto;
struct JSObject;
struct Upval;
struct JSClosure;
struct Tier1State;
inline u32 utf16LenOfUtf8(std::string_view s);
inline int32_t utf16CharCodeAt(std::string_view s, int64_t target);
inline std::string utf16UnitToStr(int32_t cu);
inline std::string utf16SliceStr(std::string_view s, int64_t st, int64_t en);
inline int utf16Compare(std::string_view a, std::string_view b);
inline int32_t utf16UnitAt(std::string_view s, VmUtf16Pos at, VmUtf16Pos* next);
inline bool utf16HasAt(std::string_view s, VmUtf16Pos at, std::string_view sub);
bool utf16Find(std::string_view s, std::string_view sub, VmUtf16Pos from, bool back, VmUtf16Pos& at);
void captureErrorStackTier1(JSRuntime* rt, JSObject* target, JSVal ctorOpt = JS_UNDEF);
JSVal makeTimerHandleObj(JSRuntime* rt, u32 id);
JSVal natObjectGetOwnPropDesc(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
bool ordinarySet(JSRuntime* rt, JSVal target, JSVal key, JSVal val, JSVal rec);
bool setOnReceiver(JSRuntime* rt, JSVal key, JSVal val, JSVal rec);
JSVal makeImportMetaObj(JSRuntime* rt, const std::string& absPath, const std::string& modDir);
using JSNativeFn = JSVal (*)(JSRuntime*, JSVal, const JSVal*, u32);
using JitEntryFn = JSVal (*)(JSRuntime*, JSClosure*, JSVal, const JSVal*, uintptr_t);
using JitOsrFn = JSVal (*)(JSRuntime*, JSClosure*, JSVal, JSVal*);
using JitGenFn = JSVal (*)(JSRuntime*, JSClosure*, JSVal, JSVal*, u32*, JSVal);

using GcFrame = VmGcFrame;
using SmallU32Map = VmSmallU32Map;

// V8-style flat open-addressed dictionary table for dynamic string-keyed objects (OBJ_DICT)
// Bytes that the hash tables and joined strings of this thread got since maybeGC() last asked
inline thread_local size_t tableGrowth = 0;
inline thread_local size_t oldTextGrowth = 0;  // of it, that of strings that only a major collection frees
struct JSDict {
  static constexpr u32 EMPTY = ~0u, TOMB = ~1u;
  struct Entry {
    u32 pid, order;
    JSVal val;
  };
  Entry* tbl = nullptr;
  u32 cap = 0, mask = 0, count = 0, used = 0, nextOrder = 0;
  mutable u32 lastSlot = ~0u;

  explicit JSDict(size_t initCap = 64) {
    cap = (u32)initCap;
    mask = cap - 1;
    tbl = (Entry*)std::malloc(cap * sizeof(Entry));
    tableGrowth += cap * sizeof(Entry);
    for (u32 i = 0; i < cap; i++)
      tbl[i] = Entry{EMPTY, 0, JS_UNDEF};
  }
  ~JSDict() { std::free(tbl); }
  JSDict(const JSDict&) = delete;
  JSDict& operator=(const JSDict&) = delete;

  static inline u32 hashPid(u32 k) {
    k = (k ^ (k >> 16)) * 0x45d9f3bu;
    return k ^ (k >> 16);
  }
  void rehash(size_t ncap);
  // The entry of a name at the place where it was before; find() and set() leave it in lastSlot
  inline Entry* at(u32 idx, u32 pid) const { return idx < cap && tbl[idx].pid == pid ? &tbl[idx] : nullptr; }
  inline Entry* find(u32 pid) {
    if (lastSlot < cap && tbl[lastSlot].pid == pid)
      return &tbl[lastSlot];
    u32 p = hashPid(pid) & mask;
    for (;;) {
      u32 tp = tbl[p].pid;
      if (tp == pid) {
        lastSlot = p;
        return &tbl[p];
      }
      if (tp == EMPTY)
        return nullptr;
      p = (p + 1) & mask;
    }
  }
  inline const Entry* find(u32 pid) const {
    if (lastSlot < cap && tbl[lastSlot].pid == pid)
      return &tbl[lastSlot];
    u32 p = hashPid(pid) & mask;
    for (;;) {
      u32 tp = tbl[p].pid;
      if (tp == pid) {
        lastSlot = p;
        return &tbl[p];
      }
      if (tp == EMPTY)
        return nullptr;
      p = (p + 1) & mask;
    }
  }
  void set(u32 pid, JSVal v);
  bool erase(u32 pid);
  std::vector<u32> orderedKeys() const;
};
static_assert(std::is_standard_layout_v<JSDict>, "JSDict must be standard layout");
static_assert(sizeof(JSDict::Entry) == 16, "JSDict::Entry must be 16 bytes");

struct Shape {
  u32 id = 0, nslots = 0;
  bool hasToJSON = false;
  bool hasIdxKey = false;
  bool hoistedWatched = false;
  bool sawTrans = false;
  bool multiProto = false;
  bool hasSlowSet = false;
  bool hasAcc = false;  // see accessorShapeFor()
  u32 slowSetClone = 0;
  JSObject* uniqueProto = nullptr;
  u64 nonNumMask = 0;
  std::vector<u64> nonNumExt;
  bool numExtWatched = false;
  u64 hoistNumWatchedMask = 0;
  u64 numSlotWatchedMask = 0;
  u64 nonBoolMask = 0;
  u64 boolSlotWatchedMask = 0;
  u64 objSlotMonoMask = 0;
  u64 objSlotWatchedMask = 0;
  u64 plainToPrimEpoch = 0;
  u16 monoObjWrites = 0;
  bool objSlotTargetWatched = false;
  std::vector<u32> slotObjShape;
  SmallU32Map propSlot, trans;
  std::vector<u32> propOrder;
  static constexpr u32 KEEP = 0x20000000u;
  std::vector<u32> hidden;  // the names that are not enumerable, and with KEEP those that are, but can not be deleted
  bool hides(u32 pid) const { return std::find(hidden.begin(), hidden.end(), pid) != hidden.end(); }
};
// The shapes by number. A number belongs to one shape for ever, as caches, compiled code and natives keep numbers; the
// data of a shape that is out of use goes, and comes back when something still asks for it
struct ShapeTable {
  static constexpr u32 FIXED = ~0u, ROOT = ~1u;      // instead of a parent: stays, or the first one of a prototype
  static constexpr u32 CLONE = ~1u;                  // instead of a key: see slowSetShapeFor()
  static constexpr u32 ACC = 0x80000000u, ACC_ANY = 0xfffffffdu;  // see accessorShapeFor()
  static constexpr u32 HID = 0x40000000u;            // see hiddenShapeFor()
  struct Origin {
    u32 parent, key;
  };
  JSRuntime* const rt;
  std::vector<std::unique_ptr<Shape>> at;
  std::vector<Origin> from;
  size_t live = 0;
  explicit ShapeTable(JSRuntime* r) : rt(r) {}
  size_t size() const { return at.size(); }
  bool has(u32 sid) const { return sid < at.size() && at[sid]; }
  Shape& operator[](u32 sid) const {
    Shape* const s = at[sid].get();
    return __builtin_expect(s != nullptr, 1) ? *s : revive(sid);
  }
  Shape& revive(u32 sid) const;
  u32 add(Shape&& s, u32 parent = FIXED, u32 key = 0) {
    const u32 sid = (u32)at.size();
    s.id = sid;
    at.push_back(std::make_unique<Shape>(std::move(s)));
    from.push_back({parent, key});
    live++;
    return sid;
  }
  template <class Fn>
  void forEach(Fn&& fn) {
    for (const auto& s : at)
      if (s)
        fn(*s);
  }
};

struct JSObject {
  alignas(8) u32 shapeId;
  u32 cap;
  JSVal* slots;
  union {
    JSObject* proto;
    JSObject* nextFree;
  };
  u32 flags;
  u8 nativeKind;
  void* nativeData;
  JSVal inlineSlots[INLINE_SLOTS];
};
static_assert(std::is_standard_layout_v<JSObject>, "JSObject must be standard layout");
#if UINTPTR_MAX > 0xFFFFFFFFu
static_assert(sizeof(JSObject) == 96, "JSObject must stay 96 bytes");
#else
static_assert(sizeof(JSObject) <= 96, "JSObject must stay compact on 32-bit");
#endif

using ObjSlabPool = VmAlignedSlabPool<JSObject, 524288u, false, true, true>;
using ObjChunkHdr = ObjSlabPool::ChunkHdr;

template <class T, NativeKind K>
inline T* asNative(JSObject* o) {
  return (o && o->nativeKind == K) ? static_cast<T*>(o->nativeData) : nullptr;
}
template <class T, NativeKind K>
inline T* asNativeVal(JSVal v) {
  return isTag(v, TAG_OBJ) ? asNative<T, K>(asPtr<JSObject>(v)) : nullptr;
}
template <class T, NativeKind K, class... Args>
inline T* attachNative(JSObject* o, Args&&... args) {
  T* p = new T(std::forward<Args>(args)...);
  o->flags |= hasOddNames(K) ? OBJ_NATIVE | OBJ_ODD : OBJ_NATIVE;
  ObjSlabPool::markSlow(o);
  o->nativeKind = K;
  o->nativeData = p;
  return p;
}

struct JSString;
inline constexpr u32 ARR_INLINE_CAP = 12;
inline constexpr u32 ARR_INLINE_I32_CAP = ARR_INLINE_CAP * 2;
struct JSArray {
  JSVal* data;
  u32 len;
  u32 cap;
  u32 flags;
  u32 holeCount;
  union {
    JSArray* nextFree;
    JSObject* propsObj;
    JSString* reInput;
  };
  JSVal inlineData[ARR_INLINE_CAP];
};
static_assert(std::is_standard_layout_v<JSArray>, "JSArray must be standard layout");
#if UINTPTR_MAX > 0xFFFFFFFFu
static_assert(sizeof(JSArray) == 128, "JSArray must stay 128 bytes");
#else
static_assert(sizeof(JSArray) <= 128, "JSArray must stay compact on 32-bit");
#endif

using ArraySlabPool = VmAlignedSlabPool<JSArray, 262144u, false, true, true>;
using ArrayChunkHdr = ArraySlabPool::ChunkHdr;

struct JSTypedArray {
  u32 kind;
  u32 len;
  void* data;
  JSTypedArray* backing;
  u32 flags;
  u32 viewLen;  // with TA_RESIZABLE: length and place it was made with, len and byteOffset are 0 out of bounds
  JSTypedArray* nextFree;
  JSObject* bufferObj;
  u32 byteOffset;
  u32 viewOffset;
  JSObject* namedProps;
};
static_assert(std::is_standard_layout_v<JSTypedArray>, "JSTypedArray must be standard layout");

// alignas: a BigInt value keeps its address without the low bits, see fromBigIntPtr
struct alignas(8) JSBigInt {
  uint32_t* limbs;
  u32 len;
  u32 neg;
  u32 flags;
  JSBigInt* nextFree;
};
static_assert(std::is_standard_layout_v<JSBigInt>, "JSBigInt must be standard layout");
// 47 bits are left beside the tag, too few for an address of 48 bits: Linux on arm64 puts the heap above 2^47
inline constexpr unsigned BIGINT_PTR_SHIFT = 3;
static_assert(alignof(JSBigInt) == (1u << BIGINT_PTR_SHIFT), "JSBigInt addresses must have BIGINT_PTR_SHIFT low zero bits");
inline JSVal fromBigIntPtr(JSBigInt* b) { return TAG_BIGINT_PREFIX | (((uint64_t)(uintptr_t)b >> BIGINT_PTR_SHIFT) & BIGINT_PTR_MASK); }
inline JSBigInt* asBigIntPtr(JSVal v) { return (JSBigInt*)(uintptr_t)((v & BIGINT_PTR_MASK) << BIGINT_PTR_SHIFT); }

inline constexpr u32 STR_INLINE_MAX = 23;
inline constexpr u32 SMALL_STR_CAP = 115;
inline constexpr u32 MAX_POOL_STR_CAP = 8179;
struct StrChunk {
  u32 used;
  u32 cap;
  u32 refCount;  // low 28 bits: refCount, bits 28..31: SmallStrBufPool bucket+1 (0 = malloc)
  char buf[1];
  inline u32 bucket() const { return refCount >> 28; }
  inline void initRef(u32 bkt) { refCount = (bkt << 28) | 1u; }
  inline void incRef() { __atomic_add_fetch(&refCount, 1u, __ATOMIC_RELAXED); }
  inline bool decRef() { return (__atomic_sub_fetch(&refCount, 1u, __ATOMIC_ACQ_REL) & 0x0fffffffu) == 0; }
};
struct JSPromise;
struct JSGenObj;
struct JSRegExp;
struct SmallStrBufPool {
  static constexpr u32 kSizes[5] = {64, 128, 512, 2048, 8192};
  static constexpr u32 kCaps[5] = {51, 115, 499, 2035, 8179};
  static constexpr size_t kSlabs[5] = {4096, 2048, 256, 64, 16};
  static_assert(offsetof(StrChunk, buf) + kCaps[0] + 1 <= kSizes[0], "SmallStrBufPool bucket 0 too small");
  static_assert(offsetof(StrChunk, buf) + kCaps[4] + 1 <= kSizes[4], "SmallStrBufPool bucket 4 too small");
  VmBucketPool<5> pool;
  static inline u32 bucketFor(u32 len) {
    return len <= kCaps[0] ? 0u : (len <= kCaps[1] ? 1u : (len <= kCaps[2] ? 2u : (len <= kCaps[3] ? 3u : 4u)));
  }
  inline StrChunk* alloc(u32 len = SMALL_STR_CAP) {
    u32 b = bucketFor(len);
    void* mem = pool.allocBucket(b, kSizes[b], kSlabs[b]);
    if (!mem)
      return nullptr;
    StrChunk* ch = reinterpret_cast<StrChunk*>(mem);
    ch->cap = kCaps[b];
    ch->initRef(b + 1u);
    return ch;
  }
  inline void free(StrChunk* ch) { pool.freeBucket(ch->bucket() - 1u, ch); }
  void releaseEmpty() {
    pool.releaseEmpty([](u32 b) { return (size_t)kSizes[b]; });
  }
};
// The parts of objects of which programs make many: for a call of an asynchronous function, a loop over an array, and a
// regular expression
struct RecordPool {
  template <class T, class... All>
  static constexpr u32 indexIn() {
    u32 i = 0;
    (void)((std::is_same_v<T, All> || (i++, false)) || ...);
    return i;
  }
  template <class T>
  static constexpr u32 bucketOf() { return indexIn<T, JSPromise, JSGenObj, JSSeqIter, JSRegExp>(); }
  static size_t sizeOf(u32 b);
  VmBucketPool<4> pool;
  template <class T>
  T* alloc() {
    static_assert(bucketOf<T>() < 4);
    void* p = pool.allocFreeList(bucketOf<T>(), sizeof(T), 65536u / sizeof(T));
    return p ? new (p) T : nullptr;
  }
  template <class T>
  void free(T* p) {
    p->~T();
    pool.freeBucket(bucketOf<T>(), p);
  }
  void releaseEmpty() { pool.releaseEmpty(sizeOf); }
};
struct SmallArrDataPool {
  static constexpr u32 kCaps[] = {24, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384};
  static constexpr size_t kNumBuckets = countof(kCaps);
  static constexpr u32 kMaxCap = kCaps[kNumBuckets - 1];
  static constexpr size_t kSlabs[kNumBuckets] = {512, 256, 128, 64, 32, 16, 8, 4, 2, 1};
  VmBucketPool<kNumBuckets> pool;
  static inline u32 bucketFor(u32 cap) {
    for (u32 b = 0; b + 1 < kNumBuckets; b++)
      if (cap <= kCaps[b])
        return b;
    return (u32)(kNumBuckets - 1);
  }
  inline JSVal* alloc(u32 need, u32& outCap) {
    u32 b = bucketFor(need);
    outCap = kCaps[b];
    return reinterpret_cast<JSVal*>(pool.allocBucket(b, (size_t)kCaps[b] * sizeof(JSVal), kSlabs[b]));
  }
  inline void free(JSVal* p, u32 cap) { pool.freeBucket(bucketFor(cap), p); }
  void releaseEmpty() {
    pool.releaseEmpty([](u32 b) { return kCaps[b] * sizeof(JSVal); });
  }
};
struct SmallObjSlotsPool {
  static constexpr u32 kCaps[] = {16, 32, 64};
  static constexpr size_t kNumBuckets = countof(kCaps);
  static constexpr u32 kMaxCap = kCaps[kNumBuckets - 1];
  static constexpr size_t kSlabs[kNumBuckets] = {512, 256, 128};
  VmBucketPool<kNumBuckets> pool;
  static inline u32 bucketFor(u32 cap) {
    for (u32 b = 0; b + 1 < kNumBuckets; b++)
      if (cap <= kCaps[b])
        return b;
    return (u32)(kNumBuckets - 1);
  }
  inline JSVal* alloc(u32 need, u32& outCap) {
    u32 b = bucketFor(need);
    outCap = kCaps[b];
    return reinterpret_cast<JSVal*>(pool.allocBucket(b, (size_t)kCaps[b] * sizeof(JSVal), kSlabs[b]));
  }
  inline void free(JSVal* p, u32 cap) { pool.freeBucket(bucketFor(cap), p); }
  void releaseEmpty() {
    pool.releaseEmpty([](u32 b) { return kCaps[b] * sizeof(JSVal); });
  }
};
struct JSString {
  char* data;
  u32 len;
  u32 hash;
  u32 flags;
  u32 cachedPid;
  union {
    JSString* nextFree;
    char inlineBuf[STR_INLINE_MAX + 1];
    struct {
      JSString* left;
      JSString* right;
      JSString* tail;
    } rope;
    StrChunk* chunk;
  };
};
static_assert(std::is_standard_layout_v<JSString>, "JSString must be standard layout");
#if UINTPTR_MAX > 0xFFFFFFFFu
static_assert(sizeof(JSString) == 48, "JSString must stay 48 bytes");
#else
static_assert(sizeof(JSString) == 44, "JSString must stay 44 bytes on 32-bit");
#endif
using StrSlabPool = VmAlignedSlabPool<JSString, 65536u, false, true, true>;
// The buffer of a string with STR_BUF
inline StrChunk* strChunk(const JSString& s) {
  return s.flags & STR_PART ? s.chunk : reinterpret_cast<StrChunk*>(s.data - offsetof(StrChunk, buf));
}
// Appends to the text that begins at `begin`; the two halves of a character that meet there become one of four bytes
inline char* jsStrPut(const char* begin, char* out, const char* p, u32 len) {
  if (utf8::is_half(p, len, true) && out - begin >= 3 && utf8::is_half(out - 3, 3, false)) {
    char h[6];
    std::memcpy(h, out - 3, 3);
    std::memcpy(h + 3, p, 3);
    std::memcpy(out - 3, h, utf8::join_halves(h, 6));
    out++;
    p += 3;
    len -= 3;
  }
  std::memcpy(out, p, len);
  return out + len;
}
char* jsStrCopyRope(const JSString* root, char* dst, const char* begin = nullptr);
[[gnu::noinline]] void jsStrFlattenMalloc(JSString* s);
inline u32 jsStrHash(JSString* s) {
  if (__builtin_expect(s->flags & STR_ROPE, 0))
    jsStrFlattenMalloc(s);
  if (__builtin_expect(!(s->flags & STR_HAS_HASH), 0)) {
    s->hash = vmHashBytes(s->data ? s->data : "", s->len);
    s->flags |= STR_HAS_HASH;
  }
  return s->hash;
}

struct Upval {
  JSVal val;
  u32 flags;
  Upval* nextFree;
};
static_assert(std::is_standard_layout_v<Upval>, "Upval must be standard layout");
using UpvalSlabPool = VmAlignedSlabPool<Upval, 65536u, false, true, true>;

inline constexpr u32 CL_INLINE_UPVALS = 16;
struct JSClosure {
  JSProto* proto;
  JSNativeFn native;
  Upval** upvals;
  u32 nupvals;
  u32 flags;
  JSObject* props;
  JSVal superCtor;
  JSObject* superProto;
  JSVal homeObj;
  const char* nativeName;
  int8_t nativeLen;
  u32 realm;  // of a native function, or one of the host
  JSClosure* nextFree;
  Upval* inlineUpvals[CL_INLINE_UPVALS];
};
static_assert(std::is_standard_layout_v<JSClosure>, "JSClosure must be standard layout");
// An array of captured cells outside of its closure. Closures of one function that the same closure made have one together
struct SharedUpvals {
  size_t refs;
  static SharedUpvals* of(Upval** cells) { return reinterpret_cast<SharedUpvals*>(cells) - 1; }
  static Upval** share(Upval** cells) {
    of(cells)->refs++;
    return cells;
  }
};
using ClosureSlabPool = VmAlignedSlabPool<JSClosure, 131072u, false, true, true>;

inline std::string_view strView(const JSString* s) {
  if (__builtin_expect(s->flags & STR_ROPE, 0))
    jsStrFlattenMalloc(const_cast<JSString*>(s));
  return std::string_view(s->data ? s->data : "", s->len);
}

// Bytes of the ECMA-262 white space or line terminator that s starts with, 0 if there is none
inline size_t wsHead(std::string_view s) {
  auto is = [&](std::string_view w) { return s.substr(0, w.size()) == w; };
  if (s.empty())
    return 0;
  const u8 c = (u8)s[0];
  if (c < 0x80)
    return c == ' ' || (c >= '\t' && c <= '\r');
  if (c == 0xe2 && is("\xe2\x80") && s.size() > 2) {
    const u8 l = (u8)s[2];
    return l <= 0x8a || l == 0xa8 || l == 0xa9 || l == 0xaf ? 3 : 0;
  }
  return is("\xc2\xa0") ? 2 : is("\xe1\x9a\x80") || is("\xe2\x81\x9f") || is("\xe3\x80\x80") || is("\xef\xbb\xbf") ? 3
                                                                                                                   : 0;
}
inline std::string_view trimWs(std::string_view s, bool head = true, bool tail = true) {
  const auto space = [](char c) { return c == ' ' || (c >= '\t' && c <= '\r'); };
  while (head && !s.empty() && space(s.front()))
    s.remove_prefix(1);
  while (tail && !s.empty() && space(s.back()))
    s.remove_suffix(1);
  if (s.empty() || ((u8)s.front() < 0x80 && (u8)s.back() < 0x80))
    return s;
  while (size_t n = head ? wsHead(s) : 0)
    s.remove_prefix(n);
  while (tail && !s.empty()) {
    size_t n = (u8)s.back() < 0x80 ? 1 : s.size() > 1 && (u8)s[s.size() - 2] == 0xc2 ? 2
                                                                                     : 3;
    if (n > s.size() || wsHead(s.substr(s.size() - n)) != n)
      break;
    s.remove_suffix(n);
  }
  return s;
}
// ECMA-262 StringToBigInt: as in a literal, but without _ and a sign before 0x
inline VmBigInt strToBigInt(std::string_view sv, bool* ok) {
  sv = trimWs(sv);
  *ok = true;
  if (sv.empty())
    return {};
  const bool sign = sv[0] == '+' || sv[0] == '-';
  if (sv.find('_') != sv.npos || (u8)sv[0] <= ' ' || (u8)sv.back() <= ' ' || (sign && sv.size() > 2 && sv[1] == '0' && sv[2] > '9')) {
    *ok = false;
    return {};
  }
  return VmBigInt::fromStr(sv, 0, ok);
}
inline double strToNum(std::string_view sv) {
  sv = trimWs(sv);
  size_t b = 0, e = sv.size();
  if (b == e)
    return 0.0;
  double d = 0.0;
  if (vmFastParseDecimal(sv.data() + b, e - b, d))
    return d;
  // StringNumericLiteral: strtod() and strtoull() take more, "inf", "0x-5" or what follows a zero byte
  const std::string_view w = sv.substr(b, e - b), u = w.substr(w[0] == '+' || w[0] == '-');
  if (u == "Infinity")
    return w[0] == '-' ? -INFINITY : INFINITY;
  if (w.size() > 2 && w[0] == '0' && !(w[1] >= '0' && w[1] <= '9') && w[1] != '.' && (w[1] | 32) != 'e') {
    const int bits = (w[1] | 32) == 'x' ? 4 : (w[1] | 32) == 'o' ? 3
                                          : (w[1] | 32) == 'b'   ? 1
                                                                 : 0;
    uint64_t m = 0;
    int ex = 0;
    for (char c : w.substr(2)) {
      const int dg = vmHexVal((uint8_t)c);
      if (!bits || dg < 0 || dg >> bits)
        return std::nan("");
      if (m >> 60) {  // the lowest bit keeps whether anything was cut off, for the rounding
        m |= dg != 0;
        ex = std::min(ex + bits, 4096);
      } else
        m = m << bits | (uint64_t)dg;
    }
    return std::ldexp((double)m, ex);
  }
  if (w.find_first_not_of("0123456789.eE+-") != w.npos)
    return std::nan("");
  const std::string tmp(w);
  char* end = nullptr;
  d = std::strtod(tmp.c_str(), &end);
  return end == tmp.c_str() + tmp.size() ? d : std::nan("");
}

inline double toNumber(JSVal v) {
  if (isNum(v))
    return asNum(v);
  if (v == JS_TRUE)
    return 1.0;
  if (v == JS_FALSE || v == JS_NULL)
    return 0.0;
  if (isTag(v, TAG_STR))
    return strToNum(strView(asPtr<JSString>(v)));
  return std::nan("");
}
inline int32_t toInt32(JSVal v) { return vmToInt32(toNumber(v)); }
// ECMA-262 ToIntegerOrInfinity for an index: what is beyond every length stays there
inline int64_t idxFromNum(double d) { return std::isnan(d) ? 0 : (int64_t)std::clamp(d, -0x1p60, 0x1p60); }
inline bool isTruthy(JSVal v) {
  if (v == JS_UNDEF || v == JS_NULL || v == JS_FALSE || v == JS_BIGINT_ZERO)
    return false;
  if (isNum(v)) {
    double d = asNum(v);
    return d != 0.0 && !std::isnan(d);
  }
  return isTag(v, TAG_STR) ? asPtr<JSString>(v)->len != 0 : true;
}

// --- BigInt Bridge (backed by VmBigInt in vm_bigint.h) ---

inline VmBigInt bigFromVal(JSVal v) {
  VmBigInt b;
  if (isBigIntPtr(v)) {
    JSBigInt* p = asBigIntPtr(v);
    b.neg = p->neg != 0;
    b.d.assign(p->limbs, p->limbs + p->len);
    b.norm();
  }
  return b;
}

// --- Bytecode ISA & Polymorphic Inline Caches ---

enum BinSub : u32 {
  B_ADD,
  B_SUB,
  B_MUL,
  B_DIV,
  B_MOD,
  B_POW,
  B_OR,
  B_XOR,
  B_AND,
  B_SHL,
  B_SHR,
  B_USHR,
  B_EQ,
  B_NE,
  B_SEQ,
  B_SNE,
  B_LT,
  B_LE,
  B_GT,
  B_GE,
  B_INSTANCEOF,
  B_IN,
  B_FORIN,  // whether a for-in loop over b still gets to the key a
  B_KINDOF  // instanceof in scripts of the host: b stands for the same class of all realms
};
enum UnSub : u32 { U_NEG,
                   U_POS,
                   U_BNOT,
                   U_NOT,
                   U_TYPEOF,
                   U_VOID,
                   U_TONUMERIC };
inline bool isUnPos(u32 u) { return u == U_POS || u == U_TONUMERIC; }
enum MathSub : u32 { M_SQRT,
                     M_ABS,
                     M_FLOOR,
                     M_CEIL,
                     M_FROUND,
                     M_CLZ32,
                     M_MIN,
                     M_MAX,
                     M_IMUL };
enum class PatStep : u8 { Value, Skip, Rest };
inline constexpr u32 STORE_INIT = 4;
enum class BcOp : u8 {
  PushNum,
  PushVal,
  PushThis,
  Pop,
  Dup,
  Dup2,
  Swap,
  LoadLocal,
  StoreLocal,
  AllocUpval,
  LoadCell,
  StoreCell,
  LoadUpval,
  StoreUpval,
  LoadGlobal,
  StoreGlobal,  // aux: 1 in strict code, 2 var without a value, STORE_INIT the declaration of a let, const or class
  BinOp,
  UnOp,
  Jmp,
  JmpFalse,
  JmpTrue,
  JmpNotNullish,
  Switch,
  PushTry,
  PopTry,
  Throw,
  GetThrown,
  NewObj,
  NewArr,
  NewTyped,
  Closure,
  SetClassProto,
  GetProp,
  SetProp,
  DelProp,
  GetElem,
  SetElem,
  DelElem,
  GetSuperProp,
  GetSuperElem,
  SetHomeObj,
  MakeArguments,
  ArgsLen,
  ArgsElem,
  GetNewTarget,
  CallVal,
  CallMethod,
  Construct,
  CallSuper,
  CallSpread,
  CollectRest,
  ArrPush,
  Math,
  GetKeys,
  IterStart,
  IterLen,
  SliceRest,
  ObjRest,
  CopyProps,
  DefAccessor,
  DefAccessorDyn,
  DynImport,
  HasPriv,
  NewRegex,
  ToStr,
  Concat,
  Await,
  Yield,
  GetIter,
  DirectEval,
  IterTrack,
  WithObj,
  WithHas,
  CheckTdz,
  ThrowConst,
  DelGlobal,
  Ret
};

struct BcInst {
  BcOp op;
  u32 imm = 0, aux = 0;
};

inline constexpr u32 IC_UNINIT = ~0u, IC_MEGA = ~1u, EK_ARR = 16, EK_DICT = 17, EK_OBJ_STR = 18, EK_STR = 19, EK_OBJ_OR_DICT = 20;
inline constexpr u32 MAX_PIC = VM_MAX_PIC;
inline constexpr u32 MAX_CALL_PIC = 8;

enum PropKind : u8 { PK_NONE = 0,
                     PK_OWN = 1,
                     PK_PROTO = 2,
                     PK_TRANS = 3,
                     PK_FUNC_OWN = 4,
                     PK_GETTER = 5,
                     PK_SETTER = 6,
                     PK_HAS = 7 };  // of WithHas: cachedVal tells if the name is there
struct PropICEntry {
  u32 shapeId = IC_UNINIT;
  u32 newShapeId = IC_UNINIT;
  u32 slot = 0;
  u8 kind = PK_NONE;
  JSObject* proto = nullptr;
  u64 epoch = 0;
  JSVal cachedVal = JS_UNDEF;
};
inline constexpr u8 PRIV_ACCESS = 1, PRIV_DEFINE = 2, FIELD_DEFINE = 3;
inline constexpr u8 IC_SAW_DEOPT = 16u, IC_NO_DEOPT = 32u, IC_LEN_TA = 64u;
inline constexpr u8 PRIM_STR = 1, PRIM_ARR = 2;
struct PropIC {
  u32 propId = 0;
  u8 count = 0;
  bool mega = false;
  u8 icFlags = 1;  // bit 0: track mega hits; bit 1: stale; bit 2-3,6: arr/other/ta len; bit 4-5: deopt backoff
  u8 losses = 0;   // how often a collection emptied it after the compiler had read it
  u8 priv = 0;     // private name: PRIV_ACCESS or PRIV_DEFINE; FIELD_DEFINE makes the public field of a class
  // The getter that all known shapes of a full cache have, or 0
  JSVal fullGetter() const {
    for (u8 i = 0; i < count; i++)
      if (entries[i].kind != PK_GETTER || entries[i].cachedVal != entries[0].cachedVal)
        return 0;
    return mega && count ? entries[0].cachedVal : 0;
  }
  bool iterResult = false;  // `done` of what next() gave, which has to be an object
  bool ran = false;         // asked at least once, also where nothing could be kept
  bool ofArrays = false;  // found in the named properties of an array, or a class of arrays
  u32 dictIdx = ~0u;    // where a JSDict had the name last
  u8 moved = 0;         // exits of compiled code because that was another place
  u8 prims = 0;         // which values without names of their own had it from their prototype: PRIM_STR, PRIM_ARR
  JSProto* owner = nullptr;
  std::unique_ptr<PropICEntry[]> entries;
  bool neverRan() const { return !ran && !count && !mega && !losses && !priv && !prims && !(icFlags & ~1u) && dictIdx == ~0u; }
  PropICEntry* ensureEntries() {
    if (!entries)
      entries = std::make_unique<PropICEntry[]>(MAX_PIC);
    return entries.get();
  }
};
struct ElemIC {
  u32 kind = IC_UNINIT;
  u32 elemObjSid = 0;  // 0: unseen, UINT32_MAX: poly/non-obj, >0: monomorphic element shapeId
  bool sawSparse = false;
  bool sawNonInt = false;
  bool sawNonNum = false;
  bool sawOob = false;
  bool madeForOob = false;  // compiled code was left for that
  bool sawI32 = false;
  bool sawBoxed = false;  // an array with elements that is not ARR_I32
  bool sawOther = false;  // the object was neither an array nor a typed array
  bool sawDeopt = false;
  bool noDeopt = false;
  // For a cache that has seen several kinds: whether arrays are among them, and the last typed array of numbers
  bool sawArr = false;
  u8 taKind = 0xff;
  JSProto* owner = nullptr;
  u64 compiledFor = 0;  // what was seen() when the function was last compiled
  u64 seen() const { return (u64)kind << 8 | (u64)sawSparse | (u64)sawNonInt << 1 | (u64)sawNonNum << 2 | (u64)sawOob << 3 | (u64)sawI32 << 4 | (u64)sawBoxed << 5 | (u64)sawOther << 6; }
};
struct CallIC {
  u8 count = 0;
  bool mega = false;
  u8 icFlags = 1;
  u8 losses = 0;
  JSProto* owner = nullptr;
  JSVal targets[MAX_CALL_PIC] = {};
};
// Functions whose caches the compilation under way has read: its code may have pointers from them
struct JitUseLog {
  u32 stamp = 0, last = 0;
  std::vector<JSProto*> protos;
};
inline thread_local JitUseLog jitUseLog;
struct JitUseScope {
  u32 stamp = jitUseLog.stamp;
  std::vector<JSProto*> protos = std::move(jitUseLog.protos);
  JitUseScope() {
    jitUseLog.protos.clear();
    if (!++jitUseLog.last)
      jitUseLog.last = 1;
    jitUseLog.stamp = jitUseLog.last;
  }
  ~JitUseScope() {
    jitUseLog.stamp = stamp;
    jitUseLog.protos = std::move(protos);
  }
};
template <typename P>
[[gnu::always_inline]] inline P* jitUse(P* p) {
  p->jitSeen = true;
  if (p->singleClosure)
    p->singleClosure->flags |= CL_FOLDED;
  if (jitUseLog.stamp && p->jitUseStamp != jitUseLog.stamp) {
    p->jitUseStamp = jitUseLog.stamp;
    jitUseLog.protos.push_back(const_cast<JSProto*>(p));
  }
  return p;
}
struct UpvalDesc {
  bool inLocal = false;
  u32 idx = 0;
};
// The names that an eval declares in the function around it: properties of an object that is looked up like one of `with`
inline constexpr const char* kEvalVars = "\x01vars$";
struct EvalVars {
  std::unordered_set<std::string> names;  // those of this eval
  std::string object;                     // the binding with the object
  bool skip = false;                      // no later eval can add names that this code has to see
};
// Code of eval() and Function() for the next time that the same text comes to the same place
struct EvalCode {
  JSProto* code = nullptr;
  const JSProto* from = nullptr;  // the function with the eval(), none for Function()
  u32 site = 0;                   // in that function, or the scope of Function()
  u32 referrer = ~0u;
  std::vector<std::string> names;  // around the eval(), with those that had no value
  std::vector<bool> tdz;
  bool hasVars = false;
  std::vector<std::string> vars;  // that this eval() adds to the function
  bool used = true;               // since functions were collected
};
struct ForLoopHint {
  u32 headerPc = 0, bodyPc = 0, stepPc = 0, endPc = 0;
  u32 ivLocal = 0, boundLocal = UINT32_MAX, stepLocal = UINT32_MAX;
  bool isLe = false;
  i32 stepConst = 1;
  double boundConst = 0.0;
  bool isForOf = false;
  u32 iterLocal = UINT32_MAX, elemLocal = UINT32_MAX;
  u32 boundUpval = UINT32_MAX;
};

struct EvalBinding {
  std::string name;
  bool inLocal = false;
  bool isLexical = false;
  u32 idx = 0;
  u32 withs = 0;   // objects of `with` that come before it
  u8 isConst = 0;  // as FnCtx::localIsConst
};
// What a private name of a class stands for. Methods and accessors are in an object that the class has once, and the
// instances, or the constructor for static ones, have that object in the slot `brand`
struct PrivName {
  enum Kind : u8 { Field, Method, Accessor } kind = Field;
  u32 pid = 0, setter = 0;  // setter of a method: its message for an assignment
  u32 brand = 0;
};
struct EvalSite {
  bool once = false;               // runs at most once in a call, and is the only one that the function has so far
  std::vector<std::string> withs;  // names of the bindings with the objects of `with`, innermost first
  bool isStrict = false;
  bool isGlobal = false;
  u8 allowed = 0;  // what the code around allows, see Parser::Allowed
  std::vector<EvalBinding> bindings;
  std::unordered_map<std::string, PrivName> privPids;
};

struct SwitchTable {
  i32 minVal = 0;
  u32 defPc = 0;
  bool isCharSwitch = false;
  std::vector<u32> targets;
  std::vector<u32> uniqueTargets;
};

struct ReEngine;
// Strings of a source, each of them once
struct AstName {
  std::string text;
  size_t hash = 0;
  u32 id = ~0u;
};
// add() changes nothing for a string that is there: threads that read functions of one program again share its names
struct NameTable {
  struct Slot {
    u32 id1, hash;  // id + 1, and the upper half of the hash: most other names are told apart without reading them
  };
  std::deque<AstName> names;
  std::vector<Slot> table;  // by hash
  size_t slotOf(std::string_view s, size_t hash) const {
    size_t i = hash & (table.size() - 1);
    while (table[i].id1 && (table[i].hash != (u32)((u64)hash >> 32) || names[table[i].id1 - 1].text != s))
      i = (i + 1) & (table.size() - 1);
    return i;
  }
  const AstName* add(std::string_view s);
};
// A string of the syntax tree, which one of its tables holds
struct AstStr {
  const AstName* n = &kNone;
  static const AstName kNone, kThis, kNewTarget;
  const std::string& s() const { return n->text; }
  operator const std::string&() const { return n->text; }
  operator std::string_view() const { return n->text; }
  bool empty() const { return n->text.empty(); }
  size_t size() const { return n->text.size(); }
  char operator[](size_t i) const { return n->text[i]; }
  friend bool operator==(const AstStr& a, const AstStr& b) { return a.n == b.n || a.n->text == b.n->text; }
  friend bool operator!=(const AstStr& a, const AstStr& b) { return !(a == b); }
  friend bool operator==(const AstStr& a, std::string_view b) { return a.n->text == b; }
  friend bool operator!=(const AstStr& a, std::string_view b) { return a.n->text != b; }
  friend bool operator==(std::string_view a, const AstStr& b) { return a == b.n->text; }
  friend bool operator!=(std::string_view a, const AstStr& b) { return a != b.n->text; }
};
inline AstName nameOutside(const char* s) { return {s, std::hash<std::string_view>()(s), ~0u}; }  // of no table
inline const AstName AstStr::kNone = nameOutside(""), AstStr::kThis = nameOutside("<this>"), AstStr::kNewTarget = nameOutside("<new.target>");
// The memory of a syntax tree, which is given back in one step
struct AstArena {
  struct Block {
    std::unique_ptr<char[]> mem;
    size_t size;
  };
  struct Mark {
    size_t block = 0, used = 0;
  } at;
  std::vector<Block> blocks;
  void* alloc(size_t n) {
    n = (n + alignof(std::max_align_t) - 1) & ~(alignof(std::max_align_t) - 1);
    while (at.block < blocks.size() && at.used + n > blocks[at.block].size)
      at = {at.block + 1, 0};
    if (at.block == blocks.size()) {
      const size_t size = std::max(n, blocks.empty() ? (size_t)4096 : std::min<size_t>(blocks.back().size * 2, 1 << 20));
      blocks.push_back({std::unique_ptr<char[]>(new char[size]), size});
    }
    void* const p = blocks[at.block].mem.get() + at.used;
    at.used += n;
    return p;
  }
  template <typename T>
  T* make() {
    static_assert(std::is_trivially_destructible_v<T>, "nothing destroys it");
    return new (alloc(sizeof(T))) T();
  }
};
template <typename T>
struct AstVec {
  T* data = nullptr;
  u32 n = 0, cap = 0;
  AstVec() = default;
  AstVec(T* one, u32 count) : data(one), n(count), cap(count) {}
  void add(AstArena& mem, const T& v) {
    static_assert(std::is_trivially_copyable_v<T> && std::is_trivially_destructible_v<T>, "nothing destroys it");
    if (n == cap) {
      T* const to = (T*)mem.alloc(sizeof(T) * (cap = cap ? cap * 2 : 4));
      if (n)
        memcpy((void*)to, (const void*)data, sizeof(T) * n);
      data = to;
    }
    new (data + n++) T(v);
  }
  size_t size() const { return n; }
  bool empty() const { return !n; }
  T* begin() const { return data; }
  T* end() const { return data + n; }
  T& operator[](size_t i) const { return data[i]; }
  T& front() const { return data[0]; }
  T& back() const { return data[n - 1]; }
};

// Names of a source and what LazyScan knows of them at its current position
struct LazyNames : NameTable {
  std::string hiddenPrefix;  // see Parser
  bool hostScript = false, module = false;
  std::vector<u32> declared;           // number of open scopes with the name
  std::vector<u32> lexFunc, lexScope;  // function and scope of the innermost let, const or class
  std::vector<u32> fnScope;            // last scope with a function of that name
  std::vector<u8> freeUse;             // 1=used, 2=assigned
  u32 serial = 0;
  u32 known(u32 id) {
    if (id >= declared.size()) {
      const size_t n = std::max(names.size(), declared.size() * 2);
      declared.resize(n);
      lexFunc.resize(n);
      lexScope.resize(n);
      fnScope.resize(n);
      freeUse.resize(n);
    }
    return id;
  }
  u32 id(const std::string& s) { return known(add(s)->id); }
  u32 id(const AstStr& s) { return s.n->id < names.size() && &names[s.n->id] == s.n ? known(s.n->id) : id(s.s()); }
};
// A function body that was parsed for its errors and free names only, the first call compiles it
struct LazyBody {
  struct FreeName {
    u32 id : 31;
    u32 assigned : 1;
  };
  u32 off = 0, end = 0;
  u32 line = 1, endLine = 1;
  size_t lineStart = 0, endLineStart = 0;
  bool strict = false;      // has the directive
  bool strictKeep = false;  // to compile at once in strict code, which has an error there
  bool isAsync = false, isGen = false;
  bool concise = false;     // the expression of an arrow function
  bool withParams = false;  // the parameters have patterns or defaults, and are read again as well
  u32 parOff = 0, parLine = 1;
  size_t parLineStart = 0;
  std::shared_ptr<LazyNames> names;
  std::vector<FreeName> freeNames;
  std::vector<std::shared_ptr<const LazyBody>> inner;
};
struct LazyFuncInfo {
  std::shared_ptr<const std::string> srcBuf;
  std::shared_ptr<const LazyBody> body;
  std::vector<u32> paramNames, upvalNames;  // ids in body->names, ~0 for a pattern
  std::vector<u8> upvalIsConst;
  std::vector<bool> upvalMayTdz;
  bool hasRest = false;
  bool isStrict = false;
};

inline void putVarint(std::vector<u8>& out, u32 v) {
  for (; v >= 0x80; v >>= 7)
    out.push_back((u8)(v | 0x80));
  out.push_back((u8)v);
}
inline u32 getVarint(const std::vector<u8>& in, size_t& at) {
  u32 v = 0;
  for (int shift = 0; at < in.size(); shift += 7) {
    const u8 b = in[at++];
    v |= (u32)(b & 0x7f) << shift;
    if (!(b & 0x80))
      break;
  }
  return v;
}
inline u32 zigzag(i32 v) { return ((u32)v << 1) ^ (u32)(v >> 31); }
inline i32 unzigzag(u32 v) { return (i32)(v >> 1) ^ -(i32)(v & 1); }

// The private names of one evaluation of a class: as many ids as those that its text has from `text` on, from `base` on.
// They are free again when no function with them is left
struct PrivSet {
  struct Unused {
    u32 text, base, count;
  };
  std::vector<Unused>& unused;  // JSRuntime::unusedPrivSets
  const u32 text, base, count;
  const std::shared_ptr<PrivSet> outer;  // of the classes around it
  PrivSet(std::vector<Unused>& u, u32 t, u32 b, u32 n, std::shared_ptr<PrivSet> o) : unused(u), text(t), base(b), count(n), outer(std::move(o)) {}
  PrivSet(const PrivSet&) = delete;
  PrivSet& operator=(const PrivSet&) = delete;
  ~PrivSet() { unused.push_back({text, base, count}); }
  u32 named(u32 pid) const { return pid - text < count ? base + (pid - text) : pid; }
};

struct JSProto {
  std::string name;  // as shown in stack traces, `K.m` for a method of a class
  u32 nameOff = 0;   // start of the `name` property in it
  std::string_view jsName() const { return std::string_view(name).substr(nameOff); }
  std::shared_ptr<const std::string> sourceBuf;
  u32 sourceOff = 0, sourceLen = 0;
  bool isHostScript = false;  // see Parser::hostScript
  std::string_view sourceView() const {
    if (!sourceBuf || sourceLen == 0 || sourceOff >= sourceBuf->size())
      return {};
    size_t len = std::min<size_t>(sourceLen, sourceBuf->size() - sourceOff);
    return std::string_view(*sourceBuf).substr(sourceOff, len);
  }
  std::string fileName;
  u32 scope = 0;       // its global object, see ScriptScope
  u32 callScope = 0;   // the same, or kAnyScope for functions of the host, which work for their caller
  u32 referrer = ~0u;  // name of the script or module that import() in this function starts from, see referrerName()
  u32 startLine = 1, startCol = 1;
  u32 length = 0;  // the property: parameters before the first one with a default
  u32 id = 0, nparams = 0, nlocals = 0, callCount = 0, closureCount = 0;
  JSProto *plainCtor = nullptr, *plainOf = nullptr;  // see takePlainCtor()
  bool isArrow = false, isMethod = false, isCtor = false, isDerivedCtor = false, isDefaultDerivedCtor = false, hasRest = false, hasArguments = false, hasNonSimpleParams = false, usesNewTarget = false, usesUserNewTarget = false, isStrict = false;
  bool hasTry = false, hasLoops = false, hasHoClosure = false;
  bool isAsync = false, isGen = false;
  bool bindsAtCall = false;  // a generator whose parameters run code: the call goes up to the first Yield, which has aux 1
  bool neverWaits = false;  // asynchronous without await: an ordinary function that returns a promise, see emitSettled()
  bool suspends() const { return isGen || (isAsync && !neverWaits); }
  bool jitTried = false, jitGenTried = false, isLazy = false;
  bool jitAlone = false, jitTooLarge = false;  // too large to compile: with the functions it calls, by itself
  std::unique_ptr<LazyFuncInfo> lazy;
  u32 genSteps = 0;
  std::vector<u32> genLoops;    // the loops at which the next jitGen can be entered
  std::vector<u32> genEntries;  // those of the present one
  u32 hoistBails = 0;
  u32 nonNumParamMask = 0;
  u32 nonIntParamMask = 0;
  u32 nonNumArrParamMask = 0;
  bool noHoistObj = false, hoistRetried = false, isIife = false, noSpecDeopt = false, sawNonObjThis = false, sawTaOob = false;
  std::vector<u8> globalsChange;  // by instruction: 1 where a global can have changed since the function was entered, see FoldTrack
  u8 staleEntry = 0;              // direct calls enter it after such a change: 1 it looks at its entry, 2 it cannot
  u8 deoptCount = 0;
  std::vector<JSProto*> batchCallers;
  u32 elideArgsLocal = UINT32_MAX, forwardCtorPropId = UINT32_MAX, forwardCtorSelfUv = UINT32_MAX, derivedThisLocal = UINT32_MAX;
  bool forwardCtorStatic = false;
  u64 constUpvalMask = 0, iifeConstUpvalMask = 0;
  u64 sharedConstUvWatchedMask = 0;
  std::vector<Upval*> sharedUpvals;
  static inline Upval* kMultiUpval() { return reinterpret_cast<Upval*>((uintptr_t)1); }
  inline Upval* constUpval(u32 u) const {
    if (singleClosure && u < singleClosure->nupvals && singleClosure->upvals[u]) {
      jitUse(this);
      return singleClosure->upvals[u];
    }
    if (u < sharedUpvals.size()) {
      Upval* uv = sharedUpvals[u];
      if (uv && uv != kMultiUpval()) {
        jitUse(this);
        return uv;
      }
    }
    return nullptr;
  }
  std::vector<u32> mappedArgSlots;
  JSClosure* singleClosure = nullptr;
  bool singleClosurePinned = false;
  bool singleClosureSpec = false;
  mutable bool jitSeen = false;  // the compiler read its caches
  bool jitLost = false;          // during a collection: something in them is gone
  mutable u32 jitUseStamp = 0;
  u32 jitRunStamp = 0;  // jitRunNo if code on the stack has pointers from its caches
  u32 liveStamp = 0;    // see JSRuntime::dropDeadFunctions()
  // A function that evaluates a class with private names, whose ids are these. All after the first get a copy of it
  u32 privBase = 0, privCount = 0;
  bool isClassEval = false, classEvalRan = false;
  std::shared_ptr<PrivSet> privSet;  // of a copy, and of the functions in it
  bool held = false;    // the program itself, for who compiled it: has no closure yet
  bool noArrHdrMut = false;
  std::vector<BcInst> code;
  std::vector<double> nums;
  std::vector<JSVal> vals;
  std::vector<std::vector<u32>> objLits;
  std::vector<u32> objLitShapes;
  std::vector<std::pair<std::string, std::string>> regexLits;
  struct RegexLitCache {
    std::shared_ptr<ReEngine> eng;
    bool flags[8];
  };
  std::vector<RegexLitCache> regexLitCache;
  std::vector<UpvalDesc> upvalDescs;
  std::vector<JSProto*> subProtos;
  std::vector<PropIC> propICs;
  std::vector<ElemIC> elemICs;
  std::vector<CallIC> callICs;
  struct CalleeText {
    u32 off = 0, end = 0;
  };
  // Where the instructions that can throw are in sourceBuf: pairs of differences to the entry before, as varints. An
  // instruction without an entry has the one before
  std::vector<u8> places;
  std::vector<CalleeText> callees;         // by call IC: where the expression of the callee is in sourceBuf, or in calleeBuf
  std::unique_ptr<std::string> calleeBuf;  // of code without sourceBuf
  std::vector<ForLoopHint> loops;
  std::vector<std::vector<u32>> splits;  // other places of the name that may hold cells at a StoreLocal: it ends the values in splits[aux - 1]
  std::vector<SwitchTable> switches;
  std::vector<EvalSite> evalSites;
  struct OsrState {
    std::unordered_map<u32, u32> backedgeHits;
    std::unordered_map<u32, JitOsrFn> osrEntries;
    std::unordered_set<u32> osrTried;
    u32 exits = 0;  // how often the function was left after code had been made for its loops
  };
  std::unique_ptr<OsrState> osr;
  u64 totalBackedges = 0;
  u32 osrThresh = 0;
  OsrState& ensureOsr() {
    if (!osr)
      osr = std::make_unique<OsrState>();
    return *osr;
  }
  void shrinkVectors();
  void resetCode();
  // Offset in sourceBuf of the instruction at `pc`, ~0u if it is not known
  u32 placeAt(u32 pc) const {
    u32 off = ~0u, at = 0, cur = 0;
    for (size_t i = 0; i < places.size();) {
      at += getVarint(places, i);
      if (at > pc)
        break;
      off = cur += (u32)unzigzag(getVarint(places, i));
    }
    return off;
  }
  JitEntryFn jitEntry = nullptr;
  // The try of the function in the order of their PushTry. Number 0 is none, number i + 1 is tryRegions[i]
  struct TryRegion {
    u32 pushPc, catchPc, outer, depth;  // outer: the number of the one around it; depth: how many there are with it
  };
  std::vector<TryRegion> tryRegions;
  u32 tryDepth(u32 region) const { return region ? tryRegions[region - 1].depth : 0; }
  u8 jitTryOk = 2;  // JSRuntime::canJitTry(), 2: not asked yet
  JitGenFn jitGen = nullptr;
  bool hasJitCode() const { return jitEntry || jitGen; }
  u32 jitGenStack = 0;  // the most operands that wait below the value of a yield or await
  void* jitFast = nullptr;
  u32 jitFastKey = 0;  // 0=not fast-callable; else (nparams+1) | (jitCanAlloc ? 0x80000000u : 0u)
  inline void updateJitFastKey() {
    jitFastKey = (jitFast && jitFastFixed && !isCtor && !hasTry && nparams <= 6u)
                     ? ((nparams + 1u) | (jitCanAlloc ? 0x80000000u : 0u))
                     : 0u;
  }
  bool jitFastFixed = false;
  bool jitCanAlloc = true;
  bool jitNoProtoMut = false;
  bool jitNoShapeMut = false;
  bool jitTier3Tried = false;
  bool sawStrAdd = false;
  bool sawNonNumArith = false;
  bool sawNonNumCmp = false;
  bool hasUnpinnedVals = false;
  bool minorDirty = false;
  bool inRootProtos = false;
  u8 jitTier = 0;
  u8 icRecompiles = 0;
  u16 icMisses = 0;
  u32 tier1Hits = 0;
  u32 jitTier2Ms = 0;  // ms since rt.startTimeMs when Tier 2 was first installed
  u32 icGen = 0;
  u32 jitProtoEpoch = 0;
  u32 lastDeoptPc = UINT32_MAX;
  // Of a function with many captures that are all captures of the function around it: its last closure, which closure
  // made it, and JSRuntime::gcRuns then
  JSClosure *lastClosure = nullptr, *lastMaker = nullptr;
  size_t lastMadeAt = 0;
  u32 correctedNo = 0;  // JSRuntime::jitNo when code was left last: older code does not know why
  u8 asyncQueued = 0;
  JitEntryFn baselineEntry = nullptr;
  void* baselineFast = nullptr;
  bool baselineFastFixed = false;
  VmDeoptState deoptState;
  inline void preserveBaseline(u64 epoch) {
    if (jitEntry && (!baselineEntry || deoptState.baselineEpoch != epoch)) {
      baselineEntry = jitEntry;
      baselineFast = jitFast;
      baselineFastFixed = jitFastFixed;
      deoptState.baselineEpoch = epoch;
    }
  }
};

// The call that gets the closure made at pc as its last argument, or before one simple value as in reduce(f, 0); else 0
inline u32 callOfClosure(const JSProto* p, u32 pc) {
  const auto op = [&](u32 k) { return k < (u32)p->code.size() ? p->code[k].op : BcOp::Ret; };
  const auto isCall = [&](u32 k) { return op(k) == BcOp::CallMethod || op(k) == BcOp::CallVal; };
  if (isCall(pc + 1))
    return pc + 1;
  switch (op(pc + 1)) {
  case BcOp::NewArr:
    if (p->code[pc + 1].imm)
      return 0;
    [[fallthrough]];
  case BcOp::PushNum:
  case BcOp::PushVal:
  case BcOp::PushThis:
  case BcOp::LoadLocal:
  case BcOp::LoadUpval:
    return isCall(pc + 2) && p->code[pc + 2].aux >= 2 ? pc + 2 : 0;
  default:
    return 0;
  }
}

struct JitBundle {
  JitImage img;
  Obj obj;
};
// The frame table of an image, for the unwinder
struct JitFrames {
  Vec<u8> eh;
  ~JitFrames() {
#ifdef JS_UNWIND
    if (eh.n)
      __deregister_frame(eh.p);
#endif
  }
  void add([[maybe_unused]] const JitImage& img, [[maybe_unused]] Obj& o, [[maybe_unused]] ObjTarget& T) {
#ifdef JS_UNWIND
    Vec<Pair<u32, u32>> starts;
    buildEhFrame(o, T, eh, starts);
    for (const auto& s : starts) {
      const uintptr_t at = (uintptr_t)img.func(o, s.second);
      memcpy(eh.p + s.first, &at, sizeof at);
    }
    __register_frame(eh.p);
#endif
  }
};
// Where code is from: at `off` of the source of a function (~0: its start), inlined at the place parent - 1
struct CodePlace {
  const JSProto* proto = nullptr;
  u32 off = ~0u, parent = 0;
};
struct JitCode {
  std::vector<u32> genLoops;  // of a generator: JSProto::genEntries
  static constexpr u32 NO_PLACE = 1;  // a call whose frame does not count; Loc::line of the others is their place + 2
  struct Places {
    std::vector<CodePlace> places;
    std::vector<std::pair<u32, u32>> rows;  // from this offset of the code on: place + 1, or 0
  };
  std::vector<CodePlace> lowered;    // until the code is made
  // By function of the module: from which instruction on calls have which place + 1
  std::vector<std::pair<IRFunc*, std::vector<std::pair<u32, u32>>>> marks;
  std::array<u32, 2> toInterpreter{};  // helpers that go on with the activation of their caller
  [[gnu::cold]] void finishIr(IRModule& M, bool verify);
  std::vector<const JSProto*> from;  // the functions of the places in `packed`: places, then rows, as varints
  std::vector<u8> packed;
  std::unique_ptr<Places> unpacked;  // for the first error
  std::unique_ptr<JitFrames> frames;
  Obj* obj = nullptr;
  [[gnu::cold]] void packPlaces(const IRModule& M, Obj& o);
  [[gnu::cold]] const Places& placeTable();
  std::vector<JSProto*> uses;                  // whose caches it has pointers from
  std::vector<JSProto*> holds;                 // whose addresses it has, or that it calls
  std::vector<std::pair<JSProto*, u32>> made;  // functions it is the code of, and their jitProtoEpoch
  const JitImage* img = nullptr;               // null until it is installed
  u32 no = 0;                                  // JSRuntime::jitNo when it was lowered
};
// An object on the stack whose destructor runs also when an error passes its frame, which longjmp() alone would not do
struct Unwind {
  Unwind* prev = nullptr;
  void* obj = nullptr;
  void (*destroy)(void*) = nullptr;
};
inline Unwind*& unwindTopOf(JSRuntime* rt);
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpragmas"
#pragma GCC diagnostic ignored "-Wdangling-pointer"  // the destructor takes it out again
inline void failed(void*) {}  // overloaded for what has to undo more
template <typename T>
struct OnFrame : T {
  template <typename... A>
  explicit OnFrame(JSRuntime* r, A&&... a) : T(std::forward<A>(a)...), rt(r) {
    if (!rt)
      return;
    link = {unwindTopOf(rt), this, [](void* p) {
              failed(static_cast<T*>(static_cast<OnFrame*>(p)));
              static_cast<OnFrame*>(p)->~OnFrame();
            }};
    unwindTopOf(rt) = &link;
  }
  OnFrame(const OnFrame&) = delete;
  OnFrame& operator=(const OnFrame&) = delete;
  template <typename V>
  OnFrame& operator=(V&& v) {
    T::operator=(std::forward<V>(v));
    return *this;
  }
  ~OnFrame() {
    if (rt)
      unwindTopOf(rt) = link.prev;
  }

private:
  JSRuntime* rt;
  Unwind link;
};
#pragma GCC diagnostic pop
struct JSGenObj;
struct ErrFrame {
  jmp_buf env;
  JSGenObj* gen = nullptr;  // whose try are not frames of their own
  const JSProto* jit = nullptr;  // the same for compiled code of this function,
  u32 jitRegion = 0;             // which is in this one of its tryRegions
  Unwind* savedUnwind = nullptr;
  ErrFrame* prev = nullptr;
  GcFrame* savedGcTop = nullptr;
  uintptr_t savedJitOuter = 0;
  void* savedLoops = nullptr;
  JSClosure* savedNativeCl = nullptr;
  size_t savedVTop = 0;
  size_t savedCallDepth = 0;
  u32 savedRecDepth = 0;
  size_t savedJoinDepth = 0, savedJsonDepth = 0, savedGenDepth = 0;
  u32 savedJsonStringifyDepth = 0;
  void* savedWasmTrap = nullptr;
  void* savedWasmExn = nullptr;
  u32 savedWasmCallDepth = 0;
  u32 catchPc = 0;
  u32 savedCompileReferrer = ~0u;
  u32 savedCompileScope = 0;
  u32 savedCurScope = 0;
  void* savedScopeTop = nullptr;
};

struct Accessor {
  JSVal getter = JS_UNDEF, setter = JS_UNDEF;
};

inline uint32_t jsValHash(JSVal v) {
  if (isTag(v, TAG_STR))
    return jsStrHash(asPtr<JSString>(v)) ^ 0x9e3779b9u;
  if (isBigInt(v)) {
    if (v == JS_BIGINT_ZERO)
      return 0x517cc1b7u;
    JSBigInt* b = asBigIntPtr(v);
    uint32_t h = b->neg ? 0x811c9dc5u : 0x27d4eb2du;
    for (u32 i = 0; i < b->len; i++)
      h = (h ^ b->limbs[i]) * 16777619u;
    return h;
  }
  if (isNum(v)) {
    double d = asNum(v);
    if (d == 0.0)
      v = 0;
    else if (std::isnan(d))
      v = 0x7ff8000000000000ULL;
  }
  v ^= v >> 32;  // a whole number has all its bits in the upper half. emitHashProbe0() does the same
  uint64_t x = v * 0x9e3779b97f4a7c15ULL;
  return (uint32_t)(x ^ (x >> 32));
}
inline bool jsStrEqual(const JSString* sa, const JSString* sb) {
  if (sa == sb)
    return true;
  if (sa->len != sb->len)
    return false;
  if ((sa->flags & sb->flags & STR_HAS_HASH) && sa->hash != sb->hash)
    return false;
  if (sa->len == 0)
    return true;
  if (sa->len <= STR_INLINE_MAX) {
    uint64_t a0, a1, a2, b0, b1, b2;
    memcpy(&a0, sa->inlineBuf, 8);
    memcpy(&a1, sa->inlineBuf + 8, 8);
    memcpy(&a2, sa->inlineBuf + 16, 8);
    memcpy(&b0, sb->inlineBuf, 8);
    memcpy(&b1, sb->inlineBuf + 8, 8);
    memcpy(&b2, sb->inlineBuf + 16, 8);
    return ((a0 ^ b0) | (a1 ^ b1) | (a2 ^ b2)) == 0;
  }
  if (__builtin_expect(sa->flags & STR_ROPE, 0))
    jsStrFlattenMalloc(const_cast<JSString*>(sa));
  if (__builtin_expect(sb->flags & STR_ROPE, 0))
    jsStrFlattenMalloc(const_cast<JSString*>(sb));
  return memcmp(sa->data, sb->data, sa->len) == 0;
}
// Below, equal to or above 0, by the units of UTF-16. Short texts lie in the string itself, with zeros behind them
inline int jsStrOrder(const JSString* a, const JSString* b) {
  if (!(a->flags & b->flags & STR_ASCII) || a->len > STR_INLINE_MAX || b->len > STR_INLINE_MAX)
    return utf16Compare(strView(a), strView(b));
  for (u32 i = 0; i < sizeof(a->inlineBuf); i += 8) {
    u64 x, y;
    memcpy(&x, a->inlineBuf + i, 8);
    memcpy(&y, b->inlineBuf + i, 8);
    if (x != y) {
#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ != __ORDER_BIG_ENDIAN__
      x = __builtin_bswap64(x);
      y = __builtin_bswap64(y);
#endif
      return x < y ? -1 : 1;
    }
  }
  return (int)a->len - (int)b->len;
}
inline bool jsSameValueZero(JSVal a, JSVal b) {
  if (a == b)
    return true;
  if (isNum(a) && isNum(b)) {
    double da = asNum(a), db = asNum(b);
    return da == db || (std::isnan(da) && std::isnan(db));
  }
  if (isTag(a, TAG_STR) && isTag(b, TAG_STR))
    return jsStrEqual(asPtr<JSString>(a), asPtr<JSString>(b));
  if (isBigInt(a) && isBigInt(b)) {
    if (a == JS_BIGINT_ZERO || b == JS_BIGINT_ZERO)
      return a == b;
    JSBigInt *ba = asBigIntPtr(a), *bb = asBigIntPtr(b);
    return ba->neg == bb->neg && ba->len == bb->len &&
           (ba->len == 0 || memcmp(ba->limbs, bb->limbs, ba->len * sizeof(uint32_t)) == 0);
  }
  return false;
}
inline bool jsSameValue(JSVal a, JSVal b) {
  if (isNum(a) && isNum(b))
    return a == b || (std::isnan(asNum(a)) && std::isnan(asNum(b)));
  return jsSameValueZero(a, b);
}
struct JSMapEntry {
  JSVal first;
  JSVal second;
};
static_assert(std::is_standard_layout_v<JSMapEntry>, "JSMapEntry must be standard layout");
static_assert(sizeof(JSMapEntry) == 16, "JSMapEntry must be 16 bytes");
inline JSVal orderedKeyOf(JSVal e) { return e; }
inline JSVal orderedKeyOf(const JSMapEntry& e) { return e.first; }

template <class Entry>
struct JSOrderedHash {
  static constexpr u32 B_EMPTY = 0, B_TOMB = ~0u;
  Entry* entries = nullptr;
  uint8_t* alive = nullptr;
  u32* buckets = nullptr;
  u32 entLen = 0, entCap = 0;
  u32 bktCap = 0, bktMask = 0;
  u32 count = 0, used = 0;
  mutable u32 lastIdx = ~0u;
  // Serial numbers of the entries, in the order they came: those of the first ones, kept when entries move, then from
  // tailSerial on
  u64 tailSerial = 0, epoch = 0;
  std::vector<u64> serials;
  bool iterated = false;

  JSOrderedHash() = default;
  ~JSOrderedHash() {
    std::free(entries);
    std::free(alive);
    std::free(buckets);
  }
  JSOrderedHash(const JSOrderedHash&) = delete;
  JSOrderedHash& operator=(const JSOrderedHash&) = delete;

  bool ensureEnt(u32 need) {
    if (need <= entCap)
      return true;
    u32 nc = entCap ? entCap * 2 : 16u;
    while (nc < need)
      nc *= 2;
    auto* ne = (Entry*)std::realloc(entries, nc * sizeof(Entry));
    if (!ne)
      return false;
    entries = ne;
    auto* na = (uint8_t*)std::realloc(alive, nc * sizeof(uint8_t));
    if (!na)
      return false;
    alive = na;
    tableGrowth += (nc - entCap) * (sizeof(Entry) + 1);
    entCap = nc;
    return true;
  }
  // Whether one more entry fits, asked where memory may run out
  bool room() {
    if (count < (1u << 22))
      return true;
    return count < (1u << 28) && ensureEnt(entLen + 1) && ((used + 1) * 4 < bktCap * 3 || rehash(count * 4 >= bktCap ? (size_t)bktCap * 2 : (size_t)bktCap));
  }
  size_t bytes() const { return entCap * (sizeof(Entry) + 1) + bktCap * sizeof(u32) + serials.capacity() * sizeof(u64); }
  u64 serialOf(u32 i) const { return i < serials.size() ? serials[i] : tailSerial + (i - serials.size()); }
  TableCursor begin() {
    iterated = true;
    return {serialOf(0), epoch, 0};
  }
  // Index of the next entry, or ~0u at the end, where entries can still be added
  u32 next(TableCursor& c) const {
    if (c.epoch != epoch) {
      const auto it = std::lower_bound(serials.begin(), serials.end(), c.serial);
      c.idx = (u32)(it - serials.begin()) + (it == serials.end() && c.serial > tailSerial ? (u32)(c.serial - tailSerial) : 0);
      c.epoch = epoch;
    }
    while (c.idx < entLen && !alive[c.idx])
      c.idx++;
    c.serial = serialOf(c.idx);
    if (c.idx >= entLen)
      return ~0u;
    c.serial++;
    return c.idx++;
  }
  void compact() {
    u32 w = 0;
    if (iterated) {
      std::vector<u64> kept;
      kept.reserve(count);
      for (u32 i = 0; i < entLen; i++)
        if (alive[i])
          kept.push_back(serialOf(i));
      tailSerial = serialOf(entLen);
      serials = std::move(kept);
      epoch++;
    }
    for (u32 i = 0; i < entLen; i++) {
      if (alive[i]) {
        if (w != i)
          entries[w] = entries[i];
        alive[w] = 1;
        w++;
      }
    }
    entLen = w;
    lastIdx = ~0u;
  }
  bool rehash(size_t ncap) {
    u32 nc = (u32)ncap;
    auto* nb = (u32*)std::calloc(nc, sizeof(u32));
    if (!nb)
      return false;
    if (entLen >= 64 && count * 2 <= entLen)
      compact();
    std::free(buckets);
    tableGrowth += nc > bktCap ? (nc - bktCap) * sizeof(u32) : 0;
    buckets = nb;
    bktCap = nc;
    bktMask = nc - 1;
    used = 0;
    lastIdx = ~0u;
    for (u32 i = 0; i < entLen; i++) {
      if (!alive[i])
        continue;
      u32 slot = jsValHash(orderedKeyOf(entries[i])) & bktMask;
      while (buckets[slot] != B_EMPTY)
        slot = (slot + 1) & bktMask;
      buckets[slot] = i + 1;
      used++;
    }
    return true;
  }
  int64_t findIdx(JSVal k) const {
    if (!bktCap)
      return -1;
    if (lastIdx < entLen && alive[lastIdx] && jsSameValueZero(orderedKeyOf(entries[lastIdx]), k))
      return (int64_t)lastIdx;
    u32 slot = jsValHash(k) & bktMask;
    for (;;) {
      u32 b = buckets[slot];
      if (b == B_EMPTY)
        return -1;
      if (b != B_TOMB && jsSameValueZero(orderedKeyOf(entries[b - 1]), k)) {
        lastIdx = b - 1;
        return (int64_t)(b - 1);
      }
      slot = (slot + 1) & bktMask;
    }
  }
  bool has(JSVal k) const { return findIdx(k) >= 0; }
  void insertEntry(const Entry& entIn) {
    Entry ent = entIn;
    JSVal k = orderedKeyOf(ent);
    if (k == 0x8000000000000000ULL) {
      k = 0;
      if constexpr (std::is_same_v<Entry, JSVal>)
        ent = 0;
      else
        ent.first = 0;
    }
    if (lastIdx < entLen && alive[lastIdx] && jsSameValueZero(orderedKeyOf(entries[lastIdx]), k)) {
      if constexpr (!std::is_same_v<Entry, JSVal>)
        entries[lastIdx].second = ent.second;
      return;
    }
    if (!bktCap)
      rehash(16);
    else if ((used + 1) * 4 >= bktCap * 3)
      rehash(count * 4 >= bktCap ? (size_t)bktCap * 2 : (size_t)bktCap);
    u32 slot = jsValHash(k) & bktMask, firstTomb = ~0u;
    for (;;) {
      u32 b = buckets[slot];
      if (b == B_EMPTY) {
        u32 dst = firstTomb != ~0u ? firstTomb : slot;
        if (firstTomb == ~0u)
          used++;
        ensureEnt(entLen + 1);
        buckets[dst] = entLen + 1;
        entries[entLen] = ent;
        alive[entLen] = 1;
        lastIdx = entLen;
        entLen++;
        count++;
        return;
      }
      if (b == B_TOMB) {
        if (firstTomb == ~0u)
          firstTomb = slot;
      } else if (jsSameValueZero(orderedKeyOf(entries[b - 1]), k)) {
        lastIdx = b - 1;
        if constexpr (!std::is_same_v<Entry, JSVal>)
          entries[b - 1].second = ent.second;
        return;
      }
      slot = (slot + 1) & bktMask;
    }
  }
  void set(JSVal k, JSVal v) {
    static_assert(!std::is_same_v<Entry, JSVal>);
    insertEntry(JSMapEntry{k, v});
  }
  void add(JSVal k) {
    static_assert(std::is_same_v<Entry, JSVal>);
    insertEntry(k);
  }
  bool erase(JSVal k) {
    if (!bktCap)
      return false;
    u32 slot = jsValHash(k) & bktMask;
    for (;;) {
      u32 b = buckets[slot];
      if (b == B_EMPTY)
        return false;
      if (b != B_TOMB && jsSameValueZero(orderedKeyOf(entries[b - 1]), k)) {
        if (lastIdx == b - 1)
          lastIdx = ~0u;
        alive[b - 1] = 0;
        if constexpr (std::is_same_v<Entry, JSVal>)
          entries[b - 1] = JS_UNDEF;
        else
          entries[b - 1] = JSMapEntry{JS_UNDEF, JS_UNDEF};
        buckets[slot] = B_TOMB;
        count--;
        if (entLen >= 64 && count * 4 <= entLen) {
          size_t ncap = 16;
          while (ncap < (size_t)count * 2)
            ncap *= 2;
          rehash(ncap);
        }
        return true;
      }
      slot = (slot + 1) & bktMask;
    }
  }
  void clear() {
    tailSerial = serialOf(entLen);
    serials.clear();
    epoch++;
    entLen = 0;
    bktCap = bktMask = 0;
    std::free(buckets);
    buckets = nullptr;
    count = used = 0;
    lastIdx = ~0u;
  }
};
using JSMap = JSOrderedHash<JSMapEntry>;
using JSSet = JSOrderedHash<JSVal>;
static_assert(std::is_standard_layout_v<JSMap>, "JSMap must be standard layout");
static_assert(std::is_standard_layout_v<JSSet>, "JSSet must be standard layout");

struct ReEngine;
struct JSRegExp {
  bool global = false, icase = false, multiline = false, dotAll = false, sticky = false, hasIndices = false, unicode = false, unicodeSets = false;
  // A literal has its text and program in the code, all others in `own`
  struct Own {
    std::string pattern, flags;
    std::shared_ptr<ReEngine> compiled;
  };
  const std::string* litPat = nullptr;
  const std::string* litFlags = nullptr;
  ReEngine* rawCompiled = nullptr;
  std::unique_ptr<Own> own;
  u32 lastIndex = 0;
  // The flags, one after the other
  static constexpr size_t kFlags = 8;
  void setFlags(const bool* from) { std::memcpy(&global, from, kFlags); }
  Own& ownText() {
    if (!own)
      own = std::make_unique<Own>();
    return *own;
  }
  const std::string& patStr() const {
    static const std::string none;
    return litPat ? *litPat : own ? own->pattern : none;
  }
  const std::string& flagsStr() const {
    static const std::string none;
    return litFlags ? *litFlags : own ? own->flags : none;
  }
  ReEngine* engPtr() const { return rawCompiled ? rawCompiled : own ? own->compiled.get() : nullptr; }
};
static_assert(offsetof(JSRegExp, unicodeSets) - offsetof(JSRegExp, global) == JSRegExp::kFlags - 1);
struct JSDate {
  double ms = 0.0;
};
struct JSUrl : VmUrl {
  JSObject* paramsObj = nullptr;
};
struct JSUrlParams {
  std::vector<std::pair<std::string, std::string>> entries;
  JSObject* parentUrl = nullptr;
};
struct JSTextEncoder {
  u8 dummy = 0;
};
struct JSTextDecoder {
  std::string encoding = "utf-8";
  bool fatal = false;
  bool ignoreBOM = false;
  // Of a stream that goes on
  bool more = false, begun = false;
  utf8::Decoder state;
};
struct JSSymbol {
  std::string desc;
  bool hasDesc = false;
  u32 propId = 0;
};
struct PropMeta {
  bool writable = true, enumerable = true, configurable = true;
};
struct JSWeakMap {
  std::unordered_map<JSVal, JSVal> entries;
};
struct JSWeakSet {
  std::unordered_set<JSVal> entries;
};
struct JSDataView;
struct JSArrayBuffer {
  uint8_t* data = nullptr;
  u32 byteLen = 0;
  bool shared = false;
  u32 maxByteLen = 0;
  bool resizable = false;
  bool detached = false;
  bool external = false;
  bool manyViews = false;          // typed arrays; else `view` is the only one, if it still lives
  JSTypedArray* view = nullptr;
  std::vector<JSTypedArray*> views = {};  // with maxByteLength: all, and some that are gone
  JSDataView* dataViews = nullptr;
  // External data that the owner can make longer or shorter: resize() and grow() ask, other threads may have done it
  std::function<bool(u32)> hostResize = {};
  std::function<u32()> hostLength = {};
  std::vector<JSArrayBuffer*>* hostSized = nullptr;  // the list of its runtime, with hostLength
  JSObject* owner = nullptr;  // lives as long as the buffer
  void addView(JSTypedArray* t);
  bool has(const JSTypedArray* t) const {
    return (t->flags & GC_LIVE) && t->bufferObj && asNative<JSArrayBuffer, NK_ARRAYBUFFER>(t->bufferObj) == this;
  }
};
// byteOffset, byteLen and data are those of now, 0 out of bounds. Compiled code reads byteLen and data
struct JSDataView {
  JSObject* bufferObj = nullptr;
  u32 byteOffset = 0, byteLen = 0;
  uint8_t* data = nullptr;
  u32 viewOffset = 0, viewLen = 0;
  bool tracks = false, oob = false;
  JSArrayBuffer* buffer = nullptr;  // whose list it is in, until that is gone
  JSDataView *prev = nullptr, *next = nullptr;
  // Length and place on the buffer as it is now
  void place() {
    const u64 end = (u64)viewOffset + (tracks ? 0 : viewLen);
    oob = buffer->detached || end > buffer->byteLen;
    byteOffset = oob ? 0 : viewOffset;
    byteLen = oob ? 0 : tracks ? buffer->byteLen - viewOffset : viewLen;
    data = oob || !buffer->data ? nullptr : buffer->data + viewOffset;
  }
  void unlink() {
    if (!buffer)
      return;
    (prev ? prev->next : buffer->dataViews) = next;
    if (next)
      next->prev = prev;
  }
};
struct Upval;
// The exports of a module as the members of its namespace object, in the order of their names
struct JSModuleNs {
  std::vector<std::pair<u32, Upval*>> members;  // property id and cell
  std::unordered_map<u32, u32> at;              // place in them by property id
};
struct JSProxy {
  JSVal target = JS_UNDEF, handler = JS_UNDEF;
  bool revoked = false;
  bool isCallable = false;
  bool isSuper = false;                      // reference to `super`: access to the target, null too, with `handler` as this
  std::shared_ptr<JSModuleNs> ns = nullptr;  // is the namespace object of a module, without traps
  u32 globalOf = ~0u;                        // is the global object of this ScriptScope, without traps: see globalGet()
};
struct JSIntlNumFmt {
  std::string locale, unit;
  intl::NumberFormat format;
  JSVal bound = JS_UNDEF;  // what the getter `format` gave
};
struct JSIntlPluralRules {
  std::string locale, name;  // as it is shown, and in the data
  bool ordinal = false;
  std::string_view rules;
  intl::NumberFormat format;  // for its digits
};
struct JSIntlSegmenter {
  enum What : uint8_t { Characters, Words, Sentences };
  std::string locale;
  What what = Characters;
};
struct JSIntlSegments {
  JSVal text = JS_UNDEF;
  size_t from = 0, to = 0, unit = 0, unitBehind = 0;  // the last segment in bytes, and in units of UTF-16
  JSIntlSegmenter::What what = JSIntlSegmenter::Characters;
  bool letters = false, iterator = false;
};
struct JSIntlLocale : intl::Subtags {
  std::vector<std::string> uAttrs;
  std::vector<std::pair<std::string, std::string>> uKeys;
  std::vector<std::pair<char, std::vector<std::string>>> otherExts;
  std::vector<std::string> privUse;
  std::string baseName;
  std::string tag;

  const std::string* findUKey(std::string_view k) const {
    for (const auto& kv : uKeys)
      if (kv.first == k)
        return &kv.second;
    return nullptr;
  }
  void setUKey(const std::string& k, const std::string& v) {
    for (auto& kv : uKeys) {
      if (kv.first == k) {
        kv.second = v;
        return;
      }
    }
    uKeys.emplace_back(k, v);
    std::sort(uKeys.begin(), uKeys.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
  }
  void rebuildStrings();
};
struct JSPrimBox {
  JSVal val = JS_UNDEF;
};
struct OpenIter {
  JSVal iter = JS_UNDEF;
  JSVal next = JS_TDZ;  // once a pattern has read it
  ErrFrame* errFrame = nullptr;
  size_t tryDepth = SIZE_MAX;  // number of try around it, in the frame of a generator or of compiled code
  bool stepping = false;       // an error of next() does not close it
  bool helper = false;         // a JSIterHelper that runs: an error is its end
};
enum JobKind : u8 { JOB_CALL = 0,
                    JOB_REACTION = 1,
                    JOB_THENABLE = 2,
                    JOB_CALL_ARGS = 3,
                    JOB_AWAIT = 4,           // child is the generator that goes on
                    JOB_AWAIT_RETURN = 5,    // also, after return(value)
                    JOB_PROMISE_THEN = 6 };  // child takes the result of the promise arg
struct JSPromise {
  enum State : u8 { P_PENDING = 0,
                    P_FULFILLED = 1,
                    P_REJECTED = 2 };
  struct Reaction {
    JSObject* child = nullptr;
    JSVal onFulfilled = JS_UNDEF, onRejected = JS_UNDEF;
    JSVal alsSnap = JS_UNDEF;
    JobKind kind = JOB_REACTION;
  };
  State state = P_PENDING;
  bool handled = false;
  bool hasFirst = false;
  JobKind firstKind = JOB_REACTION;
  JSVal result = JS_UNDEF;
  // The first reaction, most have no other
  JSObject* firstChild = nullptr;
  JSVal firstFulfilled = JS_UNDEF, firstRejected = JS_UNDEF, firstAls = JS_UNDEF;
  std::unique_ptr<std::vector<Reaction>> more;

  void add(JobKind kind, JSObject* child, JSVal onFulfilled, JSVal onRejected, JSVal alsSnap);
  template <class Fn>
  void forEachReaction(Fn&& fn) const {
    if (hasFirst)
      fn(firstKind, firstChild, firstFulfilled, firstRejected, firstAls);
    if (more)
      for (const Reaction& r : *more)
        fn(r.kind, r.child, r.onFulfilled, r.onRejected, r.alsSnap);
  }
  void dropReactions() {
    hasFirst = false;
    firstChild = nullptr;
    firstFulfilled = firstRejected = firstAls = JS_UNDEF;
    more.reset();
  }
};
static_assert(sizeof(JSPromise) <= sizeof(JSObject::inlineSlots) && alignof(JSPromise) <= alignof(JSVal));
enum ResumeKind : u8 { RESUME_NEXT = 0,
                       RESUME_THROW = 1,
                       RESUME_RETURN = 2 };
// Values, the first N without memory of their own
template <u32 N>
struct ValVec : SmallVec<JSVal, N> {
  using Base = SmallVec<JSVal, N>;
  size_t size() const { return this->n; }
  bool empty() const { return !this->n; }
  JSVal* data() { return this->p; }
  void push_back(JSVal v) { this->push(v); }
  void pop_back() { this->n--; }
  void resize(size_t m, JSVal v = JS_UNDEF) {
    const u32 had = this->n;
    this->reserve((u32)m);
    this->n = (u32)m;
    if (m > had)
      std::fill(this->p + had, this->p + m, v);
  }
  void assign(size_t m, JSVal v) {
    this->n = 0;
    resize(m, v);
  }
  void assign(const JSVal* from, const JSVal* to) {
    this->reserve((u32)(to - from));
    std::copy(from, to, this->p);
    this->n = (u32)(to - from);
  }
};
// The locals of a generator: more than the first come from the pool for the elements of arrays
struct GenLocals : ValVec<12> {
  void giveBack(SmallArrDataPool& pool) {
    if (p == inl || cap > SmallArrDataPool::kMaxCap)
      return;
    pool.free(p, cap);
    p = inl;
    cap = countof(inl);
  }
  bool growIn(SmallArrDataPool& pool, u32 m);
};
struct JSGenObj {
  enum State : u8 { GEN_SUSPENDED_START = 0,
                    GEN_EXECUTING = 1,
                    GEN_SUSPENDED_YIELD = 2,
                    GEN_COMPLETED = 3 };
  struct TryEntry {
    u32 catchPc = 0;
    size_t stackDepth = 0;
    bool isFinallyOnly = false;
  };
  struct AsyncGenReq {
    ResumeKind kind = RESUME_NEXT;
    JSVal arg = JS_UNDEF;
    JSObject* promiseObj = nullptr;
  };
  JSClosure* cl = nullptr;
  JSVal thisVal = JS_UNDEF;
  JSVal returnVal = JS_UNDEF;
  JSObject* promiseObj = nullptr;
  u32 pc = 0;
  u32 scope = 0;  // of the caller, for asynchronous functions of the host: a job goes on with them
  State state = GEN_SUSPENDED_START;
  bool isAsync = false;
  bool isAsyncGen = false;
  bool awaiting = false;
  bool returnAwaited = false;  // the value of return() has been waited for
  bool binding = false;        // the call itself runs it, up to where the parameters are bound
  JSGenObj* prevActive = nullptr;
  ErrFrame* savedErr = nullptr;
  GenLocals locals;
  ValVec<4> stack;
  struct ReqQueue {
    SmallVec<AsyncGenReq, 1> v;
    u32 head = 0;
    bool empty() const { return head == v.n; }
    void add(ResumeKind kind, JSVal arg, JSObject* promiseObj) {  // in place, as MicrotaskRing::add()
      AsyncGenReq& r = v.add();
      r.kind = kind;
      r.arg = arg;
      r.promiseObj = promiseObj;
    }
    AsyncGenReq take() {
      const AsyncGenReq& at = v[head++];
      const AsyncGenReq r{at.kind, at.arg, at.promiseObj};
      if (head == v.n || (head >= 32 && head * 2 >= v.n)) {
        std::copy(v.p + head, v.p + v.n, v.p);
        v.n -= head;
        head = 0;
      }
      return r;
    }
    auto begin() const { return v.begin() + head; }
    auto end() const { return v.begin() + v.n; }
  };
  struct Rare {
    std::vector<JSVal> restArgs;
    std::vector<TryEntry> tryStack;
    std::vector<OpenIter> openIters;  // while it does not run
    ReqQueue reqQueue;
  };
  std::unique_ptr<Rare> rarely;  // what most have no need of
  Rare& rare() {
    if (!rarely)
      rarely = std::make_unique<Rare>();
    return *rarely;
  }
  const JSVal* args() const { return rarely && !rarely->restArgs.empty() ? rarely->restArgs.data() : nullptr; }
  u32 argCount() const { return rarely ? (u32)rarely->restArgs.size() : 0; }
  // Of compiled code: its try, also while it waits, and when it stops the number of operands, which are behind the locals
  u32 jitRegion = 0, jitDepth = 0;
  bool inJit = false;
  size_t tries() const { return jitRegion ? cl->proto->tryDepth(jitRegion) : inJit || !rarely ? 0 : rarely->tryStack.size(); }
  void enterJit() {
    if (rarely)
      rarely->tryStack.clear();
    jitDepth = jitRegion = 0;
    inJit = true;
  }
  // The same try for the interpreter
  std::vector<TryEntry>& tryStack() {
    std::vector<TryEntry>& ts = rare().tryStack;
    const auto& regions = cl->proto->tryRegions;
    for (u32 k = std::exchange(jitRegion, 0); k; k = regions[k - 1].outer)
      ts.insert(ts.begin(), TryEntry{regions[k - 1].catchPc, 0, cl->proto->code[regions[k - 1].pushPc].aux != 0});
    return ts;
  }
};
inline size_t RecordPool::sizeOf(u32 b) {
  static constexpr size_t kSizes[] = {sizeof(JSPromise), sizeof(JSGenObj), sizeof(JSSeqIter), sizeof(JSRegExp)};
  return kSizes[b];
}
struct JSWeakRef {
  JSVal target = JS_UNDEF;
};
struct JSFinalizationReg {
  static constexpr size_t kNone = SIZE_MAX;
  struct Entry {
    JSVal target = JS_UNDEF, held = JS_UNDEF, token = JS_UNDEF;  // without a target it is gone
    bool hasToken = false;
    size_t before = kNone;  // the one before with the same token
  };
  JSVal cleanupCb = JS_UNDEF;
  std::vector<Entry> entries;
  std::unordered_map<JSVal, size_t> lastOf;  // of a token
  size_t gone = 0;

  void add(const Entry& e) {
    entries.push_back(e);
    if (e.hasToken)
      entries.back().before = std::exchange(lastOf.try_emplace(e.token, kNone).first->second, entries.size() - 1);
  }
  void drop(Entry& e) {
    e.target = e.held = JS_UNDEF;
    gone++;
  }
  bool unregister(JSVal token);
  void compact();
};
struct JSDisposableStack {
  struct Entry {
    JSVal val = JS_UNDEF, fn = JS_UNDEF;
    bool hasArg = false, isAsync = false;
  };
  std::vector<Entry> stack;
  bool disposed = false;
  bool isAsync = false;
};
// What next() of an iterator over the matches of a regular expression calls
struct JSIterState {
  JSVal next = JS_UNDEF;
};
// An object of a method of Iterator.prototype, Iterator.concat() or Iterator.from()
struct JSIterHelper {
  enum Kind : u8 { Map,
                   Filter,
                   Take,
                   Drop,
                   FlatMap,
                   Concat,
                   Wrap };
  enum State : u8 { Start,
                    Ready,
                    Running,
                    Done };
  JSVal iter = JS_UNDEF, next = JS_UNDEF;
  JSVal fn = JS_UNDEF;                           // of Concat an array with each iterable and its method
  JSVal inner = JS_UNDEF, innerNext = JS_UNDEF;  // of FlatMap and Concat, while it has values
  double count = 0.0;                            // the index, or how many to take or to drop
  Kind kind = Map;
  State state = Start;
};
struct JSEventEmitter {
  struct Listener {
    JSVal fn = JS_UNDEF;
    bool once = false;
  };
  std::vector<std::pair<JSVal, std::vector<Listener>>> events;
};
struct JSEventTarget {
  struct Listener {
    JSVal fn = JS_UNDEF;
    bool once = false;
  };
  std::unordered_map<std::string, std::vector<Listener>> listeners;
};
struct JSAbortSignal {
  JSEventTarget target;
  bool aborted = false;
  JSVal reason = JS_UNDEF;
  JSVal onabort = JS_UNDEF;
  std::vector<JSObject*> dependents;
};
#ifdef RIVR_JS_WASM
namespace rivr_wasm { struct AsyncAtomicWait; }
#endif
struct AtomicWaiter {
  const void* addr = nullptr;
  JSObject* promiseObj = nullptr;
  u32 timerId = 0;
  bool resolved = false;
#ifdef RIVR_JS_WASM
  std::shared_ptr<rivr_wasm::AsyncAtomicWait> token;
#endif
};
struct JSHash {
  u8 alg = 0;  // 0=sha256, 1=sha512, 2=sha1, 3=md5
  bool finalized = false;
  std::vector<uint8_t> buf;
};
struct JSHmac {
  u8 alg = 0;
  bool finalized = false;
  std::vector<uint8_t> key, buf;
};
struct Microtask {
  JobKind kind = JOB_CALL;
  u8 state = 0;
  JSVal fn = JS_UNDEF, arg = JS_UNDEF, onFulfilled = JS_UNDEF, onRejected = JS_UNDEF;
  JSVal alsSnap = JS_UNDEF;
  JSObject* child = nullptr;
  std::unique_ptr<std::vector<JSVal>> args;  // of JOB_CALL_ARGS, if there are some
  void addArg(JSVal v) {
    if (!args)
      args = std::make_unique<std::vector<JSVal>>();
    args->push_back(v);
  }
};
struct MicrotaskRing {
  std::vector<Microtask> buf;
  size_t head = 0, len = 0;

  MicrotaskRing() : buf(64) {}
  inline bool empty() const { return len == 0; }
  void grow() {
    size_t ncap = buf.size() * 2;
    std::vector<Microtask> nb(ncap);
    size_t mask = buf.size() - 1;
    for (size_t i = 0; i < len; i++)
      nb[i] = std::move(buf[(head + i) & mask]);
    buf = std::move(nb);
    head = 0;
  }
  // A place at the end, without args; the other members are of an old one. Filled there: a copy of what was just
  // written in smaller parts waits for it
  inline Microtask& add() {
    if (len == buf.size())
      grow();
    return buf[(head + len++) & (buf.size() - 1)];
  }
  inline void push_back(Microtask&& mt) { add() = std::move(mt); }
  // Of the jobs that follow, their promises are loaded ahead: with many waiting they are no longer in the cache
  void prefetch() const {
    constexpr size_t kObject = 6, kRecord = 3;
    if (len > kObject) {
      __builtin_prefetch(buf[(head + kObject) & (buf.size() - 1)].child);
      if (const JSObject* o = buf[(head + kRecord) & (buf.size() - 1)].child)
        __builtin_prefetch(o->nativeData);
    }
  }
  inline Microtask pop_front() {
    size_t idx = head;
    head = (head + 1) & (buf.size() - 1);
    len--;
    return std::move(buf[idx]);
  }
  inline void clear() {
    size_t mask = buf.size() - 1;
    for (size_t i = 0; i < len; i++)
      buf[(head + i) & mask] = Microtask{};
    head = 0;
    len = 0;
  }
  template <class Fn>
  void forEach(Fn&& fn) const {
    size_t mask = buf.size() - 1;
    for (size_t i = 0; i < len; i++)
      fn(buf[(head + i) & mask]);
  }
};
struct JSTimer {
  u32 id = 0;
  u64 seq = 0;
  double delayMs = 0.0;
  double fireAtMs = 0.0;
  double intervalMs = 0.0;
  JSVal fn = JS_UNDEF;
  JSVal alsSnap = JS_UNDEF;
  std::vector<JSVal> args;
  bool cancelled = false;
  bool isInterval = false;
  bool refed = true;
};

void destroyNativeObj(JSObject& o);
inline JSVal natBoundFn(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

#ifndef RIVR_HAS_NODE_SANDBOX_FLAG
#define RIVR_HAS_NODE_SANDBOX_FLAG 1
#endif

struct JSRuntime;
struct JSModuleTable;
bool markModules(JSRuntime* rt, bool minor, bool scoped);
void dropModules(JSRuntime* rt);

// --- Modules (ECMA-262 16.2.1). The engine opens no file and no address: the host finds and fetches ---
struct JSModule;  // belongs to the runtime, and lives as long as its global object
struct JSModuleRequest {
  std::string specifier;                                        // as written
  std::vector<std::pair<std::string, std::string>> attributes;  // with { type: "json" }
  u32 line = 0, column = 0;                                     // of the specifier; 0 for import()
};
struct JSModuleHost {
  // Wanted: the module for a request in the file `referrer`. The host answers with exactly one of finishModuleLoad() and
  // failModuleLoad(), in this call or later. It keeps the map from address to module itself: the same address gives the
  // same module, and an address that failed the same error again
  void (*load)(JSRuntime* rt, u32 loadId, const JSModuleRequest& req, const std::string& referrer, JSVal globalObject, void* data) = nullptr;
  // Before the first load() for a module: moduleRequests() has all that will be wanted, to fetch it side by side
  void (*prepare)(JSRuntime* rt, JSModule* m, void* data) = nullptr;
  // Fills import.meta, which has no properties otherwise
  void (*meta)(JSRuntime* rt, JSModule* m, JSObject* meta, void* data) = nullptr;
  void* data = nullptr;
};
#ifdef RIVR_JS_WASM
struct JSWasmState;
void markWasmRoots(JSRuntime* rt, bool minor = false);
void sweepWasmExternRefs(JSRuntime* rt);
void markWasmNativeObj(JSRuntime* rt, JSObject* o);
void destroyWasmNativeObj(JSObject& o);
inline void destroyWasmState(JSWasmState* st);
inline u32 wasmGetCallDepth(const JSWasmState* st);
inline void wasmSetCallDepth(JSWasmState* st, u32 d);
void drainWasmAsyncJobs(JSRuntime* rt);
inline bool wasmHasReadyAsync(const JSRuntime* rt);
inline bool wasmHasPendingAsync(const JSRuntime* rt);
void initWebAssemblyGlobal(JSRuntime* rt);
#endif
inline std::mutex gJsAsyncRegMu;
inline std::vector<const JSRuntime*> gJsAsyncRegRts;

inline JSVal natDateGetTime(JSRuntime* rt, JSVal th, const JSVal*, u32);
inline JSVal natDateToPrimitive(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

// The built-in objects of a realm (ECMA-262 9.3). The runtime has those of the running one as members of its own
struct JSIntrinsics {
  JSObject *objProto = nullptr, *arrProto = nullptr, *taProto = nullptr, *u8Proto = nullptr, *bufProto = nullptr;
  JSObject *strProto = nullptr, *numProto = nullptr, *boolProto = nullptr, *fnProto = nullptr;
  JSObject *asyncFnProto = nullptr, *genFnProto = nullptr, *asyncGenFnProto = nullptr;
  JSObject *intlNumProto = nullptr, *intlDtProto = nullptr, *intlColProto = nullptr, *intlPlurProto = nullptr;
  JSObject *intlListProto = nullptr, *intlRtfProto = nullptr, *intlSegProto = nullptr, *intlSegmentsProto = nullptr, *intlSegIterProto = nullptr;
  JSObject *intlDispProto = nullptr, *intlDurProto = nullptr, *intlLocaleProto = nullptr;
  JSObject *mapProto = nullptr, *setProto = nullptr, *reProto = nullptr;
  JSObject *promiseProto = nullptr, *iterProto = nullptr, *iterHelperProto = nullptr, *iterWrapProto = nullptr, *reStrIterProto = nullptr, *asyncIterProto = nullptr, *genProto = nullptr, *asyncGenProto = nullptr;
  JSObject *arrIterProto = nullptr, *strIterProto = nullptr, *mapIterProto = nullptr, *setIterProto = nullptr, *paramsIterProto = nullptr;
  JSObject *symProto = nullptr, *bigIntProto = nullptr;
  JSObject *weakMapProto = nullptr, *weakSetProto = nullptr, *weakRefProto = nullptr, *finRegProto = nullptr;
  JSObject *abProto = nullptr, *sabProto = nullptr, *dvProto = nullptr;
  JSObject *errorProto = nullptr, *typeErrorProto = nullptr, *rangeErrorProto = nullptr;
  JSObject* memoryError = nullptr;  // made in advance
  JSObject *wasmModuleProto = nullptr, *wasmInstanceProto = nullptr, *wasmMemoryProto = nullptr, *wasmTableProto = nullptr, *wasmGlobalProto = nullptr;
  JSObject *wasmTagProto = nullptr, *wasmExceptionProto = nullptr, *wasmCompileErrProto = nullptr, *wasmLinkErrProto = nullptr, *wasmRuntimeErrProto = nullptr;
  JSObject *refErrorProto = nullptr, *syntaxErrorProto = nullptr, *uriErrorProto = nullptr, *evalErrorProto = nullptr, *aggErrorProto = nullptr;
  JSObject* suppressedErrorProto = nullptr;
  JSObject* domExceptionProto = nullptr;
  JSObject *dispStackProto = nullptr, *asyncDispStackProto = nullptr;
  JSObject *eventEmitterProto = nullptr, *eventProto = nullptr, *customEventProto = nullptr;
  JSObject *eventTargetProto = nullptr, *abortSignalProto = nullptr, *abortCtrlProto = nullptr;
  JSObject *hashProto = nullptr, *hmacProto = nullptr;
  JSObject *dateProto = nullptr, *urlProto = nullptr, *urlParamsProto = nullptr;
  JSObject *textEncoderProto = nullptr, *textDecoderProto = nullptr;
  JSObject* taProtos[12] = {};
  JSObject* temporalProtos[8] = {};  // by TemporalKind, null until something needs them
  JSClosure *arrayCtor = nullptr, *taCtor = nullptr, *f64Ctor = nullptr, *i32Ctor = nullptr, *u8Ctor = nullptr, *u8cCtor = nullptr;
  JSClosure *f32Ctor = nullptr, *u32Ctor = nullptr, *i16Ctor = nullptr, *u16Ctor = nullptr, *i8Ctor = nullptr;
  JSClosure *bi64Ctor = nullptr, *bu64Ctor = nullptr, *f16Ctor = nullptr, *bufferCtor = nullptr;
  JSClosure *objectCtor = nullptr, *stringCtor = nullptr, *numberCtor = nullptr, *boolCtor = nullptr, *errorCtor = nullptr;
  JSClosure *typeErrorCtor = nullptr, *rangeErrorCtor = nullptr, *refErrorCtor = nullptr;
  JSClosure *syntaxErrorCtor = nullptr, *uriErrorCtor = nullptr, *evalErrorCtor = nullptr, *aggErrorCtor = nullptr, *suppressedErrorCtor = nullptr;
  JSClosure* domExceptionCtor = nullptr;
  JSClosure *iteratorCtor = nullptr, *dispStackCtor = nullptr, *asyncDispStackCtor = nullptr;
  JSClosure *mapCtor = nullptr, *setCtor = nullptr, *reCtor = nullptr, *dateCtor = nullptr;
  JSClosure *urlCtor = nullptr, *urlParamsCtor = nullptr, *textEncoderCtor = nullptr, *textDecoderCtor = nullptr;
  JSClosure *promiseCtor = nullptr, *symCtor = nullptr, *bigIntCtor = nullptr;
  JSClosure *weakMapCtor = nullptr, *weakSetCtor = nullptr, *weakRefCtor = nullptr, *finRegCtor = nullptr;
  JSClosure *abCtor = nullptr, *sabCtor = nullptr, *dvCtor = nullptr;
  JSClosure *proxyCtor = nullptr, *fnCtor = nullptr;
  JSClosure *asyncFnCtor = nullptr, *genFnCtor = nullptr, *asyncGenFnCtor = nullptr;
  JSClosure *intlNumCtor = nullptr, *intlDtCtor = nullptr, *intlColCtor = nullptr, *intlPlurCtor = nullptr;
  JSClosure *intlListCtor = nullptr, *intlRtfCtor = nullptr, *intlSegCtor = nullptr;
  JSClosure *intlDispCtor = nullptr, *intlDurCtor = nullptr, *intlLocaleCtor = nullptr;
  JSClosure *eventEmitterCtor = nullptr, *eventCtor = nullptr, *customEventCtor = nullptr;
  JSClosure *eventTargetCtor = nullptr, *abortSignalCtor = nullptr, *abortCtrlCtor = nullptr;
  JSVal mathVal = JS_UNDEF, jsonVal = JS_UNDEF, consoleVal = JS_UNDEF, perfVal = JS_UNDEF, dateVal = JS_UNDEF;
  JSVal intlVal = JS_UNDEF, evalFnVal = JS_UNDEF, throwTypeErrorFn = JS_UNDEF;
  JSVal atomicsVal = JS_UNDEF;
  u32 intlFallback = 0;  // the symbol of ECMA-402 8.2, as a key; 0 if nobody needed it
  JSVal reflectVal = JS_UNDEF, temporalVal = JS_UNDEF;
  // Whether a RegExp.prototype method is the builtin one, valid for one protoEpoch
  struct ReProtoFn {
    u64 epoch = 0;
    bool isDefault = false;
  };
  ReProtoFn reExecFn, reMatchFn, reReplaceFn, reSplitFn, reFlagFns;
  // Prototypes without a property for a for-in loop, nor one above them, valid for one protoEpoch
  struct {
    const JSObject* proto = nullptr;
    u64 epoch = 0;
  } noKeys[4];
  // Pinned builtin method closures for JIT inlining
  JSVal fnArrPush = JS_UNDEF, fnArrPop = JS_UNDEF, fnArrForEach = JS_UNDEF, fnArrMap = JS_UNDEF, fnArrFilter = JS_UNDEF, fnArrReduce = JS_UNDEF, fnArrSome = JS_UNDEF,
        fnArrEvery = JS_UNDEF, fnArrFind = JS_UNDEF, fnArrFindIndex = JS_UNDEF, fnStrCharCodeAt = JS_UNDEF, fnStrCharAt = JS_UNDEF, fnStrIndexOf = JS_UNDEF,
        fnStrFromCharCode = JS_UNDEF, fnStrSlice = JS_UNDEF, fnStrSubstring = JS_UNDEF, fnStrReplace = JS_UNDEF;
  JSVal fnReExec = JS_UNDEF, fnReTest = JS_UNDEF;
  JSVal fnFnApply = JS_UNDEF, fnFnCall = JS_UNDEF, fnParseInt = JS_UNDEF;
  JSVal fnMapGet = JS_UNDEF, fnMapSet = JS_UNDEF, fnMapHas = JS_UNDEF, fnSetHas = JS_UNDEF, fnGenNext = JS_UNDEF;
  JSVal fnDvGetU32 = JS_UNDEF, fnDvGetI32 = JS_UNDEF, fnDvSetU32 = JS_UNDEF, fnDvSetI32 = JS_UNDEF;
  JSVal fnBufReadU32LE = JS_UNDEF, fnBufReadU32BE = JS_UNDEF, fnBufReadI32LE = JS_UNDEF, fnBufReadI32BE = JS_UNDEF;
  JSVal fnBufWriteU32LE = JS_UNDEF, fnBufWriteU32BE = JS_UNDEF, fnBufWriteI32LE = JS_UNDEF, fnBufWriteI32BE = JS_UNDEF;
  JSVal fnArrIter = JS_UNDEF, fnHasInstance = JS_UNDEF, cachedArrIter = JS_UNDEF;
  JSVal fnFromAsync = JS_UNDEF;  // the code of Array.fromAsync, once used
  u64 cachedArrIterEpoch = 0;
  u64 arrCtorEpoch = ~0ull;  // as long as the names `constructor` of prototypes are as then, that of arrays is the built-in one
  JSVal objProtoDefValOf = JS_UNDEF, objProtoDefToStr = JS_UNDEF;
  bool bufProtoReady = false, hashProtosReady = false, asyncIterInited = false;
  // All that the collector has to know
  // Classes of the engine that are not in ECMA-262. The host can put members of its own into them
  template <class F>
  void eachWebClass(F f) {
    f(domExceptionProto, domExceptionCtor);
    f(eventEmitterProto, eventEmitterCtor);
    f(eventTargetProto, eventTargetCtor);
    f(eventProto, eventCtor);
    f(customEventProto, customEventCtor);
    f(abortSignalProto, abortSignalCtor);
    f(abortCtrlProto, abortCtrlCtor);
    f(urlProto, urlCtor);
    f(urlParamsProto, urlParamsCtor);
    f(textEncoderProto, textEncoderCtor);
    f(textDecoderProto, textDecoderCtor);
  }
  template <class ObjFn, class FuncFn, class ValFn>
  void each(ObjFn obj, FuncFn func, ValFn val) const {
    for (JSObject* o : taProtos)
      obj(o);
    for (JSObject* o : temporalProtos)
      obj(o);
    for (JSObject* o : {objProto, arrProto, taProto, u8Proto, bufProto, strProto, numProto, boolProto, fnProto, asyncFnProto, genFnProto, asyncGenFnProto,
          intlNumProto, intlDtProto, intlColProto, intlPlurProto, intlListProto, intlRtfProto, intlSegProto, intlSegmentsProto, intlSegIterProto,
          intlDispProto, intlDurProto, intlLocaleProto, mapProto, setProto, reProto, promiseProto, iterProto, iterHelperProto, iterWrapProto, reStrIterProto, asyncIterProto,
          genProto, asyncGenProto, arrIterProto, strIterProto, mapIterProto, setIterProto, paramsIterProto, symProto, bigIntProto, weakMapProto, weakSetProto,
          weakRefProto, finRegProto, abProto, sabProto, dvProto, errorProto, typeErrorProto, rangeErrorProto, memoryError, refErrorProto,
          syntaxErrorProto, uriErrorProto, evalErrorProto, aggErrorProto, suppressedErrorProto, domExceptionProto, dispStackProto, asyncDispStackProto,
          eventEmitterProto, eventProto, customEventProto, eventTargetProto, abortSignalProto, abortCtrlProto, hashProto, hmacProto, dateProto,
          urlProto, urlParamsProto, textEncoderProto, textDecoderProto, wasmModuleProto, wasmInstanceProto, wasmMemoryProto, wasmTableProto,
          wasmGlobalProto, wasmTagProto, wasmExceptionProto, wasmCompileErrProto, wasmLinkErrProto, wasmRuntimeErrProto})
      obj(o);
    for (JSClosure* c : {arrayCtor, taCtor, f64Ctor, i32Ctor, u8Ctor, u8cCtor, f32Ctor, u32Ctor, i16Ctor, u16Ctor, i8Ctor, bi64Ctor, bu64Ctor, f16Ctor, bufferCtor,
          objectCtor, stringCtor, numberCtor, boolCtor, errorCtor, typeErrorCtor, rangeErrorCtor, refErrorCtor, syntaxErrorCtor, uriErrorCtor,
          evalErrorCtor, aggErrorCtor, suppressedErrorCtor, domExceptionCtor, iteratorCtor, dispStackCtor, asyncDispStackCtor, mapCtor, setCtor,
          reCtor, dateCtor, urlCtor, urlParamsCtor, textEncoderCtor, textDecoderCtor, promiseCtor, symCtor, bigIntCtor, weakMapCtor, weakSetCtor,
          weakRefCtor, finRegCtor, abCtor, sabCtor, dvCtor, proxyCtor, fnCtor, asyncFnCtor, genFnCtor, asyncGenFnCtor, intlNumCtor, intlDtCtor,
          intlColCtor, intlPlurCtor, intlListCtor, intlRtfCtor, intlSegCtor, intlDispCtor, intlDurCtor, intlLocaleCtor, eventEmitterCtor, eventCtor,
          customEventCtor, eventTargetCtor, abortSignalCtor, abortCtrlCtor})
      func(c);
    for (JSVal v : {mathVal, jsonVal, consoleVal, perfVal, dateVal, intlVal, evalFnVal, throwTypeErrorFn, atomicsVal, reflectVal, temporalVal, fnArrPush, fnArrPop,
          fnArrForEach, fnArrMap, fnArrFilter, fnArrReduce, fnArrSome, fnArrEvery, fnArrFind, fnArrFindIndex, fnStrCharCodeAt, fnStrCharAt, fnStrIndexOf, fnStrFromCharCode, fnStrSlice, fnStrSubstring, fnStrReplace, fnReExec, fnReTest,
          fnFnApply, fnFnCall, fnParseInt, fnMapGet, fnMapSet, fnMapHas, fnSetHas, fnGenNext, fnDvGetU32, fnDvGetI32, fnDvSetU32, fnDvSetI32,
          fnBufReadU32LE, fnBufReadU32BE, fnBufReadI32LE, fnBufReadI32BE, fnBufWriteU32LE, fnBufWriteU32BE, fnBufWriteI32LE, fnBufWriteI32BE,
          fnArrIter, fnHasInstance, fnFromAsync, cachedArrIter, objProtoDefValOf, objProtoDefToStr})
      val(v);
  }
};

struct JSRuntime : JSIntrinsics {
  ObjSlabPool objPool;
  ArraySlabPool arrPool;
  VmSlabPool<JSTypedArray, 1024> taPool;
  StrSlabPool strPool;
  SmallStrBufPool smallStrPool;
  RecordPool recordPool;
  SmallArrDataPool arrDataPool;
  SmallObjSlotsPool objSlotsPool;
  inline JSVal* allocObjExtSlots(u32 need, u32& outCap, bool& outPooled) {
    if (need <= SmallObjSlotsPool::kMaxCap) {
      outPooled = true;
      return buffer([&] { return objSlotsPool.alloc(need, outCap); });
    }
    outPooled = false;
    outCap = need;
    return buffer([&] { return new (std::nothrow) JSVal[need]; });
  }
  inline void freeObjExtSlots(JSObject& o) {
    if (o.slots && o.slots != o.inlineSlots) {
      if (o.flags & OBJ_POOLED_SLOTS)
        objSlotsPool.free(o.slots, o.cap);
      else
        delete[] o.slots;
    }
  }
  ClosureSlabPool clPool;
  UpvalSlabPool uvPool;
  VmSlabPool<JSBigInt, 1024> biPool;

  inline void freeStrData(JSString& s) {
    if (s.flags & STR_BUF) {
      StrChunk* ch = strChunk(s);
      u32 bkt = (s.flags >> STR_BKT_SHIFT) & 7u;
      if (__builtin_expect(!(s.flags & STR_BUF_SHARED), 1) || ch->decRef()) {
        if (bkt)
          smallStrPool.pool.freeBucket(bkt - 1u, ch);
        else
          std::free(ch);
      }
    } else if (s.data && s.data != s.inlineBuf) {
      std::free(s.data);
    }
  }

  struct PropBucket {
    u32 hash;
    u32 pid;  // ~0u = empty
  };
  ShapeTable shapes{this};
  std::vector<u32> shapeNslots;
  std::vector<u64> shapeNonNum;
  u64* shapeNonNumData = nullptr;
  inline void pushShapeMeta(u32 nslots, u64 nnMask = 0) {
    shapeNslots.push_back(nslots);
    shapeNonNum.push_back(nnMask);
    shapeNonNumData = shapeNonNum.data();
    if (shapes.live >= shapeSweepAt)
      gcThreshold = 0;  // the next cell that may collect does, and sweeps them
  }
  std::vector<PropBucket> propTbl;
  u32 propTblCount = 0;
  std::unordered_map<std::string, u32> globalIds;
  std::vector<std::string> propNames;
  std::vector<std::string> propJsonKeys;
  std::vector<JSString*> propStrs;
  // Short literals of all programs, by their hash. They are never freed
  struct LitPool {
    struct Slot {
      JSString* str;
      size_t hash;
    };
    std::vector<Slot> table;
    size_t count = 0;
    Slot& slotOf(std::string_view s, size_t hash);
  } strLitPool;
  using ShortStrCache = VmShortStrCache<JSString, 13>;
  using ShortStrEnt = ShortStrCache::Entry;
  JSString* emptyStr = nullptr;
  JSString* asciiStrs[256] = {};
  u32 numPropIds[256];
  std::unique_ptr<ShortStrCache> shortStrCache;
  std::vector<uint8_t> propIsSym;
  std::vector<u32> propSymId;
  std::vector<u32> propArrIdx;
  std::vector<JSSymbol> symbols;
  std::unordered_map<std::string, u32> symRegistry;
  std::unordered_map<u32, std::string> symKeyById;
  std::unordered_set<std::string> builtinAccNames;
  std::vector<u32> builtinShapes;  // of the built-in objects, in the order in which they are made
  size_t nextBuiltinShape = 0;
  size_t sabShapeAt = 0, atomicsShapeAt = 0;  // in it, made when they are first used
  std::vector<JSObject*> builtinObjs;  // only while they are made
  std::deque<JSVal> globals;
  std::vector<std::string> globalNames;
  std::vector<uint8_t> globalConst;     // 0=mutable/unset, 1=top-level const, 2=reassigned, 3=mutated-after-fold
  std::vector<uint8_t> globalFolded;    // 1 if JIT folded globalConst[gid]==1 or hoisted TA gid
  std::vector<uint8_t> globalMutInFn;   // count of non-global StoreGlobal sites (255 = loop/dynamic)
  std::vector<uint8_t> globalMutCount;  // saturating runtime StoreGlobal write count for gid
  std::vector<uint8_t> globalJitMut;    // 1 if any JIT-compiled function lowers StoreGlobal for gid
  std::vector<uint8_t> globalWatched;   // 1 if JIT EA/TA guards rely on gid immutability
  std::vector<uint8_t> globalDeleted;   // 1 if gid was ever deleted (disables TDZ elision/folding for gid only)
  std::vector<uint8_t> globalSpecFail;  // bit 0: saw non-i32, bit 1: saw non-number
  std::vector<uint8_t> globalIsConst;
  std::vector<uint8_t> globalNonConfig;
  std::vector<uint8_t> globalNonEnum;
  // Scripts with a global object of their own: their names are globals that belong to `obj` and live as long as it does.
  // Number 0 is globalThis.
  struct ScriptScope {
    JSObject* obj = nullptr;            // null once it is gone
    JSVal self = JS_UNDEF;              // `this` of its scripts and sloppy functions
    std::unordered_map<u32, u32> gids;  // by property id
    std::unordered_set<u32> unmade;     // properties that are made when they are needed, see makeGlobal()
    std::vector<JSVal> pinned;          // what compiled code of its functions needs
    u32 realm = 0;                      // number in `realms`; 0 is that of the runtime, which others share
  };
  struct Realm {
    JSIntrinsics own;  // old while the realm runs, the runtime has them then
    u32 scope = 0;     // of its scripts
    bool marked = false;
    JSObject* globals = nullptr;               // the built-in objects by name
    std::unordered_map<JSVal, JSVal> copies;  // of what is in hostKinds, by the original
    std::unordered_map<JSVal, JSVal> callees;  // functions of the engine that code of the host calls here
  };
  // The interfaces and functions that the host defines for every window, as they were when it handed them over. Code of the
  // host that runs in another realm sees a copy, made when it first meets one: with the code and the captured variables of the
  // original, so that its state is the same one everywhere
  struct HostKind {
    struct Prop {
      u32 pid;
      PropMeta meta;
      bool isAcc;
      JSVal val, setter;  // the value, or getter and setter
    };
    std::vector<Prop> props;
    JSVal parent = JS_UNDEF;  // the prototype of an object
    u32 flags = 0;
  };
  std::unordered_map<JSVal, HostKind> hostKinds;       // by function or object of realm 0; functions without properties are not in it
  std::unordered_map<JSVal, JSVal> hostOrigins;  // the original in realm 0 of a copy, or of a built-in object
  std::unordered_map<u32, JSVal> hostMembers;    // of the global object, whatever the page does with that
  bool hostKindsYoung = false;                   // until a complete collection has marked them
  u32 hostFnRealm = 0x7fffffff;                  // of a function that compiled code of the host makes, kAnyRealm until then
  bool hostIsSetUp = false;                      // functions that its code makes from now on belong to the window for which it runs
  std::vector<JSClosure*> hostClasses;           // made since the set-up began, whether they have a global name or not
  void addHostKind(JSVal v);
  // `keep`: there can be other windows
  void finishHostSetUp(bool keep) {
    for (size_t i = 0; keep && i < hostClasses.size(); i++)
      addHostKind(fromPtr(TAG_FUNC, hostClasses[i]));
    hostClasses.clear();
    hostIsSetUp = true;
    hostFnRealm = 0;
  }
  // What `v` of realm 0 is in the realm of a script scope
  JSVal hostViewIn(u32 scope, JSVal v);
  void addHostMember(u32 pid, JSVal v) {
    hostMembers[pid] = v;
    addHostKind(v);
  }
  JSVal hostCopy(JSVal v);
  // What `v` of realm 0 is for code of the host in the running realm
  JSVal hostView(JSVal v) {
    return (isTag(v, TAG_FUNC) && (asPtr<JSClosure>(v)->flags & CL_HOST_KIND)) || (isTag(v, TAG_OBJ) && (asPtr<JSObject>(v)->flags & OBJ_HOST_KIND)) ? hostCopy(v) : v;
  }
  // Not in realm 0. What the engine has made and the host left as it was is in the globals of the realm
  JSVal hostGlobal(u32 pid, JSVal v) {
    const auto it = hostMembers.find(pid);
    const bool isMember = it != hostMembers.end();
    const JSVal first = isMember ? it->second : v, here = hostView(first);
    JSObject* const own = realms[curRealm]->globals;
    return (!isMember || (here == first && isObjectLike(first))) && own && objHasOwn(own, pid) ? getObjProp(own, pid) : here;
  }
  JSVal hostOrigin(JSVal v) const {
    const auto it = hostOrigins.find(v);
    return it == hostOrigins.end() ? v : it->second;
  }
  JSVal builtinOfRealm(JSVal v) const;
  // A function of the engine that the host calls makes its results, and throws, in the running realm. Scripts do not see it
  JSVal hostCallee(JSVal fn) {
    const JSClosure* cl = isTag(fn, TAG_FUNC) ? asPtr<JSClosure>(fn) : nullptr;
    return cl && cl->native && !cl->realm && !(cl->flags & CL_HOST_KIND) ? calleeOfRealm(fn) : fn;
  }
  JSVal calleeOfRealm(JSVal fn);
  bool isOfHost(JSVal v) const {
    const JSClosure* cl = isTag(v, TAG_FUNC) ? asPtr<JSClosure>(v) : nullptr;
    return cl && (cl->proto ? cl->proto->callScope == kAnyScope : cl->realm == kAnyRealm || (cl->flags & CL_HOST_KIND));
  }
  bool hasHostMember(JSObject* proto, const JSClosure* ctor);
  // Functions of built-in objects that interfaces of the host have too: number of the object, name
  std::unordered_map<JSVal, std::pair<size_t, u32>> hostShared;
  void noteShared(JSVal v);
  void fillHostCopy(JSObject* o, const HostKind& kind);
  void forgetRealm(u32 n);
  bool isKindOf(JSVal v, JSVal ctor);
  std::vector<std::unique_ptr<Realm>> realms;  // empty without a second one; those that are gone are null
  u32 curRealm = 0;
  u32 arrRealms = ARR_REALMS;  // those whose number fits into the flags of an array
  static constexpr u32 kAnyRealm = 0x7fffffff;  // of native functions that work for their caller
  u32 nativeRealm = kAnyRealm;           // of those that are made now
  JSObject* realmGlobals = nullptr;  // gets the globals of the realm that initBuiltins() fills
  static constexpr u32 kAnyScope = 0x7fffffff;
  std::vector<ScriptScope> scriptScopes;
  bool hasScriptScopes = false;  // calls into another scope then go through runFunc(), which sets curScope
  u32 curScope = 0;              // of the innermost function that is not of the host
  struct ScopeSwitch;
  ScopeSwitch* scopeTop = nullptr;
  std::unordered_map<const JSObject*, u32> scriptScopeIds;
  std::vector<u32> globalScope;        // number of the scope of each global
  std::unordered_map<u32, std::vector<u32>> deadGlobals;  // of scopes that are gone, while functions of them are left
  std::vector<u32> freeGlobals;
  u32 compileScope = 0;                // for the code that is being compiled
  std::vector<uint8_t> globalLexical;  // 1 for let, const and class, which are not properties of globalThis
  std::vector<uint8_t> propMutInFn;
  // By name: OBJ_CONST_FOLDED if code relies on the value that some object has there. Compiled writes load it, so it stays in place
  std::deque<u32> propFolded;
  JSProto* curWatchProto = nullptr;
  std::unordered_map<u32, std::vector<JSProto*>> protoPropDeps;
  std::vector<JSProto*> allProtoDeps;
  std::vector<JSProto*> arrProtoDeps;
  std::vector<JSProto*> customHasInstDeps;
  std::vector<JSProto*> noTaDeps;
  std::unordered_map<u32, std::vector<std::pair<u64, JSProto*>>> shapeNumDeps;
  std::unordered_map<u32, std::vector<JSProto*>> shapeNumExtDeps;
  std::unordered_map<u32, std::vector<std::pair<u64, JSProto*>>> shapeBoolDeps;
  std::unordered_map<u32, std::vector<std::pair<u64, JSProto*>>> shapeObjDeps;
  std::unordered_map<u32, std::vector<std::pair<u32, u32>>> objSlotTargetDeps;
  std::unordered_map<u32, std::vector<JSProto*>> objTargetProtoDeps;
  std::unordered_map<u32, std::vector<JSProto*>> shapeProtoDeps;
  std::unordered_map<JSObject*, std::vector<std::pair<u32, JSProto*>>> constObjDeps;
  std::unordered_map<u32, std::vector<JSProto*>> globalFoldDeps;
  std::unordered_map<JSProto*, std::vector<JSProto*>> singleClosureDeps;
  std::unordered_map<JSProto*, std::vector<JSProto*>> sharedConstUvDeps;
  u64 scopedInvalEvents = 0, scopedInvalProtos = 0;
  static inline void addDepProto(std::vector<JSProto*>& vec, JSProto* p) {
    if (!p)
      return;
    if (!vec.empty() && vec.back() == p)
      return;
    if (std::find(vec.begin(), vec.end(), p) == vec.end())
      vec.push_back(p);
  }
  inline bool isGlobalDeleted(u32 gid) const {
    return gid < globalDeleted.size() && globalDeleted[gid] != 0;
  }
  inline void markPropMutInFn(u32 pid) {
    if (pid >= propMutInFn.size())
      propMutInFn.resize(pid + 1, 0);
    propMutInFn[pid] = 1;
  }
  inline u32* propFoldedAddr(u32 pid) {
    if (pid >= propFolded.size())
      propFolded.resize(pid + 1, 0);
    return &propFolded[pid];
  }
  inline void notePropConstFolded(u32 pid) {
    *propFoldedAddr(pid) = OBJ_CONST_FOLDED;
  }
  inline void watchConstObjProp(JSObject* o, u32 pid) {
    if (!o)
      return;
    setObjSlowFlags(o, OBJ_CONST_FOLDED);
    notePropConstFolded(pid);
    if (shapes[o->shapeId].hoistedWatched)
      shapeGuardEpoch++;
    if (JSProto* p = curWatchProto) {
      auto& vec = constObjDeps[o];
      for (const auto& e : vec)
        if (e.first == pid && e.second == p)
          return;
      vec.push_back({pid, p});
    }
  }
  // Whether a write of an own property must go the whole way. Code relies on some values of OBJ_CONST_FOLDED, the others are free
  inline bool isSlowWrite(const JSObject* o, u32 pid) const {
    const u32 fl = o->flags & OBJ_SLOW_SET;
    return __builtin_expect(fl != 0, 0) && (fl != OBJ_CONST_FOLDED || isPropConstFolded(pid));
  }
  inline bool isPropConstFolded(u32 pid) const {
    return pid < propFolded.size() && propFolded[pid] != 0;
  }
  [[gnu::noinline, gnu::cold]] void noteConstObjMut(JSObject* o, u32 pid = UINT32_MAX);
  inline void noteGlobalFolded(u32 gid) {
    if (gid >= globalFolded.size())
      globalFolded.resize(globals.size(), 0);
    globalFolded[gid] = 1;
    if (curWatchProto)
      addDepProto(globalFoldDeps[gid], curWatchProto);
  }
  inline void watchGlobal(u32 gid) {
    if (gid >= globalWatched.size())
      globalWatched.resize(globals.size(), 0);
    globalWatched[gid] = 1;
    if (curWatchProto)
      addDepProto(globalFoldDeps[gid], curWatchProto);
  }
  inline void watchSingleClosure(JSProto* target) {
    if (!target)
      return;
    target->singleClosureSpec = true;
    addDepProto(singleClosureDeps[target], curWatchProto ? curWatchProto : target);
  }
  inline void watchConstUpval(JSProto* target, u32 u) {
    if (!target || u >= 64)
      return;
    target->sharedConstUvWatchedMask |= (1ULL << u);
    addDepProto(sharedConstUvDeps[target], curWatchProto ? curWatchProto : target);
  }
  [[gnu::noinline, gnu::cold]] void invalidateSharedConstUv(JSProto* target);
  inline void noteSharedUpval(JSProto* p, u32 u, Upval* uv) {
    if (!p || !uv || u >= 64 || !((p->constUpvalMask | p->iifeConstUpvalMask) & (1ULL << u)))
      return;
    if (u >= p->sharedUpvals.size())
      p->sharedUpvals.resize((size_t)u + 1, nullptr);
    Upval* cur = p->sharedUpvals[u];
    if (!cur) {
      p->sharedUpvals[u] = uv;
      noteRootProto(p);
    } else if (cur != uv && cur != JSProto::kMultiUpval()) {
      p->sharedUpvals[u] = JSProto::kMultiUpval();
      if (p->sharedConstUvWatchedMask & (1ULL << u))
        invalidateSharedConstUv(p);
    }
  }
  inline void markSharedUpvalMulti(JSProto* p, u32 u) {
    if (!p || u >= 64 || !((p->constUpvalMask | p->iifeConstUpvalMask) & (1ULL << u)))
      return;
    if (u >= p->sharedUpvals.size())
      p->sharedUpvals.resize((size_t)u + 1, nullptr);
    if (p->sharedUpvals[u] != JSProto::kMultiUpval()) {
      p->sharedUpvals[u] = JSProto::kMultiUpval();
      if (p->sharedConstUvWatchedMask & (1ULL << u))
        invalidateSharedConstUv(p);
    }
  }
  inline void noteClosureUpvals(JSProto* p, JSClosure* cl) {
    u64 mask = p ? (p->constUpvalMask | p->iifeConstUpvalMask) : 0;
    if (!mask || !cl || !cl->nupvals)
      return;
    u32 lim = std::min<u32>(cl->nupvals, 64u);
    for (u32 u = 0; u < lim; u++)
      if ((mask & (1ULL << u)) && cl->upvals[u])
        noteSharedUpval(p, u, cl->upvals[u]);
  }
  [[gnu::noinline, gnu::cold]] void invalidateSingleClosure(JSProto* target);
  [[gnu::noinline, gnu::cold]] void invalidateGlobalWatched(u32 gid);
  [[gnu::noinline, gnu::cold]] void noteGlobalDeleted(u32 gid);
  inline void markGlobalConstMut(u32 gid) {
    bool wasFolded = (gid < globalFolded.size() && globalFolded[gid] != 0);
    if (gid < globalConst.size())
      globalConst[gid] = wasFolded ? 3 : 2;
    if (wasFolded && gid < globalMutCount.size())
      globalMutCount[gid] = 255;
    if (wasFolded) {
      globalFolded[gid] = 0;
      if (auto it = globalFoldDeps.find(gid); it != globalFoldDeps.end()) {
        auto victims = std::move(it->second);
        globalFoldDeps.erase(it);
        invalidateProtos(victims);
      }
    }
  }
  bool hasEval = false;
  u64 withSeq = 0;  // for the names of bindings with an object of `with`
  bool lazyGlobalsReady = false;
  u32 builtinGlobalCount = 0;
  JSObject* objBump = nullptr;
  JSObject* objEnd = nullptr;
  JSObject* objBumpStart = nullptr;
  JSArray* arrBump = nullptr;
  JSArray* arrEnd = nullptr;
  JSArray* arrBumpStart = nullptr;
  JSString* strBump = nullptr;
  JSString* strEnd = nullptr;
  JSString* strBumpStart = nullptr;
  Upval* uvBump = nullptr;
  Upval* uvEnd = nullptr;
  Upval* uvBumpStart = nullptr;
  JSClosure* clBump = nullptr;
  JSClosure* clEnd = nullptr;
  JSClosure* clBumpStart = nullptr;
  bool shortStrCacheDirty = false;
  std::atomic<bool> gcLeftOut{false};  // by one of the lists, see markLeftOut()
  VmMarkList<JSObject*> gcMarkQ{gcLeftOut};
  VmMarkList<JSArray*> gcArrQ{gcLeftOut};
  VmMarkList<JSClosure*> gcClQ{gcLeftOut};
  VmMarkList<Upval*> gcUvQ{gcLeftOut};
  VmMarkList<JSString*> gcStrQ{gcLeftOut};
  bool gcMarking = false;
  size_t gcMarkedLive = 0;
  struct GcWorkerState {
    explicit GcWorkerState(std::atomic<bool>& leftOut) : slowObjs(leftOut), slowArrs(leftOut), slowVals(leftOut) {}
    VmMarkList<JSObject*> slowObjs;
    VmMarkList<JSArray*> slowArrs;
    VmMarkList<JSVal> slowVals;
    size_t marked = 0;
  };
  std::vector<VmThread> gcWorkers;
  std::vector<GcWorkerState> gcWorkerStates;
  std::vector<VmMarkList<JSObject*>> gcSharedBatches;
  std::atomic<size_t> gcSharedBatchCount{0};
  std::mutex gcMu;
  std::condition_variable gcCv;
  u64 gcGen = 0;
  u32 gcActive = 0;
  u32 gcDoneWorkers = 0;
  bool gcStop = false;
  // Concurrent background sweeper for all non-pinned obj/arr/str chunks (dirty slots finalized on main thread)
  struct ConcSweepJob {
    size_t ci;
    void* hdr;
    u8 poolKind;  // 0 = obj, 1 = arr, 2 = str
    bool dirty;
    bool buildFree;
  };
  VmList<ConcSweepJob> gcSweepJobs;
  size_t gcSweepCursor = 0;
  struct SweptObjChunk {
    ObjSlabPool::SweptChunk sc;
    void* bufHead[SmallObjSlotsPool::kNumBuckets] = {};
    void* bufTail[SmallObjSlotsPool::kNumBuckets] = {};
  };
  VmList<SweptObjChunk> gcSweptObjs;  // room for all jobs
  struct SweptArrChunk {
    ArraySlabPool::SweptChunk sc;
    void* bufHead[SmallArrDataPool::kNumBuckets] = {};
    void* bufTail[SmallArrDataPool::kNumBuckets] = {};
  };
  struct SweptStrChunk {
    StrSlabPool::SweptChunk sc;
    void* bufHead[5] = {};
    void* bufTail[5] = {};
  };
  VmList<SweptArrChunk> gcSweptArrs;  // room for all jobs
  VmList<SweptStrChunk> gcSweptStrs;  // room for all jobs
  std::atomic<bool> gcSweepRunning{false};
  std::atomic<bool> gcHasSweptObjs{false};
  std::atomic<bool> gcHasSweptArrs{false};
  std::atomic<bool> gcHasSweptStrs{false};
  u32 gcTaskKind = 0;  // 1 = parallel mark, 2 = concurrent sweep
  void waitConcurrentSweep() {
    if (!gcSweepRunning.load(std::memory_order_acquire))
      return;
    std::unique_lock<std::mutex> lk(gcMu);
    gcCv.wait(lk, [&]() { return !gcSweepRunning.load(std::memory_order_relaxed); });
  }
  // Takes over one of the chunks that the other threads have swept, or all at the end of the sweep
  template <class Pool, class Swept, class Bufs, class Fin>
  size_t drainSwept(Pool& pool, VmList<Swept>& list, std::atomic<bool>& has, Bufs& bufs, bool all, Fin&& fin) {
    size_t freed = 0;
    while (has.load(std::memory_order_acquire)) {
      Swept w;
      {
        std::lock_guard<std::mutex> lk(gcMu);
        w = list.back();
        list.pop_back();
        if (list.empty())
          has.store(false, std::memory_order_relaxed);
      }
      for (u32 b = 0; b < std::size(w.bufHead); b++)
        if (w.bufHead[b])
          bufs.pool.spliceFreeList(b, w.bufHead[b], w.bufTail[b]);
      freed += pool.applySweptChunk(w.sc, fin, !all);
      if (!all)
        break;
    }
    return freed;
  }
  size_t drainSweptObjs(bool all = true) {
    return drainSwept(objPool, gcSweptObjs, gcHasSweptObjs, objSlotsPool, all, [&](JSObject& o) {
      if (__builtin_expect((o.flags & (OBJ_HAS_ACC | OBJ_HAS_META | OBJ_KEPT_META | OBJ_NATIVE | OBJ_DICT | OBJ_EXT_SLOTS | OBJ_EXOTIC_PROTO)) != 0, 0))
        finalizeSlowObj(o);
    });
  }
  size_t drainSweptArrs(bool all = true) {
    return drainSwept(arrPool, gcSweptArrs, gcHasSweptArrs, arrDataPool, all, [&](JSArray& a) { finalizeArr(a); });
  }
  size_t drainSweptStrs(bool all = true) {
    return drainSwept(strPool, gcSweptStrs, gcHasSweptStrs, smallStrPool, all, [&](JSString& s) { finalizeStr(s); });
  }
  void shutdownGcWorkers();
  std::vector<PrivSet::Unused> unusedPrivSets;             // objects can still have their names
  std::unordered_map<u32, std::vector<u32>> freePrivSets;  // those that nothing has, by text
  std::vector<std::unique_ptr<JSProto>> protos;
  std::vector<JSProto*> rootProtos;
  std::vector<JSProto*> minorDirtyProtos;  // protos modified since the last minor GC
  std::vector<JSProto*> gcColdProtos;      // of them, those whose caches a major collection does not keep alive
  std::vector<JSClosure*> gcShells;        // dead call targets that the compiler has read
  std::vector<JSProto*> gcScopedProtos;    // of them, those that are roots only while their global object lives
  inline void noteRootProto(JSProto* p) {
    if (!p)
      return;
    if (!p->minorDirty) {
      p->minorDirty = true;
      minorDirtyProtos.push_back(p);
    }
    if (!p->inRootProtos) {
      p->inRootProtos = true;
      rootProtos.push_back(p);
    }
  }
  VmCodeArenas codeArenas;
  VmCompileCache compileCache;
  VmAsyncJit asyncJit;
  VmWatchEpoch protoWatch;
  VmTrapScope trapScope;
  VmDiskCache diskCache;
  VmProfile diskProf;
  std::atomic<u64> asyncSubmitted{0};
  std::atomic<u64> offThreadLowered{0};
  void* megaGetObjStub = nullptr;
  void* megaGetAnyStub = nullptr;
  void* megaSetNumStub = nullptr;
  void* megaSetAnyStub = nullptr;
  std::unique_ptr<JitImage> megaStubImg;
  void ensureMegaStubs();
  std::vector<std::unique_ptr<JitBundle>> jitBundles;
  std::vector<std::unique_ptr<VmAsyncResult>> asyncBundles;
  VmPatchIndex patchIdx;
  std::vector<JSVal> jitPinnedRoots;
  JSVal settleFns[2] = {JS_UNDEF, JS_UNDEF};  // what asynchronous functions that never wait call, see emitSettled()
  JSVal settleFn(JSNativeFn how);
  std::vector<std::shared_ptr<JitCode>> jitCode;
  u32 jitRunNo = 0;         // of the last search for running code
  std::vector<const JitCode*> jitRunning;  // what it found
  u32 compiling = 0;        // programs and functions that are being compiled
  u32 liveNo = 0;           // of the last search for functions that are used
  std::unordered_multimap<size_t, EvalCode> evalCodes;  // by the hash of the text
  EvalCode* evalCodeFor(std::string_view src, const EvalCode& place);
  void keepEvalCode(std::string_view src, EvalCode&& made);
  std::unordered_set<size_t> evalSeen;  // hashes of texts that were evaluated once since the last major collection
  size_t codeMade = 0, codeKept = 0;  // bytes of functions and sources: since then, and what it left
  std::vector<JSProto*> protosByAddr;  // as far as protoAt() has seen them
  size_t protosSeen = 0;
  void forgetProtos() {
    protosByAddr.clear();
    protosSeen = 0;
  }
  JSProto* protoAt(uintptr_t a);
  bool jitAllHeld = false;  // the stack could not be searched
  u64 jitInvalidEpoch = 1;
  std::unique_ptr<Target> jitTarget;

  bool isOwnAsyncJitBusy() const {
    return asyncJit.pending.load(std::memory_order_acquire) > 0 || asyncJit.active.load(std::memory_order_acquire) > 0;
  }
  bool isOwnAsyncJitFull() const {
    return asyncJit.pending.load(std::memory_order_acquire) >= asyncJit.maxPending();
  }
  static bool isAnyAsyncJitBusy() {
    std::lock_guard<std::mutex> lk(gJsAsyncRegMu);
    for (const JSRuntime* r : gJsAsyncRegRts)
      if (r->isOwnAsyncJitBusy())
        return true;
    return false;
  }
  void shutdownAsyncJit() {
    asyncJit.shutdown();
    asyncSubmitted.store(asyncJit.completed.load(std::memory_order_relaxed), std::memory_order_release);
  }
  std::unordered_map<JSObject*, std::unordered_map<u32, Accessor>> accessors;
  std::unordered_map<JSObject*, std::vector<u32>> ownPropOrder;
  std::unordered_map<JSObject*, std::unordered_map<u32, PropMeta>> propMeta;
  std::unordered_map<void*, JSVal> exoticProtos;
  void* exoticProtoCacheKey = nullptr;
  JSVal exoticProtoCacheVal = JS_NULL;
  inline JSVal findExoticProto(void* p) {
    if (__builtin_expect(p == exoticProtoCacheKey && p != nullptr, 1))
      return exoticProtoCacheVal;
    auto it = exoticProtos.find(p);
    if (it == exoticProtos.end())
      return JS_NULL;
    exoticProtoCacheKey = p;
    exoticProtoCacheVal = it->second;
    return it->second;
  }
  inline void setExoticProto(void* p, JSVal v) {
    exoticProtos[p] = v;
    exoticProtoCacheKey = p;
    exoticProtoCacheVal = v;
  }
  inline void eraseExoticProto(void* p) {
    if (exoticProtos.empty())
      return;
    if (exoticProtoCacheKey == p) {
      exoticProtoCacheKey = nullptr;
      exoticProtoCacheVal = JS_NULL;
    }
    exoticProtos.erase(p);
  }
  struct CallFrame {
    const JSProto* proto;
    uintptr_t at = 0;  // the address of the interpreter's pc, the next instruction. Odd for compiled code: an address above its frames
    CallFrame(const JSProto* p = nullptr, uintptr_t a = 0) : proto(p), at(a) {}
    const volatile size_t* pc() const { return at & 1 ? nullptr : (const volatile size_t*)at; }
  };
  std::vector<CallFrame> callStack;
  // Line and column (from 1, in UTF-16 units) in a source: marks a kilobyte apart, made for the first error in it
  struct SourceLines {
    struct Mark {
      u32 off = 0, line = 1, column = 1;
    };
    std::weak_ptr<const std::string> src;
    std::vector<Mark> marks;
    static void walk(const std::string& s, Mark& m, u32 end, std::vector<Mark>* marks = nullptr);
  };
  std::unordered_map<const std::string*, SourceLines> sourceLines;
  [[gnu::noinline, gnu::cold]] void sourcePlace(const std::shared_ptr<const std::string>& src, u32 off, u32& line, u32& column);
  // Where a function is: at the instruction `off` of the source, or at its start
  void placeIn(const JSProto* p, u32 off, u32& line, u32& column) {
    line = p->startLine;
    column = p->startCol;
    if (off != ~0u && p->sourceBuf)
      sourcePlace(p->sourceBuf, off, line, column);
  }
  // The functions that run, the innermost first, and where they are in their source: at most `limit`
  struct PlacedFrame {
    const JSProto* proto;
    u32 off;
  };
  std::map<uintptr_t, JitCode*> jitCodeAt;  // by the start of the image
  u32 jitNo = 1;
  JitCode* codeOfAddress(uintptr_t ip) const {
    const auto it = jitCodeAt.upper_bound(ip);
    return it != jitCodeAt.begin() && ip - std::prev(it)->first < std::prev(it)->second->img->size ? std::prev(it)->second : nullptr;
  }
  void replaceOldCode(JitCode& c);
  struct FrameWalk {
    JSRuntime* rt;
    size_t limit, next;  // entries of callStack to come
    bool withHost;
    bool compiled = false;  // since the last entry
    const JSProto* interpreted = nullptr;  // function of the last entry, which may have begun as compiled code
    u32 classOff = ~0u;                   // where the class is evaluated that the last frame was the function of
    std::vector<PlacedFrame> out = {};
    void add(const JSProto* p, u32 off) {
      if (p && p->isClassEval) {
        classOff = classOff == ~0u ? off : classOff;
        return;
      }
      if (p && classOff != ~0u)
        off = std::exchange(classOff, ~0u);
      if (withHost || !p || !p->isHostScript)
        out.push_back({p, off});
    }
    // The entries of callStack below an address of the stack
    void entriesTo(uintptr_t addr) {
      for (; next && out.size() < limit && (rt->callStack[next - 1].at & ~(uintptr_t)1) < addr; next--) {
        const CallFrame& f = rt->callStack[next - 1];
        const volatile size_t* const pc = f.pc();
        if (!(f.at & 1) || !(compiled || (f.proto && f.proto == interpreted)))
          add(f.proto, f.proto && pc && *pc ? f.proto->placeAt((u32)*pc - 1) : ~0u);
        compiled = false;
        interpreted = f.at & 1 ? nullptr : f.proto;
      }
    }
    void code(uintptr_t ip);
  };
  [[gnu::noinline, gnu::cold]] std::vector<PlacedFrame> framesNow(size_t limit, bool withHost = false);
  // Where thrownVal was thrown
  struct ThrowPlace {
    const JSProto* proto = nullptr;
    u32 off = ~0u;
    std::string url;  // of an error of the parser, with its line and column
    u32 line = 0, column = 0;
  } throwPlace;
  // The place where `error` was thrown, or where it was made if another one was thrown since. False if that is not known.
  // Lines and columns count from 1, in the text that was given to evalSource(); columns in UTF-16 units
  bool errorPlace(JSVal error, std::string& url, u32& line, u32& column);

#ifdef RIVR_JS_WASM
  JSWasmState* wasmState = nullptr;
#endif
  JSVal globalThisVal = JS_UNDEF;
  JSVal processVal = JS_UNDEF, processEnvVal = JS_UNDEF, scriptArgsVal = JS_UNDEF;
  JSVal requireVal = JS_UNDEF, moduleVal = JS_UNDEF, exportsVal = JS_UNDEF;
  JSVal fsModVal = JS_UNDEF, fsPromisesModVal = JS_UNDEF, pathModVal = JS_UNDEF, eventsModVal = JS_UNDEF;
  JSVal cryptoModVal = JS_UNDEF, bufferModVal = JS_UNDEF, urlModVal = JS_UNDEF, utilModVal = JS_UNDEF;
  JSVal osModVal = JS_UNDEF, zlibModVal = JS_UNDEF, cpModVal = JS_UNDEF;
  JSVal streamModVal = JS_UNDEF, netModVal = JS_UNDEF, httpModVal = JS_UNDEF;
  JSVal webStreamsVal = JS_UNDEF, webFetchVal = JS_UNDEF, tcpNativeVal = JS_UNDEF;
  JSVal ioTickFn = JS_UNDEF;
  JSObject* requireCacheObj = nullptr;
  u32 proxyShapeId = 0, dictShapeId = 0, iterResultShapeId = 0, matchPropsShapeId = 0, dataDescShapeId = 0, accDescShapeId = 0;
  // Common method property ids
  u32 propPush = 0, propPop = 0, propForEach = 0, propCharCodeAt = 0, propCharAt = 0, propIndexOf = 0, propSlice = 0, propSubstring = 0, propReplace = 0;
  u32 propLastIndex = 0, propExec = 0, propTest = 0, propIndex = 0, propInput = 0, propGroups = 0, propIndices = 0, propCall = 0;
  bool anyFuncOwnCall = false;
  bool anyFuncOwnApply = false;
  uint8_t arrProtoHasElem = 0;
  std::string jsonScratch;
  std::vector<JSVal> jsonVisited;
  u32 jsonStringifyDepth = 0;
  struct PrivFieldVal {
    JSVal val = JS_UNDEF;
    bool isMethod = false;
  };
  std::unordered_map<JSVal, std::unordered_map<u32, PrivFieldVal>> privFields;
  std::unordered_map<JSVal, std::unordered_map<u32, Accessor>> privAcc;
  JSVal lastReInputVal = JS_UNDEF;
  bool lastReUnits = false;  // the offsets are in the text of units
  size_t lastReStart = 0, lastReEnd = 0;
  u32 lastReNCaps = 0;
  int32_t lastReGrps[18] = {};
  struct ReCacheEntry {
    std::string pat, flags;
    std::shared_ptr<ReEngine> eng;
  };
  // Texts that are not ASCII, as patterns and offsets in UTF-16 units need them. A collection drops them
  struct MatchText {
    const JSString* str = nullptr;
    const char* orig = nullptr;
    size_t origLen = 0;
    bool split = false, valid = true, wide = false;  // in halves, proper WTF-8, has characters beyond U+FFFF
    std::string own;
    std::string_view text;
    std::unique_ptr<VmUtf16Index> index;
    size_t lastUnit = 0, lastByte = 0;
    bool indexed() {
      if (!index && text.size() >= 512)
        index = std::make_unique<VmUtf16Index>(text);
      return index != nullptr;
    }
    size_t units() { return indexed() ? index->units() : vmUtf16Len(text); }
    // Most calls go on from the place of the last one; byte is the start of a character or the end
    size_t unitOf(size_t byte) {
      const size_t unit = byte >= lastByte && byte - lastByte < 1024 ? lastUnit + utf8::units(text.data() + lastByte, byte - lastByte)
                          : indexed()                                ? index->toUnit(byte)
                                                                     : vmByteToUtf16(text, byte);
      lastUnit = unit;
      lastByte = byte;
      return unit;
    }
    VmUtf16Pos byteOf(size_t unit) {
      if (unit == lastUnit)
        return {lastByte, false};
      return indexed() ? index->toByte(unit) : vmUtf16ToByte(text, unit);
    }
  };
  std::array<MatchText, 16> matchTexts;
  size_t matchTextTurn[2] = {0, 0};
  MatchText* lastMatchText = matchTexts.data();
  MatchText& matchText(const JSString* str, bool units) {
    MatchText& t = *lastMatchText;
    if (t.str == str && t.split == (units && t.wide))
      if (const std::string_view sv = strView(str); t.orig == sv.data() && t.origLen == sv.size())
        return t;
    return *(lastMatchText = &findMatchText(str, units));
  }
  MatchText& findMatchText(const JSString* str, bool units);
  static constexpr size_t RE_CACHE_SIZE = 1024;
  std::vector<ReCacheEntry> reCache;
  size_t reEvictCtr = 0;
  // Math.random(), every runtime of the process has a sequence of its own
  static uint64_t newRandomState() {
    static std::atomic<uint64_t> n{0};
    uint64_t s = 88172645463325252ULL + n.fetch_add(1, std::memory_order_relaxed) * 0x9E3779B97F4A7C15ULL;
    return s ? s : 1;
  }
  uint64_t randomState = newRandomState();
  std::vector<u8> pidHasAccessor;
  std::vector<u8> pidHasRO;
  bool anyFrozenObj = false;
  inline bool hasAnyAccessor(u32 pid) const { return pid < pidHasAccessor.size() && pidHasAccessor[pid] != 0; }
  inline bool hasAnyRO(u32 pid) const { return pid < pidHasRO.size() && pidHasRO[pid] != 0; }
  static inline bool protoChainNoRO(JSObject* pr) {
    for (JSObject* p = pr; p; p = p->proto)
      if (__builtin_expect(p->flags & (OBJ_HAS_META | OBJ_FROZEN | OBJ_PROXY), 0))
        return false;
    return true;
  }
  static inline bool protoChainNoAcc(JSObject* pr) {
    for (JSObject* p = pr; p; p = p->proto)
      if (__builtin_expect(p->flags & (OBJ_HAS_ACC | OBJ_PROXY), 0))
        return false;
    return true;
  }
  inline void markPidRO(u32 pid) {
    if (pid >= pidHasRO.size())
      pidHasRO.resize(pid + 1, 0);
    pidHasRO[pid] = 1;
    invalidateMegaSetTrans();
  }
  struct MegaGetEntry {
    u32 shapeId = IC_UNINIT;
    u32 pid = 0;
    u16 slot = 0;
    u8 kind = PK_NONE;
    u8 pad = 0;
    u32 epoch = 0;
    JSObject* proto = nullptr;
#if UINTPTR_MAX <= 0xFFFFFFFFu
    u32 pad32;
#endif
    JSVal cachedVal = JS_UNDEF;
  };
  static_assert(sizeof(MegaGetEntry) == 32, "MegaGetEntry must be 32 bytes");
  static_assert(offsetof(MegaGetEntry, shapeId) == 0 && offsetof(MegaGetEntry, pid) == 4, "MegaGetEntry key layout");
  struct MegaSetEntry {
    u32 shapeId = IC_UNINIT;
    u32 pid = 0;
    u32 newShapeId = 0;
    u16 slot = 0;
    u8 nonNumOk = 0;
    u8 isTrans = 0;
  };
  static_assert(sizeof(MegaSetEntry) == 16, "MegaSetEntry must be 16 bytes");
  static_assert(offsetof(MegaSetEntry, shapeId) == 0 && offsetof(MegaSetEntry, pid) == 4, "MegaSetEntry key layout");
  static constexpr u32 MEGA_GET_MASK = 16383u, MEGA_SET_MASK = 16383u;
  std::unique_ptr<MegaGetEntry[]> megaGetCache;
  std::unique_ptr<MegaSetEntry[]> megaSetCache;
  bool megaGetHasProto = false;
  std::vector<u32> megaSetTransAt;  // the entries that add a property
  static inline u32 megaHash(u32 sid, u32 pid) { return (sid * 2654435761u) ^ (pid * 40503u); }
  inline void invalidateMegaSetTrans() {
    for (const u32 i : megaSetTransAt) {
      if (megaSetCache[i].isTrans) {
        megaSetCache[i].shapeId = IC_UNINIT;
        megaSetCache[i].isTrans = 0;
      }
    }
    megaSetTransAt.clear();
  }
  inline void setMegaTrans(MegaSetEntry& e, u8 kind) {
    if (!e.isTrans) {
      // An entry is listed again after it was used for a property that exists
      if (megaSetTransAt.size() > MEGA_SET_MASK) {
        megaSetTransAt.clear();
        for (u32 i = 0; i <= MEGA_SET_MASK; i++)
          if (megaSetCache[i].isTrans)
            megaSetTransAt.push_back(i);
      }
      megaSetTransAt.push_back((u32)(&e - megaSetCache.get()));
    }
    e.isTrans = kind;
  }
  inline void sweepMegaCaches() {
    if (!megaGetCache || !megaGetHasProto)
      return;
    bool anyProto = false;
    for (u32 i = 0; i <= MEGA_GET_MASK; i++) {
      MegaGetEntry& e = megaGetCache[i];
      if (e.shapeId == IC_UNINIT || e.kind == PK_OWN)
        continue;
      if ((e.proto && !ObjSlabPool::isMarkedBit(e.proto)) || !isValMarked(e.cachedVal)) {
        e.shapeId = IC_UNINIT;
        e.kind = PK_NONE;
        e.proto = nullptr;
        e.cachedVal = JS_UNDEF;
      } else {
        anyProto = true;
      }
    }
    megaGetHasProto = anyProto;
  }
  std::unordered_map<JSArray*, std::unordered_map<u32, JSVal>> arrSparse;
  // Units of a long string: a table, and the place behind the unit that was read last
  struct StrUtf16Info {
    std::vector<uint8_t> latin1;          // the units, if none is above U+00FF
    std::unique_ptr<VmUtf16Index> index;  // otherwise, and for offsets of bytes
    bool hasIdx = false;                  // one of them is made
    u32 utf16Len = 0, lastU16 = 0;
    VmUtf16Pos last;
  };
  std::unordered_map<JSString*, StrUtf16Info> strUtf16Cache;
  struct U16FastEnt {
    JSString* s = nullptr;
    StrUtf16Info* info = nullptr;
    const uint8_t* latin1 = nullptr;
    u32 utf16Len = 0;
  };
  static constexpr u32 kU16FastShift = (sizeof(void*) == 8) ? 5u : 4u;
  static_assert(sizeof(U16FastEnt) == (1u << kU16FastShift), "U16FastEnt must be power-of-2 sized");
  static constexpr u32 U16_FAST_MASK = 255u;
  U16FastEnt u16Fast[U16_FAST_MASK + 1u];
  static inline u32 u16FastSlot(const JSString* s) { return (u32)((((uintptr_t)s >> 6) ^ ((uintptr_t)s >> 13)) & U16_FAST_MASK); }
  std::vector<u32> pidToGlobal;
  inline u32 resolveGlobalPid(u32 pid) {
    if (pid < propIsSym.size() && propIsSym[pid])
      return UINT32_MAX;
    if (pid < pidToGlobal.size() && pidToGlobal[pid] != UINT32_MAX)
      return pidToGlobal[pid];
    if (pid >= propNames.size())
      return UINT32_MAX;
    auto it = globalIds.find(propNames[pid]);
    if (it == globalIds.end())
      return UINT32_MAX;
    if (pid >= pidToGlobal.size())
      pidToGlobal.resize(pid + 1, UINT32_MAX);
    pidToGlobal[pid] = it->second;
    return it->second;
  }
  // The global of a property of a global object, UINT32_MAX if no script has named it
  inline u32 globalIdOf(u32 scope, u32 pid) {
    if (!scope)
      return resolveGlobalPid(pid);
    const auto& gids = scriptScopes[scope].gids;
    const auto it = gids.find(pid);
    return it != gids.end() ? it->second : UINT32_MAX;
  }
  // Whether the slot of a global is a property of the global object: not so for let, const and class
  bool globalIsProp(u32 gid) const { return gid != UINT32_MAX && globals[gid] != JS_TDZ && !globalLexical[gid]; }
  void storeGlobalSlot(u32 gid, JSVal val) {
    if (isTag(globals[gid], TAG_TYPED) || isTag(val, TAG_TYPED))
      taEpoch++;
    globals[gid] = val;
    markGlobalConstMut(gid);
    globalMutInFn[gid] = 255;
    if (globalWatched[gid])
      invalidateGlobalWatched(gid);
  }
  void clearGlobalSlot(u32 gid) {
    const bool had = globals[gid] != JS_TDZ;
    storeGlobalSlot(gid, JS_TDZ);
    if (had)
      noteGlobalDeleted(gid);
  }
  const std::vector<u8>* globalsChange = nullptr;  // of the function that is being compiled
  bool mayFoldGlobal(u32 pc) const { return !globalsChange || !(*globalsChange)[pc]; }
  // Whether the slot has a value for good; any call can delete the others
  bool globalStays(u32 gid) const { return globals[gid] != JS_TDZ && (globalNonConfig[gid] || globalLexical[gid]); }
  // Number of the ScriptScope whose global object `o` is, or ~0u
  static u32 scopeOfGlobalObj(const JSObject* o) {
    if (!(o->flags & OBJ_PROXY))
      return ~0u;
    const auto* pr = asNative<JSProxy, NK_PROXY>(const_cast<JSObject*>(o));
    return pr ? pr->globalOf : ~0u;
  }
  inline bool tryGetGlobalFast(const JSObject* o, u32 pid, JSVal& out) {
    const u32 scope = scopeOfGlobalObj(o), gid = scope != ~0u ? globalIdOf(scope, pid) : UINT32_MAX;
    if (!globalIsProp(gid))
      return false;
    out = globals[gid];
    return true;
  }
  inline bool trySetGlobalFast(const JSObject* o, u32 pid, JSVal val) {
    const u32 scope = scopeOfGlobalObj(o), gid = scope != ~0u ? globalIdOf(scope, pid) : UINT32_MAX;
    if (!globalIsProp(gid) || globalIsConst[gid])
      return false;
    storeGlobalSlot(gid, val);
    return true;
  }
  StrUtf16Info& getStrUtf16Info(JSString* s, bool wantIdx);
  const VmUtf16Index& strU16Index(JSString* s);
  u32 strU16Len(JSString* s);
  int32_t strU16CharCodeAt(JSString* s, int64_t target);
  std::string strU16Slice(JSString* s, int64_t st, int64_t en);
  VmUtf16Pos strU16ToByte(JSString* s, size_t unit);
  u32 strByteToU16(JSString* s, VmUtf16Pos at);
  std::vector<JSArray*> joinActive;
  u32 callDepth = 0;
  uintptr_t cStackLimit = 0;
  u32 propToJSON = 0;

  // Whether the stack has `bytes` left. The only limit of a depth: a count says nothing about the stack
  bool stackHas(size_t bytes) const {
#if defined(__hppa__)
    return !vmStackOverflow(vmCurrentStackPtr() + bytes, cStackLimit);
#else
    return !vmStackOverflow(vmCurrentStackPtr(), cStackLimit + bytes);
#endif
  }
  inline void checkStack() {
    if (vmStackOverflow(vmCurrentStackPtr(), cStackLimit))
      throwRangeError("Maximum call stack size exceeded");
  }
  struct DepthGuard {
    u32& d;
    explicit DepthGuard(JSRuntime* rt) : d(rt->callDepth) {
      rt->checkStack();
      ++d;
    }
    ~DepthGuard() {
      if (d)
        --d;
    }
  };

  Unwind* unwindTop = nullptr;
  inline void pushErrFrame(ErrFrame& ef) {
    fillErrFrame(ef);
    errTop = &ef;
  }
  inline void fillErrFrame(ErrFrame& ef) {
    ef.prev = errTop;
    ef.savedGcTop = gcTop;
    ef.savedJitOuter = jitOuter;
    ef.savedLoops = interpLoops;
    ef.savedNativeCl = curNativeCl;
    ef.savedVTop = vtop;
    ef.savedCallDepth = callStack.size();
    ef.savedRecDepth = callDepth;
    ef.savedCompileReferrer = compileReferrer;
    ef.savedCompileScope = compileScope;
    ef.savedCurScope = curScope;
    ef.savedScopeTop = scopeTop;
    ef.savedUnwind = unwindTop;
    ef.savedJoinDepth = joinActive.size();
    ef.savedJsonDepth = jsonVisited.size();
    ef.savedJsonStringifyDepth = jsonStringifyDepth;
    ef.savedGenDepth = activeGenObjs.size();
#ifdef RIVR_JS_WASM
    rivr_wasm::saveFrames(ef.savedWasmTrap, ef.savedWasmExn);
    ef.savedWasmCallDepth = wasmGetCallDepth(wasmState);
#endif
  }
  const JSIntrinsics& intrinsics(u32 realm) const { return __builtin_expect(realm == curRealm, 1) ? static_cast<const JSIntrinsics&>(*this) : realms[realm]->own; }
  // ECMA-262 GetFunctionRealm
  u32 realmOfFunc(const JSClosure* cl) const { return cl->proto && cl->proto->callScope != kAnyScope ? realmOfScope(cl->proto->callScope) : cl->realm < realms.size() ? cl->realm : 0; }
  u32 realmOfFunc(JSVal fn) const;
  // Whether `o` is the built-in object `which` of any realm
  bool isIntrinsic(const JSObject* o, JSObject* JSIntrinsics::* which) const {
    return o == this->*which || ((o->flags & OBJ_PROTO) && std::any_of(realms.begin(), realms.end(), [&](const auto& r) { return r && r->own.*which == o; }));
  }
  bool isFnProto(JSVal v) const { return isTag(v, TAG_OBJ) && isIntrinsic(asPtr<JSObject>(v), &JSIntrinsics::fnProto); }
  // The object of the named properties of an array with a prototype of its own keeps that at hand in nativeData
  static void arrForgetProto(JSArray* a) {
    if ((a->flags & (ARR_HAS_PROPS | ARR_RE_MATCH)) == ARR_HAS_PROPS && a->propsObj)
      a->propsObj->nativeData = nullptr;
  }
  inline JSVal arrProtoValFor(JSArray* a) const {
    if (a->flags & ARR_CUSTOM_PROTO) {
      JSObject* const props = (a->flags & (ARR_HAS_PROPS | ARR_RE_MATCH)) == ARR_HAS_PROPS ? a->propsObj : nullptr;
      if (props && props->nativeData)
        return fromPtr(TAG_OBJ, props->nativeData);
      auto it = exoticProtos.find(a);
      if (it == exoticProtos.end())
        return JS_NULL;
      if (props && isTag(it->second, TAG_OBJ))
        props->nativeData = asPtr<JSObject>(it->second);
      return it->second;
    }
    JSObject* const own = intrinsics(a->flags >> ARR_REALM_SHIFT).arrProto;
    return own ? fromPtr(TAG_OBJ, own) : JS_NULL;
  }
  inline JSVal taProtoValFor(JSTypedArray* t) const {
    if (t->flags & TA_CUSTOM_PROTO) {
      auto it = exoticProtos.find(t);
      return it != exoticProtos.end() ? it->second : JS_NULL;
    }
    const JSIntrinsics& in = intrinsics(t->flags >> ARR_REALM_SHIFT);
    JSObject* p = (t->flags & TA_BUFFER) ? bufProto : ((t->kind < 12 && in.taProtos[t->kind]) ? in.taProtos[t->kind] : in.taProto);
    return p ? fromPtr(TAG_OBJ, p) : JS_NULL;
  }
  inline JSObject* arrProtoFor(JSArray* a) const {
    JSVal pv = arrProtoValFor(a);
    return isTag(pv, TAG_OBJ) ? asPtr<JSObject>(pv) : nullptr;
  }
  inline JSObject* taProtoFor(JSTypedArray* t) const {
    JSVal pv = taProtoValFor(t);
    return isTag(pv, TAG_OBJ) ? asPtr<JSObject>(pv) : nullptr;
  }
  JSVal getProtoVal(JSVal v);
  inline JSVal arrGetAt(JSArray* a, u32 idx) const {
    if (a->flags & ARR_I32)
      return (idx < a->len && idx < a->cap) ? fromNum((double)reinterpret_cast<const int32_t*>(a->data)[idx]) : JS_UNDEF;
    if (idx < a->cap && idx < a->len) {
      JSVal v = a->data[idx];
      return v == JS_HOLE ? JS_UNDEF : v;
    }
    if (idx < a->len && (a->flags & ARR_BIG_SPARSE)) {
      auto it = arrSparse.find(a);
      if (it != arrSparse.end()) {
        auto vit = it->second.find(idx);
        if (vit != it->second.end())
          return vit->second;
      }
    }
    return JS_UNDEF;
  }
  inline void arrSetAt(JSArray* a, u32 idx, JSVal v) {
    if (a->flags & ARR_I32) {
      if (idx < a->cap && isInt32Val(v)) {
        reinterpret_cast<int32_t*>(a->data)[idx] = (int32_t)asNum(v);
        return;
      }
      arrUnpackI32(a);
    }
    if (idx < a->cap) {
      bool clearedSparse = false;
      if ((a->flags & ARR_SPARSE) && idx < a->len && a->data[idx] == JS_HOLE && a->holeCount > 0) {
        if (--a->holeCount == 0 && !(a->flags & ARR_BIG_SPARSE)) {
          a->flags &= ~ARR_SPARSE;
          clearedSparse = true;
        }
      }
      a->data[idx] = v;
      a->flags |= arrValFlags(v);
      wbArrVal(a, v);
      if (clearedSparse && a->len >= 4 &&
          !(a->flags & (ARR_I32 | ARR_SPARSE | ARR_BIG_SPARSE | ARR_HAS_NON_INT | ARR_HAS_NON_NUM | ARR_HAS_HEAP |
                        ARR_FROZEN | ARR_VAL_CACHED | ARR_RE_MATCH)))
        arrPackI32(a);
      return;
    } else {
      a->flags |= ARR_SPARSE | ARR_BIG_SPARSE;
      ArraySlabPool::markDirty(a);
      arrSparse[a][idx] = v;
    }
    a->flags |= arrValFlags(v);
    wbArrVal(a, v);
  }

  [[gnu::noinline, gnu::cold]] void arrGrowSparse(JSArray* a, u32 len);
  [[gnu::noinline, gnu::cold]] void arrSetHoles(JSArray* a, u32 len);
  [[gnu::noinline, gnu::cold]] void arrSpliceSparse(JSArray* a, u32 start, u32 del, u32 ins);

  inline bool isArrHole(JSArray* a, u32 idx) const {
    if (!(a->flags & ARR_SPARSE))
      return false;
    if (idx < a->cap)
      return idx >= a->len || a->data[idx] == JS_HOLE;
    if (a->flags & ARR_BIG_SPARSE) {
      auto it = arrSparse.find(a);
      return it == arrSparse.end() || it->second.find(idx) == it->second.end();
    }
    return true;
  }
  inline void markArrHole(JSArray* a, u32 idx) {
    arrClearObjMono(a);
    if (a->flags & ARR_I32)
      arrUnpackI32(a);
    if (a->flags & ARR_RE_MATCH)
      materializeReMatchProps(a);
    a->flags |= ARR_SPARSE;
    if (idx < a->cap) {
      if (idx >= a->len || a->data[idx] != JS_HOLE) {
        a->data[idx] = JS_HOLE;
        a->holeCount++;
      }
    } else if (a->flags & ARR_BIG_SPARSE) {
      auto it = arrSparse.find(a);
      if (it != arrSparse.end())
        it->second.erase(idx);
    }
  }
  // Elements with an accessor or an attribute that is off are properties of propsObj and holes of the array, which is
  // ARR_BIG_SPARSE then, so that compiled code leaves it alone
  bool arrHasOddElems(const JSArray* a) const {
    constexpr u32 kOdd = ARR_HAS_PROPS | ARR_BIG_SPARSE;
    return __builtin_expect((a->flags & kOdd) == kOdd, 0) && a->propsObj &&
           ((a->propsObj->flags & (OBJ_HAS_ACC | OBJ_DICT)) || shapes[a->propsObj->shapeId].hasIdxKey);
  }
  // Its property in propsObj if element idx is such a one
  bool arrOddElem(const JSArray* a, u32 idx, u32& pid) {
    if (!arrHasOddElems(a))
      return false;
    pid = propKeyId(fromNum((double)idx));
    return objHasOwnAny(a->propsObj, pid);
  }
  // Their indices in order
  std::vector<u32> arrOddIdxs(const JSArray* a) const {
    std::vector<u32> out;
    if (arrHasOddElems(a))
      for (u32 pid : objAllOwnKeys(a->propsObj, true, false))
        if (u32 i; isArrayIndexPid(pid, i))
          out.push_back(i);
    return out;
  }
  std::vector<u32> arrOwnIdxs(JSArray* a) const;
  // Element idx as script reads it: a hole can have an accessor or an element of a prototype behind it
  JSVal arrRead(JSArray* a, u32 idx) {
    if (__builtin_expect(idx >= a->len || ((a->flags & ARR_SPARSE) && isArrHole(a, idx)), 0))
      return getElem(fromPtr(TAG_ARR, a), fromNum((double)idx));
    return arrGetAt(a, idx);
  }
  // Whether reading, setting or deleting elements of an array can run script or see elements of its prototypes
  bool arrElemsRunScript(JSArray* a) const {
    if (arrHasOddElems(a))
      return true;
    if (!(a->flags & ARR_SPARSE))
      return false;
    return arrProtoHasElem || ((a->flags & ARR_CUSTOM_PROTO) && customArrProtoHasElem(a));
  }
  // Whether a new element of the array may meet a setter or a property that can not be written
  bool arrNewElemRunsScript(JSArray* a) const {
    return arrHasOddElems(a) || __builtin_expect(arrProtoHasElem, 0) || ((a->flags & ARR_CUSTOM_PROTO) && customArrProtoHasElem(a));
  }
  [[gnu::noinline, gnu::cold]] bool customArrProtoHasElem(JSArray* a) const;
  inline void clearArrHole(JSArray* a, u32 idx) {
    if (!(a->flags & ARR_SPARSE))
      return;
    if (idx < a->cap && a->data[idx] == JS_HOLE) {
      a->data[idx] = JS_UNDEF;
      a->flags |= ARR_HAS_NON_NUM | ARR_HAS_NON_INT;
      if (a->holeCount > 0 && --a->holeCount == 0 && !(a->flags & ARR_BIG_SPARSE))
        a->flags &= ~ARR_SPARSE;
    }
  }

  // Common property & symbol ids
  u32 propLength = 0, propByteLength = 0, propByteOffset = 0, propBuffer = 0, propCallee = 0;
  u32 idxPids[16] = {};
  std::vector<u32> argsShapes[2];  // by the number of arguments, sloppy and strict
  JSVal valTypeUndef = JS_UNDEF, valTypeBool = JS_UNDEF, valTypeNum = JS_UNDEF, valTypeStr = JS_UNDEF;
  JSVal valTypeObj = JS_UNDEF, valTypeFunc = JS_UNDEF, valTypeSym = JS_UNDEF, valTypeBigint = JS_UNDEF;
  bool customHasInstance = false;
  bool customSpecies = false;  // some constructor has a Symbol.species that is not the built-in one
  bool hasAnyTypedArray = false;
  u32 propPrototype = 0, propConstructor = 0, propProto = 0, propMessage = 0, propName = 0, propStack = 0, propCause = 0;
  u32 propWritable = 0, propEnumerable = 0, propConfigurable = 0;
  u32 propValue = 0, propDone = 0, propNext = 0, propReturn = 0, propThen = 0, propDefault = 0, propEsModule = 0;
  u32 propGet = 0, propSet = 0, propHas = 0, propDeleteProperty = 0, propApply = 0, propConstruct = 0, propOwnKeys = 0;
  u32 propGetProtoOf = 0, propSetProtoOf = 0, propIsExtensible = 0, propPreventExtensions = 0;
  u32 propGetOwnPropDesc = 0, propDefineProperty = 0, propValueOf = 0, propToString = 0;
  JSVal valObjToStr = JS_UNDEF;
  u32 symIterator = 0, symAsyncIterator = 0, symToPrimitive = 0, symToStringTag = 0;
  u32 symDispose = 0, symAsyncDispose = 0, symHasInstance = 0, symIsConcatSpreadable = 0, symSpecies = 0;
  u32 symMatch = 0, symMatchAll = 0, symReplace = 0, symSearch = 0, symSplit = 0, symUnscopables = 0;
  u32 propSymIterator = 0, propSymAsyncIterator = 0, propSymToPrimitive = 0, propSymToStringTag = 0;
  u32 propSymDispose = 0, propSymAsyncDispose = 0, propSymHasInstance = 0, propSymIsConcatSpreadable = 0, propSymSpecies = 0;
  u32 propSymMatch = 0, propSymMatchAll = 0, propSymReplace = 0, propSymSearch = 0, propSymSplit = 0, propSymUnscopables = 0;
  std::vector<OpenIter> openIters;

  // Event loop, console & native closure context
  MicrotaskRing nextTicks;
  MicrotaskRing microtasks;
  std::vector<JSTimer> timers;
  static inline bool timerHeapLater(const JSTimer& a, const JSTimer& b) {
    if (a.fireAtMs != b.fireAtMs)
      return a.fireAtMs > b.fireAtMs;
    return a.seq > b.seq;
  }
  inline void pushTimer(JSTimer&& tm) {
    timers.push_back(std::move(tm));
    std::push_heap(timers.begin(), timers.end(), timerHeapLater);
  }
  inline bool popDueTimer(double dueCutoff, JSTimer& out) {
    while (!timers.empty()) {
      const JSTimer& top = timers.front();
      if (top.cancelled || cancelledTimers.count(top.id)) {
        u32 cid = top.id;
        std::pop_heap(timers.begin(), timers.end(), timerHeapLater);
        timers.pop_back();
        cancelledTimers.erase(cid);
        continue;
      }
      if (top.fireAtMs > dueCutoff)
        return false;
      std::pop_heap(timers.begin(), timers.end(), timerHeapLater);
      out = std::move(timers.back());
      timers.pop_back();
      return true;
    }
    return false;
  }
  inline bool hasActiveTimers() const {
    if (timers.empty())
      return false;
    if (cancelledTimers.empty())
      return true;
    for (const auto& tm : timers)
      if (!tm.cancelled && cancelledTimers.count(tm.id) == 0)
        return true;
    return false;
  }
  std::vector<AtomicWaiter> atomicWaiters;
  std::function<void()> hostWakeup;
  bool hasReadyAtomicWaiters() const;
  void drainReadyAtomicWaiters();
  void cancelAllAtomicWaiters();
  std::unordered_set<u32> cancelledTimers;
  std::unordered_map<std::string, double> consoleTimers;
  std::unordered_map<std::string, u64> consoleCounts;
  u32 nextTimerId = 1;
  u64 nextTimerSeq = 1;
  JSClosure* curNativeCl = nullptr;
  JSVal pendingNewTarget = JS_UNDEF;
  JSClosure* pendingNewTargetCl = nullptr;
  bool hasAnyBigInt = false;
  bool listIsProto = false;  // some object has inherited from an array or a typed array
  void markHasBigInt() {
    if (!hasAnyBigInt) {
      hasAnyBigInt = true;
      invalidateAllJit();
    }
  }
  bool hasNonAsciiStr = false;  // only a hint for what is worth to be compiled, code must look at the flags of a text
  bool inNewErr = false, inPrepStack = false, inUncaughtPrint = false;  // against recursion while an error is created or shown
  std::string currentDir = ".";
  std::string currentParseFile;
  u32 compileReferrer = ~0u;    // for code of eval() and new Function: the referrer of the caller
  size_t lazyMinSource = 4096;  // functions of a source of this size are compiled at their first call
  JSVal alsContext = JS_UNDEF;
  JSVal (*codeForEval)(JSRuntime*, JSVal) = nullptr;  // HostGetCodeForEval: the text of an object, else undefined
  Tier1State* tier1 = nullptr;

  // GC & VM state
  GcFrame* gcTop = nullptr;
  uintptr_t jitOuter = 0;  // frame of the function that entered a script, native or compiled code first, 0 if none runs
  uintptr_t gcStackFrom = 0;
  // For each function that runs a script or calls a native or compiled code, also of WebAssembly
  struct InCompiled {
    JSRuntime* rt;
    uintptr_t prev;
    [[gnu::always_inline]] explicit InCompiled(JSRuntime* r) : rt(r), prev(r->jitOuter) {
      if (!prev)
#if defined(__GNUC__) && !defined(__rivr__)
        r->jitOuter = (uintptr_t)__builtin_frame_address(0);
#else
        r->jitOuter = vmCurrentStackPtr();
#endif
    }
    InCompiled(const InCompiled&) = delete;
    InCompiled& operator=(const InCompiled&) = delete;
    ~InCompiled() { rt->jitOuter = prev; }
  };
  // The frame of execBytecode(), which lists its values: what is left in it after an error is no root.
  // The registers of its callers are saved in the frame of the function that calls it
  struct InterpLoop {
    JSRuntime* rt;
    InterpLoop* prev;
    uintptr_t from, to;
    [[gnu::always_inline]] explicit InterpLoop(JSRuntime* r) : rt(r), prev(r->interpLoops) {
#if defined(__GNUC__) && !defined(__rivr__)
      __builtin_unwind_init();
#endif
      from = to = vmFrameBottom();
      r->interpLoops = this;
    }
    InterpLoop(const InterpLoop&) = delete;
    InterpLoop& operator=(const InterpLoop&) = delete;
    ~InterpLoop() { rt->interpLoops = prev; }
  };
  InterpLoop* interpLoops = nullptr;
  uintptr_t thrownFrom = 0;  // the stack pointer of the last throwVal()
  [[gnu::noinline]] void clearDeadStack();
  [[gnu::always_inline]] void clearAfterError() {
    vmClearRegisters();  // the next call saves them on the stack
    clearDeadStack();
    vmClearRegisters();
  }
  template <bool IsGen, typename... A>
  [[gnu::always_inline]] JSVal interpret(JSClosure* cl, const A&... a) {
    const InterpLoop loop(this);
    if (!IsGen && cl->proto->hasTry)
      return execBytecode<false, true>(cl, a...);
    return execBytecode<IsGen, false>(cl, a...);
  }
  std::vector<JSVal> vstack;
  size_t vtop = 0;
  size_t allocSinceGC = 0, allocBytes = 0, gcThreshold = 131072, gcByteThreshold = 48u << 20, gcRuns = 0;
  struct Spare {
    void* p = nullptr;
    size_t size = 0;
    ~Spare() { std::free(p); }
  } gcSpare, errSpare;  // gcSpare: for the collector when there is no other memory, which goes on without but is slower
                        // then. errSpare: for the buffers of who catches the error that there is none
  bool gcStress = false;  // no larger threshold for many live cells
  static inline bool checksRoots = false;  // for tests: checkRoots() before each collection
  size_t gcMinorRuns = 0, gcMajorRuns = 0, gcOldLive = 0, gcLastMajorLive = 0, gcLastMajorChunks = 0;
  size_t gcMarkedElems = 0, gcOldElems = 0, gcLastMajorElems = 0;  // bytes of elements and long texts outside of the cells
  size_t gcCellsSinceMajor = 0, gcBytesSinceMajor = 0;
  size_t gcOldWait = 4;  // times the old part that is allocated until it is looked at again; longer if that frees little
  bool gcWasMajor = false;
  size_t gcPeakLive = 0, gcPeakElems = 0;  // the most of gcLastMajorLive and gcLastMajorElems since memory was given back
  size_t taAllocSinceGC = 0, biAllocSinceGC = 0, taAllocBytes = 0;
  u32 gcHighSurvMajors = 0;
  bool gcHighSurvival = false;
  bool gcMarksSticky = false;
  bool gcSweepSticky = true;
  std::vector<JSObject*> liveWeakMaps, liveWeakSets, liveWeakRefs, liveFinRegs;
  std::vector<JSObject*> activeGenObjs;
  std::vector<JSTypedArray*> dirtyTAs;
  static inline void wbObj(JSObject* o) { ObjSlabPool::writeBarrier(o); }
  static inline void wbObjVal(JSObject* o, JSVal v) {
    if (isHeapVal(v))
      ObjSlabPool::writeBarrier(o);
  }
  static inline void wbArr(JSArray* a) { ArraySlabPool::writeBarrier(a); }
  static inline void wbArrVal(JSArray* a, JSVal v) {
    if (isHeapVal(v))
      ArraySlabPool::writeBarrier(a);
  }
  static inline void wbUpvalVal(Upval* u, JSVal v) {
    if (isHeapVal(v) && !(u->flags & GC_PIN))
      UpvalSlabPool::writeBarrier(u);
  }
  static inline void wbClosure(JSClosure* c) {
    if (!(c->flags & CL_STACK))
      ClosureSlabPool::writeBarrier(c);
  }
  static inline void wbClosureVal(JSClosure* c, JSVal v) {
    if (isHeapVal(v) && !(c->flags & CL_STACK))
      ClosureSlabPool::writeBarrier(c);
  }
  size_t gcMinObjThreshold = 131072, gcMaxObjThreshold = 5242880, gcInfantObjCap = 1048576;
  size_t gcMinByteThreshold = 48u << 20, gcMaxByteThreshold = 256u << 20, gcHardMaxObjs = vmMaxHeapCells(sizeof(JSArray));
  void setGcProfile(size_t objThreshold, size_t byteThreshold, size_t maxObjs) {
    gcMinObjThreshold = std::max<size_t>(objThreshold, 1024);
    gcMaxObjThreshold = std::max<size_t>(maxObjs, gcMinObjThreshold);
    gcInfantObjCap = std::clamp<size_t>(gcMinObjThreshold * 8, gcMinObjThreshold, gcMaxObjThreshold);
    gcMinByteThreshold = std::max<size_t>(byteThreshold, 512u << 10);
    gcMaxByteThreshold = std::max<size_t>(gcMinByteThreshold * 5, gcMinByteThreshold);
    gcHardMaxObjs = std::max<size_t>(gcMaxObjThreshold + (gcMaxObjThreshold >> 1), vmMaxHeapCells(sizeof(JSArray)));
    gcThreshold = gcMinObjThreshold;
    gcByteThreshold = gcMinByteThreshold;
  }
  static constexpr u32 PROTO_PROP_EPOCHS = 256u;
  static constexpr u32 SHAPE_NUM_EPOCHS = 256u;
  u64 protoEpoch = 1, numFieldEpoch = 1, objMetaEpoch = 1, taEpoch = 1, shapeGuardEpoch = 1;
  u64 taLenEpoch = 1;  // a typed array has got another length or place, other than by a store to a variable
  u32 slowCallEpoch = 0;
  u64 protoPropEpoch[PROTO_PROP_EPOCHS];
  // Which values without own names give their elements when they are iterated, in every realm; 0 is unknown. See js_iter_start()
  static constexpr u32 SEQ_ARR = 1, SEQ_STR = 2, SEQ_TA = 4, SEQ_KNOWN = 8;
  u32 seqPlain = 0;
  u64 shapeNumEpoch[SHAPE_NUM_EPOCHS];
  u16 protoPropBucketCnt[PROTO_PROP_EPOCHS] = {};
  bool anyProtoWatched = false;
  bool anyNumSlotWatched = false;
  bool anyBoolSlotWatched = false;
  bool anyObjSlotWatched = false;
  inline u64 propProtoEp(u32 pid) const { return protoPropEpoch[pid & (PROTO_PROP_EPOCHS - 1u)]; }
  inline const u64* propProtoEpAddr(u32 pid) const { return &protoPropEpoch[pid & (PROTO_PROP_EPOCHS - 1u)]; }
  inline u64 shapeNumEp(u32 sid) const { return shapeNumEpoch[sid & (SHAPE_NUM_EPOCHS - 1u)]; }
  inline const u64* shapeNumEpAddr(u32 sid) const { return &shapeNumEpoch[sid & (SHAPE_NUM_EPOCHS - 1u)]; }
  inline void watchProtoProp(u32 pid) {
    if (!curWatchProto)
      return;
    auto [it, ins] = protoPropDeps.try_emplace(pid);
    if (ins) {
      u32 st = pid & (PROTO_PROP_EPOCHS - 1u);
      if (protoPropBucketCnt[st] < UINT16_MAX)
        protoPropBucketCnt[st]++;
    }
    addDepProto(it->second, curWatchProto);
    anyProtoWatched = true;
  }
  inline void watchAllProto() {
    if (!curWatchProto)
      return;
    addDepProto(allProtoDeps, curWatchProto);
    anyProtoWatched = true;
  }
  inline void watchArrProto() {
    if (!curWatchProto)
      return;
    addDepProto(arrProtoDeps, curWatchProto);
    anyProtoWatched = true;
  }
  inline void watchCustomHasInstance() {
    if (curWatchProto)
      addDepProto(customHasInstDeps, curWatchProto);
  }
  void noteCustomHasInstance() {
    customHasInstance = true;
    if (!customHasInstDeps.empty()) {
      auto victims = std::move(customHasInstDeps);
      customHasInstDeps.clear();
      invalidateProtos(victims);
    }
  }
  inline void watchNoTypedArray() {
    if (curWatchProto)
      addDepProto(noTaDeps, curWatchProto);
  }
  void noteTypedArray() {
    if (!hasAnyTypedArray) {
      hasAnyTypedArray = true;
      if (!noTaDeps.empty()) {
        auto victims = std::move(noTaDeps);
        noTaDeps.clear();
        invalidateProtos(victims);
      }
    }
  }
  inline void watchShapeProto(u32 sid) {
    if (curWatchProto && sid < shapes.size())
      addDepProto(shapeProtoDeps[sid], curWatchProto);
  }
  inline void watchShapeNumSlots(u32 sid, u64 mask) {
    if (sid < shapes.size() && mask) {
      shapes[sid].numSlotWatchedMask |= mask;
      anyNumSlotWatched = true;
      if (JSProto* p = curWatchProto) {
        auto& vec = shapeNumDeps[sid];
        for (auto& e : vec)
          if (e.second == p) {
            e.first |= mask;
            return;
          }
        vec.push_back({mask, p});
      }
    }
  }
  inline bool isShapeSlotNonNum(u32 sid, u32 sl) const {
    if (sl < 64u)
      return (shapes[sid].nonNumMask & (1ULL << sl)) != 0;
    if (sl >= MAX_NUM_TRACK_SLOTS)
      return true;
    u32 wi = (sl - 64u) >> 6;
    const auto& ext = shapes[sid].nonNumExt;
    return wi < ext.size() && (ext[wi] & (1ULL << (sl & 63u))) != 0;
  }
  inline void watchShapeNumSlot(u32 sid, u32 sl) {
    if (sl < 64u) {
      watchShapeNumSlots(sid, 1ULL << sl);
      return;
    }
    if (sid < shapes.size() && sl < MAX_NUM_TRACK_SLOTS) {
      shapes[sid].numExtWatched = true;
      anyNumSlotWatched = true;
      if (JSProto* p = curWatchProto)
        addDepProto(shapeNumExtDeps[sid], p);
    }
  }
  inline void watchShapeBoolSlots(u32 sid, u64 mask) {
    if (sid < shapes.size() && mask) {
      shapes[sid].boolSlotWatchedMask |= mask;
      anyBoolSlotWatched = true;
      if (JSProto* p = curWatchProto) {
        auto& vec = shapeBoolDeps[sid];
        for (auto& e : vec)
          if (e.second == p) {
            e.first |= mask;
            return;
          }
        vec.push_back({mask, p});
      }
    }
  }
  inline bool isWatchedTargetShapeOk(u32 tsid) const {
    if (tsid == 0 || tsid >= shapes.size() || tsid == dictShapeId || tsid == proxyShapeId)
      return false;
    const Shape& tsh = shapes[tsid];
    return !tsh.sawTrans && !tsh.hasSlowSet && tsh.slowSetClone == 0 && !tsh.hasAcc;
  }
  inline void watchObjShapeTarget(u32 tsid) {
    if (!isWatchedTargetShapeOk(tsid))
      return;
    shapes[tsid].objSlotTargetWatched = true;
    if (JSProto* p = curWatchProto)
      addDepProto(objTargetProtoDeps[tsid], p);
  }
  inline u32 peekObjSlotShape(u32 sid, u32 slot) const {
    if (sid >= shapes.size() || slot >= 64u)
      return 0;
    const Shape& sh = shapes[sid];
    if (sh.monoObjWrites < 12u || !(sh.objSlotMonoMask & (1ULL << slot)) || slot >= sh.slotObjShape.size())
      return 0;
    u32 tsid = sh.slotObjShape[slot];
    return isWatchedTargetShapeOk(tsid) ? tsid : 0u;
  }
  inline void watchShapeObjSlot(u32 sid, u32 slot, u32 targetSid) {
    if (sid >= shapes.size() || slot >= 64u || targetSid == 0 || targetSid >= shapes.size())
      return;
    u64 bit = 1ULL << slot;
    shapes[sid].objSlotWatchedMask |= bit;
    anyObjSlotWatched = true;
    if (JSProto* p = curWatchProto) {
      auto& vec = shapeObjDeps[sid];
      bool found = false;
      for (auto& e : vec)
        if (e.second == p) {
          e.first |= bit;
          found = true;
          break;
        }
      if (!found)
        vec.push_back({bit, p});
    }
    shapes[targetSid].objSlotTargetWatched = true;
    auto& tvec = objSlotTargetDeps[targetSid];
    for (auto& te : tvec)
      if (te.first == sid && te.second == slot)
        return;
    tvec.push_back({sid, slot});
  }
  void patchOutProto(JSProto* p);
  void dropJitEntry(JSProto* p, bool clearBaseline = true);
  bool restoreBaselineOrDrop(JSProto* p);
  static void dropJitLoops(JSProto* p);
  void dropJitCode(JSProto* p);
  bool isCodeOf(const JitCode& c, const std::pair<JSProto*, u32>& made) const;
  void invalidateProtos(const std::vector<JSProto*>& roots);
  void invalidateProto(JSProto* rootP) {
    if (!rootP)
      return;
    std::vector<JSProto*> one = {rootP};
    invalidateProtos(one);
  }
  void markShapeObjSlotPoly(u32 sid, u32 slot);
  void invalidateObjSlotTarget(u32 targetSid);
  void invalidateProtoPropWatched(u32 pid);
  void invalidateProtoWatched();
  inline void bumpProtoEpochProp(u32 pid) {
    protoEpoch++;
    protoWatch.invalidate();
    u32 st = pid & (PROTO_PROP_EPOCHS - 1u);
    protoPropEpoch[st]++;
    if (pid == propSymIterator || pid == propNext)
      seqPlain = 0;
    if (__builtin_expect(protoPropBucketCnt[st] != 0 || !allProtoDeps.empty(), 0))
      invalidateProtoPropWatched(pid);
  }
  inline void bumpProtoEpochAll() {
    protoEpoch++;
    protoWatch.invalidate();
    for (u32 i = 0; i < PROTO_PROP_EPOCHS; i++)
      protoPropEpoch[i]++;
    seqPlain = 0;
    if (__builtin_expect(anyProtoWatched, 0))
      invalidateProtoWatched();
  }
  JSArray* valArr = nullptr;
  u32 valShape = 0, valLen = 0;
  u64 valEpoch = 0;
  bool gcEnabled = true;

  inline void arrClearObjMono(JSArray* a) {
    if (__builtin_expect((a->flags & ARR_OBJ_MONO) != 0, 0)) {
      a->flags &= ~ARR_OBJ_MONO;
      a->holeCount = 0;
    }
  }
  inline u32 probeArrObjMono(JSArray* a) {
    if (a->flags & ARR_OBJ_MONO)
      return a->holeCount;
    constexpr u32 kBad = ARR_OBJ_POLY | ARR_SPARSE | ARR_BIG_SPARSE | ARR_I32 | ARR_RE_MATCH |
                         ARR_CUSTOM_PROTO | ARR_HAS_PROPS | ARR_FROZEN;
    if ((a->flags & kBad) || a->len == 0 || a->len > 1024u)
      return 0;
    JSVal v0 = a->data[0];
    if (!isTag(v0, TAG_OBJ)) {
      a->flags |= ARR_OBJ_POLY;
      return 0;
    }
    JSObject* o0 = asPtr<JSObject>(v0);
    if ((o0->flags & OBJ_DICT) || !isWatchedTargetShapeOk(o0->shapeId))
      return 0;
    u32 sid = o0->shapeId;
    for (u32 i = 1; i < a->len; i++) {
      JSVal vi = a->data[i];
      if (!isTag(vi, TAG_OBJ)) {
        a->flags |= ARR_OBJ_POLY;
        return 0;
      }
      JSObject* oi = asPtr<JSObject>(vi);
      if ((oi->flags & OBJ_DICT) || oi->shapeId != sid) {
        if ((oi->flags & OBJ_DICT) || oi->proto != o0->proto)
          a->flags |= ARR_OBJ_POLY;
        return 0;
      }
    }
    a->flags |= ARR_OBJ_MONO;
    a->holeCount = sid;
    return sid;
  }
  inline void recElemArrObj(ElemIC* ic, JSArray* a) {
    if (!ic)
      return;
    if (a->len && !(a->flags & ARR_I32))
      ic->sawBoxed = true;
    if (ic->elemObjSid == UINT32_MAX)
      return;
    u32 sid = probeArrObjMono(a);
    if (sid == 0)
      ic->elemObjSid = UINT32_MAX;
    else if (ic->elemObjSid == 0)
      ic->elemObjSid = sid;
    else if (ic->elemObjSid != sid)
      ic->elemObjSid = UINT32_MAX;
  }
  inline void invalidateArrVal(JSArray* a) {
    if (__builtin_expect((a->flags & (ARR_VAL_CACHED | ARR_OBJ_MONO)) != 0, 0)) {
      if (a->flags & ARR_VAL_CACHED) {
        a->flags &= ~ARR_VAL_CACHED;
        if (valArr == a)
          valArr = nullptr;
      }
      if (a->flags & ARR_OBJ_MONO) {
        a->flags &= ~ARR_OBJ_MONO;
        a->holeCount = 0;
      }
    }
  }
  inline void noteProtoPropWrite(JSObject* o, u32 pid) {
    if (__builtin_expect((o->flags & OBJ_PROTO) && !arrProtoHasElem, 0) && pid < propNames.size()) {
      const std::string& nm = propNames[pid];
      if (!nm.empty() && (unsigned char)(nm[0] - '0') < 10u) {
        arrProtoHasElem = 1;
        if (!arrProtoDeps.empty()) {
          auto victims = std::move(arrProtoDeps);
          arrProtoDeps.clear();
          invalidateProtos(victims);
        }
      }
    }
  }
  inline void noteObjShapeGuardMut(const JSObject* o) {
    if (__builtin_expect(o && shapes[o->shapeId].hoistedWatched, 0))
      shapeGuardEpoch++;
    if (__builtin_expect(o && shapes[o->shapeId].objSlotTargetWatched, 0))
      invalidateObjSlotTarget(o->shapeId);
  }
  inline void bumpObjMetaEpoch() {
    objMetaEpoch++;
    valArr = nullptr;
  }
  inline void bumpObjMetaEpochObj(const JSObject* o) {
    objMetaEpoch++;
    valArr = nullptr;
    noteObjShapeGuardMut(o);
  }
  inline void bumpObjMetaEpochTrans(u32 oldSid) {
    objMetaEpoch++;
    valArr = nullptr;
    shapes[oldSid].sawTrans = true;
    if (__builtin_expect(shapes[oldSid].hoistedWatched, 0))
      shapeGuardEpoch++;
    if (__builtin_expect(shapes[oldSid].objSlotTargetWatched, 0))
      invalidateObjSlotTarget(oldSid);
  }
  [[gnu::noinline]] JSVal* globalSlotAddr(u32 idx);
  inline u64 jitEpoch() const {
    return jitInvalidEpoch;
  }
  void invalidateAllJit(const char* = nullptr);
  static void clearIcStale(JSProto* p) {
    p->icMisses = 0;
    u8 keepTrack = (p->icRecompiles < 2) ? 1 : 0;
    for (auto& pic : p->propICs)
      pic.icFlags = (u8)((pic.icFlags & ~3u) | (pic.mega ? 0u : keepTrack));
    for (auto& cic : p->callICs)
      cic.icFlags = (u8)((cic.icFlags & ~3u) | (cic.mega ? 0u : keepTrack));
    for (ElemIC& eic : p->elemICs)
      eic.compiledFor = eic.seen();
  }
  void renewJitGen(JSProto* p);
  [[gnu::noinline, gnu::cold]] void noteIcStaleHit(JSProto* owner);
  [[gnu::noinline, gnu::cold]] void onMegaGetOwn(PropIC* ic, u32 sid, u32 slot);
  [[gnu::noinline, gnu::cold]] void onMegaGetProto(PropIC* ic, u32 sid, JSObject* proto, JSVal val);
  [[gnu::noinline, gnu::cold]] void onCallIcTrack(CallIC* ic, JSVal callee);
  [[gnu::noinline, gnu::cold]] void onMegaGetFuncOwn(PropIC* ic, u32 sid, u32 slot);
  void indexJitPatchSites(JitImage& img);
  void patchJitCallers(JSProto* p, void* entryPtr, void* fastPtr);
  static void* reenterFixedFor(u32 nparams);
  void reconcileJitPatchSites(JitImage& img);
  void placeJitCode(JitCode& c, const JitImage& img, Obj& obj) {
    c.img = &img;
    c.obj = &obj;
    jitCodeAt[(uintptr_t)img.base] = &c;
    trapScope.registerImage(img, obj);
  }
  // For tests: the code of the compiler threads is taken at each n-th question for it, whatever time it needs
  u32 jitPace = 0, jitAsked = 0;
  inline bool jitCodeReady() { return __builtin_expect(jitPace != 0, 0) ? jitPaceReady() : asyncJit.hasReady.load(std::memory_order_relaxed); }
  [[gnu::noinline, gnu::cold]] bool jitPaceReady();
  [[gnu::noinline, gnu::cold]] void installAsyncJit();

  // Exception state
  ErrFrame* errTop = nullptr;
  // errFrame and tryDepth of an iterator that is opened now
  void noteOpenIter(JSVal iter) {
    const bool gen = errTop && errTop->gen && errTop->gen->inJit;
    const size_t tries = gen ? errTop->gen->tries() : errTop && errTop->jit ? errTop->jit->tryDepth(errTop->jitRegion) : SIZE_MAX;
    OpenIter& oi = openIters.emplace_back();  // filled in place: copying what was just written is slow
    oi.iter = iter;
    oi.next = JS_TDZ;
    oi.errFrame = errTop;
    oi.tryDepth = tries;
  }
  JSGenObj* activeSyncGen = nullptr;
  JSVal thrownVal = JS_UNDEF;  // until a script catches it
  JSVal placedVal = JS_TDZ;    // what throwPlace belongs to; only compared, so it holds nothing
  void (*hostMarkRoots)(JSRuntime*, void*) = nullptr;
  // Called in every collection when all that is reachable is marked, and again until neither it nor a WeakMap marks
  // more. It may ask isValMarked() and mark, and returns whether it marked something. hostMarked has the objects with
  // OBJ_HOST that were scanned since it was last cleared; old ones that a minor collection does not scan are missing
  bool (*hostMarkStep)(JSRuntime*, void*) = nullptr;
  std::vector<JSObject*> hostMarked;
  void (*hostPostGcSweep)(JSRuntime*, void*) = nullptr;
  void (*hostUnhandledRejection)(JSRuntime*, JSObject*, JSVal, void*) = nullptr;
  void* hostMarkData = nullptr;
  void (*hostScheduleAsync)(std::function<void()>, void*) = nullptr;
  void* hostScheduleAsyncData = nullptr;
  size_t wasmAsyncMinBytes = 4096;
  // For compileStreaming() and instantiateStreaming(): a promise of the bytes of what should be a Response, or it throws
  JSVal (*hostResponseBytes)(JSRuntime*, JSVal) = nullptr;
  inline bool hasReadyWasmAsync() const {
#ifdef RIVR_JS_WASM
    return wasmHasReadyAsync(this);
#else
    return false;
#endif
  }
  inline bool hasPendingWasmAsync() const {
#ifdef RIVR_JS_WASM
    return wasmHasPendingAsync(this);
#else
    return false;
#endif
  }
  std::vector<JSObject*> unhandledRejections;

  // JIT / CLI / Sandbox state
#ifdef RIVR_BROWSER_SANDBOX
  static constexpr bool kDefaultNodeHostAPIs = false;
#else
  static constexpr bool kDefaultNodeHostAPIs = true;
#endif
  bool enableNodeHostAPIs = kDefaultNodeHostAPIs;
  bool builtinsInitialized = false;
  bool jitEnabled = true, verifyIr = false, dumpIr = false, stats = std::getenv("BRWSR_JIT_STATS") != nullptr;
  u32 icRecompileCount = 0;
  u32 tier3Compiles = 0;
  // Time-replenishing token buckets for Tier-3 promotions and IC recompiles (long-lived runtimes)
  double tier3Tokens = 48.0, tier3TokensAt = 0.0;
  double icRecompileTokens = 64.0, icRecompileTokensAt = 0.0;
  bool hasTier3Budget(bool hasLoops) {
    const double now = vmNowMs();
    const double cap = (protos.size() < 600u) ? 36.0 : 48.0;
    if (tier3TokensAt <= 0.0) {
      tier3Tokens = cap;
      tier3TokensAt = now;
    } else {
      tier3Tokens = std::min(cap, tier3Tokens + (now - tier3TokensAt) * 0.005);
      tier3TokensAt = now;
    }
    return tier3Tokens >= (hasLoops ? 1.0 : 16.0);
  }
  void spendTier3Token() {
    tier3Tokens = std::max(0.0, tier3Tokens - 1.0);
    tier3Compiles++;
  }
  bool hasIcRecompileBudget() {
    const double now = vmNowMs();
    const double cap = (protos.size() >= 600u) ? 64.0 : (protos.size() >= 480u ? 16.0 : 32.0);
    if (icRecompileTokensAt <= 0.0) {
      icRecompileTokens = cap;
      icRecompileTokensAt = now;
    } else {
      icRecompileTokens = std::min(cap, icRecompileTokens + (now - icRecompileTokensAt) * 0.020);
      icRecompileTokensAt = now;
    }
    return icRecompileTokens >= 1.0;
  }
  void spendIcRecompileToken() {
    icRecompileTokens = std::max(0.0, icRecompileTokens - 1.0);
    icRecompileCount++;
  }
  double firstJitMs = 0.0;
  double jitCompileMs = 0.0, parseMs = 0.0, bcCompileMs = 0.0;
  // Large programs: this thread builds code for a fifth of the time at most, with 50 ms in reserve; meanwhile functions
  // are interpreted
  double jitShareMs = 50.0, jitShareAt = 0.0;
  struct JitShare {
    JSRuntime* rt;
    double from = vmNowMs();
    bool inner = std::exchange(rt->jitBusy, true);
    ~JitShare();
  };
  bool jitBusy = false;
  static constexpr u32 kLargeForJit = 3072;
  bool isLargeForJit() const {
    if (!asyncJit.enabled || verifyIr || dumpIr)
      return false;
    if (protos.size() >= kLargeForJit)
      return true;
    if (execDeadlineMs > 0.0 && protos.size() >= 600u)
      return (execDeadlineMs - vmNowMs() < 500.0) ||
             asyncJit.pending.load(std::memory_order_relaxed) >= asyncJit.maxPending() / 2u;
    return false;
  }
  // Calls and rounds of loops after which functions of a large program are compiled, 0 in others. The more functions
  // there are, the more of them run only while it starts. A loop that runs long in one call does not wait for it
  u32 jitWorkDue() const {
    const size_t n = protos.size();
    return n < kLargeForJit || !isLargeForJit() ? 0 : (u32)std::min<size_t>(64u + (n - kLargeForJit) / 4u, 4096u);
  }
  [[gnu::noinline]] bool jitShareLeft();
  // For tests that look at the code: no thread makes what would be made here
  static inline bool jitHereFirst = false;
  bool jitHere = jitHereFirst;
  size_t jitCompiles = 0, asyncEpochDrops = 0;
  // Instructions of the IR for all functions of a compilation. Beyond it the code is not worth its time and memory
  u64 jitIrLimit = 1u << 19;
  u64 jitIrMost = 0;  // that a compilation had
  double startTimeMs;
  double execDeadlineMs = 0.0;
  u32 execTickCounter = 0;
  bool execTimedOut = false;
  bool hasNoDeadlineJit = false;
  bool hostLimitsTime = false;  // the host sets limits for some of its calls: all compiled code minds them

  // With a time limit, also one far away, the host can look after its own work in a long task: it is called at a check
  // of the time from hostPollAtMs on, which it sets again. It runs no script and makes no value, since compiled code has
  // not given its roots; execTimedOut = true ends the task as the limit does
  void (*hostPoll)(JSRuntime*) = nullptr;
  double hostPollAtMs = 0.0;
  bool pastDeadline() {
    if (execTimedOut || execDeadlineMs <= 0.0)
      return execTimedOut;
    const double now = vmNowMs();
    if (hostPoll && now >= hostPollAtMs)
      hostPoll(this);
    return execTimedOut || (execDeadlineMs > 0.0 && now >= execDeadlineMs);
  }
  [[gnu::noinline, gnu::cold]] void checkExecDeadlineSlow();
  inline void checkExecDeadline() {
    if (__builtin_expect(execTimedOut || (execDeadlineMs > 0.0 && ((++execTickCounter & 0xFFFFu) == 0)), 0))
      checkExecDeadlineSlow();
  }

  [[gnu::noinline, gnu::cold]] explicit JSRuntime(bool enableNodeHost = kDefaultNodeHostAPIs,
                                                  bool autoInitBuiltins = true);

  ~JSRuntime();

  // --- GC Mark & Sweep (with Ephemeron WeakMap/WeakSet Support) ---
  void markBigInt(JSBigInt* b) {
    if (b)
      b->flags |= GC_MARK;
  }
  bool isValMarked(JSVal v) const;
  [[gnu::noinline]] void markObjDict(JSObject* o);
  [[gnu::noinline]] void markObjExtra(JSObject* o);
  [[gnu::noinline, gnu::cold]] void markNonObjVal(JSVal v);
  [[gnu::noinline]] void parallelMarkWorker(u32 tid);
  void concurrentSweepWorker();
  void launchConcurrentSweep();
  void startGcWorkers(u32 nWorkers);
  [[gnu::noinline]] void drainMarkQParallel();

  static constexpr size_t kMinMarkList = 256;  // each list has room for so many
  [[gnu::noinline, gnu::cold]] void markLeftOut();
  void drainMarkQ(bool minor = false) {
    if (gcMarking)
      return;
    drainMarkLists(minor);
    if (__builtin_expect(gcLeftOut.load(std::memory_order_relaxed), 0))
      markLeftOut();
  }
  [[gnu::noinline]] void drainMarkLists(bool minor);
  void markObj(JSObject* o) {
    if (!o || !ObjSlabPool::testAndSetMark(o))
      return;
    gcMarkedLive++;
    gcMarkQ.push_back(o);
    if (!gcMarking)
      drainMarkQ();
  }
  static inline size_t elemBytes(const JSArray* a) {
    return a->data == a->inlineData ? 0 : (size_t)a->cap * ((a->flags & ARR_I32) ? sizeof(int32_t) : sizeof(JSVal));
  }
  void markArr(JSArray* a) {
    if (!a || !ArraySlabPool::testAndSetMark(a))
      return;
    u32 afl = a->flags;
    gcMarkedLive++;
    gcMarkedElems += elemBytes(a);
    if (afl & ARR_MARK_MASK) {
      gcArrQ.push_back(a);
      if (!gcMarking)
        drainMarkQ();
    }
  }
  // What belongs to a realm keeps its global object, and that the realm
  void markRealm(u32 realm) {
    if (__builtin_expect(realm != 0, 0) && realm < realms.size() && realms[realm])
      markObj(scriptScopes[realms[realm]->scope].obj);
  }
  void markArrProto(JSArray* a) {
    if (a->flags & ARR_CUSTOM_PROTO) {
      if ((a->flags & (ARR_HAS_PROPS | ARR_RE_MATCH)) == ARR_HAS_PROPS && a->propsObj && a->propsObj->nativeData)
        markObj(static_cast<JSObject*>(a->propsObj->nativeData));
      else if (const auto it = exoticProtos.find(a); it != exoticProtos.end())
        markVal(it->second);
    }
    markRealm(a->flags >> ARR_REALM_SHIFT);
  }
  void markTyped(JSTypedArray* t);
  inline void noteMarkedStr(JSString* s) {
    gcMarkedLive++;
    if (__builtin_expect(s->flags & STR_ROPE, 0))
      gcStrQ.push_back(s);
    else if (s->len > STR_INLINE_MAX)
      gcMarkedElems += s->flags & STR_PART ? s->len / (s->chunk->refCount & 0x0fffffffu) : s->len;
  }
  void markStr(JSString* s) {
    if (!s || (s->flags & GC_PIN) || !StrSlabPool::testAndSetMark(s))
      return;
    noteMarkedStr(s);
    if (__builtin_expect(s->flags & STR_ROPE, 0) && !gcMarking)
      drainMarkQ();
  }
  void markUpval(Upval* u);
  void markClosure(JSClosure* c) {
    if (!c || (c->flags & (CL_STACK | GC_PIN)) || !ClosureSlabPool::testAndSetMark(c))
      return;
    gcMarkedLive++;
    gcClQ.push_back(c);
    if (!gcMarking)
      drainMarkQ();
  }
  void markVal(JSVal v);

  void dropNative(JSObject& o);
  // As attachNative(), for what comes from recordPool
  template <class T, NativeKind K>
  T* attachRecord(JSObject* o) {
    JSVal root = fromPtr(TAG_OBJ, o);
    GcFrame gf{gcTop, &root, 1};
    gcTop = &gf;
    T* p = buffer([&] { return recordPool.alloc<T>(); });
    gcTop = gf.prev;
    o->flags |= hasOddNames(K) ? OBJ_NATIVE | OBJ_ODD : OBJ_NATIVE;
    ObjSlabPool::markSlow(o);
    o->nativeKind = K;
    o->nativeData = p;
    return p;
  }
  [[gnu::noinline]] void finalizeSlowObj(JSObject& o);

  void finalizeArr(JSArray& a);
  void finalizeStr(JSString& s) {
    if (s.flags & STR_HAS_U16) {
      U16FastEnt& fe = u16Fast[u16FastSlot(&s)];
      if (fe.s == &s)
        fe = U16FastEnt{};
      strUtf16Cache.erase(&s);
    }
    freeStrData(s);
    s.data = nullptr;
    s.len = 0;
  }
  void finalizeTa(JSTypedArray& t) {
    if (t.flags & TA_CUSTOM_PROTO)
      eraseExoticProto(&t);
    if (t.data && !t.backing && !t.bufferObj)
      std::free(t.data);
    t.data = nullptr;
    t.backing = nullptr;
    t.bufferObj = nullptr;
    t.namedProps = nullptr;
    t.len = 0;
    t.byteOffset = 0;
  }

#if defined(__GNUC__) || defined(__clang__)
  __attribute__((no_sanitize_address, no_sanitize_thread))
#endif
  [[gnu::noinline, gnu::cold]] bool findRunningCode();
  // Whether a major collection keeps what is in the caches of p
  bool holdsCaches(const JSProto* p) const { return p->jitSeen && (jitAllHeld || p->jitRunStamp == jitRunNo); }
  bool holdsPinned(JSVal v) const {
    return !gcWeakCaches || !isTag(v, TAG_FUNC) || !asPtr<JSClosure>(v)->proto || holdsCaches(asPtr<JSClosure>(v)->proto);
  }

#if defined(__GNUC__) || defined(__clang__)
  __attribute__((no_sanitize_address, no_sanitize_thread))
#endif
  [[gnu::noinline]] void markStack(bool major);
  [[gnu::noinline, gnu::cold]] void checkRoots() const;

  void markIntrinsics(const JSIntrinsics& in) {
    in.each([this](JSObject* o) { markObj(o); }, [this](JSClosure* c) { markClosure(c); }, [this](JSVal v) { markVal(v); });
  }
  void markAllRoots(bool minor);
  bool gcWeakCaches = false;
  void markRootProto(JSProto* p);
  // A closure that only stands for its function in the cache of a call: compiled code has nothing it captured
  static bool canBeShell(JSVal v) {
    if (!isTag(v, TAG_FUNC))
      return false;
    const JSClosure* c = asPtr<JSClosure>(v);
    return c->proto && !(c->flags & CL_FOLDED) && !c->props && !c->superProto && c->superCtor == JS_UNDEF && c->homeObj == JS_UNDEF;
  }
  void dropDeadCaches();
  // After all that is weak was looked at: the closures in gcShells stay, without what they captured
  void keepShells() {
    for (JSClosure* c : gcShells) {
      for (u32 i = 0; i < c->nupvals; i++)
        if (Upval* u = c->upvals[i]; u && !isValMarked(fromPtr(TAG_UPVAL, u))) {
          u->val = JS_UNDEF;
          markUpval(u);
        }
      markClosure(c);
    }
    gcShells.clear();
  }
  // Frees the functions that no closure, running code or other function needs, with their sources. Looks for them when
  // as much was compiled as half of what the last search left
  [[gnu::noinline, gnu::cold]] void dropDeadFunctions();
  void dropScopedProtos();

  void scanOldObj(JSObject* cur);
  void scanOldArr(JSArray* a);
  void scanOldClosure(JSClosure* c);
  void scanOldUpval(Upval* u) {
    if (isHeapVal(u->val))
      markVal(u->val);
  }
  void markRememberedCards();

  size_t sweepOneObjChunk(bool buildFree);
  size_t sweepOneArrChunk(bool buildFree) {
    if (buildFree)
      arrPool.selectSparsestUnswept();
    return arrPool.sweepOneChunk(
        GC_LIVE, GC_MARK | GC_PIN, GC_MARK, [&](JSArray& a) { finalizeArr(a); },
        [](const JSArray& o, u32 fl) {
          return (o.data && o.data != o.inlineData) || (fl & (GC_PIN | ARR_BIG_SPARSE | ARR_CUSTOM_PROTO));
        },
        buildFree, gcSweepSticky, !gcSweepSticky);
  }
  size_t sweepOneStrChunk(bool buildFree) {
    if (buildFree)
      strPool.selectSparsestUnswept();
    return strPool.sweepOneChunk(
        GC_LIVE, GC_MARK | GC_PIN, GC_MARK, [&](JSString& s) { finalizeStr(s); },
        [](const JSString& s, u32 fl) {
          return (fl & (GC_PIN | STR_BUF | STR_HAS_U16)) != 0 || (s.data && s.data != s.inlineBuf);
        },
        buildFree, gcSweepSticky, !gcSweepSticky);
  }
  size_t sweepOneClChunk(bool buildFree);
  size_t sweepOneUvChunk(bool buildFree) {
    if (buildFree)
      uvPool.selectSparsestUnswept();
    return uvPool.sweepOneChunk(
        GC_LIVE, GC_MARK | GC_PIN, GC_MARK, [](Upval& u) { u.val = JS_UNDEF; }, [](const Upval&, u32) { return false; },
        buildFree, gcSweepSticky, !gcSweepSticky);
  }
  // Whether the free list or bump tail has cells from the holes of an old chunk
  template <class Pool, class T, class Sweep>
  T* takeFromHoles(Pool& pool, T*& start, T*& bump, T*& end, Sweep&& sweep) {
    if (!pool.sweepHoles())
      return nullptr;
    allocSinceGC += sweep();
    if (pool.freeList)
      return pool.popFree();
    return pool.takeBumpTail(start, bump, end) ? bump++ : nullptr;
  }
  void finishAllLazySweeps();
  // Cells and buffers of what has died since the last collection
  void sweepAll() {
    waitConcurrentSweep();
    while (gcHasSweptObjs.load(std::memory_order_acquire))
      drainSweptObjs(false);
    while (gcHasSweptArrs.load(std::memory_order_acquire))
      drainSweptArrs(false);
    while (gcHasSweptStrs.load(std::memory_order_acquire))
      drainSweptStrs(false);
    while (objPool.hasUnswept() || arrPool.hasUnswept() || strPool.hasUnswept() || clPool.hasUnswept() || uvPool.hasUnswept())
      sweepLazyBackground(1);
  }
  void releasePools(bool all) {
    const auto release = [&](auto& pool) { pool.releaseEmpty(all ? 0 : pool.nTaken + pool.activeChunkCount() / 2); };
    release(objPool), release(arrPool), release(strPool), release(clPool), release(uvPool);
  }
  void releaseBuffers() {
    smallStrPool.releaseEmpty();
    recordPool.releaseEmpty();
    arrDataPool.releaseEmpty();
    objSlotsPool.releaseEmpty();
  }
  // A buffer of `take`. If the system has no memory for it, then from what lies free in the pools, or an error
  template <class F>
  inline auto buffer(F&& take, bool mayCollect = false) -> decltype(take()) {
    auto p = take();
    if (__builtin_expect(!p, 0)) {
      sweepAll();
      releasePools(true);
      releaseBuffers();
      const auto single = [&](bool on) { smallStrPool.pool.single = recordPool.pool.single = arrDataPool.pool.single = objSlotsPool.pool.single = on; };
      single(true);
      p = take();
      single(false);
      if (!p && mayCollect) {
        collectGC(true);
        sweepAll();
        releasePools(true);
        releaseBuffers();
        single(true);
        p = take();
        single(false);
      }
      if (!p)
        throwOutOfMemory();
    }
    return p;
  }
  template <class T>
  inline T* mallocBuffer(size_t bytes, bool mayCollect = false) {
    return (T*)buffer([&] { return std::malloc(bytes); }, mayCollect);
  }
  // The captured variables of a closure that has no room for them itself: a page makes many that see a whole bundle
  static u32 upvalWords(u32 n) { return (u32)((sizeof(SharedUpvals) + (size_t)n * sizeof(Upval*) + sizeof(JSVal) - 1) / sizeof(JSVal)); }
  Upval** allocUpvals(u32 n) {
    const u32 words = upvalWords(n);
    u32 cap = 0;
    void* p = words <= SmallArrDataPool::kMaxCap ? buffer([&] { return arrDataPool.alloc(words, cap); }) : mallocBuffer<JSVal>((size_t)words * sizeof(JSVal));
    std::memset(p, 0, (size_t)words * sizeof(JSVal));
    auto* const s = (SharedUpvals*)p;
    s->refs = 1;
    return (Upval**)(s + 1);
  }
  void freeUpvals(JSClosure& cl) {
    if (!cl.upvals || cl.upvals == cl.inlineUpvals)
      return;
    auto* const s = SharedUpvals::of(cl.upvals);
    if (--s->refs)
      return;
    if (const u32 words = upvalWords(cl.nupvals); words <= SmallArrDataPool::kMaxCap)
      arrDataPool.free((JSVal*)s, words);
    else
      std::free(s);
  }
  // The system has no memory for a further chunk of a pool: takes a cell that is free again, or reports the error. Where
  // the caller has given its roots it collects for that, once: if that frees few cells, the next ones would do it again
  template <class Pool, class T>
  [[gnu::noinline, gnu::cold]] T* cellWithoutChunk(Pool& pool, T*& start, T*& bump, T*& end, bool mayCollect) {
    const auto hasFree = [&](size_t want) {
      size_t n = pool.nEmpty() * Pool::CHUNK + pool.tailFreeSlots() + (size_t)(end - bump);
      for (const T* c = pool.freeList; c && n < want; c = c->nextFree)
        n++;
      return n >= want;
    };
    sweepAll();
    if (!hasFree(1)) {
      if (!mayCollect)
        throwOutOfMemory();
      collectGC(true);
      sweepAll();
      // A handler lives on the reserve while the script holds the rest
      if (!hasFree(pool.reserveOpen ? Pool::CHUNK / 4 : pool.chunks.size() * Pool::CHUNK / 16 + 1))
        throwOutOfMemory();
    }
    if (bump < end)
      return bump++;
    if (pool.freeList)
      return pool.popFree();
    if (pool.takeBumpTail(start, bump, end))
      return bump++;
    start = bump = pool.allocChunk();
    end = bump + pool.chunkSize();
    return bump++;
  }
  void sweepLazyBackground(u32 budget);

  // For the handler of an error that there is no memory. Untouched, so they only take addresses
  bool memoryLow = false;  // since an allocation failed; the script may have let go of a lot then
  void takeReserves() {
    objPool.takeReserve(), arrPool.takeReserve(), strPool.takeReserve(), clPool.takeReserve(), uvPool.takeReserve();
    if (!errSpare.p && !objPool.reserveOpen)
      errSpare.p = std::malloc(1u << 20);
  }
  // At the collection after a major one, when all is swept: chunks go back to the system, except what one round between
  // collections takes and half of what is in use. Free buffers are only looked through when the heap has shrunk a lot
  void giveMemoryBack() {
    releasePools(gcStress);
    if (!gcStress && gcLastMajorLive * 2 >= gcPeakLive && gcLastMajorElems * 2 >= gcPeakElems)
      return;
    gcPeakLive = gcLastMajorLive;
    gcPeakElems = gcLastMajorElems;
    releaseBuffers();
  }
  [[gnu::noinline]] static void clearStackBelow();
  [[gnu::noinline]] void collectGC(bool forceMajor = true);
  u64 gcLastEndNs = 0;
  [[gnu::noinline]] void runGC(bool forceMajor);

  inline bool hasAnyUnswept() const {
    return objPool.hasUnswept() || arrPool.hasUnswept() || strPool.hasUnswept() || clPool.hasUnswept() ||
           uvPool.hasUnswept() || gcSweepRunning.load(std::memory_order_relaxed);
  }
  [[gnu::always_inline]] bool isGcDue() const { return allocSinceGC >= gcThreshold || allocBytes + tableGrowth >= gcByteThreshold; }
  // While another thread still sweeps, a collection waits for some more: this share of the threshold, as a shift
  inline bool isGcNow(u32 more) {
    allocBytes += std::exchange(tableGrowth, 0);
    return gcEnabled && (allocSinceGC >= gcThreshold || allocBytes >= gcByteThreshold) &&
           (!gcSweepRunning.load(std::memory_order_relaxed) || allocSinceGC >= gcThreshold + (gcThreshold >> more) ||
            allocBytes >= gcByteThreshold + (gcByteThreshold >> more));
  }
  inline void maybeGC() {
    if (isGcNow(2))
      collectGC(false);
  }
  [[gnu::noinline]] void collectDue();

  // --- Interning, Symbols, BigInts, Shapes & Object Allocation ---
  static inline JSDict* asDict(const JSObject* o) {
    return (o->flags & OBJ_DICT) ? reinterpret_cast<JSDict*>(o->slots) : nullptr;
  }
  // The record of a regular expression that holds its lastIndex itself: it has no other names of its own, and the value
  // is a whole number of 32 bits. spreadRe() makes an ordinary property of it
  static JSRegExp* bareRe(const JSObject* o) {
    return (o->flags & OBJ_ODD) && o->nativeKind == NK_REGEXP ? static_cast<JSRegExp*>(o->nativeData) : nullptr;
  }
  [[gnu::noinline, gnu::cold]] void spreadRe(JSObject* o);
  void spreadIfRe(JSVal v) {
    if (isTag(v, TAG_OBJ) && bareRe(asPtr<JSObject>(v)))
      spreadRe(asPtr<JSObject>(v));
  }
  inline bool objHasOwn(const JSObject* o, u32 pid) const {
    if (o->flags & OBJ_DICT)
      return asDict(o)->find(pid) != nullptr;
    return shapes[o->shapeId].propSlot.has(pid) || (__builtin_expect(pid == propLastIndex, 0) && bareRe(o));
  }
  [[gnu::noinline, gnu::cold]] int mappedArgIdx(const JSObject* o, u32 pid) const;
  [[gnu::noinline, gnu::cold]] Upval* unmapArg(JSObject* o, u32 pid);
  [[gnu::noinline, gnu::cold]] bool getMappedArg(const JSObject* o, u32 pid, JSVal& out) const;
  [[gnu::noinline, gnu::cold]] int setMappedArg(JSObject* o, u32 pid, JSVal val);
  inline bool objGetOwn(const JSObject* o, u32 pid, JSVal& out) const {
    if (__builtin_expect((o->flags & OBJ_NATIVE) && o->nativeKind == NK_ARGS, 0))
      if (getMappedArg(o, pid, out))
        return true;
    if (o->flags & OBJ_DICT) {
      if (const auto* e = asDict(o)->find(pid)) {
        out = e->val;
        return true;
      }
      return false;
    }
    u32 sl = shapes[o->shapeId].propSlot.find(pid);
    if (sl != SmallU32Map::EMPTY) {
      out = o->slots[sl];
      return true;
    }
    if (const JSRegExp* re = __builtin_expect(pid == propLastIndex, 0) ? bareRe(o) : nullptr) {
      out = fromNum((double)re->lastIndex);
      return true;
    }
    return false;
  }
  std::vector<u32> objOwnKeys(const JSObject* o) const {
    if (__builtin_expect(bareRe(o) != nullptr, 0))
      const_cast<JSRuntime*>(this)->spreadRe(const_cast<JSObject*>(o));
    if (o->flags & OBJ_DICT)
      return asDict(o)->orderedKeys();
    return shapes[o->shapeId].propOrder;
  }
  inline bool isArrayIndexPid(u32 pid, u32& outIdx) const {
    if (pid >= propIsSym.size() || propIsSym[pid] != 0)
      return false;
    const std::string& nm = propNames[pid];
    if (nm.empty() || nm.size() > 10)
      return false;
    char c0 = nm[0];
    if (c0 < '0' || c0 > '9')
      return false;
    if (c0 == '0') {
      if (nm.size() == 1) {
        outIdx = 0;
        return true;
      }
      return false;
    }
    uint64_t val = 0;
    for (char ch : nm) {
      if (ch < '0' || ch > '9')
        return false;
      val = val * 10 + (uint64_t)(ch - '0');
    }
    if (val > 4294967294ULL)
      return false;
    outIdx = (u32)val;
    return true;
  }
  [[gnu::noinline, gnu::cold]] void makeArgsCallee(JSObject* o);
  inline auto findAccessors(JSObject* o, u32 pid) {
    if (__builtin_expect(pid == propCallee, 0))
      makeArgsCallee(o);
    return accessors.find(o);
  }
  inline bool objHasOwnAcc(const JSObject* o, u32 pid) const {
    if (!(o->flags & OBJ_HAS_ACC))
      return false;
    auto it = const_cast<JSRuntime*>(this)->findAccessors(const_cast<JSObject*>(o), pid);
    return it != accessors.end() && it->second.count(pid) != 0;
  }
  inline bool objHasOwnAny(const JSObject* o, u32 pid) const {
    return objHasOwn(o, pid) || objHasOwnAcc(o, pid);
  }
  void recordOwnKey(JSObject* o, u32 pid);
  void eraseOwnKey(JSObject* o, u32 pid) {
    if (!(o->flags & OBJ_HAS_ACC))
      return;
    auto it = ownPropOrder.find(o);
    if (it != ownPropOrder.end()) {
      auto& ord = it->second;
      ord.erase(std::remove(ord.begin(), ord.end(), pid), ord.end());
    }
  }
  std::vector<u32> objAllOwnKeys(const JSObject* o, bool includeStr = true, bool includeSym = true) const;
  // Not all objects that had this shape have it still: what was noted about the objects in a slot or an array is void
  void noteShapeLeft(const JSObject* o) {
    shapes[o->shapeId].sawTrans = true;
    noteObjShapeGuardMut(o);
  }
  void convertToDict(JSObject* o);
  void rehashPropTbl(size_t ncap);
  u32 findPropView(const char* s, u32 len, u32 h, size_t& p) const;
  // Whether the decimal text of this number is the name of any property
  bool isNamedIndex(uint64_t i) const;
  u32 internPropView(const char* s, u32 len, u32 h);
  [[gnu::noinline]] u32 internProp(std::string_view s);
  u32 newSymbol(std::string desc, bool hasDesc) {
    u32 id = (u32)symbols.size();
    u32 pid = (u32)propNames.size();
    propNames.push_back(desc);
    propStrs.push_back(newStringRaw(desc.data(), (u32)desc.size(), true));
    propIsSym.push_back(1);
    propSymId.push_back(id);
    propArrIdx.push_back(UINT32_MAX);
    symbols.push_back(JSSymbol{std::move(desc), hasDesc, pid});
    return id;
  }
  // Property of the host: used like any other one, also in frozen objects, but no script can list it, and a Proxy passes
  // it to its target without a trap. To be called before an object has a property of that name
  u32 hideProp(std::string_view name) {
    const u32 pid = internPropView(name.data(), (u32)name.size(), vmHashBytes(name.data(), name.size()));
    propIsSym[pid] = 3;
    anyHiddenProp = true;
    return pid;
  }
  // All names that start with it are hidden, see hideProp(); to set before the first of them is used
  std::string hiddenPrefix;
  bool anyHiddenProp = false;
  bool isHiddenKey(JSVal k) { return (anyHiddenProp || !hiddenPrefix.empty()) && isTag(k, TAG_STR) && isHiddenProp(propKeyId(k)); }
  bool isHiddenProp(u32 pid) const { return pid < propIsSym.size() && propIsSym[pid] == 3; }
  // Private names are slots of an object as its other properties are, but no reflection, prototype, proxy or freezing
  // has to do with them; what one stands for is in propSymId
  enum PrivKind : u32 { PRIV_FIELD, PRIV_METHOD, PRIV_GETTER, PRIV_SETTER, PRIV_CONST, PRIV_BRAND, PRIV_STATIC_BRAND };
  u32 newPrivateId(const std::string& desc, PrivKind kind) {
    u32 pid = (u32)propNames.size();
    propNames.push_back(desc);
    propStrs.push_back(newStringRaw(desc.data(), (u32)desc.size(), true));
    propIsSym.push_back(2);  // 2 = private class brand/field/method key (never enumerated or reflected)
    propSymId.push_back(kind);
    propArrIdx.push_back(UINT32_MAX);
    return pid;
  }
  u32 propKeyId(JSVal k);
  JSVal propKeyToVal(u32 pid) {
    if (pid < propIsSym.size() && propIsSym[pid] && propIsSym[pid] != 3)
      return fromSym(propSymId[pid]);
    return fromPtr(TAG_STR, propStrs[pid]);
  }
  JSVal newBigInt(const VmBigInt& bn, bool pin = false);
  JSObject* newArrayBuffer(u32 byteLen, bool shared = false, bool resizable = false, u32 maxByteLen = 0) {
    u32 allocLen = resizable ? std::max(byteLen, maxByteLen) : byteLen;
    taAllocBytes += allocLen;
    noteBytes(allocLen);
    JSObject* o = newObject(0, shared ? sabProto : abProto);
    uint8_t* data = (uint8_t*)std::calloc(allocLen ? allocLen : 1, 1);
    if (!data)
      throwRangeError("Array buffer allocation failed");
    attachNative<JSArrayBuffer, NK_ARRAYBUFFER>(
        o, JSArrayBuffer{data, byteLen, shared, resizable ? allocLen : byteLen, resizable, false});
    return o;
  }
  JSObject* moveArrayBuffer(JSObject* from, u32 byteLen, bool resizable = false, u32 maxByteLen = 0);
  // An old typed array may get a young buffer object
  void setTypedBuffer(JSTypedArray* t, JSObject* ab) {
    if (t->bufferObj != ab && (t->flags & GC_MARK))
      dirtyTAs.push_back(t);
    t->bufferObj = ab;
    asNative<JSArrayBuffer, NK_ARRAYBUFFER>(ab)->addView(t);
  }
  JSObject* getTypedBuffer(JSTypedArray* t);
  static void placeView(JSTypedArray& t, const JSArrayBuffer& ab) {
    const u32 esz = taElemSize(t.kind);
    const bool tracks = (t.flags & TA_TRACKS) != 0, oob = t.viewOffset + (tracks ? 0 : (u64)t.viewLen * esz) > ab.byteLen;
    t.byteOffset = oob ? 0 : t.viewOffset;
    t.len = oob ? 0 : tracks ? (ab.byteLen - t.viewOffset) / esz : t.viewLen;
    t.data = oob ? nullptr : ab.data + t.viewOffset;
    t.flags = oob ? t.flags | TA_OOB : t.flags & ~TA_OOB;
  }
  std::vector<JSArrayBuffer*> hostSized;  // those with hostLength
  // Takes over the lengths that other threads gave to shared memory. Whether one has changed
  bool syncHostLengths() {
    bool any = false;
    for (JSArrayBuffer* ab : hostSized)
      if (const u32 len = ab->hostLength(); len != ab->byteLen) {
        setBufferLength(*ab, len);
        any = true;
      }
    return any;
  }
  // The buffer has got longer or shorter: its views follow it, go out of bounds or come back
  void setBufferLength(JSArrayBuffer& ab, u32 byteLen) {
    ab.byteLen = byteLen;
    for (JSTypedArray* t : ab.views)
      if (ab.has(t))
        placeView(*t, ab);
    for (JSDataView* d = ab.dataViews; d; d = d->next)
      d->place();
    taLenEpoch++;
  }
  JSObject* newDataView(JSObject* abObj, u32 byteOff, u32 len, bool tracks = false);
  void detachArrayBuffer(JSObject* abObj);
  u32 scriptScopeFor(JSVal obj, JSVal self);
  JSVal scriptScopeObj(u32 scope) const { return scope && scriptScopes[scope].obj ? fromPtr(TAG_OBJ, scriptScopes[scope].obj) : globalThisVal; }
  u32 activeScope() const { return curScope; }
  // Scope of the code that a function of the global object `self` runs: parent.eval() sees the names of the parent
  u32 scopeOfCall(JSVal self) const {
    if (self == globalThisVal)
      return 0;
    if (!hasScriptScopes || !isTag(self, TAG_OBJ))
      return curScope;
    if (const auto it = scriptScopeIds.find(asPtr<JSObject>(self)); it != scriptScopeIds.end())
      return it->second;
    for (u32 i = 1; i < (u32)scriptScopes.size(); i++)
      if (scriptScopes[i].obj && scriptScopes[i].self == self)
        return i;
    return curScope;
  }
  // kAnyScope: compiled code of such a function belongs to realm 0
  u32 realmOfScope(u32 scope) const { return scope < scriptScopes.size() ? scriptScopes[scope].realm : 0; }
  void enterRealm(u32 realm) {
    if (__builtin_expect(realm == curRealm, 1))
      return;
    realms[curRealm]->own = *this;
    static_cast<JSIntrinsics&>(*this) = realms[realm]->own;
    curRealm = realm;
  }
  static bool hasOwnScope(u32 scope) { return scope && scope != kAnyScope; }
  // Where the function runs, kAnyScope: where its caller does
  u32 scopeOfFunc(const JSClosure* cl) const {
    const u32 s = cl->proto->callScope;
    return s != kAnyScope || cl->realm == kAnyRealm ? s : cl->realm ? realms[cl->realm]->scope : 0;
  }
  // Whether a call from `from` cannot enter the code of `callee` directly. Compiled code of the host runs in scope 0
  bool isOtherScope(const JSClosure* callee, u32 from) const {
    if (!hasScriptScopes)
      return false;
    if (callee->proto->callScope == kAnyScope && callee->realm != kAnyRealm && callee->realm)
      return true;
    const u32 s = scopeOfFunc(callee);
    return s == kAnyScope ? hasOwnScope(from) : s != (from == kAnyScope ? 0 : from);
  }
  // For code that the compiler takes over from a function which is one of the running realm
  bool isOtherScope(const JSProto* callee, u32 from) const {
    return hasScriptScopes && (callee->callScope == kAnyScope ? hasOwnScope(from) : callee->callScope != (from == kAnyScope ? 0 : from));
  }
  // `this` of a call from `from` that names none: functions of the host get their global object, or that of the caller if they
  // work for many
  JSVal thisOfCall(JSVal callee, JSVal thisVal, u32 from) const {
    if (thisVal != JS_UNDEF || !hasScriptScopes || !isTag(callee, TAG_FUNC))
      return thisVal;
    const JSClosure* const cl = asPtr<JSClosure>(callee);
    if (cl->proto ? !cl->proto->isHostScript : cl->realm != kAnyRealm)
      return thisVal;
    const u32 own = cl->proto ? scopeOfFunc(cl) : kAnyScope, s = own == kAnyScope ? from : own;
    return hasOwnScope(s) ? scriptScopes[s].self : thisVal;
  }
  bool needsRealm(const JSClosure* native) const { return native->realm != curRealm && native->realm != kAnyRealm; }
  bool needsScope(const JSClosure* callee) const {
    const u32 s = hasScriptScopes ? scopeOfFunc(callee) : kAnyScope;
    return s != kAnyScope && s != curScope;
  }
  // A function of the host runs in the realm of its caller, its compiled code only in realm 0
  bool mayRunCompiled(const JSProto* p) const { return !curRealm || (p->callScope != kAnyScope && curRealm < arrRealms); }
  // Code is compiled with the built-in objects of its own realm
  struct RealmOf {
    JSRuntime* const rt;
    const u32 prev;
    RealmOf(JSRuntime* r, u32 scope) : rt(r), prev(r->curRealm) { r->enterRealm(r->realmOfScope(scope)); }
    ~RealmOf() { rt->enterRealm(prev); }
    RealmOf(const RealmOf&) = delete;
    RealmOf& operator=(const RealmOf&) = delete;
  };
  // Gives the scripts of `global` a realm of their own, and `target` its built-in objects as properties. False if some of
  // them were compiled already
  bool newRealm(JSVal global, JSVal self, JSObject* target);
  // Sets curScope while `callee` runs and keeps its global object alive; an exception sets both back
  struct ScopeSwitch {
    JSRuntime* rt;
    ScopeSwitch* const up;
    const u32 prev;
    ScopeSwitch(JSRuntime* r, u32 scope) : rt(r), up(r->scopeTop), prev(r->curScope) {
      if (scope != prev) {
        r->curScope = scope;
        r->scopeTop = this;
        r->enterRealm(r->realmOfScope(scope));
      }
    }
    ScopeSwitch(JSRuntime* r, const JSClosure* callee)
        : ScopeSwitch(r, callee->proto ? (r->needsScope(callee) ? r->scopeOfFunc(callee) : r->curScope) : callee->realm == kAnyRealm ? r->curScope : callee->realm ? r->realms[callee->realm]->scope : 0) {}
    ~ScopeSwitch() {
      rt->curScope = prev;
      rt->enterRealm(rt->realmOfScope(prev));
      rt->scopeTop = up;
    }
    ScopeSwitch(const ScopeSwitch&) = delete;
    ScopeSwitch& operator=(const ScopeSwitch&) = delete;
  };
  [[gnu::noinline, gnu::cold]] void startScriptScopes();
  // Constants of the language, which a global object of evalSource() does not have to bring along
  static bool isGlobalConstant(const std::string& s) { return s == "undefined" || s == "NaN" || s == "Infinity"; }
  // The global that a name of the script that is being compiled means
  u32 internScopeGlobal(const std::string& s) {
    if (!compileScope || isGlobalConstant(s))
      return internGlobal(s);
    const u32 pid = internProp(s);
    const auto [it, ins] = scriptScopes[compileScope].gids.emplace(pid, 0u);
    if (!ins)
      return it->second;
    const u32 gid = it->second = addGlobal(s, compileScope);
    globalFromTarget(compileScope, pid);
    return gid;
  }
  u32 addGlobal(const std::string& s, u32 scope);
  u32 internGlobal(const std::string& s) {
    auto [it, ins] = globalIds.emplace(s, 0u);
    if (ins) {
      it->second = addGlobal(s, 0);
      if (lazyGlobalsReady) {
        initLazyGlobal(s, it->second);
        globalNonEnum[it->second] = globals[it->second] != JS_TDZ;
      }
    }
    return it->second;
  }
  void markShapeNonNum(u32 sid, u64 bits);
  void markShapeNonNumExt(u32 sid, u32 wi, u64 bits);
  void markShapeNonBool(u32 sid, u64 bits);
  inline u8 shapeWriteMetaState(u32 sid, u32 sl) const {
    if (sl >= MAX_NUM_TRACK_SLOTS)
      return 2u;
    if (sl >= 64u)
      return isShapeSlotNonNum(sid, sl) ? 2u : 1u;
    const Shape& sh = shapes[sid];
    u64 bit = 1ULL << sl;
    if ((sh.objSlotMonoMask & bit) || !(sh.nonBoolMask & bit))
      return 0u;
    return (sh.nonNumMask & bit) ? 2u : 1u;
  }
  inline void noteShapeWrite(u32 sid, u32 slot, JSVal v, bool isInit = false) {
    if (slot >= 64u) {
      if (slot < MAX_NUM_TRACK_SLOTS && !isNum(v) && !isShapeSlotNonNum(sid, slot))
        markShapeNonNumExt(sid, (slot - 64u) >> 6, 1ULL << (slot & 63u));
      return;
    }
    if (slot < 64) {
      u64 bit = 1ULL << slot;
      Shape& sh = shapes[sid];
      if (!isNum(v) && !(sh.nonNumMask & bit))
        markShapeNonNum(sid, bit);
      if (v != JS_TRUE && v != JS_FALSE && !(sh.nonBoolMask & bit))
        markShapeNonBool(sid, bit);
      if (sh.objSlotMonoMask & bit) {
        u32 vsid = (isTag(v, TAG_OBJ) && !(asPtr<JSObject>(v)->flags & OBJ_DICT)) ? asPtr<JSObject>(v)->shapeId : UINT32_MAX;
        u32 cur = (slot < sh.slotObjShape.size()) ? sh.slotObjShape[slot] : UINT32_MAX;
        if (cur == vsid && cur != 0) {
          if (sh.monoObjWrites < 0xffffu) {
            sh.monoObjWrites++;
            if (sh.monoObjWrites == 12u && (sh.slowSetClone != 0 || sh.trans.count > 0)) {
              std::vector<u32> wl;
              if (sh.slowSetClone != 0 && sh.slowSetClone != sid)
                wl.push_back(sh.slowSetClone);
              sh.trans.forEachVal([&](u32 nsid) { wl.push_back(nsid); });
              while (!wl.empty()) {
                u32 c = wl.back();
                wl.pop_back();
                Shape& csh = shapes[c];
                if (csh.monoObjWrites >= 12u)
                  continue;
                csh.monoObjWrites = 12u;
                if (csh.slowSetClone != 0 && csh.slowSetClone != c)
                  wl.push_back(csh.slowSetClone);
                csh.trans.forEachVal([&](u32 nsid) { wl.push_back(nsid); });
              }
            }
          }
        } else if (!isInit || vsid == UINT32_MAX || cur != 0) {
          markShapeObjSlotPoly(sid, slot);
        } else {
          sh.slotObjShape[slot] = vsid;
          if (sh.monoObjWrites < 0xffffu)
            sh.monoObjWrites++;
          if (sh.slowSetClone != 0 || sh.trans.count > 0) {
            std::vector<u32> wl;
            if (sh.slowSetClone != 0 && sh.slowSetClone != sid)
              wl.push_back(sh.slowSetClone);
            sh.trans.forEachVal([&](u32 nsid) { wl.push_back(nsid); });
            while (!wl.empty()) {
              u32 c = wl.back();
              wl.pop_back();
              Shape& csh = shapes[c];
              if (!(csh.objSlotMonoMask & bit) || slot >= csh.slotObjShape.size())
                continue;
              if (csh.slotObjShape[slot] == 0) {
                csh.slotObjShape[slot] = vsid;
                if (csh.monoObjWrites < sh.monoObjWrites)
                  csh.monoObjWrites = sh.monoObjWrites;
                if (csh.slowSetClone != 0 && csh.slowSetClone != c)
                  wl.push_back(csh.slowSetClone);
                csh.trans.forEachVal([&](u32 nsid) { wl.push_back(nsid); });
              } else if (csh.slotObjShape[slot] != vsid) {
                markShapeObjSlotPoly(c, slot);
              }
            }
          }
        }
      }
    }
  }
  std::unordered_map<JSObject*, u32> protoRootShapes;
  struct ProtoRootCacheEnt {
    JSObject* pr = nullptr;
    u32 sid = 0;
  };
  static constexpr size_t kProtoRootCacheN = 256;
  mutable ProtoRootCacheEnt protoRootCache[kProtoRootCacheN] = {};
  static inline size_t protoRootHash(JSObject* pr) {
    u64 h = (u64)(uintptr_t)pr * 0x9e3779b97f4a7c15ull;
    return (size_t)((h >> 56) & (kProtoRootCacheN - 1));
  }
  inline u32 findProtoRootShape(JSObject* pr) const {
    if (!pr || pr == objProto)
      return 0;
    ProtoRootCacheEnt& e = protoRootCache[protoRootHash(pr)];
    if (__builtin_expect(e.pr == pr, 1))
      return e.sid;
    auto it = protoRootShapes.find(pr);
    if (it == protoRootShapes.end())
      return 0;
    e.pr = pr;
    e.sid = it->second;
    return it->second;
  }
  u32 rootShapeForProto(JSObject* pr);
  size_t privSweepAt = 64;
  [[gnu::noinline, gnu::cold]] void sweepPrivSets();
  size_t shapeSweepAt = 8192;
  void sweepShapes();
  void clearDeadProtoRootShape(u32 sid);
  void markShapeMultiProto(u32 sid);
  inline void noteShapeProto(u32 sid, JSObject* pr) {
    if (sid == 0 || sid >= shapes.size())
      return;
    const Shape& s = shapes[sid];
    if (__builtin_expect(!s.multiProto && s.uniqueProto != pr, 0))
      markShapeMultiProto(sid);
  }
  bool moveShapeToProto(JSObject* o, JSObject* pr);
  inline bool shapeImpliesProto(u32 sid, JSObject* pr) const {
    return pr && sid < shapes.size() && !shapes[sid].multiProto && shapes[sid].uniqueProto == pr;
  }
  inline bool shapeImpliesProtoWatched(u32 sid, JSObject* pr) {
    if (!shapeImpliesProto(sid, pr))
      return false;
    watchShapeProto(sid);
    return true;
  }
  u32 slowSetShapeFor(u32 sid);
  inline void ensureObjSlowSet(JSObject* o) {
    if (__builtin_expect(!shapes[o->shapeId].hasSlowSet, 0)) {
      noteObjShapeGuardMut(o);
      o->shapeId = slowSetShapeFor(o->shapeId);
      bumpObjMetaEpoch();
    }
  }
  inline void setObjSlowFlags(JSObject* o, u32 fl) {
    o->flags |= fl;
    if (fl & (OBJ_HAS_ACC | OBJ_HAS_META | OBJ_KEPT_META | OBJ_NATIVE | OBJ_DICT | OBJ_EXT_SLOTS | OBJ_EXOTIC_PROTO))
      ObjSlabPool::markSlow(o);
    if (__builtin_expect((fl & OBJ_SLOW_SET) != 0 && !shapes[o->shapeId].hasSlowSet, 0)) {
      noteObjShapeGuardMut(o);
      o->shapeId = slowSetShapeFor(o->shapeId);
      bumpObjMetaEpoch();
    }
  }
  u32 transitionShape(u32 sid, u32 pid);
  void inheritShapeFacts(u32 existing, u32 sid);
  // Objects with own accessors have shapes of their own, shared by all that got there from the same shape. A key that
  // had a slot loses it; which accessors there are is not in the shape
  u32 accessorTransKey(u32 sid, u32 pid) const {
    return shapes[sid].propSlot.find(pid) != SmallU32Map::EMPTY ? ShapeTable::ACC | pid : ShapeTable::ACC_ANY;
  }
  u32 accessorShapeFor(u32 sid, u32 pid);
  // The shape of an object of shape `sid` whose writable property is as an entry of Shape::hidden tells
  u32 hiddenShapeFor(u32 sid, u32 entry);
  void setPropMeta(JSObject* o, u32 pid, PropMeta m);
  // Whether an own property with a slot is left out where the names of an object are listed
  bool isSlotHidden(JSObject* o, u32 pid) {
    return o->flags & (OBJ_HAS_META | OBJ_ARGS_META | OBJ_CTOR_META) ? !isPropEnumerable(o, pid) : (o->flags & OBJ_KEPT_META) && shapes[o->shapeId].hides(pid);
  }
  inline bool shapeTransFull(u32 sid, u32 key) const {
    return shapes[sid].trans.find(key) == SmallU32Map::EMPTY && !roomForShape(sid);
  }
  // Objects with names that are data get tables. The shapes may grow with the heap
  bool roomForShape(u32 sid) const { return shapes[sid].trans.count < 512u && shapes.live < std::max<size_t>(65536u, gcOldLive / 8); }
  void markProtoChain(JSObject* p) { markProtoValChain(p ? fromPtr(TAG_OBJ, p) : JS_NULL); }
  void markProtoValChain(JSVal pv);
  [[gnu::noinline, gnu::cold]] JSObject* refillObjSlot();
  inline JSObject* allocObjSlot() {
    if (__builtin_expect(objBump < objEnd, 1))
      return objBump++;
    if (objPool.freeList)
      return objPool.popFree();
    return refillObjSlot();
  }
  JSObject* newObject(u32 sid = 0, JSObject* proto = nullptr);
  void setProtoOfNew(JSObject* o, JSVal proto);  // of an object of shape 0 without properties; any object can be the prototype
  [[gnu::noinline, gnu::cold]] JSArray* refillArrSlot();
  // Counts memory outside of the cells. The next new object or array collects when there is enough of it, as the place
  // that asks for the memory often can not
  inline void noteBytes(size_t bytes) {
    allocBytes += bytes;
    if (__builtin_expect(allocBytes >= gcByteThreshold, 0) && gcEnabled) {
      ObjSlabPool::syncBump(objBumpStart, objBump);
      ArraySlabPool::syncBump(arrBumpStart, arrBump);
      objBump = objEnd = objBumpStart = nullptr;
      arrBump = arrEnd = arrBumpStart = nullptr;
      objPool.freeList = nullptr;
      arrPool.freeList = nullptr;
    }
  }
  inline void noteGrown(const JSArray* a, size_t bytes) {
    if (const size_t old = elemBytes(a); bytes > old) {
      if (ArraySlabPool::isMarkedBit(a))
        gcOldElems += bytes - old;
      noteBytes(bytes - old);
    }
  }
  inline JSArray* allocArrSlot() {
    if (__builtin_expect(arrBump < arrEnd, 1))
      return arrBump++;
    if (arrPool.freeList)
      return arrPool.popFree();
    return refillArrSlot();
  }
  // The callers write n elements to data, longer arrays are made by newArrayOfLen()
  // In the flags of new arrays
  u32 realmBits() const { return curRealm < arrRealms ? curRealm << ARR_REALM_SHIFT : 0u; }
  JSArray* newArray(u32 n = 0, bool hasHeap = true, bool fill = true, JSVal fillVal = JS_UNDEF);
  // An array of any length, a long one consists of holes unless its elements come from one without
  JSArray* newArrayOfLen(u32 n, const JSArray* from = nullptr) {
    if (n <= (from && !(from->flags & ARR_BIG_SPARSE) ? kMaxDenseArr : kMaxDenseHoles))
      return newArray(n);
    JSArray* a = newArray(0);
    arrSetHoles(a, n);
    return a;
  }
  JSObject* arrMakeOdd(JSArray* a, u32 idx);
  // Deletes the elements from len on that are properties; returns the length that one which has to stay allows
  u32 arrDropOddElems(JSArray* a, u32 len) {
    const std::vector<u32> idxs = arrOddIdxs(a);
    for (size_t k = idxs.size(); k-- && idxs[k] >= len;) {
      const u32 pid = propKeyId(fromNum((double)idxs[k]));
      if (!isPropConfigurable(a->propsObj, pid))
        return idxs[k] + 1;
      delProp(fromPtr(TAG_OBJ, a->propsObj), pid, false);
    }
    return len;
  }
  void arrDefineElem(JSArray* a, u32 idx, JSVal v);
  [[gnu::noinline]] void arrPackI32(JSArray* a);
  [[gnu::noinline]] void arrUnpackI32(JSArray* a);
  // A list of the host, like a NodeList: no array for scripts, which can not write its elements. ARR_FROZEN keeps
  // all fast paths from writing; the host itself appends and stores as in any array
  void arrSetHostList(JSArray* a, JSObject* proto) {
    arrClearObjMono(a);
    a->flags |= ARR_HOST_LIST | ARR_FROZEN | ARR_CUSTOM_PROTO;
    ArraySlabPool::markDirty(a);
    arrForgetProto(a);
    exoticProtos[a] = proto ? fromPtr(TAG_OBJ, proto) : JS_NULL;
  }
  // Says exactly what is in a new array: the ways for arrays of numbers are not for others
  static JSArray* arrTyped(JSArray* a) {
    constexpr u32 kAny = ARR_HAS_HEAP | ARR_HAS_NON_NUM | ARR_HAS_NON_INT;
    if (!(a->flags & kAny) || (a->flags & (ARR_I32 | ARR_SPARSE | ARR_BIG_SPARSE)))
      return a;
    u32 fl = 0;
    for (u32 i = 0; i < a->len && fl != kAny; i++)
      fl |= arrValFlags(a->data[i]);
    a->flags = (a->flags & ~kAny) | fl;
    return a;
  }
  inline void arrAppend(JSArray* a, JSVal v) {
    if (__builtin_expect((a->flags & (ARR_VAL_CACHED | ARR_OBJ_MONO)) != 0, 0))
      invalidateArrVal(a);
    if (a->flags & ARR_I32) {
      if (isInt32Val(v)) {
        if (a->len >= a->cap)
          arrEnsure(a, a->len + 1);
        reinterpret_cast<int32_t*>(a->data)[a->len++] = (int32_t)asNum(v);
        return;
      }
      arrUnpackI32(a);
    }
    if (a->len >= a->cap)
      arrEnsure(a, a->len + 1);
    a->data[a->len++] = v;
    a->flags |= arrValFlags(v);
    wbArrVal(a, v);
  }
  void arrEnsure(JSArray* a, u32 need, bool mayCollect = false);
  JSObject* typedNamedProps(JSTypedArray* t);
  void setRealm(JSTypedArray* t) {
    t->flags |= realmBits();
    if (__builtin_expect(curRealm >= arrRealms, 0)) {
      t->flags |= TA_CUSTOM_PROTO;
      setExoticProto(t, fromPtr(TAG_OBJ, t->kind < 12 && taProtos[t->kind] ? taProtos[t->kind] : taProto));
      dirtyTAs.push_back(t);
    }
  }
  JSTypedArray* newTypedArray(u32 k, u32 len);
  JSTypedArray* newTypedFromBuffer(u32 k, JSObject* abObj, u32 byteOff, u32 len, bool tracks = false);
  JSTypedArray* newTypedView(JSTypedArray* base, u32 off, u32 len);
  JSTypedArray* newBuffer(u32 len) {
    if (!bufProtoReady)
      initBufProto();
    JSTypedArray* t = newTypedArray(TA_U8, len);
    t->flags |= TA_BUFFER;
    return t;
  }
  [[gnu::noinline, gnu::cold]] JSString* refillStrSlot(bool mayCollect = true);
  inline JSString* allocStrSlot(bool mayCollect = true) {
    if (__builtin_expect(strBump < strEnd, 1))
      return strBump++;
    if (strPool.freeList)
      return strPool.popFree();
    return refillStrSlot(mayCollect);
  }
  char* newStrBuf(u32 len, u32& flags);
  // A string of `len` bytes of ASCII, at least two, which the caller writes to `text`
  JSString* newAsciiText(u32 len, char*& text);
  JSString* partOf(JSString* s, u32 from, u32 len);
  JSString* newStringRawHash(const char* p, u32 len, u32 h, bool pin = false);
  // A text that has become short by the join: strings of this length are compared by their inline bytes
  void moveInline(JSString* s, u32 len, u32 bufFlag) {
    char t[STR_INLINE_MAX + 1] = {};
    memcpy(t, s->data, len);
    s->flags = bufFlag;
    freeStrData(*s);
    memcpy(s->inlineBuf, t, sizeof(s->inlineBuf));
    s->data = s->inlineBuf;
  }
  // A string never has the two halves of a character next to each other, so that equal strings have equal bytes
  static u32 joinInline(JSString* s, u32 len) {
    const u32 n = (u32)utf8::join_halves(s->inlineBuf, len);
    memset(s->inlineBuf + n, 0, len - n);
    return n;
  }
  static uint64_t fillInline(char* d, const char* p, u32 len);
  [[gnu::noinline]] JSString* newStringRaw(const char* p, u32 len, bool pin = false, bool knownAscii = false);
  [[gnu::noinline]] const char* flattenRope(JSString* s);
  // First or last piece of a string that may be a rope
  static std::string_view ropeEnd(const JSString* s, bool last) {
    while (s->flags & STR_ROPE)
      s = !last ? s->rope.left : s->rope.tail ? s->rope.tail
                                              : s->rope.right;
    return std::string_view(s->data ? s->data : "", s->len);
  }
  static bool halvesMeet(const JSString* a, const JSString* b) {
    return !(a->flags & (STR_ASCII | STR_ROPE_ASCII)) && !(b->flags & (STR_ASCII | STR_ROPE_ASCII)) && vmStartsWithLow(ropeEnd(b, false)) &&
           vmEndsWithHigh(ropeEnd(a, true));
  }
  JSString* newStringRope(JSString* sa, JSString* sb, JSString* sc, JSVal rootA, JSVal rootB, JSVal rootC);
  JSString* newStringConcatRaw(JSString* sa, const char* bData, u32 bLen, bool bAsc, JSVal rootA, JSVal rootB);
  JSString* newShortAscii(std::string_view a, std::string_view b, std::string_view c);
  JSString* newString(std::string_view sv, bool pin = false) { return newStringRaw(sv.data(), (u32)sv.size(), pin); }
  JSString* internLitStr(std::string_view s) { return internLitStr(s, std::hash<std::string_view>()(s)); }
  JSString* internLitStr(std::string_view s, size_t hash);
  [[gnu::noinline, gnu::cold]] Upval* refillUvSlot();
  [[gnu::noinline]] Upval* newUpval(JSVal init = JS_UNDEF);
  [[gnu::noinline, gnu::cold]] JSClosure* refillClSlot(bool native);
  [[gnu::noinline]] JSClosure* newClosure(JSProto* p, JSNativeFn nat = nullptr, u32 nup = 0);

  void countClosure(JSProto* p, JSClosure* cl) {
    p->closureCount++;
    if (p->closureCount == 1) {
      p->singleClosure = cl;
      noteRootProto(p);
    } else if (p->singleClosure) {
      clearSingleClosure(p);
    }
  }
  void clearSingleClosure(JSProto* p) {
    if (!p || !p->singleClosure)
      return;
    JSClosure* prevSingle = p->singleClosure;
    p->singleClosure = nullptr;
    if (p->singleClosurePinned || p->singleClosureSpec)
      (p->scope && scriptScopes[p->scope].obj ? scriptScopes[p->scope].pinned : jitPinnedRoots).push_back(fromPtr(TAG_FUNC, prevSingle));
    if (p->singleClosureSpec) {
      p->singleClosureSpec = false;
      invalidateSingleClosure(p);
    }
  }

  // --- IC Recording ---
  static inline void markIcStale(PropIC* ic) {
    if (ic->owner)
      ic->owner->icGen++;
    if (ic->mega) {
      if (ic->owner && ic->owner->hasJitCode() && ic->owner->hasLoops && ic->owner->icRecompiles < 1)
        ic->icFlags = (u8)((ic->icFlags & ~1u) | 2u);
      else
        ic->icFlags &= (u8)~3u;
      return;
    }
    if (ic->owner && ic->owner->hasJitCode() && ic->owner->icRecompiles < (ic->owner->hasLoops ? 2u : 1u))
      ic->icFlags |= 2u;
  }
  static inline void markIcStale(CallIC* ic) {
    if (ic->owner)
      ic->owner->icGen++;
    if (ic->mega) {
      ic->icFlags &= (u8)~3u;
      return;
    }
    if (ic->owner && ic->owner->hasJitCode() && ic->owner->icRecompiles < (ic->owner->hasLoops ? 2u : 1u))
      ic->icFlags |= 2u;
  }
  static bool recPropOwn(PropIC* ic, u32 sid, u32 slot);
  static bool recPropFuncOwn(PropIC* ic, u32 sid, u32 slot);
  bool recPropProto(PropIC* ic, u32 sid, JSObject* proto, JSVal val);
  bool recPropAcc(PropIC* ic, PropKind kind, u32 sid, JSObject* proto, JSVal fn);
  void recPropTrans(PropIC* ic, u32 fromSid, u32 toSid, u32 slot);
  static void recElem(ElemIC* ic, u32 k);
  bool recCall(CallIC* ic, JSVal callee);

  void defineAccessor(JSObject* o, u32 pid, JSVal fn, bool isSet);

  // --- Property, Proxy, BigInt & Element Operations ---
  JSObject* errorProtoFor(const char* name) const;
  std::string formatStack(const char* name, const std::string& msg) const {
    std::string st = msg.empty() ? std::string(name) : (std::string(name) + ": " + msg);
    for (int i = (int)callStack.size() - 1; i >= 0; i--) {
      const JSProto* p = callStack[(size_t)i].proto;
      st += "\n    at ";
      st += (p && !p->name.empty()) ? p->name : "<anonymous>";
    }
    if (callStack.empty())
      st += "\n    at <main>";
    return st;
  }
  [[gnu::noinline]] void setHiddenProp(JSObject* o, u32 pid, JSVal v);
  // The name of an error comes from its prototype, errors of the host without a class have their own
  void setErrorName(JSObject* o, std::string_view name) {
    const JSVal have = getObjProp(o, propName);
    if (!isTag(have, TAG_STR) || strView(asPtr<JSString>(have)) != name)
      setHiddenProp(o, propName, fromPtr(TAG_STR, newString(name)));
  }
  [[gnu::noinline]] JSVal newErrorObj(const char* name, std::string_view msg);
  // A text made for the call is freed here, as the caller does not go on
  template <typename S>
  using IfText = std::enable_if_t<std::is_same_v<S, std::string>, int>;
  [[noreturn, gnu::noinline, gnu::cold]] void throwWithText(const char* type, std::string& msg);
  template <typename S, IfText<S> = 0>
  [[noreturn]] void throwTypeError(S&& msg) { throwWithText("TypeError", msg); }
  template <typename S, IfText<S> = 0>
  [[noreturn]] void throwRangeError(S&& msg) { throwWithText("RangeError", msg); }
  template <typename S, IfText<S> = 0>
  [[noreturn]] void throwRefError(S&& msg) { throwWithText("ReferenceError", msg); }
  template <typename S, IfText<S> = 0>
  [[noreturn]] void throwSyntaxError(S&& msg) { throwWithText("SyntaxError", msg); }
  [[noreturn, gnu::noinline, gnu::cold]] void throwTypeError(std::string_view msg);
  [[noreturn, gnu::noinline, gnu::cold]] void throwRangeError(std::string_view msg);
  [[noreturn, gnu::noinline, gnu::cold]] void throwOutOfMemory(bool collected = false);
  [[noreturn, gnu::noinline, gnu::cold]] void throwRefError(std::string_view msg);
  [[noreturn, gnu::noinline, gnu::cold]] void throwSyntaxError(std::string_view msg);
  [[noreturn, gnu::noinline, gnu::cold]] void throwURIError(std::string_view msg);

  PropMeta argsDefaultMeta(const JSObject* o, u32 pid) const {
    if (pid == propLength || pid == propSymIterator)
      return PropMeta{true, false, true};
    if (pid == propCallee)
      return (o->flags & OBJ_HAS_ACC) ? PropMeta{false, false, false} : PropMeta{true, false, true};
    return PropMeta{true, true, true};
  }
  // Before the attributes of `pid` change or its entry in propMeta is read
  void materializeMeta(JSObject* o, u32 pid) {
    if (o->flags & OBJ_ARGS_META)
      materializeArgsMeta(o);
    if ((o->flags & OBJ_CTOR_META) && pid == propConstructor) {
      o->flags &= ~OBJ_CTOR_META;
      setObjSlowFlags(o, OBJ_HAS_META);
      propMeta[o][pid] = PropMeta{true, false, true};
    }
  }
  void materializeArgsMeta(JSObject* o);
  bool isPropEnumerable(JSObject* o, u32 pid);
  [[gnu::noinline]] bool isBoxedUnit(const JSObject* o, u32 pid);
  bool isPropWritable(JSObject* o, u32 pid);
  bool isPropConfigurable(JSObject* o, u32 pid);

  JSProxy* requireProxy(JSObject* pObj, const char* trap) {
    auto* pr = asNative<JSProxy, NK_PROXY>(pObj);
    if (!pr || pr->revoked)
      throwTypeError(std::string("Cannot perform '") + trap + "' on a proxy that has been revoked");
    return pr;
  }
  static bool isCallableTarget(JSVal v) {
    if (const auto* p = asNativeVal<JSProxy, NK_PROXY>(v))
      return p->isCallable;  // as its target was when the proxy was made
    return isTag(v, TAG_FUNC);
  }
  bool isCallable(JSVal v) const { return isCallableTarget(v) || isFnProto(v); }
  // The function to call for v: itself, or one that calls the proxy of a function or Function.prototype. JS_UNDEF if v is
  // not callable. Not for a value that scripts get back
  JSVal asFunc(JSVal v) { return __builtin_expect(isTag(v, TAG_FUNC), 1) ? v : isCallable(v) ? wrapCallable(v) : JS_UNDEF; }
  JSVal wrapCallable(JSVal v);
  JSVal superGet(JSVal proto, u32 pid, JSVal thisVal) {
    if (!isTag(proto, TAG_OBJ))
      throwNullishProp(JS_NULL, pid);
    return getObjProp(asPtr<JSObject>(proto), pid, nullptr, thisVal);
  }
  bool superSet(JSObject* ref, const JSProxy* pr, u32 pid, JSVal val) {
    if (!isTag(pr->target, TAG_OBJ))
      throwNullishProp(JS_NULL, pid, true);
    JSVal roots[2] = {fromPtr(TAG_OBJ, ref), val};
    GcFrame gf{gcTop, roots, 2};
    gcTop = &gf;
    const bool ok = setObjPropBool(asPtr<JSObject>(pr->target), pid, roots[1], nullptr, pr->handler);
    gcTop = gf.prev;
    return ok;
  }
  static bool isArrayIndexKey(JSVal key) {
    u32 i = 0;
    return isArrayIndexKey(key, i);
  }
  static bool isArrayIndexKey(JSVal key, u32& i) {
    return isTag(key, TAG_STR) && isArrayIndexKey(strView(asPtr<JSString>(key)), i);
  }
  static bool isArrayIndexKey(std::string_view s, u32& i) {
    const auto r = std::from_chars(s.data(), s.data() + s.size(), i);
    return !s.empty() && r.ec == std::errc() && r.ptr == s.data() + s.size() && i != ~0u && (s[0] != '0' || s.size() == 1);
  }
  const Accessor* accessorOf(JSVal v, u32 pid, JSVal& proxy);
  [[gnu::noinline, gnu::cold]] JSVal getWithReceiver(JSVal obj, JSVal key, JSVal receiver);
  // Whether defining a property on the receiver is the same as writing it to `obj`
  bool isPlainReceiver(JSVal obj, JSVal receiver, JSVal key) {
    if (obj == receiver)
      return true;
    auto* pr = asNativeVal<JSProxy, NK_PROXY>(receiver);
    return pr && !pr->revoked && !pr->isSuper && pr->target == obj && isObjectLike(pr->handler) &&
           !(isTag(obj, TAG_OBJ) && (asPtr<JSObject>(obj)->flags & OBJ_PROXY)) &&
           (isHiddenKey(key) || (isNullish(getProp(pr->handler, internProp("getOwnPropertyDescriptor"))) &&
                                 isNullish(getProp(pr->handler, internProp("defineProperty")))));
  }
  [[gnu::noinline, gnu::cold]] bool setWithReceiver(JSVal obj, JSVal key, JSVal val, JSVal receiver);
  // Namespace objects of modules, ECMA-262 10.4.6
  bool nsHas(const JSModuleNs& ns, u32 pid) const { return pid == propSymToStringTag || ns.at.count(pid); }
  JSVal nsGet(const JSModuleNs& ns, u32 pid) {
    const auto it = ns.at.find(pid);
    if (it == ns.at.end())
      return pid == propSymToStringTag ? fromPtr(TAG_STR, newString("Module", true)) : JS_UNDEF;
    const JSVal v = ns.members[it->second].second->val;
    if (v == JS_TDZ)
      throwTdz(pid + 1);
    return v;
  }
  [[gnu::noinline, gnu::cold]] JSVal proxyGet(JSObject* pObj, JSVal keyVal, JSVal receiver);
  [[gnu::noinline, gnu::cold]] bool proxySet(JSObject* pObj, JSVal keyVal, JSVal val, JSVal receiver);
  [[gnu::noinline, gnu::cold]] bool proxyHas(JSObject* pObj, JSVal keyVal);
  [[gnu::noinline, gnu::cold]] bool proxyDelete(JSObject* pObj, JSVal keyVal);
  [[gnu::noinline, gnu::cold]] JSVal proxyApply(JSObject* pObj, JSVal thisVal, const JSVal* args, u32 argc);
  [[gnu::noinline, gnu::cold]] JSVal proxyConstruct(JSObject* pObj, const JSVal* args, u32 argc, JSVal newTarget);
  [[gnu::noinline, gnu::cold]] JSVal proxyGetProtoOf(JSObject* pObj);
  [[gnu::noinline, gnu::cold]] bool proxySetProtoOf(JSObject* pObj, JSVal proto);
  [[gnu::noinline, gnu::cold]] bool proxyIsExtensible(JSObject* pObj);
  [[gnu::noinline, gnu::cold]] bool proxyPreventExtensions(JSObject* pObj);
  [[gnu::noinline, gnu::cold]] JSVal proxyGetOwnPropDesc(JSObject* pObj, JSVal keyVal);
  [[gnu::noinline, gnu::cold]] bool proxyDefineProperty(JSObject* pObj, JSVal keyVal, JSVal descVal);
  [[gnu::noinline, gnu::cold]] JSVal proxyOwnKeys(JSObject* pObj);
  [[gnu::noinline, gnu::cold]] bool nsDefine(const JSModuleNs& ns, u32 pid, JSVal desc);

  // The next object of a chain, which can be a ring only through a proxy; `proxies` counts those
  JSVal nextProto(JSVal v, u32& proxies) {
    static constexpr u32 kRing = 100 * 1024;
    if (isTag(v, TAG_OBJ) && (asPtr<JSObject>(v)->flags & OBJ_PROXY) && ++proxies > kRing)
      throwRangeError("Maximum call stack size exceeded");
    return getProtoVal(v);
  }
  // For the compiler: the value of a property without running script. JS_UNDEF if a getter or trap would give it
  // The place of a property in an object that has a table instead of a shape, if the cache still knows it. Accessors are
  // not in the table
  static JSDict::Entry* dictHit(const JSObject* o, const PropIC* ic) {
    return (o->flags & (OBJ_DICT | OBJ_PROXY | OBJ_ODD)) == OBJ_DICT ? asDict(o)->at(ic->dictIdx, ic->propId) : nullptr;
  }
  // The prototype that a string or an array without names of its own takes its methods from
  const JSObject* methodHome(JSVal v) const {
    JSVal p = JS_UNDEF;
    if (isTag(v, TAG_STR))
      return strProto;  // odd by its length and indices only, which recMethod() leaves out
    if (isTag(v, TAG_ARR) && !(asPtr<JSArray>(v)->flags & (ARR_HAS_PROPS | ARR_RE_MATCH | ARR_CUSTOM_PROTO)))
      p = arrProtoValFor(asPtr<JSArray>(v));
    return isTag(p, TAG_OBJ) && !(asPtr<JSObject>(p)->flags & (OBJ_PROXY | OBJ_ODD)) ? asPtr<JSObject>(p) : nullptr;
  }
  // Finds the method again that recMethod() has noted, in the table of the prototype or by its shape
  const JSVal* methodHit(const JSObject* home, const PropIC* ic) const {
    if (home->flags & OBJ_DICT) {
      const JSDict::Entry* e = asDict(home)->at(ic->dictIdx, ic->propId);
      return e ? &e->val : nullptr;
    }
    const u32 pid = ic->propId;
    const MegaGetEntry& me = megaGetCache[megaHash(home->shapeId, pid) & MEGA_GET_MASK];
    return me.shapeId == home->shapeId && me.pid == pid && me.kind == PK_OWN && !((home->flags & OBJ_HAS_ACC) && hasAnyAccessor(pid)) ? &home->slots[me.slot] : nullptr;
  }
  void recMethod(JSVal v, const JSObject* home, PropIC* ic);
  static void recDict(PropIC* ic, const JSObject* o) {
    if (!ic)
      return;
    if (std::exchange(ic->dictIdx, asDict(o)->lastSlot) == ~0u && !ic->count)
      markIcStale(ic);
  }
  JSDict::Entry* dictStoreHit(const JSObject* o, const PropIC* ic) const {
    JSDict::Entry* e = dictHit(o, ic);
    return e && !(o->flags & (OBJ_FROZEN | OBJ_CONST_FOLDED | OBJ_PROTO | OBJ_ARGS_META)) &&
                   (!(o->flags & OBJ_HAS_META) || !hasAnyRO(ic->propId))
               ? e
               : nullptr;
  }
  // Whether no getter, trap or host can take part when this property is read
  bool readsNoCode(const JSObject* o, u32 pid) const {
    if (hasAnyAccessor(pid))
      return false;
    for (; o; o = o->proto)
      if (o->flags & (OBJ_PROXY | OBJ_ODD | OBJ_EXOTIC_PROTO | OBJ_ARGS_META))
        return false;
    return true;
  }
  JSVal peekProp(JSObject* o, u32 pid);

  JSVal getObjProp(JSObject* o, u32 pid, PropIC* ic = nullptr, JSVal receiver = 0, bool skipMega = false);

  [[gnu::noinline, gnu::cold]] JSVal getProtoValProp(JSVal pv, u32 pid, JSVal rec);

  [[gnu::noinline, gnu::cold]] bool hasProtoValProp(JSVal pv, u32 pid);

  [[gnu::noinline, gnu::cold]] int checkExoticProtoSet(JSVal pv, u32 pid, JSVal val, JSVal rec);

  JSObject* funcProtoFor(JSClosure* cl) const {
    const JSIntrinsics& in = cl ? intrinsics(realmOfFunc(cl)) : *this;
    if (cl && cl->proto) {
      if (cl->proto->isAsync && cl->proto->isGen)
        return in.asyncGenFnProto;
      if (cl->proto->isAsync)
        return in.asyncFnProto;
      if (cl->proto->isGen)
        return in.genFnProto;
    }
    return in.fnProto;
  }
  static inline bool funcHasLazyProto(const JSClosure* cl) {
    return cl && !cl->native && cl->proto && (cl->proto->isGen || !(cl->proto->isArrow || cl->proto->isMethod || cl->proto->isAsync));
  }
  // Whether `pid` is a property that the function has without an entry in props
  bool isFuncBuiltin(const JSClosure* cl, u32 pid) const {
    return (pid == propName || pid == propLength) && !(cl->flags & CL_OWN_PROPS);
  }
  JSVal funcBuiltin(JSClosure* cl, u32 pid) {
    if (pid == propLength)
      return fromNum((double)(cl->proto ? cl->proto->length : cl->nativeLen));
    return fromPtr(TAG_STR, newString(cl->proto ? cl->proto->jsName() : std::string_view(cl->nativeName ? cl->nativeName : "")));
  }
  JSObject* funcProps(JSClosure* cl) {
    if (!cl->props) {
      cl->props = newObject(0, funcProtoFor(cl));
      wbClosure(cl);
    }
    return cl->props;
  }
  void defineFuncProp(JSObject* o, u32 pid, JSVal v);
  // All that a function has becomes an entry in props, so that it can be deleted or frozen
  JSObject* ownFuncProps(JSClosure* cl) {
    JSObject* o = funcProps(cl);
    ensureFuncProto(cl);
    if (!(cl->flags & CL_OWN_PROPS)) {
      for (u32 pid : {propLength, propName})
        if (!objHasOwnAny(o, pid))
          defineFuncProp(o, pid, funcBuiltin(cl, pid));
      cl->flags |= CL_OWN_PROPS;
    }
    return o;
  }
  JSObject* ensureFuncProto(JSClosure* cl);

  [[gnu::noinline, gnu::cold]] JSObject* materializeReMatchProps(JSArray* a);

  // Named property of an array, its own or of its prototype, from the cache of getObjProp()
  inline bool arrPropsHit(JSArray* a, u32 pid, JSVal& out) {
    if ((a->flags & (ARR_HAS_PROPS | ARR_RE_MATCH)) != ARR_HAS_PROPS || !a->propsObj || !megaGetCache)
      return false;
    const JSObject* const po = a->propsObj;
    const MegaGetEntry& me = megaGetCache[megaHash(po->shapeId, pid) & MEGA_GET_MASK];
    if (me.shapeId != po->shapeId || me.pid != pid || (po->flags & (OBJ_HAS_ACC | OBJ_DICT)))
      return false;
    if (me.kind == PK_OWN) {
      out = po->slots[me.slot];
      return true;
    }
    if (me.epoch != (u32)propProtoEp(pid) || arrProtoValFor(a) != fromPtr(TAG_OBJ, me.proto))
      return false;
    if (me.kind == PK_GETTER) {
      out = call(me.cachedVal, fromPtr(TAG_ARR, a), nullptr, 0);
      return true;
    }
    out = me.cachedVal;
    return me.kind == PK_PROTO;
  }
  [[gnu::noinline]] bool arrPropsFind(JSArray* a, u32 pid, JSVal& out);

  JSVal getProp(JSVal objVal, u32 pid, PropIC* ic = nullptr);

  [[gnu::noinline]] void growSlots(JSObject* o, u32 slot);
  bool setObjPropBool(JSObject* o, u32 pid, JSVal val, PropIC* ic = nullptr, JSVal receiver = 0, bool wideShape = false, bool skipMega = false);

  [[gnu::noinline]] void setObjProp(JSObject* o, u32 pid, JSVal val, PropIC* ic = nullptr);

  // ECMA-262 OrdinarySet for a name that an array or a typed array does not have: 1 if a setter of a prototype took it, 0 if
  // a prototype refuses it, -1 if it becomes a property of its own
  int setThroughProto(JSVal objVal, u32 pid, JSVal val, bool customProto) {
    const bool anySpecial = hasAnyAccessor(pid) || anyFrozenObj || hasAnyRO(pid);
    if (__builtin_expect(!customProto && !anySpecial, 1))
      return -1;
    const JSVal pv = getProtoVal(objVal);
    if (!anySpecial && isTag(pv, TAG_OBJ) && isPlainChain(asPtr<JSObject>(pv)))
      return -1;
    return checkExoticProtoSet(pv, pid, val, objVal);
  }
  JSObject* arrNamedProps(JSArray* a);
  void setArrProto(JSArray* a, JSVal proto);
  // Whether a write to a name below `p` can only meet accessors and read-only properties
  static bool isPlainChain(const JSObject* p) {
    for (; p; p = p->proto)
      if ((p->flags & (OBJ_PROXY | OBJ_EXOTIC_PROTO)) || ((p->flags & OBJ_NATIVE) && p->nativeKind == NK_HOST_NAMED))
        return false;
    return true;
  }
  bool setPropBool(JSVal objVal, u32 pid, JSVal val, PropIC* ic = nullptr);

  // False if the store was refused, as for all functions that set something
  bool setProp(JSVal objVal, u32 pid, JSVal val, PropIC* ic = nullptr, bool strict = false) {
    const bool ok = setPropBool(objVal, pid, val, ic);
    if (!ok && strict)
      throwReadOnly(pid);
    return ok;
  }
  [[noreturn]] void throwReadOnly(u32 pid) { throwTypeError("Cannot assign to read only property '" + propKeyText(pid) + "'"); }

  // The object whose slots have the private names of a value; null if it has none
  static JSObject* privSlots(JSVal v) {
    if (isTag(v, TAG_OBJ))
      return asPtr<JSObject>(v);
    if (isTag(v, TAG_FUNC))
      return asPtr<JSClosure>(v)->props;
    if (isTag(v, TAG_ARR))
      return asPtr<JSArray>(v)->flags & ARR_HAS_PROPS ? asPtr<JSArray>(v)->propsObj : nullptr;
    return isTag(v, TAG_TYPED) ? asPtr<JSTypedArray>(v)->namedProps : nullptr;
  }
  bool privHas(JSVal v, u32 pid) const {
    const JSObject* o = privSlots(v);
    return o && objHasOwn(o, pid);
  }
  [[noreturn, gnu::noinline, gnu::cold]] void throwPriv(JSVal v, u32 pid, bool set, bool twice = false);
  [[gnu::noinline]] JSVal privGet(JSVal v, PropIC* ic);
  [[gnu::noinline]] void privSet(JSVal v, PropIC* ic, JSVal val);
  void storeOwn(JSObject* o, u32 pid, JSVal val, PropIC* ic);

  // For messages
  std::string withoutHiddenPrefix(std::string s) const {
    if (!hiddenPrefix.empty())
      for (size_t at = 0; (at = s.find(hiddenPrefix, at)) != std::string::npos;)
        s.erase(at, hiddenPrefix.size());
    return s;
  }
  std::string propKeyText(u32 pid) const;
  [[noreturn, gnu::noinline, gnu::cold]] void throwNullishKey(JSVal v, const std::string* key, bool set);
  [[noreturn, gnu::noinline, gnu::cold]] void throwNullishProp(JSVal v, u32 pid, bool set = false);
  [[noreturn, gnu::noinline, gnu::cold]] void throwNullishElem(JSVal v, JSVal key, bool set = false);
  [[noreturn, gnu::noinline, gnu::cold]] void throwNotIterable(JSVal v);
  // A value in the text of an error
  std::string shownText(JSVal v) {
    return isTag(v, TAG_STR) ? "\"" + toString(v) + "\"" : isObjectLike(v) ? "#<Object>" : toString(v);
  }
  [[noreturn, gnu::noinline, gnu::cold]] void throwIterResult(JSVal v);
  void checkIterResult(JSVal v, const PropIC& ic) {
    if (__builtin_expect(ic.iterResult, 0) && !isObjectLike(v))
      throwIterResult(v);
  }
  [[noreturn, gnu::noinline, gnu::cold]] void throwTdz(u32 name);
  [[noreturn, gnu::noinline, gnu::cold]] void throwNotCallable(JSVal v, bool isNew, const CallIC* site = nullptr);
  // Before a call that would fail, while the place is known
  void checkCallee(JSVal v, bool isNew, const CallIC* site) {
    if (__builtin_expect(!isTag(v, TAG_FUNC), 0) && !(isTag(v, TAG_OBJ) && (isFnProto(v) || (asPtr<JSObject>(v)->flags & OBJ_PROXY))))
      throwNotCallable(v, isNew, site);
  }

  bool isCanonicalNumericIndex(std::string_view sv, double& outD);

  bool strTryIndex(JSString* s, JSVal idxVal, JSVal& out);

  JSVal delProp(JSVal objVal, u32 pid, bool strict = false);

  JSVal toBigIntValue(JSVal v);
  [[gnu::noinline]] JSVal elemKey(JSVal k, JSVal obj, JSVal val = JS_UNDEF);
  JSVal getElem(JSVal objVal, JSVal idxVal, ElemIC* ic = nullptr);

  bool setElem(JSVal objVal, JSVal idxVal, JSVal val, ElemIC* ic = nullptr, bool strict = false);

  bool isArrayVal(JSVal v) {
    while (isTag(v, TAG_OBJ) && (asPtr<JSObject>(v)->flags & OBJ_PROXY))
      v = requireProxy(asPtr<JSObject>(v), "IsArray")->target;
    return isTag(v, TAG_ARR) ? !(asPtr<JSArray>(v)->flags & ARR_HOST_LIST) : isArrayProto(v);
  }
  // Array.prototype is an array itself, here an object with a length
  bool isArrayProto(JSVal v) const { return isTag(v, TAG_OBJ) && isIntrinsic(asPtr<JSObject>(v), &JSIntrinsics::arrProto); }
  JSVal boxPrimitive(JSVal v);
  JSVal coerceSloppyThis(JSVal tv) {
    if (isObjectLike(tv))
      return tv;
    if (isNullish(tv))
      return globalThisVal != JS_UNDEF ? globalThisVal : JS_UNDEF;
    return boxPrimitive(tv);
  }
  // Global objects. The value of a data property that can be written and that scripts name is in the slot of its global,
  // where compiled code finds it. All other properties, and the attributes, are in the target of the proxy
  JSObject* globalTargetObj(u32 scope = 0) {
    const JSVal g = scriptScopeObj(scope);
    if (!isTag(g, TAG_OBJ))
      return nullptr;
    const auto* pr = asNative<JSProxy, NK_PROXY>(asPtr<JSObject>(g));
    return pr && isTag(pr->target, TAG_OBJ) ? asPtr<JSObject>(pr->target) : nullptr;
  }
  // The page makes some of its globals when they are first looked for
  void findGlobal(u32 scope, u32 pid) {
    if (!scope && lazyGlobalsReady && !propIsSym[pid] && resolveGlobalPid(pid) == UINT32_MAX)
      internGlobal(propNames[pid]);
  }
  void makeGlobalObject(JSVal obj, u32 scope);
  void makeGlobal(u32 scope, u32 pid);
  void setTargetOwn(JSObject* t, u32 pid, JSVal val, PropMeta meta);
  void globalToTarget(u32 scope, u32 pid);
  void globalFromTarget(u32 scope, u32 pid);
  JSVal globalGet(u32 scope, u32 pid, JSVal receiver);
  bool globalSet(u32 scope, u32 pid, JSVal val, JSVal receiver);
  bool globalHas(u32 scope, u32 pid);
  bool globalDelete(u32 scope, u32 pid);
  JSVal globalGetOwnDesc(u32 scope, JSVal key);
  bool globalDefine(u32 scope, JSVal key, JSVal desc, bool throwOnFail = false);
  JSVal globalOwnKeys(u32 scope);
  bool globalPreventExtensions(u32 scope);
  // For StoreGlobal when the slot is empty; var and functions of scripts, which eval() can delete
  void storeGlobalName(u32 gid, JSVal val, bool strict);
  bool globalIsFixed(u32 gid);
  bool canDeclareGlobalFn(u32 gid);
  void declareGlobalVar(u32 gid, bool stays, bool make);
  void declareGlobalFn(u32 gid, bool stays, bool make);
  // Properties with accessors or a read-only value have no value in the slot
  bool hasGlobalTargetProp(u32 gid) {
    JSObject* gt = gid < globalNames.size() ? globalTargetObj(globalScope[gid]) : nullptr;
    return gt && (gt->shapeId != 0 || (gt->flags & OBJ_HAS_ACC)) && objHasOwnAny(gt, internProp(globalNames[gid]));
  }
  // A let, const or class of a script that its declaration has not reached yet. It hides the property of that name
  void checkGlobalInit(u32 gid) {
    if (globalLexical[gid] && globals[gid] == JS_TDZ)
      throwTdz(internProp(globalNames[gid]) + 1);
  }
  // A const that a later script than that of the function has declared; the compiler sees to the others
  bool isLexicalConst(u32 gid) const { return globalIsConst[gid] && globalLexical[gid]; }
  // The value of a name whose slot is empty
  bool loadGlobalFallback(u32 gid, JSVal& out);
  // let, const or class takes the slot of a global; a property of that name lives on in the target
  void makeGlobalLexical(u32 gid) {
    if (globalLexical[gid])
      return;
    if (globals[gid] != JS_TDZ) {
      if (globalTargetObj(globalScope[gid]))
        globalToTarget(globalScope[gid], internProp(globalNames[gid]));
      clearGlobalSlot(gid);
    }
    globalLexical[gid] = 1;
    globalNonEnum[gid] = globalNonConfig[gid] = 0;
  }

  JSVal delElem(JSVal objVal, JSVal idxVal, bool strict = false);

  inline bool isPlainDefaultToPrim(JSObject* o) {
    if (__builtin_expect((o->flags & (OBJ_PROXY | OBJ_HAS_ACC | OBJ_NATIVE | OBJ_DICT | OBJ_EXOTIC_PROTO | OBJ_ARGS_META)) != 0, 0))
      return false;
    Shape& osh = shapes[o->shapeId];
    if (__builtin_expect(!osh.multiProto && osh.uniqueProto == o->proto && osh.plainToPrimEpoch == protoEpoch, 1))
      return true;
    auto hasCustom = [&](JSObject* p) -> bool {
      const auto& ps = shapes[p->shapeId].propSlot;
      return ps.has(propSymToPrimitive) || ps.has(propValueOf) || ps.has(propToString) || ps.has(propSymToStringTag);
    };
    if (hasCustom(o))
      return false;
    JSObject* p = o->proto;
    u32 hops = 0;
    while (p && p != objProto) {
      if (++hops > 4 || (p->flags & (OBJ_PROXY | OBJ_HAS_ACC | OBJ_NATIVE | OBJ_DICT | OBJ_EXOTIC_PROTO)) || hasCustom(p))
        return false;
      p = p->proto;
    }
    if (p != objProto || __builtin_expect((objProto->flags & (OBJ_PROXY | OBJ_DICT)) != 0, 0))
      return false;
    if (objProto->flags & OBJ_HAS_ACC) {
      auto it = accessors.find(objProto);
      if (it != accessors.end() &&
          (it->second.count(propSymToPrimitive) || it->second.count(propValueOf) ||
           it->second.count(propToString) || it->second.count(propSymToStringTag)))
        return false;
    }
    const auto& ops = shapes[objProto->shapeId].propSlot;
    if (ops.has(propSymToPrimitive) || ops.has(propSymToStringTag))
      return false;
    u32 sv = ops.find(propValueOf), st = ops.find(propToString);
    if (sv == SmallU32Map::EMPTY || st == SmallU32Map::EMPTY)
      return false;
    if (objProto->slots[sv] != objProtoDefValOf || objProto->slots[st] != objProtoDefToStr)
      return false;
    if (!osh.multiProto && osh.uniqueProto == o->proto) {
      markProtoChain(o->proto);
      osh.plainToPrimEpoch = protoEpoch;
    }
    return true;
  }

  JSVal toPrimitive(JSVal v, const char* hint);
  JSVal ordinaryToPrimitive(JSVal v, bool strFirst);
  double toNumberVal(JSVal v) {
    if (isNum(v))
      return asNum(v);
    if (isObjectLike(v))
      v = toPrimitive(v, "number");
    if (isBigInt(v))
      throwTypeError("Cannot convert a BigInt value to a number");
    if (isSym(v))
      throwTypeError("Cannot convert a Symbol value to a number");
    return toNumber(v);
  }

  static u32 jsNumToBuf(double d, char out[48]);
  static std::string jsNumToStr(double d) {
    char buf[48];
    u32 n = jsNumToBuf(d, buf);
    return std::string(buf, n);
  }

  // ToString of ECMA-262; toString() also describes symbols, for console and messages
  std::string toText(JSVal v) {
    if (__builtin_expect(isSym(v) && !describing, 0))
      throwTypeError("Cannot convert a Symbol value to a string");
    return toString(v);
  }
  // USVString of Web IDL: no halves of characters
  std::string toUsv(JSVal v) { return utf8::well_formed(toText(v)); }
  bool describing = false;
  // Whether toString() and join() of an array are the built-in ones
  bool joinsAsBuiltin(JSVal arr);
  std::string toString(JSVal v);

  bool isInstanceOf(JSVal lhs, JSVal rhs);

  JSVal evalBigIntBin(u32 sub, JSVal a, JSVal b);
  bool takePlainCtor(JSClosure* cl);
  void dropPlainCtor(JSClosure* cl);  // another class is above it
  // ToNumeric: a number or a BigInt
  JSVal toNumeric(JSVal v) {
    if (isObjectLike(v))
      v = toPrimitive(v, "number");
    return isBigInt(v) ? v : fromNum(toNumberVal(v));
  }
  // StringToBigInt, ok tells whether the text is one

  JSVal evalUn(u32 sub, JSVal v);

  static inline JSVal evalBinNum(u32 sub, JSVal a, JSVal b) {
    double x = asNum(a), y = asNum(b);
    if (sub <= B_POW)
      return fromNum(sub == B_ADD ? x + y : sub == B_SUB ? x - y
                                        : sub == B_MUL   ? x * y
                                        : sub == B_DIV   ? x / y
                                        : sub == B_MOD   ? vmFastFmod(x, y)
                                                         : vmPowNaN(x, y));
    if (sub <= B_USHR) {
      int32_t xi = toInt32(a), yi = toInt32(b);
      if (sub == B_USHR)
        return fromNum((double)((uint32_t)xi >> (yi & 31)));
      return fromNum((double)(sub == B_OR ? (xi | yi) : sub == B_XOR ? (xi ^ yi)
                                                    : sub == B_AND   ? (xi & yi)
                                                    : sub == B_SHL   ? (int32_t)((uint32_t)xi << (yi & 31))
                                                                     : (xi >> (yi & 31))));
    }
    bool r = (sub == B_EQ || sub == B_SEQ)   ? (x == y)
             : (sub == B_NE || sub == B_SNE) ? (x != y)
             : (sub == B_LT)                 ? (x < y)
             : (sub == B_LE)                 ? (x <= y)
             : (sub == B_GT)                 ? (x > y)
                                             : (x >= y);
    return r ? JS_TRUE : JS_FALSE;
  }

  // ++ and --, sub is B_ADD or B_SUB; the instruction for them has aux 1
  JSVal evalStep(u32 sub, JSVal a) {
    return isBigInt(a) ? evalBigIntBin(sub, a, newBigInt(VmBigInt::fromI64(1))) : evalBin(sub, a, fromNum(1.0));
  }
  bool forInHas(JSVal obj, JSVal key);
  JSVal evalBin(u32 sub, JSVal a, JSVal b);

  JSVal evalTypeof(JSVal v);

  void closeIterator(JSVal iter, bool suppressThrow);

  [[noreturn, gnu::noinline, gnu::cold]] void throwStmt(JSVal v);
  [[noreturn, gnu::noinline, gnu::cold]] void throwVal(JSVal v);

  void initBuiltins();
  void setBuiltinGlobal(const char* name, JSVal v);
  void initTier1Builtins();
  void initBufProto();
  void initHashProtos();
  [[gnu::noinline, gnu::cold]] void initDispProtos();
  void ensureAsyncIterator();
  void initLazyGlobal(std::string_view name, u32 gid);
  void ensureWebStreams();
  void ensureWebFetch();
  void ensureWebFetchTier1();
  void ensureWebRound5Globals();
  void ensureWebRound6Globals();
  JSVal getWebCryptoSubtle();
  JSVal getTcpNative();
  JSVal getBuiltinModule(std::string_view mod);
  JSVal getTier1BuiltinModule(std::string_view mod);
  void runEventLoopTier1();
  void markTier1Roots();
  void cleanupTier1();
  void safeCleanupTier1();
  std::string resolveModulePathTier1(std::string_view reqPath, const std::string& fromDir, bool isImport);
  JSVal loadModuleTier1(std::string_view reqPath, JSObject** outAsyncPromise, bool isImport);
  void setCliArgs(const char* prog, int argc, char** argv, int fileIdx);
  JSVal callNative(JSClosure* cl, JSVal thisVal, const JSVal* args, u32 argc);
  JSVal call(JSVal callee, JSVal thisVal, const JSVal* args, u32 argc);
  JSVal construct(JSVal ctorVal, const JSVal* args, u32 argc, JSVal newTarget = JS_UNDEF);
  JSVal protoFromNewTarget(JSVal r, JSVal newTarget);
  JSVal protoOfNewTarget(JSVal newTarget, JSVal usual);
  JSVal giveProto(JSVal r, JSVal proto);
  JSVal intrinsicOfRealm(JSVal v, u32 realm) const;
  JSVal runFunc(JSClosure* cl, JSVal thisVal, const JSVal* args, u32 argc);
  // SetsJmp: with a try of its own. As setjmp() keeps the values around it out of the registers, others do without
  template <bool IsGen, bool SetsJmp>
  [[gnu::noinline]] JSVal execBytecode(JSClosure* cl, JSVal thisVal, const JSVal* args, u32 argc, JSObject* genObj, JSGenObj* gp,
                     ErrFrame* genEf, size_t locBase, size_t stBase, size_t savedTop, size_t startPc = 0);
  // Whether a function can be compiled, as far as its try are concerned
  static bool canJitTry(JSProto* p) {
    if (p->hasTry && p->jitTryOk > 1)
      p->jitTryOk = canJitTryProto(p);
    return !p->hasTry || p->jitTryOk;
  }
  static bool canJitTryProto(JSProto* p);
  [[gnu::noinline]] JitOsrFn osrEntryAt(JSProto* proto, u32 tgt);
  [[gnu::noinline]] bool runOsrEntry(JitOsrFn entry, JSProto* proto, JSClosure* cl, JSVal thisVal, size_t locBase,
                                     size_t savedTop, JSVal& out);
  [[gnu::noinline, gnu::cold]] void execColdOp(bool isGen, JSGenObj* gp, size_t locBase, JSClosure* cl, JSVal thisVal,
                                               const JSVal* args, u32 argc, BcInst in);
  bool jitCompileBatch(JSProto* root, u32 osrPc = UINT32_MAX, bool asyncOnly = false, u8 asyncTier = 2, bool icRecompile = false, bool nonBlocking = false);
  [[gnu::noinline, gnu::cold]] void materializeLazyProto(JSProto* p);

  // Promises, Generators, Event Loop, Eval, Modules
  JSObject* newPromise();
  void resolvePromise(JSObject* pObj, JSVal val);
  void rejectPromise(JSObject* pObj, JSVal reason);
  void addReactionJob(const JSPromise* pr, JSObject* child, JSVal onFulfilled, JSVal onRejected, JSVal als, JobKind kind);
  void settleReactions(JSPromise* pr);
  void addReaction(JSObject* pObj, JSObject* child, JSVal onFulfilled, JSVal onRejected, JSVal als, JobKind kind = JOB_REACTION);
  JSVal promiseThen(JSObject* pObj, JSVal onFulfilled, JSVal onRejected);
  void enqueueMicrotask(Microtask& mt);  // takes what is in it
  Microtask& newJob(JobKind kind, JSVal fn, JSVal arg);
  void drainMicrotasks();
  void runEventLoop();
  // An ordinary object of a shape made at the start, with a value for each of its slots, at most INLINE_SLOTS
  JSVal newShaped(u32 sid, std::initializer_list<JSVal> vals);
  JSVal makeIterResult(JSVal val, bool done);
  JSVal settleRequest(JSGenObj* gp, JSVal val, bool done);
  JSVal stepGen(JSObject* genObj, ResumeKind kind, JSVal arg);
  bool canStepJit(const JSGenObj* gp);
  bool canEnterGenLoop(JSProto* p, u32 tgt);
  JSVal stepJitGen(JSObject* genObj, JSGenObj* gp, ErrFrame* ef);
  void stepAsync(JSObject* asyncObj, ResumeKind kind, JSVal arg);
  void pumpAsyncGen(JSObject* genObj);
  JSVal enqueueAsyncGen(JSObject* genObj, ResumeKind kind, JSVal arg);
  void awaitInGen(JSObject* genObj, JSVal promise, bool ofReturn = false);
  void resumeAwait(JSObject* genObj, bool ok, JSVal v, bool ofReturn);
  JSVal promiseFor(JSVal v);
  JSVal makeSeqIter(JSVal src, u8 mode = 0, u8 kind = SIK_ARRAY);
  JSVal makeArrayIter(JSVal src, u8 mode = 0);
  JSVal getIterator(JSVal iterable);
  JSVal getAsyncIterator(JSVal iterable, bool orNone = false);
  JSVal asyncFromSyncIterator(JSVal syncIter);
  std::vector<JSVal> iterableToVec(JSVal iterable);
  // Runs a script. `referrer` is for import() in it if that is not currentParseFile. Does not ask hostAllowsEval
  // With `globalObject` its names are the properties of that object, and `this` is the object. let, const and class are
  // shared by the scripts of the object
  JSVal evalSource(std::string_view src, bool returnLastExpr, std::string_view referrer = {}, JSVal globalObject = JS_UNDEF,
                   JSVal thisValue = JS_UNDEF);
  enum class CodeKind : u8 { Script,
                             Eval,
                             Function };
  JSVal evalInScope(std::string_view src, bool returnLastExpr, u32 referrer, u32 scope, CodeKind kind = CodeKind::Script);
  void checkEvalAllowed(std::string_view src);
  u32 activeReferrerId() const { return callStack.empty() || !callStack.back().proto ? ~0u : callStack.back().proto->referrer; }
  const std::string& referrerName(u32 id) const {
    static const std::string none;
    return id < propNames.size() ? propNames[id] : none;
  }
  // Global object of the script whose function runs; functions of the host work for their caller
  JSVal activeGlobal() const { return scriptScopeObj(curScope); }
  // Script or module of the innermost function that is on record; only good as referrer
  std::string activeReferrer() const { return referrerName(activeReferrerId()); }
  // Value of a name that neither the scripts nor the global object of evalSource() have, or false
  bool (*hostMissingGlobal)(JSRuntime* rt, JSVal globalObject, JSVal name, JSVal& out) = nullptr;
  void addUnmadeGlobal(JSVal obj, u32 pid, PropMeta meta);
  void addUnmadeBuiltins(u32 scope);
  JSVal temporalNamespace();
  // The value of a name of addUnmadeGlobal(), asked for once
  JSVal (*hostMakeGlobal)(JSRuntime* rt, JSVal globalObject, JSVal name) = nullptr;
  // Named properties of an object made by makeHostNamed(); they come before its own ones. Without `out` it only asks
  bool (*hostNamedProperty)(JSRuntime* rt, JSObject* o, const std::string& name, JSVal* out) = nullptr;
  void makeHostNamed(JSObject* o) {
    o->flags |= OBJ_NATIVE | OBJ_ODD;
    o->nativeKind = NK_HOST_NAMED;
  }
  bool hostNamed(JSObject* o, u32 pid, JSVal* out) {
    return hostNamedProperty && pid < propNames.size() && !propIsSym[pid] && hostNamedProperty(this, o, std::string(propNames[pid]), out);
  }
  // import() of the host: returns the promise, an exception becomes a rejection
  JSVal (*hostImport)(JSRuntime* rt, JSVal specifier, const std::string& referrer) = nullptr;
  // Whether text may become code, asked by eval() and the constructors of functions before it is parsed
  bool (*hostAllowsEval)(JSRuntime* rt, JSVal source) = nullptr;
  // Whether bytes may become a WebAssembly module, asked before they are parsed, but not by validate()
  bool (*hostAllowsWasm)(JSRuntime* rt) = nullptr;
  // Host names of class URL with other letters than ASCII, percent-decoded, or with xn--: the ASCII form (UTS 46), or false
  bool (*hostNameToAscii)(std::string_view name, std::string& out) = nullptr;
  // Module records. import() uses them as well, with its file as referrer, unless hostImport is set
  JSModuleHost moduleHost;  // without load() every import fails with a TypeError
  std::shared_ptr<JSModuleTable> modules;
  // Parses only. Throws the SyntaxError; its place is that of errorPlace(). `globalObject` as in evalSource()
  JSModule* parseModule(std::string_view src, std::string_view url, JSVal globalObject = JS_UNDEF);
  // A module without source, for JSON and the like
  JSModule* newDataModule(std::string_view url, const std::vector<std::pair<std::string, JSVal>>& exports, JSVal globalObject = JS_UNDEF);
  // The answers to load(). The host may still give them when the global object of the import is gone; they do nothing then
  void finishModuleLoad(u32 loadId, JSModule* m);
  void failModuleLoad(u32 loadId, JSVal error);
  // Loads what the module imports, links and evaluates, the last two in a job (drainMicrotasks()). The promise is for its
  // namespace object, and waits for await at the top level. An error is reported by this promise alone
  JSVal importModule(JSModule* m);
  JSVal moduleNamespace(JSModule* m);  // of linked modules only
  const std::vector<JSModuleRequest>& moduleRequests(const JSModule* m) const;
  const std::string& moduleUrl(const JSModule* m) const;
  std::string resolveModulePath(std::string_view reqPath, const std::string& fromDir);
  JSVal loadModuleImpl(std::string_view reqPath, JSObject** outAsyncPromise);
  JSVal requireModule(std::string_view reqPath);
  JSVal dynImport(JSVal spec, u32 referrer, JSVal options = JS_UNDEF);
};
inline Unwind*& unwindTopOf(JSRuntime* rt) { return rt->unwindTop; }

// --- Standard Builtins ---

inline double jsRound(double x) {
  if (!std::isfinite(x) || x == 0.0)
    return x;
  if (x >= -0.5 && x < 0.0)
    return -0.0;
  return std::floor(x + 0.49999999999999994);  // the sum with 0.5 is rounded up for the number before it
}

// The library is off by one place for many cubes: one step with the exact rest corrects it
inline double jsCbrt(double x) {
  const double t = std::cbrt(x);
  if (!std::isfinite(t) || t == 0.0)
    return t;
  const double hi = t * t, lo = std::fma(t, t, -hi);
  return t - (std::fma(hi, t, -x) + lo * t) / (3.0 * hi);
}
template <double (*Fn)(double)>
JSVal natMath1(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return fromNum(n ? Fn(rt->toNumberVal(a[0])) : std::nan(""));
}
inline constexpr JSNativeFn natMathSqrt = natMath1<static_cast<double (*)(double)>(std::sqrt)>;
inline constexpr JSNativeFn natMathAbs = natMath1<static_cast<double (*)(double)>(std::fabs)>;
inline constexpr JSNativeFn natMathFloor = natMath1<static_cast<double (*)(double)>(std::floor)>;
inline constexpr JSNativeFn natMathCeil = natMath1<static_cast<double (*)(double)>(std::ceil)>;
inline constexpr JSNativeFn natMathRound = natMath1<jsRound>;
inline constexpr JSNativeFn natMathTrunc = natMath1<static_cast<double (*)(double)>(std::trunc)>;
inline constexpr JSNativeFn natMathSin = natMath1<static_cast<double (*)(double)>(std::sin)>;
inline constexpr JSNativeFn natMathCos = natMath1<static_cast<double (*)(double)>(std::cos)>;
inline constexpr JSNativeFn natMathTan = natMath1<static_cast<double (*)(double)>(std::tan)>;
inline constexpr JSNativeFn natMathExp = natMath1<static_cast<double (*)(double)>(std::exp)>;
inline constexpr JSNativeFn natMathLog = natMath1<static_cast<double (*)(double)>(std::log)>;
inline JSVal natMathAtan2(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  double y = n > 0 ? rt->toNumberVal(a[0]) : std::nan("");
  double x = n > 1 ? rt->toNumberVal(a[1]) : std::nan("");
  return fromNum(std::atan2(y, x));
}
inline JSVal natMathPow(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  double x = n > 0 ? rt->toNumberVal(a[0]) : std::nan("");
  double y = n > 1 ? rt->toNumberVal(a[1]) : std::nan("");
  return fromNum(vmPowNaN(x, y));
}
inline JSVal natMathImul(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  int32_t x = n > 0 ? toInt32(fromNum(rt->toNumberVal(a[0]))) : 0;
  int32_t y = n > 1 ? toInt32(fromNum(rt->toNumberVal(a[1]))) : 0;
  return fromNum((double)(int32_t)((uint32_t)x * (uint32_t)y));
}
inline JSVal natMathClz32(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  uint32_t x = n > 0 ? (uint32_t)toInt32(fromNum(rt->toNumberVal(a[0]))) : 0u;
  return fromNum((double)(x == 0 ? 32 : __builtin_clz(x)));
}
inline JSVal natMathFround(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return fromNum(n ? (double)(float)rt->toNumberVal(a[0]) : std::nan(""));
}
inline JSVal natMathF16round(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return fromNum(n ? vmF16ToF64(vmF64ToF16(rt->toNumberVal(a[0]))) : std::nan(""));
}
inline JSVal natMathSign(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  double x = n > 0 ? rt->toNumberVal(a[0]) : std::nan("");
  return fromNum(std::isnan(x) || x == 0.0 ? x : (x > 0.0 ? 1.0 : -1.0));
}
inline JSVal natMathMin(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  double r = INFINITY;
  bool hasNaN = false;
  for (u32 i = 0; i < n; i++) {
    double x = rt->toNumberVal(a[i]);
    if (std::isnan(x))
      hasNaN = true;
    else if (!hasNaN && (x < r || (x == 0.0 && r == 0.0 && std::signbit(x))))
      r = x;
  }
  return fromNum(hasNaN ? std::nan("") : r);
}
inline JSVal natMathMax(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  double r = -INFINITY;
  bool hasNaN = false;
  for (u32 i = 0; i < n; i++) {
    double x = rt->toNumberVal(a[i]);
    if (std::isnan(x))
      hasNaN = true;
    else if (!hasNaN && (x > r || (x == 0.0 && r == 0.0 && !std::signbit(x))))
      r = x;
  }
  return fromNum(hasNaN ? std::nan("") : r);
}
inline JSVal natMathRandom(JSRuntime* rt, JSVal, const JSVal*, u32) {
  uint64_t& s = rt->randomState;
  s ^= s << 13;
  s ^= s >> 7;
  s ^= s << 17;
  return fromNum((double)(s >> 11) * (1.0 / 9007199254740992.0));
}
[[gnu::noinline, gnu::cold]] JSVal natMathSumPrecise(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

JSVal natArrayCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natArrayIsArray(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return (n > 0 && rt->isArrayVal(a[0])) ? JS_TRUE : JS_FALSE;
}
bool isConstructorVal(const JSRuntime* rt, JSVal v);
// Whether Array.of() and Array.from() make their result with this
inline bool isOwnArrayCtor(JSRuntime* rt, JSVal th) { return th != fromPtr(TAG_FUNC, rt->arrayCtor) && isConstructorVal(rt, th); }
void defineElem(JSRuntime* rt, JSVal to, uint64_t i, JSVal v);
JSVal arrayLength(JSRuntime* rt, JSVal v);
JSVal natArrayOf(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline uint64_t toGenericLen(JSRuntime* rt, JSVal th) {
  if (isNullish(th))
    rt->throwTypeError("Cannot convert undefined or null to object");
  double d = rt->toNumberVal(rt->getProp(th, rt->propLength));
  if (std::isnan(d) || d <= 0.0)
    return 0;
  if (d >= 9007199254740991.0)
    return 9007199254740991ULL;
  return (uint64_t)std::trunc(d);
}
// ToObject(this) of the methods of Array.prototype
inline JSVal arrThis(JSRuntime* rt, JSVal th, const char* what) {
  if (isNullish(th))
    rt->throwTypeError(std::string("Array.prototype.") + what + " called on null or undefined");
  return isObjectLike(th) ? th : rt->boxPrimitive(th);
}
JSVal natArrPush(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natArrPop(JSRuntime* rt, JSVal th, const JSVal*, u32);
JSVal natArrShift(JSRuntime* rt, JSVal th, const JSVal*, u32);
JSVal natArrUnshift(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline int64_t clampIdx(int64_t idx, int64_t len) {
  if (idx < 0)
    idx += len;
  return idx < 0 ? 0 : (idx > len ? len : idx);
}
JSVal natArrFill(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal speciesCtor(JSRuntime* rt, JSVal obj, JSClosure* builtin);
JSVal arrSpeciesCreate(JSRuntime* rt, JSVal orig, uint64_t len, bool* plain = nullptr);
[[gnu::noinline]] JSVal natArrSlice(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natArrJoin(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
[[gnu::noinline, gnu::cold]] void stableSortIndices(JSRuntime* rt, std::vector<size_t>& idx, bool (*less)(void*, size_t, size_t),
                                                           void* ud);
[[gnu::noinline, gnu::cold]] void stableSortVals(JSRuntime* rt, std::vector<JSVal>& vals, bool (*cmp)(void*, JSVal, JSVal),
                                                        void* ud);
template <class Fn>
inline void stableSortValsFn(JSRuntime* rt, std::vector<JSVal>& vals, Fn&& fn) {
  using F = std::remove_reference_t<Fn>;
  stableSortVals(rt, vals, [](void* ud, JSVal x, JSVal y) { return (*static_cast<F*>(ud))(x, y); }, &fn);
}

JSVal arrLikeSort(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
[[gnu::noinline, gnu::cold]] JSVal natArrSort(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline JSNativeFn nativeOf(JSVal fn) { return isTag(fn, TAG_FUNC) ? asPtr<JSClosure>(fn)->native : nullptr; }
inline JSVal callArrCb3(JSRuntime* rt, JSClosure* ccl, JSVal cb, JSVal a0, JSVal a1, JSVal a2, JSVal thisArg = JS_UNDEF) {
  if (ccl->proto && __builtin_expect(rt->isOtherScope(ccl, rt->curScope), 0)) {
    JSVal sa[] = {a0, a1, a2};
    return rt->call(cb, thisArg, sa, countof(sa));
  }
  if (thisArg == JS_UNDEF && ccl->proto && ccl->proto->jitFast && ccl->proto->jitFastFixed) {
    u32 np = ccl->proto->nparams;
    const JSRuntime::InCompiled in(rt);
    if (np == 1)
      return reinterpret_cast<JSVal (*)(JSRuntime*, JSClosure*, JSVal, JSVal)>(ccl->proto->jitFast)(rt, ccl, JS_UNDEF, a0);
    if (np == 2)
      return reinterpret_cast<JSVal (*)(JSRuntime*, JSClosure*, JSVal, JSVal, JSVal)>(ccl->proto->jitFast)(rt, ccl, JS_UNDEF, a0, a1);
    if (np == 3)
      return reinterpret_cast<JSVal (*)(JSRuntime*, JSClosure*, JSVal, JSVal, JSVal, JSVal)>(ccl->proto->jitFast)(rt, ccl, JS_UNDEF, a0, a1, a2);
    if (np == 0)
      return reinterpret_cast<JSVal (*)(JSRuntime*, JSClosure*, JSVal)>(ccl->proto->jitFast)(rt, ccl, JS_UNDEF);
  }
  JSVal ca[3] = {a0, a1, a2};
  if (thisArg == JS_UNDEF && ccl->proto && ccl->proto->jitEntry) {
    const JSRuntime::InCompiled in(rt);
    return ccl->proto->jitEntry(rt, ccl, JS_UNDEF, ca, 3);
  }
  return rt->call(cb, thisArg, ca, 3);
}
inline JSVal callArrCb4(JSRuntime* rt, JSClosure* ccl, JSVal cb, JSVal a0, JSVal a1, JSVal a2, JSVal a3) {
  if (ccl->proto && __builtin_expect(rt->isOtherScope(ccl, rt->curScope), 0)) {
    JSVal sa[] = {a0, a1, a2, a3};
    return rt->call(cb, JS_UNDEF, sa, countof(sa));
  }
  if (ccl->proto && ccl->proto->jitFast && ccl->proto->jitFastFixed) {
    u32 np = ccl->proto->nparams;
    const JSRuntime::InCompiled in(rt);
    if (np == 2)
      return reinterpret_cast<JSVal (*)(JSRuntime*, JSClosure*, JSVal, JSVal, JSVal)>(ccl->proto->jitFast)(rt, ccl, JS_UNDEF, a0, a1);
    if (np == 3)
      return reinterpret_cast<JSVal (*)(JSRuntime*, JSClosure*, JSVal, JSVal, JSVal, JSVal)>(ccl->proto->jitFast)(rt, ccl, JS_UNDEF, a0, a1, a2);
    if (np == 4)
      return reinterpret_cast<JSVal (*)(JSRuntime*, JSClosure*, JSVal, JSVal, JSVal, JSVal, JSVal)>(ccl->proto->jitFast)(rt, ccl, JS_UNDEF, a0, a1, a2, a3);
    if (np == 1)
      return reinterpret_cast<JSVal (*)(JSRuntime*, JSClosure*, JSVal, JSVal)>(ccl->proto->jitFast)(rt, ccl, JS_UNDEF, a0);
    if (np == 0)
      return reinterpret_cast<JSVal (*)(JSRuntime*, JSClosure*, JSVal)>(ccl->proto->jitFast)(rt, ccl, JS_UNDEF);
  }
  JSVal ca[4] = {a0, a1, a2, a3};
  if (ccl->proto && ccl->proto->jitEntry) {
    const JSRuntime::InCompiled in(rt);
    return ccl->proto->jitEntry(rt, ccl, JS_UNDEF, ca, 4);
  }
  return rt->call(cb, JS_UNDEF, ca, 4);
}
JSVal natObjToString(JSRuntime* rt, JSVal th, const JSVal*, u32);
inline JSVal natArrToString(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (isNullish(th))
    rt->throwTypeError("Cannot convert undefined or null to object");
  JSVal joinFn = rt->getProp(th, rt->internProp("join"));
  return rt->isCallable(joinFn) ? rt->call(joinFn, th, nullptr, 0) : natObjToString(rt, th, nullptr, 0);
}
inline bool JSRuntime::joinsAsBuiltin(JSVal arr) {
  JSVal s = getProp(arr, internProp("toString")), j = getProp(arr, internProp("join"));
  return isTag(s, TAG_FUNC) && asPtr<JSClosure>(s)->native == natArrToString && isTag(j, TAG_FUNC) &&
         asPtr<JSClosure>(j)->native == natArrJoin;
}
inline void maybeJitArrCb(JSRuntime* rt, JSClosure* ccl, u32 len) {
  if (ccl->proto && !ccl->proto->jitEntry && !ccl->proto->jitTried && len >= 32 && rt->jitEnabled)
    rt->jitCompileBatch(ccl->proto, UINT32_MAX, false, 2, false, true);
}
JSVal natArrMap(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natArrFilter(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline JSVal natArrReduce(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natArrForEach(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
bool elemIfAnySlow(JSRuntime* rt, JSVal th, int64_t i, JSVal& v);
// The element of an array or of what is like one, if there is one. Script that ran since may have changed it
inline bool elemIfAny(JSRuntime* rt, JSVal th, int64_t i, JSVal& v) {
  if (isTag(th, TAG_ARR)) {
    JSArray* const arr = asPtr<JSArray>(th);
    if (__builtin_expect(!(arr->flags & (ARR_SPARSE | ARR_BIG_SPARSE | ARR_I32)) && i < arr->len && i < arr->cap, 1)) {
      v = arr->data[i];
      return true;
    }
    if (i < arr->len && !rt->arrElemsRunScript(arr)) {
      if (rt->isArrHole(arr, (u32)i))
        return false;
      v = rt->arrGetAt(arr, (u32)i);
      return true;
    }
  }
  if (isTag(th, TAG_TYPED) && i < asPtr<JSTypedArray>(th)->len) {
    v = rt->getElem(th, fromNum((double)i));
    return true;
  }
  return elemIfAnySlow(rt, th, i, v);
}
JSVal arrReduce(JSRuntime* rt, JSVal th, const JSVal* a, u32 n, const char* what, int step, bool isTa);
// First index in [i, end) whose element is equal to `target` as === or, with `zero`, SameValueZero has it, or `end`.
// The elements are all there; `step` is -1 to search down from i to end
template <int step>
int64_t findDense(const JSArray* arr, int64_t i, int64_t end, JSVal target, bool zero) {
  const auto scan = [&](const auto* p, auto want) {
    for (; (end - i) * step >= 8; i += 8 * step) {
      bool hit = false;
      for (int k = 0; k < 8; k++)
        hit |= p[i + k * step] == want;
      if (hit)
        break;
    }
    while (i != end && p[i] != want)
      i += step;
    return i;
  };
  const double num = isNum(target) ? asNum(target) : 0.0;
  if (arr->flags & ARR_I32)
    return isNum(target) && num >= INT32_MIN && num <= INT32_MAX && num == (double)(int32_t)num ? scan(reinterpret_cast<const int32_t*>(arr->data), (int32_t)num) : end;
  if (isNum(target)) {
    const bool nan = std::isnan(num);
    if (nan && !zero)
      return end;
    for (; i != end; i += step)
      if (const JSVal v = arr->data[i]; isNum(v) && (asNum(v) == num || (nan && std::isnan(asNum(v)))))
        break;
    return i;
  }
  if (isTag(target, TAG_STR) || isBigInt(target)) {
    for (; i != end; i += step)
      if (arr->data[i] == target || (!isNum(arr->data[i]) && jsSameValueZero(arr->data[i], target)))
        break;
    return i;
  }
  return scan(arr->data, target);
}
JSVal natArrIndexOf(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natArrIncludes(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natArrReverse(JSRuntime* rt, JSVal th, const JSVal*, u32);
[[gnu::noinline, gnu::cold]] JSVal natArrConcat(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline JSTypedArray* taThis(JSRuntime* rt, JSVal th, const char* what);
// Methods of Array.prototype on any object, step by step as in ECMA-262; done() has to be called on every return
struct ArrLike {
  JSRuntime* rt;
  JSVal roots[5];  // this, result, argument, two for the method
  GcFrame gf;
  int64_t len;
  // `isTa`: a typed array of that length, whose property with the name is not read
  ArrLike(JSRuntime* r, JSVal th, const char* what, JSVal arg = JS_UNDEF, bool isTa = false) : rt(r), roots{arrThis(r, th, what), JS_UNDEF, arg, JS_UNDEF, JS_UNDEF} {
    gf = {rt->gcTop, roots, 5};
    rt->gcTop = &gf;
    len = isTa ? taThis(rt, self(), what)->len : isTag(self(), TAG_ARR) ? asPtr<JSArray>(self())->len : (int64_t)toGenericLen(rt, self());
  }
  ArrLike(const ArrLike&) = delete;
  JSVal self() const { return roots[0]; }
  // The element, if there is one. Script that ran since may have changed the array
  bool get(int64_t i, JSVal& v) const { return elemIfAny(rt, self(), i, v); }
  void set(int64_t i, JSVal v) const { rt->setElem(self(), fromNum((double)i), v, nullptr, true); }
  void del(int64_t i) const { rt->delElem(self(), fromNum((double)i), true); }
  void move(int64_t from, int64_t to) const {
    if (JSVal v; get(from, v))
      set(to, v);
    else
      del(to);
  }
  JSVal setLength(int64_t n) const {
    const JSVal v = fromNum((double)n);
    rt->setProp(self(), rt->propLength, v, nullptr, true);
    return v;
  }
  JSVal done(JSVal v) {
    rt->gcTop = gf.prev;
    return v;
  }
};
[[gnu::noinline, gnu::cold]] JSVal arrLikeSort(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natArrAt(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natArrFlat(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natArrFlatMap(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal seqPredLoop(JSRuntime* rt, JSVal th, const JSVal* a, u32 n, bool isTa, int mode);
template <bool IsTa, int Mode>
JSVal natSeqPred(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return seqPredLoop(rt, th, a, n, IsTa, Mode);
}
// The array or array-like object that toSorted, toReversed, toSpliced and with copy, and the copy
struct ArrCopy {
  JSRuntime* rt;
  JSVal roots[2];
  GcFrame gf;
  int64_t len;
  ArrCopy(JSRuntime* r, JSVal th, const char* what) : rt(r), roots{th, JS_UNDEF} {
    if (isNullish(th))
      rt->throwTypeError(std::string("Array.prototype.") + what + " called on null or undefined");
    if (!isObjectLike(th))
      roots[0] = rt->boxPrimitive(th);
    gf = {rt->gcTop, roots, 2};
    rt->gcTop = &gf;
    len = isTag(roots[0], TAG_ARR) ? asPtr<JSArray>(roots[0])->len : (int64_t)std::min<uint64_t>(toGenericLen(rt, roots[0]), 1ULL << 53);
  }
  ArrCopy(const ArrCopy&) = delete;
  void create(int64_t n) {
    if (n > 9007199254740991LL)
      rt->throwTypeError("Invalid array length");
    if (n > (int64_t)UINT32_MAX)
      rt->throwRangeError("Invalid array length");
    roots[1] = fromPtr(TAG_ARR, rt->newArray((u32)n));
  }
  // Script that ran since may have changed the array
  JSVal get(int64_t i) const {
    if (isTag(roots[0], TAG_ARR)) {
      JSArray* arr = asPtr<JSArray>(roots[0]);
      if (i < arr->len && !rt->arrElemsRunScript(arr) && !rt->isArrHole(arr, (u32)i))
        return rt->arrGetAt(arr, (u32)i);
    }
    return rt->getElem(roots[0], fromNum((double)i));
  }
  void put(int64_t i, JSVal v) {
    JSArray* out = asPtr<JSArray>(roots[1]);
    out->data[i] = v;
    JSRuntime::wbArrVal(out, v);
  }
  JSVal done() {
    rt->gcTop = gf.prev;
    return roots[1];
  }
};
inline JSVal natArrToSorted(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (n > 0 && a[0] != JS_UNDEF && !rt->isCallable(a[0]))
    rt->throwTypeError("The comparison function must be either a function or undefined");
  ArrCopy c(rt, th, "toSorted");
  c.create(c.len);
  for (int64_t i = 0; i < c.len; i++)
    c.put(i, c.get(i));
  return natArrSort(rt, c.done(), a, n);
}
inline JSVal natArrToReversed(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  ArrCopy c(rt, th, "toReversed");
  c.create(c.len);
  for (int64_t i = 0; i < c.len; i++)
    c.put(i, c.get(c.len - 1 - i));
  return c.done();
}
[[gnu::noinline, gnu::cold]] JSVal arrSpliceSteps(JSRuntime* rt, JSVal th, int64_t len, int64_t start, int64_t del, const JSVal* items, u32 ins, JSVal out, bool plain);
JSVal natArrSplice(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natArrToSpliced(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline JSVal natArrWith(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  ArrCopy c(rt, th, "with");
  int64_t idx = n > 0 ? idxFromNum(rt->toNumberVal(a[0])) : 0;
  if (idx < 0)
    idx += c.len;
  if (idx < 0 || idx >= c.len)
    rt->throwRangeError("Invalid index in Array.prototype.with");
  c.create(c.len);
  for (int64_t i = 0; i < c.len; i++)
    c.put(i, i == idx ? (n > 1 ? a[1] : JS_UNDEF) : c.get(i));
  return c.done();
}
JSVal natArrCopyWithin(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natArrLastIndexOf(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
template <bool IsTa>
JSVal natSeqToLocaleString(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline JSVal natArrKeys(JSRuntime* rt, JSVal th, const JSVal*, u32) { return rt->makeArrayIter(arrThis(rt, th, "keys"), 1); }
inline JSVal natArrEntries(JSRuntime* rt, JSVal th, const JSVal*, u32) { return rt->makeArrayIter(arrThis(rt, th, "entries"), 2); }

// TypedArray builtins
inline bool taIsBig(u32 kind) { return kind == TA_I64 || kind == TA_U64; }
// ValidateTypedArray: what the methods of typed arrays are called on
inline JSTypedArray* taThis(JSRuntime* rt, JSVal th, const char* what) {
  if (!isTag(th, TAG_TYPED))
    rt->throwTypeError("this is not a typed array.");
  JSTypedArray* t = asPtr<JSTypedArray>(th);
  if (t->flags & TA_OOB)
    rt->throwTypeError(std::string("Cannot perform %TypedArray%.prototype.") + what + " on a detached or out-of-bounds ArrayBuffer");
  return t;
}
// What the constructor of a class made, for at least len elements
inline JSTypedArray* taMade(JSRuntime* rt, JSVal v, double len) {
  if (!isTag(v, TAG_TYPED) || (asPtr<JSTypedArray>(v)->flags & TA_OOB) || asPtr<JSTypedArray>(v)->len < len)
    rt->throwTypeError("The constructor did not return a typed array of the length");
  return asPtr<JSTypedArray>(v);
}
// A method of arrays as that of typed arrays
inline JSVal natArrReduce(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return arrReduce(rt, th, a, n, "reduce", 1, false); }
inline JSVal natArrReduceRight(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return arrReduce(rt, th, a, n, "reduceRight", -1, false); }
inline JSVal natTaReduce(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return arrReduce(rt, th, a, n, "reduce", 1, true); }
inline JSVal natTaReduceRight(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return arrReduce(rt, th, a, n, "reduceRight", -1, true); }
template <JSNativeFn Fn>
JSVal natTaLike(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  taThis(rt, th, "method");
  return Fn(rt, th, a, n);
}
inline double toIndexNum(JSRuntime* rt, JSVal v, const char* msg) {
  const double d = v == JS_UNDEF ? 0.0 : rt->toNumberVal(v), t = std::isnan(d) ? 0.0 : std::trunc(d) + 0.0;
  if (t < 0.0 || t > 9007199254740991.0)
    rt->throwRangeError(msg);
  return t;
}
JSVal taOnBuffer(JSRuntime* rt, u32 kind, JSObject* abObj, double byteOff, bool hasLen, double len);
[[gnu::noinline]] std::vector<JSVal> typedSourceItems(JSRuntime* rt, JSVal src);
[[gnu::noinline, gnu::cold]] JSVal makeTypedFromArgs(JSRuntime* rt, u32 kind, const JSVal* a, u32 n);
template <u32 Kind>
JSVal natTaCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return makeTypedFromArgs(rt, Kind, a, n);
}
[[gnu::noinline, gnu::cold]] JSVal natTaOf(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
[[gnu::noinline, gnu::cold]] JSVal natTaFrom(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natUint8FromBase64(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natUint8ToBase64(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natUint8SetFromBase64(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natUint8FromHex(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natUint8ToHex(JSRuntime* rt, JSVal th, const JSVal*, u32);
JSVal natUint8SetFromHex(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natTaFill(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSClosure* taDefaultCtor(JSRuntime* rt, u32 kind);
// The constructor of new typed arrays made from this one, undefined for the built-in one of the kind
inline JSVal taSpeciesCtor(JSRuntime* rt, JSVal orig, u32 kind) {
  JSClosure* const builtin = taDefaultCtor(rt, kind);
  if (rt->getProtoVal(fromPtr(TAG_FUNC, builtin)) != fromPtr(TAG_FUNC, rt->taCtor))  // has the getter
    rt->customSpecies = true;
  return speciesCtor(rt, orig, builtin);
}
inline JSVal taSpeciesCreate(JSRuntime* rt, JSVal orig, u32 kind, u32 len) {
  const JSVal sp = taSpeciesCtor(rt, orig, kind);
  if (sp == JS_UNDEF)
    return fromPtr(TAG_TYPED, rt->newTypedArray(kind, len));
  JSVal lenV = fromNum((double)len);
  JSVal res = rt->construct(sp, &lenV, 1);
  if (taIsBig(taMade(rt, res, len)->kind) != taIsBig(kind))
    rt->throwTypeError("TypedArray species constructor returned one with elements of the other type");
  return res;
}
// Calls Fn with numbers in place of the objects among the arguments of the bits in Mask (ToNumber). That runs
// scripts, which can detach buffers: so it is done before Fn looks at anything
template <JSVal (*Fn)(JSRuntime*, JSVal, const JSVal*, u32), u32 Mask>
JSVal natWithNumbers(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const auto wanted = [&](u32 i) { return (Mask >> std::min(i, 31u) & 1) && !isNum(a[i]) && a[i] != JS_UNDEF; };
  u32 first = 0;
  while (first < n && !wanted(first))
    first++;
  if (__builtin_expect(first == n, 1))
    return Fn(rt, th, a, n);
  std::vector<JSVal> args(a, a + n);
  GcFrame gf{rt->gcTop, args.data(), args.size()};
  rt->gcTop = &gf;
  for (u32 i = first; i < n; i++)
    if (wanted(i))
      args[i] = fromNum(rt->toNumberVal(a[i]));
  const JSVal out = Fn(rt, th, args.data(), n);
  rt->gcTop = gf.prev;
  return out;
}
JSVal natTaSubarray(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline JSVal taClonePlain(JSRuntime* rt, JSVal th, const char* what) {
  const JSTypedArray* t = taThis(rt, th, what);
  JSTypedArray* out = rt->newTypedArray(t->kind, t->len);
  if (t->len)
    memcpy(out->data, t->data, (size_t)t->len * taElemSize(t->kind));
  return fromPtr(TAG_TYPED, out);
}
JSVal natTaSlice(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natTaSet(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline JSVal natTaAt(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const int64_t len = taThis(rt, th, "at")->len;
  int64_t idx = n > 0 ? idxFromNum(rt->toNumberVal(a[0])) : 0;
  if (idx < 0)
    idx += len;
  return idx >= 0 && idx < len ? rt->getElem(th, fromNum((double)idx)) : JS_UNDEF;
}
inline JSVal natTaIndexOf(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSTypedArray* t = taThis(rt, th, "indexOf");
  const u32 len = t->len;
  if (!len || n < 1)
    return fromNum(-1.0);
  const int64_t s = n > 1 ? clampIdx(idxFromNum(rt->toNumberVal(a[1])), len) : 0;
  for (u32 i = (u32)s; i < std::min(len, t->len); i++)
    if (rt->evalBin(B_SEQ, rt->getElem(th, fromNum((double)i)), a[0]) == JS_TRUE)
      return fromNum((double)i);
  return fromNum(-1.0);
}
inline JSVal natTaIncludes(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const u32 len = taThis(rt, th, "includes")->len;
  if (!len)
    return JS_FALSE;
  const JSVal want = n > 0 ? a[0] : JS_UNDEF;
  const int64_t s = n > 1 ? clampIdx(idxFromNum(rt->toNumberVal(a[1])), len) : 0;
  for (u32 i = (u32)s; i < len; i++)
    if (jsSameValueZero(rt->getElem(th, fromNum((double)i)), want))
      return JS_TRUE;
  return JS_FALSE;
}
JSVal natTaJoin(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natTaReverse(JSRuntime* rt, JSVal th, const JSVal*, u32);
JSVal natTaCopyWithin(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
template <class T>
int cmpIntElem(const void* a, const void* b) {
  T x = *(const T*)a, y = *(const T*)b;
  return (x > y) - (x < y);
}
template <class T>
int cmpFloatElem(const void* a, const void* b) {
  T x = *(const T*)a, y = *(const T*)b;
  bool nx = std::isnan(x), ny = std::isnan(y);
  if (nx || ny)
    return (int)nx - (int)ny;
  if (x == 0 && y == 0)
    return (int)(!std::signbit(x)) - (int)(!std::signbit(y));
  return (x > y) - (x < y);
}
[[gnu::noinline, gnu::cold]] JSVal natTaSort(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline JSVal natTaToSorted(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (n > 0 && a[0] != JS_UNDEF && !rt->isCallable(a[0]))
    rt->throwTypeError("The comparison function must be either a function or undefined");
  return natTaSort(rt, taClonePlain(rt, th, "toSorted"), a, n);
}
inline JSVal natTaToReversed(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return natTaReverse(rt, taClonePlain(rt, th, "toReversed"), nullptr, 0);
}
JSVal natTaWith(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
// The function among the arguments of a method of typed arrays
inline JSVal taCallback(JSRuntime* rt, const JSVal* a, u32 n) {
  const JSVal cb = n ? rt->asFunc(a[0]) : JS_UNDEF;
  if (cb == JS_UNDEF)
    rt->throwTypeError("The callback of a method of a typed array is not a function");
  return cb;
}
JSVal natTaMap(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natTaFilter(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

// String builtins
inline JSVal natStringCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return fromPtr(TAG_STR, rt->newString(n > 0 ? rt->toString(a[0]) : ""));
}
JSVal natStringFromCharCode(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natStringFromCodePoint(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  std::string out;
  out.reserve(n);
  for (u32 i = 0; i < n; i++) {
    double d = rt->toNumberVal(a[i]);
    if (!std::isfinite(d) || std::floor(d) != d || d < 0.0 || d > 0x10ffff)
      rt->throwRangeError("Invalid code point");
    utf8::append(out, (uint32_t)d);
  }
  return fromPtr(TAG_STR, rt->newString(out));
}
JSString* nextStrCodePoint(JSRuntime* rt, JSString* s, u32& idx);
JSVal natFnHasInstance(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natArrayFrom(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natArrayFromAsync(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natEscape(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natUnescape(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
template <int TagIdx>
JSVal natStrHtml(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (isNullish(th))
    rt->throwTypeError("String.prototype HTML method called on null or undefined");
  static constexpr struct {
    const char *tag, *attr;
  } kHtml[] = {
      {"a", "name"}, {"big", nullptr}, {"blink", nullptr}, {"b", nullptr}, {"tt", nullptr}, {"font", "color"}, {"font", "size"}, {"i", nullptr}, {"a", "href"}, {"small", nullptr}, {"strike", nullptr}, {"sub", nullptr}, {"sup", nullptr}};
  std::string s = rt->toString(th);
  std::string out = "<";
  out += kHtml[TagIdx].tag;
  if (kHtml[TagIdx].attr) {
    out += ' ';
    out += kHtml[TagIdx].attr;
    out += "=\"";
    std::string av = rt->toString(n > 0 ? a[0] : JS_UNDEF);
    for (char ch : av)
      if (ch == '"')
        out += "&quot;";
      else
        out.push_back(ch);
    out += '"';
  }
  out += '>';
  out += s;
  out += "</";
  out += kHtml[TagIdx].tag;
  out += '>';
  return fromPtr(TAG_STR, rt->newString(out));
}
double intlCompareTexts(JSRuntime* rt, std::string_view a, std::string_view b, JSVal locales, JSVal options);

inline bool isRegExpArg(JSRuntime* rt, JSVal v);
inline JSVal toStrVal(JSRuntime* rt, JSVal v);
std::vector<std::string> canonicalizeLocaleList(JSRuntime* rt, JSVal locales);
#include "examples/vm/js_string.h"

JSVal natStrSplit(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline bool isRegExpArg(JSRuntime* rt, JSVal v) {
  if (!isObjectLike(v))
    return false;
  JSVal m = rt->getProp(v, rt->propSymMatch);
  if (m != JS_UNDEF)
    return isTruthy(m);
  return asNativeVal<JSRegExp, NK_REGEXP>(v) != nullptr;
}

// Number & Global builtins
inline std::string normJsExp(std::string s) {
  // Normalize C's e+05 / e-03 to JS's e+5 / e-3
  size_t ep = s.find('e');
  if (ep == std::string::npos || ep + 2 >= s.size())
    return s;
  size_t dig = ep + 2;
  while (dig + 1 < s.size() && s[dig] == '0')
    s.erase(dig, 1);
  return s;
}
inline JSVal unwrapPrimBox(JSVal th) {
  if (auto* pb = asNativeVal<JSPrimBox, NK_PRIM_BOX>(th))
    return pb->val;
  return th;
}
inline double thisNumberValue(JSRuntime* rt, JSVal th) {
  JSVal v = unwrapPrimBox(th);
  if (!isNum(v))
    rt->throwTypeError("Number.prototype method requires a Number");
  return asNum(v);
}
double bigIntToDouble(const JSBigInt* b);
JSVal natNumberCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
[[gnu::noinline, gnu::cold]] JSVal natNumToFixed(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
[[gnu::noinline, gnu::cold]] JSVal natNumToExponential(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
[[gnu::noinline, gnu::cold]] JSVal natNumToPrecision(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline JSVal natNumValueOf(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return fromNum(thisNumberValue(rt, th));
}
inline JSVal natStrValueOf(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  JSVal v = unwrapPrimBox(th);
  if (!isTag(v, TAG_STR))
    rt->throwTypeError("String.prototype.valueOf requires a String");
  return v;
}
inline JSVal natBoolValueOf(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  JSVal v = unwrapPrimBox(th);
  if (v != JS_TRUE && v != JS_FALSE)
    rt->throwTypeError("Boolean.prototype.valueOf requires a Boolean");
  return v;
}
inline JSVal natBoolToString(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  JSVal v = unwrapPrimBox(th);
  if (v != JS_TRUE && v != JS_FALSE)
    rt->throwTypeError("Boolean.prototype.toString requires a Boolean");
  return fromPtr(TAG_STR, rt->newString(v == JS_TRUE ? "true" : "false", true));
}
[[gnu::noinline, gnu::cold]] JSVal natNumToString(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline int digitOf(char c) {
  return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'z' ? c - 'a' + 10 : c >= 'A' && c <= 'Z' ? c - 'A' + 10 : 99;
}
double longInteger(const std::string& digits, int radix);
JSVal natParseInt(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natParseFloat(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natIsNaN(JSRuntime*, JSVal, const JSVal* a, u32 n) {
  return (n == 0 || std::isnan(toNumber(a[0]))) ? JS_TRUE : JS_FALSE;
}
inline JSVal natIsFinite(JSRuntime*, JSVal, const JSVal* a, u32 n) {
  return (n > 0 && std::isfinite(toNumber(a[0]))) ? JS_TRUE : JS_FALSE;
}
inline JSVal natNumIsNaN(JSRuntime*, JSVal, const JSVal* a, u32 n) {
  return (n > 0 && isNum(a[0]) && std::isnan(asNum(a[0]))) ? JS_TRUE : JS_FALSE;
}
inline JSVal natNumIsFinite(JSRuntime*, JSVal, const JSVal* a, u32 n) {
  return (n > 0 && isNum(a[0]) && std::isfinite(asNum(a[0]))) ? JS_TRUE : JS_FALSE;
}
inline JSVal natNumIsInt(JSRuntime*, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || !isNum(a[0]))
    return JS_FALSE;
  double d = asNum(a[0]);
  return (std::isfinite(d) && std::trunc(d) == d) ? JS_TRUE : JS_FALSE;
}
inline JSVal natNumIsSafeInt(JSRuntime*, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || !isNum(a[0]))
    return JS_FALSE;
  double d = asNum(a[0]);
  return (std::isfinite(d) && std::trunc(d) == d && std::fabs(d) <= 9007199254740991.0) ? JS_TRUE : JS_FALSE;
}
inline JSVal natBooleanCtor(JSRuntime*, JSVal, const JSVal* a, u32 n) {
  return (n > 0 && isTruthy(a[0])) ? JS_TRUE : JS_FALSE;
}

inline JSVal natObjectDefineProperty(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal js_def_accessor(JSRuntime* rt, JSVal obj, uintptr_t pid, JSVal fn, uintptr_t isSet);
inline constexpr u32 DEF_NAMES = 8, DEF_NAMES_OBJ = 16, LIT_PROTO = 32;  // LIT_PROTO: `__proto__: value` of a literal
JSVal js_def_accessor_dyn(JSRuntime* rt, JSVal obj, JSVal key, JSVal fn, uintptr_t isSet);
bool jsonStringifyVal(JSRuntime* rt, JSVal v, std::string& out, size_t baseDepth = 0, JSVal keyVal = JS_UNDEF, int64_t keyIdx = -1);

// ECMA-262 WhiteSpace and LineTerminator beyond ASCII
constexpr bool isWideSpace(uint32_t c) {
  return c == 0xa0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200a) || c == 0x2028 || c == 0x2029 || c == 0x202f || c == 0x205f || c == 0x3000 || c == 0xfeff;
}

// Object, Error, Function, console, Date, performance builtins
inline JSVal natObjectCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n > 0 && isObjectLike(a[0]))
    return a[0];
  if (n > 0 && !isNullish(a[0]))
    return rt->boxPrimitive(a[0]);
  return fromPtr(TAG_OBJ, rt->newObject(0, rt->objProto));
}
[[gnu::noinline, gnu::cold]] JSVal objectOwnStringKeys(JSRuntime* rt, const JSVal* a, u32 n, bool onlyEnum);
inline JSVal natObjectKeys(JSRuntime* rt, JSVal, const JSVal* a, u32 n) { return objectOwnStringKeys(rt, a, n, true); }
inline JSVal natObjectGetOwnPropNames(JSRuntime* rt, JSVal, const JSVal* a, u32 n) { return objectOwnStringKeys(rt, a, n, false); }
JSVal natObjectCreate(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
bool copyPlainProps(JSRuntime* rt, JSVal& dst, JSObject* s, const std::vector<u32>* excl, bool set);
[[gnu::noinline]] void copyOwnEnumProps(JSRuntime* rt, JSVal dst, JSVal src,
                                               const std::vector<u32>* excl, bool useSetStrict);
JSVal natObjectAssign(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
bool hasOwnVal(JSRuntime* rt, JSVal obj, JSVal key);
// ToPropertyKey (ECMA-262 7.1.19), where a number stays one
inline JSVal toPropKey(JSRuntime* rt, JSVal v) { return isSym(v) || isNum(v) || isTag(v, TAG_STR) ? v : rt->propKeyToVal(rt->propKeyId(v)); }
inline JSVal natObjHasOwn(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSVal key = toPropKey(rt, n > 0 ? a[0] : JS_UNDEF);
  if (isNullish(th))
    rt->throwTypeError("Cannot convert undefined or null to object");
  return hasOwnVal(rt, th, key) ? JS_TRUE : JS_FALSE;
}
inline JSVal natObjectHasOwn(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 1 || isNullish(a[0]))
    rt->throwTypeError("Cannot convert undefined or null to object");
  return hasOwnVal(rt, a[0], toPropKey(rt, n > 1 ? a[1] : JS_UNDEF)) ? JS_TRUE : JS_FALSE;
}
JSVal natObjectDefineProperties(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
void defineFromProps(JSRuntime* rt, JSVal obj, JSVal props);
JSVal natObjectGetOwnPropDesc(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natObjPropIsEnum(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natObjIsPrototypeOf(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline bool defineArrAccessor(JSRuntime* rt, JSVal arr, JSVal key, JSVal fn, bool isSet);
JSVal natObjDefGetterSetter(JSRuntime* rt, JSVal th, const JSVal* a, u32 n, bool isSet);
inline JSVal natObjDefineGetter(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return natObjDefGetterSetter(rt, th, a, n, false); }
inline JSVal natObjDefineSetter(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return natObjDefGetterSetter(rt, th, a, n, true); }
JSVal natObjLookupGetterSetter(JSRuntime* rt, JSVal th, const JSVal* a, u32 n, bool isSet);
inline JSVal natObjLookupGetter(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return natObjLookupGetterSetter(rt, th, a, n, false); }
inline JSVal natObjLookupSetter(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return natObjLookupGetterSetter(rt, th, a, n, true); }
inline JSVal natObjValueOf(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (isNullish(th))
    rt->throwTypeError("Cannot convert undefined or null to object");
  return isObjectLike(th) ? th : rt->boxPrimitive(th);
}
inline JSVal natObjToLocaleString(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (isNullish(th))
    rt->throwTypeError("Cannot convert undefined or null to object");
  return rt->call(rt->getProp(th, rt->internProp("toString")), th, nullptr, 0);
}
inline JSVal natObjGetProtoAcc(JSRuntime* rt, JSVal th, const JSVal*, u32);
inline JSVal natObjSetProtoAcc(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline bool isErrorProtoChain(JSRuntime* rt, JSObject* o);
[[gnu::noinline, gnu::cold]] JSVal natObjToString(JSRuntime* rt, JSVal th, const JSVal*, u32);
inline bool isErrorProtoChain(JSRuntime* rt, JSObject* o) {
  JSVal cur = o ? fromPtr(TAG_OBJ, o) : JS_NULL;
  JSVal errP = fromPtr(TAG_OBJ, rt->errorProto);
  for (u32 proxies = 0; isObjectLike(cur);) {
    cur = rt->nextProto(cur, proxies);
    if (cur == errP)
      return true;
  }
  return false;
}
JSVal makeNamedError(JSRuntime* rt, JSVal th, const char* nm, const JSVal* a, u32 n, u32 msgIdx = 0);
JSVal natErrorToString(JSRuntime* rt, JSVal th, const JSVal*, u32);
inline JSVal natErrorCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return makeNamedError(rt, th, "Error", a, n); }
inline JSVal natErrorIsError(JSRuntime*, JSVal, const JSVal* a, u32 n) {
  return (n > 0 && isTag(a[0], TAG_OBJ) && (asPtr<JSObject>(a[0])->flags & OBJ_ERROR) != 0) ? JS_TRUE : JS_FALSE;
}
inline JSVal natTypeErrorCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return makeNamedError(rt, th, "TypeError", a, n); }
inline JSVal natRangeErrorCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return makeNamedError(rt, th, "RangeError", a, n); }
inline JSVal natRefErrorCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return makeNamedError(rt, th, "ReferenceError", a, n); }
inline JSVal natSyntaxErrorCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return makeNamedError(rt, th, "SyntaxError", a, n); }
inline JSVal natURIErrorCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return makeNamedError(rt, th, "URIError", a, n); }
JSVal natAggregateErrorCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natSuppressedErrorCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
[[gnu::noinline, gnu::cold]] int domExceptionLegacyCode(std::string_view name);
[[gnu::noinline, gnu::cold]] JSVal natDomExceptionCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline JSVal makeDomError(JSRuntime* rt, std::string_view name, std::string_view msg) {
  JSVal args[2] = {JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, args, 2};
  rt->gcTop = &gf;
  args[0] = fromPtr(TAG_STR, rt->newString(msg));
  args[1] = fromPtr(TAG_STR, rt->newString(name));
  JSVal err = natDomExceptionCtor(rt, JS_UNDEF, args, 2);
  rt->gcTop = gf.prev;
  return err;
}
inline JSVal natFnCall(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSVal thisArg = n > 0 ? a[0] : JS_UNDEF;
  return rt->call(th, thisArg, n > 1 ? a + 1 : nullptr, n > 1 ? n - 1 : 0);
}
void argsFromArrayLike(JSRuntime* rt, JSVal list, std::vector<JSVal>& out);
JSVal js_call_val(JSRuntime* rt, JSVal callee, JSVal thisVal, uintptr_t argc, JSVal* args, CallIC* ic);
// One after the other: these were stored that way just before, and a wider load would wait for all of the stores
inline void copyFewVals(const JSVal* from, u32 n, JSVal* to) {
  for (u32 i = 0; i < n; i++) {
    JSVal v = from[i];
    asm volatile("" : "+r"(v));
    to[i] = v;
  }
}
JSVal callWithCopy(JSRuntime* rt, JSVal callee, JSVal thisVal, const JSVal* head, u32 nHead, const JSVal* tail = nullptr, u32 nTail = 0);
JSVal natFnApply(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline JSVal natCallWrapped(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return rt->call(rt->curNativeCl->upvals[0]->val, th, a, n); }
inline JSVal natBoundFn(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  const JSClosure* cl = rt->curNativeCl;
  const JSArray* pre = asPtr<JSArray>(cl->upvals[2]->val);
  return callWithCopy(rt, cl->upvals[0]->val, cl->upvals[1]->val, pre->data, pre->len, a, n);
}
[[gnu::noinline, gnu::cold]] JSVal natFnBind(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal fnText(JSRuntime* rt, const JSClosure* cl);
inline JSVal natFnToStringProxyAware(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (isTag(th, TAG_FUNC))
    return fnText(rt, asPtr<JSClosure>(th));
  if (rt->isFnProto(th) || JSRuntime::isCallableTarget(th))
    return fromPtr(TAG_STR, rt->newString("function () { [native code] }"));
  rt->throwTypeError("Function.prototype.toString requires that 'this' be a Function");
}
inline JSVal natSymToString(JSRuntime* rt, JSVal th, const JSVal*, u32);
// Text for the console, which never throws: a value that cannot be shown has its kind instead
template <class F>
std::string consoleGuard(JSRuntime* rt, JSVal v, F&& text) {
  std::string out;
  JSVal roots[2] = {v, rt->thrownVal};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  const size_t visited = rt->jsonVisited.size();
  const bool described = std::exchange(rt->describing, true);
  ErrFrame ef;
  rt->pushErrFrame(ef);
  if (setjmp(ef.env) == 0) {
    text(out);
    rt->errTop = ef.prev;
  } else {
    rt->errTop = ef.prev;
    out = isTag(v, TAG_ARR) ? "[object Array]" : isTag(v, TAG_FUNC) ? "[object Function]"
                                                                    : "[object Object]";
  }
  rt->describing = described;
  rt->jsonVisited.resize(visited);
  rt->thrownVal = roots[1];
  rt->gcTop = gf.prev;
  return out;
}
inline std::string consoleStr(JSRuntime* rt, JSVal v) {
  if (isSym(v))
    return rt->toString(natSymToString(rt, v, nullptr, 0));
  if (!isObjectLike(v))
    return rt->toString(v);
  return consoleGuard(rt, v, [&](std::string& out) { out = rt->toString(v); });
}
inline std::string consoleJson(JSRuntime* rt, JSVal v) {
  if (!isObjectLike(v) && !isTag(v, TAG_STR))
    return consoleStr(rt, v) + (isBigInt(v) ? "n" : "");
  return consoleGuard(rt, v, [&](std::string& out) {
    if (!jsonStringifyVal(rt, v, out, rt->jsonVisited.size()))
      out = rt->toString(v);
  });
}
std::string formatConsoleVal(JSRuntime* rt, JSVal v, bool includeErrStack);
std::string formatConsoleArgs(JSRuntime* rt, const JSVal* a, u32 n, bool includeErrStack = false);
inline JSVal consoleEmit(JSRuntime* rt, FILE* fp, const JSVal* a, u32 n) {
  std::string s = formatConsoleArgs(rt, a, n, fp == stderr);
  fwrite(s.data(), 1, s.size(), fp);
  fputc('\n', fp);
  return JS_UNDEF;
}
inline JSVal natConsoleLog(JSRuntime* rt, JSVal, const JSVal* a, u32 n) { return consoleEmit(rt, stdout, a, n); }
inline JSVal natConsoleErr(JSRuntime* rt, JSVal, const JSVal* a, u32 n) { return consoleEmit(rt, stderr, a, n); }
inline JSVal natConsoleAssert(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n > 0 && isTruthy(a[0]))
    return JS_UNDEF;
  std::string msg = "Assertion failed";
  if (n > 1) {
    msg += ": ";
    msg += formatConsoleArgs(rt, a + 1, n - 1, true);
  }
  fwrite(msg.data(), 1, msg.size(), stderr);
  fputc('\n', stderr);
  return JS_UNDEF;
}
inline JSVal natConsoleTime(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  std::string lbl = (n > 0 && a[0] != JS_UNDEF) ? rt->toString(a[0]) : "default";
  rt->consoleTimers[lbl] = vmNowMs();
  return JS_UNDEF;
}
inline JSVal natConsoleTimeEnd(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  std::string lbl = (n > 0 && a[0] != JS_UNDEF) ? rt->toString(a[0]) : "default";
  auto it = rt->consoleTimers.find(lbl);
  if (it != rt->consoleTimers.end()) {
    double dt = vmNowMs() - it->second;
    rt->consoleTimers.erase(it);
    fprintf(stdout, "%s: %.3fms\n", lbl.c_str(), dt);
  }
  return JS_UNDEF;
}
JSVal natConsoleTimeLog(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natConsoleCount(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  std::string lbl = (n > 0 && a[0] != JS_UNDEF) ? rt->toString(a[0]) : "default";
  u64 c = ++rt->consoleCounts[lbl];
  fprintf(stdout, "%s: %llu\n", lbl.c_str(), (unsigned long long)c);
  return JS_UNDEF;
}
inline JSVal natConsoleCountReset(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  std::string lbl = (n > 0 && a[0] != JS_UNDEF) ? rt->toString(a[0]) : "default";
  rt->consoleCounts.erase(lbl);
  return JS_UNDEF;
}
inline JSVal natConsoleDir(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0) {
    fputs("undefined\n", stdout);
    return JS_UNDEF;
  }
  const std::string js = consoleJson(rt, a[0]);
  fwrite(js.data(), 1, js.size(), stdout);
  fputc('\n', stdout);
  return JS_UNDEF;
}
// --- Complete Date Builtin (Hinnant Civil Calendar + Local/UTC + ISO-8601) ---
inline constexpr double kMaxDateMs = 8.64e15;
inline double dateTimeClip(double t) {
  if (!std::isfinite(t) || std::fabs(t) > kMaxDateMs)
    return std::nan("");
  double tr = std::trunc(t);
  return tr == 0.0 ? 0.0 : tr;
}
// Normalize arbitrary month into [1..12] and delegate to shared Hinnant civil calendar.
inline int64_t daysFromCivil(int64_t y, int64_t m, int64_t d) {
  int64_t m0 = m - 1;
  int64_t yAdj = m0 >= 0 ? m0 / 12 : (m0 - 11) / 12;
  return vmDaysFromCivil(y + yAdj, (int32_t)(m0 - yAdj * 12 + 1), (int32_t)d);
}
struct DateParts {
  int64_t year = 1970;
  int month = 0, day = 1, wday = 4, hour = 0, min = 0, sec = 0, ms = 0;
};
DateParts utcPartsFromMs(double t);
const VmTimeZone* systemZone();
VmTimeZone::Offset localZoneOffset(double t);
inline double localOffsetMs(double t) {
  const VmTimeZone* const zone = systemZone();
  return 1000.0 * (zone ? zone->at((int64_t)std::floor(t / 1000.0)).seconds : localZoneOffset(t).seconds);
}
inline DateParts localPartsFromMs(double t) { return utcPartsFromMs(t + localOffsetMs(t)); }
// ECMA-262 21.4.1.26: a time that the clocks show twice is the first one, one that they skip goes by the offset before
inline double utcFromLocalMs(double local) {
  if (!(std::fabs(local) <= kMaxDateMs + 864e5))
    return std::nan("");
  const double before = localOffsetMs(local - 864e5), after = localOffsetMs(local + 864e5);
  return before != after && localOffsetMs(local - before) != before && localOffsetMs(local - after) == after ? local - after : local - before;
}
inline double fullYear(double y) {
  const double yi = std::trunc(y);
  return yi >= 0.0 && yi <= 99.0 ? 1900.0 + yi : yi;
}
// MakeDate() of MakeDay() and MakeTime(), with the limits of V8 for year and month; not clipped
inline double makeDateMs(double y, double m, double d, double h, double mn, double s, double ms) {
  if (!(std::fabs(y) <= 1e6) || !(std::fabs(m) <= 1e7))
    return std::nan("");
  const double days = (double)daysFromCivil((int64_t)y, (int64_t)m + 1, 1) + (std::trunc(d) - 1.0);
  const double t = days * 864e5 + (std::trunc(h) * 36e5 + std::trunc(mn) * 6e4 + std::trunc(s) * 1e3 + std::trunc(ms));
  return std::isfinite(t) ? t : std::nan("");
}
inline double makeUtcMs(double y, double m, double d, double h, double mn, double s, double ms) {
  return dateTimeClip(makeDateMs(y, m, d, h, mn, s, ms));
}
inline double makeLocalMs(double y, double m, double d, double h, double mn, double s, double ms) {
  return dateTimeClip(utcFromLocalMs(makeDateMs(y, m, d, h, mn, s, ms)));
}
// Dates as V8 reads them: the format of ECMA-262, and after its first deviation the forms of the old browsers, which
// take day, month, year, time, zone and AM/PM in nearly any order ("Thu, 31 Dec 2026 18:50:20 GMT", "12/31/2026 10:00 PM")
struct DateReader {
  enum Kind : u8 { End,
                   Num,
                   Sym,
                   Space,
                   Month,
                   AmPm,
                   Zone,
                   TimeSep,
                   Word,
                   Other };
  struct Tok {
    Kind kind = End;
    int val = 0, len = 0;
    bool is(char c) const { return kind == Sym && val == c; }
    bool fixed(int l, int lo, int hi) const { return kind == Num && len == l && val >= lo && val <= hi; }
    bool sign() const { return is('+') || is('-'); }
    bool isZ() const { return kind == Zone && len == 1; }
  };
  static constexpr int NONE = std::numeric_limits<int>::min();
  std::string s;
  size_t pos = 0;
  Tok cur;
  std::vector<int> day, time;
  int month = NONE, halfDay = NONE, zoneSign = NONE, zoneH = NONE, zoneM = NONE;
  bool iso = false;

  explicit DateReader(std::string_view sv) {
    // Characters outside of ASCII are white space or parts of words
    for (size_t i = 0; i < sv.size();) {
      const uint32_t c = vmTakeChar(sv, i);
      s.push_back(c < 0x80 ? (char)c : isWideSpace(c) ? ' ' : '\x7f');
    }
    cur = scan();
  }
  static bool isSpace(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
  Tok scan();
  Tok next() { return std::exchange(cur, scan()); }
  bool skip(char c) {
    if (!cur.is(c))
      return false;
    next();
    return true;
  }
  static int millis(const Tok& t) {
    int v = t.val, l = std::min(t.len, 9);
    for (; l < 3; l++)
      v *= 10;
    for (; l > 3; l--)
      v /= 10;
    return v;
  }
  bool readIso(Tok& t);
  void setZone(int h) {
    zoneSign = h < 0 ? -1 : 1;
    zoneH = std::abs(h);
    zoneM = 0;
  }
  void endTime(int n) {
    time.push_back(n);
    time.resize(4, 0);
  }
  bool timeExpects(int n) const { return time.size() == 3 ? n < 1000 : (time.size() == 1 || time.size() == 2) && n < 60; }
  bool readRest(Tok t);
  double value();
  double read() {
    Tok t;
    return readIso(t) && readRest(t) ? value() : std::nan("");
  }
};
inline double parseDateString(std::string_view sv) { return DateReader(sv).read(); }
std::string formatIsoDate(double t);
inline std::string formatUtcDate(double t) {
  if (std::isnan(t))
    return "Invalid Date";
  static const char* kDays[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
  static const char* kMons[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  DateParts p = utcPartsFromMs(t);
  char buf[64];
  snprintf(buf, sizeof buf, "%s, %02d %s %s%04lld %02d:%02d:%02d GMT",
           kDays[p.wday], p.day, kMons[p.month], p.year < 0 ? "-" : "", std::llabs((long long)p.year), p.hour, p.min, p.sec);
  return buf;
}
// What the clocks of any zone show; `own` is null for that of a system which has no rules with a name
inline intl::ZoneClock intlZoneClock(const VmTimeZone* own, std::string_view ownName) {
  return [own, ownName](std::string_view name, int64_t utc, intl::ZoneTime& out) {
    std::shared_ptr<const VmTimeZone> other;
    if (name != ownName && !(other = VmTimeZone::find(name)))
      return false;
    const VmTimeZone* const zone = other ? other.get() : own;
    const VmTimeZone::Offset& o = zone ? zone->at(utc) : localZoneOffset((double)utc * 1000.0);
    out = {o.seconds, o.dst};
    return true;
  };
}
// Browsers write the name of the zone in English here
inline std::string localZoneName(double t) {
  static const std::string zone = VmTimeZone::systemName(localZoneOffset(t).seconds);
  static const intl::ZoneNames names = [] {
    std::string_view name = "en-US";
    return intl::ZoneNames("en-US", intl::best_available(name), 0, zone);
  }();
  return names.text((int64_t)std::floor(t / 1000.0), 'z', 4, intlZoneClock(nullptr, zone));
}
std::string formatLocalDate(double t, int parts);
inline double nowUtcMs() {
  return (double)std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}
inline JSVal natDateNow(JSRuntime*, JSVal, const JSVal*, u32) { return fromNum(nowUtcMs()); }
inline JSVal natDateParse(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return fromNum(n > 0 ? parseDateString(rt->toText(a[0])) : std::nan(""));
}
inline JSVal natDateUTC(JSRuntime*, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    return fromNum(std::nan(""));
  double y = toNumber(a[0]);
  double m = n > 1 ? toNumber(a[1]) : 0.0;
  double d = n > 2 ? toNumber(a[2]) : 1.0;
  double h = n > 3 ? toNumber(a[3]) : 0.0;
  double mn = n > 4 ? toNumber(a[4]) : 0.0;
  double s = n > 5 ? toNumber(a[5]) : 0.0;
  double ms = n > 6 ? toNumber(a[6]) : 0.0;
  return fromNum(makeUtcMs(fullYear(y), m, d, h, mn, s, ms));
}
JSVal natDateCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline JSDate* requireDate(JSRuntime* rt, JSVal th) {
  auto* d = asNativeVal<JSDate, NK_DATE>(th);
  if (!d)
    rt->throwTypeError("Date method called on incompatible receiver");
  return d;
}
inline JSVal natDateGetTime(JSRuntime* rt, JSVal th, const JSVal*, u32) { return fromNum(requireDate(rt, th)->ms); }
inline JSVal natDateToPrimitive(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (!isObjectLike(th))
    rt->throwTypeError("Date.prototype[Symbol.toPrimitive] called on non-object");
  const std::string hint = n > 0 && isTag(a[0], TAG_STR) ? rt->toString(a[0]) : std::string();
  if (hint != "default" && hint != "string" && hint != "number")
    rt->throwTypeError("Invalid hint: " + rt->toString(n > 0 ? a[0] : JS_UNDEF));
  return rt->ordinaryToPrimitive(th, hint != "number");
}
inline JSVal natDateSetTime(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* d = requireDate(rt, th);
  d->ms = n > 0 ? dateTimeClip(rt->toNumberVal(a[0])) : std::nan("");
  return fromNum(d->ms);
}
JSVal dateGetHelper(JSRuntime* rt, JSVal th, bool isUtc, int field);
template <bool IsUtc, int Field>
JSVal natDateGetField(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return dateGetHelper(rt, th, IsUtc, Field);
}
inline JSVal natDateGetTzOffset(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  double t = requireDate(rt, th)->ms;
  if (std::isnan(t))
    return fromNum(std::nan(""));
  return fromNum(-std::trunc(localOffsetMs(t) / 60000.0) + 0.0);
}
inline JSVal natDateToISOString(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  double t = requireDate(rt, th)->ms;
  if (!std::isfinite(t))
    rt->throwRangeError("Invalid time value");
  return fromPtr(TAG_STR, rt->newString(formatIsoDate(t)));
}
inline JSVal natDateToJSON(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (!isObjectLike(th))
    th = rt->boxPrimitive(th);
  const JSVal tv = rt->toPrimitive(th, "number");
  return isNum(tv) && !std::isfinite(asNum(tv)) ? JS_NULL : rt->call(rt->getProp(th, rt->internProp("toISOString")), th, nullptr, 0);
}
inline JSVal natDateGetYear(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  double t = requireDate(rt, th)->ms;
  if (std::isnan(t))
    return fromNum(std::nan(""));
  return fromNum((double)(localPartsFromMs(t).year - 1900));
}
inline JSVal natDateSetYear(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* d = requireDate(rt, th);
  double t = d->ms;
  double y = n > 0 ? rt->toNumberVal(a[0]) : std::nan("");
  if (!std::isfinite(y)) {
    d->ms = std::nan("");
    return fromNum(d->ms);
  }
  DateParts p = std::isnan(t) ? utcPartsFromMs(0.0) : localPartsFromMs(t); // +0 is a local time
  d->ms = makeLocalMs(fullYear(y), (double)p.month, (double)p.day, (double)p.hour, (double)p.min, (double)p.sec, (double)p.ms);
  return fromNum(d->ms);
}
inline JSVal natDateToUTCString(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return fromPtr(TAG_STR, rt->newString(formatUtcDate(requireDate(rt, th)->ms)));
}
JSVal dateSetHelper(JSRuntime* rt, JSVal th, const JSVal* a, u32 n, bool isUtc, int startField);
template <bool IsUtc, int Field>
JSVal natDateSetField(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return dateSetHelper(rt, th, a, n, IsUtc, Field);
}
template <int Parts>
JSVal natDateToString(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return fromPtr(TAG_STR, rt->newString(formatLocalDate(requireDate(rt, th)->ms, Parts)));
}

// --- Core Intl Builtins (Locale, getCanonicalLocales, supportedValuesOf, NumberFormat, DateTimeFormat, Collator, PluralRules) ---
[[gnu::noinline, gnu::cold]] bool intlIsAscAlpha(char c);
[[gnu::noinline, gnu::cold]] bool intlIsAscDigit(char c);
[[gnu::noinline, gnu::cold]] bool intlIsAscAlnum(char c);
[[gnu::noinline, gnu::cold]] bool intlAllAlpha(std::string_view s);
[[gnu::noinline, gnu::cold]] bool intlAllDigit(std::string_view s);
[[gnu::noinline, gnu::cold]] std::string intlToLower(std::string_view s);
[[gnu::noinline, gnu::cold]] std::string intlToUpper(std::string_view s);
[[gnu::noinline, gnu::cold]] std::string intlToTitle(std::string_view s);
[[gnu::noinline, gnu::cold]] bool intlIsLangSubtag(std::string_view s);
[[gnu::noinline, gnu::cold]] bool intlIsScriptSubtag(std::string_view s);
[[gnu::noinline, gnu::cold]] bool intlIsRegionSubtag(std::string_view s);
[[gnu::noinline, gnu::cold]] bool intlIsVariantSubtag(std::string_view s);
[[gnu::noinline, gnu::cold]] bool intlIsUKeySubtag(std::string_view s);
[[gnu::noinline, gnu::cold]] bool intlIsUValStr(std::string_view s);
bool parseBcp47Locale(std::string_view input, JSIntlLocale& out);
[[gnu::cold]] bool intlTransformFields(const std::vector<std::string>& parts, size_t& k, size_t end, std::vector<std::string>& to);
[[gnu::noinline, gnu::cold]] bool parseBcp47Locale(std::string_view input, JSIntlLocale& out);
[[gnu::noinline, gnu::cold]] std::string canonicalizeBcp47Tag(JSRuntime* rt, std::string_view raw);
[[gnu::noinline, gnu::cold]] std::vector<std::string> canonicalizeLocaleList(JSRuntime* rt, JSVal locales);
[[gnu::noinline, gnu::cold]] JSVal natIntlGetCanonicalLocales(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
[[gnu::noinline, gnu::cold]] JSVal natIntlSupportedValuesOf(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
[[gnu::noinline, gnu::cold]] JSVal makeIntlLocaleObj(JSRuntime* rt, JSIntlLocale loc);
inline constexpr const char* kIntlWeekdays[] = {"sun", "mon", "tue", "wed", "thu", "fri", "sat"};
[[gnu::noinline, gnu::cold]] JSVal natIntlLocaleCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSIntlLocale* requireIntlLocale(JSRuntime* rt, JSVal th, const char* what) {
  auto* loc = asNativeVal<JSIntlLocale, NK_INTL_LOCALE>(th);
  if (!loc)
    rt->throwTypeError(std::string("Incompatible receiver for Intl.Locale.prototype.") + what);
  return loc;
}
inline JSVal natIntlLocaleToString(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return fromPtr(TAG_STR, rt->newString(requireIntlLocale(rt, th, "toString")->tag));
}
inline JSVal natIntlLocaleBaseName(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return fromPtr(TAG_STR, rt->newString(requireIntlLocale(rt, th, "baseName")->baseName));
}
inline JSVal natIntlLocaleLanguage(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return fromPtr(TAG_STR, rt->newString(requireIntlLocale(rt, th, "language")->language));
}
inline JSVal natIntlLocaleScript(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const auto& s = requireIntlLocale(rt, th, "script")->script;
  return s.empty() ? JS_UNDEF : fromPtr(TAG_STR, rt->newString(s));
}
inline JSVal natIntlLocaleRegion(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const auto& s = requireIntlLocale(rt, th, "region")->region;
  return s.empty() ? JS_UNDEF : fromPtr(TAG_STR, rt->newString(s));
}
inline JSVal intlLocaleKey(JSRuntime* rt, JSVal th, const char* what, std::string_view key) {
  const auto* v = requireIntlLocale(rt, th, what)->findUKey(key);
  return v ? fromPtr(TAG_STR, rt->newString(*v)) : JS_UNDEF;
}
inline JSVal natIntlLocaleFirstDay(JSRuntime* rt, JSVal th, const JSVal*, u32) { return intlLocaleKey(rt, th, "firstDayOfWeek", "fw"); }
inline JSVal natIntlLocaleVariants(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  std::string out;
  for (const std::string& one : requireIntlLocale(rt, th, "variants")->variants)
    out += (out.empty() ? "" : "-") + one;
  return out.empty() ? JS_UNDEF : fromPtr(TAG_STR, rt->newString(out));
}
inline JSVal natIntlLocaleCalendar(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return intlLocaleKey(rt, th, "calendar", "ca");
}
inline JSVal natIntlLocaleCollation(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return intlLocaleKey(rt, th, "collation", "co");
}
inline JSVal natIntlLocaleHourCycle(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return intlLocaleKey(rt, th, "hourCycle", "hc");
}
inline JSVal natIntlLocaleCaseFirst(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return intlLocaleKey(rt, th, "caseFirst", "kf");
}
inline JSVal natIntlLocaleNumeric(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const auto* v = requireIntlLocale(rt, th, "numeric")->findUKey("kn");
  return (v && (v->empty() || *v == "true")) ? JS_TRUE : JS_FALSE;
}
inline JSVal natIntlLocaleNumberingSystem(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return intlLocaleKey(rt, th, "numberingSystem", "nu");
}
[[gnu::noinline, gnu::cold]] JSVal natIntlLocaleMaximize(JSRuntime* rt, JSVal th, const JSVal*, u32);
[[gnu::noinline, gnu::cold]] JSVal natIntlLocaleMinimize(JSRuntime* rt, JSVal th, const JSVal*, u32);
void createDataProp(JSRuntime& rt, JSObject* o, u32 pid, JSVal v);
inline void intlSetText(JSRuntime* rt, JSObject* o, const char* name, std::string_view text) {
  JSVal root = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &root, 1};
  rt->gcTop = &gf;
  createDataProp(*rt, o, rt->internProp(name), fromPtr(TAG_STR, rt->newString(text)));
  rt->gcTop = gf.prev;
}

// ECMA-402 1.1, 11.1.1 and 15.1.1: an object of the old kind, that has a prototype of Intl and the real object behind a symbol
inline bool intlInherits(JSRuntime* rt, JSVal v, JSObject* proto) {
  u32 proxies = 0;
  while (isObjectLike(v) && (v = rt->nextProto(v, proxies)) != fromPtr(TAG_OBJ, proto)) {
  }
  return isObjectLike(v);
}
inline u32 intlFallbackKey(JSRuntime* rt) {
  if (!rt->intlFallback)
    rt->intlFallback = rt->symbols[rt->newSymbol("IntlLegacyConstructedSymbol", true)].propId;
  return rt->intlFallback;
}
JSVal intlChain(JSRuntime* rt, JSVal th, JSObject* proto, JSVal made);
template <class T, NativeKind Kind>
JSVal intlUnwrap(JSRuntime* rt, JSVal th, JSObject* proto) {
  return !asNativeVal<T, Kind>(th) && intlInherits(rt, th, proto) ? rt->getProp(th, intlFallbackKey(rt)) : th;
}
// What the getters format and compare give: one function for each object, which is its first upvalue
inline JSVal intlBound(JSRuntime* rt, JSVal object, JSVal& bound, JSNativeFn native, int8_t length) {
  if (bound == JS_UNDEF) {
    JSClosure* const fn = rt->newClosure(nullptr, native, 1);
    fn->upvals[0] = rt->newUpval(object);
    fn->nativeLen = length;
    bound = fromPtr(TAG_FUNC, fn);
    JSRuntime::wbObj(asPtr<JSObject>(object));
  }
  return bound;
}
inline JSVal intlTextArray(JSRuntime* rt, const std::vector<std::string>& list) {
  JSVal out = fromPtr(TAG_ARR, rt->newArray(0));
  GcFrame gf{rt->gcTop, &out, 1};
  rt->gcTop = &gf;
  for (const std::string& text : list)
    rt->arrAppend(asPtr<JSArray>(out), fromPtr(TAG_STR, rt->newString(text)));
  rt->gcTop = gf.prev;
  return out;
}
#include "examples/vm/js_intl_number.h"

#include "examples/vm/js_temporal.h"
#include "examples/vm/js_intl_date.h"
#include "examples/vm/js_intl_phrase.h"
#include "examples/vm/js_intl_segmenter.h"
#include "examples/vm/js_intl_locale.h"
#include "examples/vm/js_intl_collator.h"

inline JSVal natPerfNow(JSRuntime* rt, JSVal, const JSVal*, u32) {
  return fromNum(vmNowMs() - rt->startTimeMs);
}

// --- RegExp ---

void destroyNativeObj(JSObject& o);

// The flags of a regular expression; gives what is wrong with them
struct ReFlagSet {
  bool g = false, ic = false, ml = false, da = false, st = false, hi = false, u = false, v = false;
  static constexpr const char* kAll = "gimsyduv";
  std::string read(const std::string& flags) {
    for (char c : flags) {
      const char* const at = strchr(kAll, c);
      bool* const to = at && c ? std::array<bool*, 8>{&g, &ic, &ml, &da, &st, &hi, &u, &v}[(size_t)(at - kAll)] : nullptr;
      if (!to || std::exchange(*to, true))
        return "Invalid RegExp flags: " + flags;
    }
    return u && v ? "RegExp flags 'u' and 'v' cannot both be set" : "";
  }
};
inline std::string regexError(const std::string& pat, const std::string& flags) {
  ReFlagSet f;
  std::string e = f.read(flags);
  if (!e.empty() || pat.find_first_of("\\()[]{}*+?") == std::string::npos)
    return e;
  ReParser p(true);
  p.parse(pat, {f.ic, f.ml, f.da}, f.u, f.v);
  return std::move(p.error);
}

JSVal makeRegExpObj(JSRuntime* rt, const std::string& pat, const std::string& flags);

inline ReEngine& ensureReCompiled(JSRegExp& re) {
  if (re.rawCompiled)
    return *re.rawCompiled;
  std::shared_ptr<ReEngine>& eng = re.ownText().compiled;
  if (!eng) {
    eng = std::make_shared<ReEngine>();
    eng->compile(re.patStr(), {re.icase, re.multiline, re.dotAll}, re.unicode, re.unicodeSets);
  }
  return *eng;
}

// Units of a string, and a part of it between two units
inline size_t strUnits(JSRuntime* rt, JSVal v) { return rt->strU16Len(asPtr<JSString>(v)); }
inline std::string strPart(JSRuntime* rt, JSVal v, size_t from, size_t to) {
  return rt->strU16Slice(asPtr<JSString>(v), (int64_t)from, (int64_t)to);
}

const ReHost reHostOf(JSRuntime* rt);
[[gnu::noinline, gnu::cold]] void buildRegExp(JSRuntime* rt, ReEngine& eng);
inline const ReEngine& builtRegExp(JSRuntime* rt, JSRegExp& re) {
  ReEngine& eng = ensureReCompiled(re);
  if (__builtin_expect(!eng.isBuilt(), 0))
    buildRegExp(rt, eng);
  return eng;
}

// One pattern on one string, with the groups of the last match as byte offsets in `s`. The caller holds the string
struct ReRun {
  JSRuntime* rt;
  const ReEngine& eng;
  JSString* str;
  std::string_view s;
  const bool ascii;
  const u32 ngrps;
  int32_t* grps;
  std::vector<int32_t> more;
  int32_t few[ReEngine::kInlineGrps * 2];

  ReRun(JSRuntime* r, JSRegExp& re, JSVal strV)
      : rt(r), eng(builtRegExp(r, re)), str(asPtr<JSString>(strV)), s(strView(str)), ascii((str->flags & STR_ASCII) != 0),
        ngrps(eng.ngroups + 1) {
    if (__builtin_expect(ngrps > ReEngine::kInlineGrps, 0))
      more.resize(ngrps * 2);
    grps = more.empty() ? few : more.data();
    if (!ascii)
      s = text().text;
  }
  // Not kept, because a collection or another match may replace it
  JSRuntime::MatchText& text() const { return rt->matchText(str, !eng.uni); }
  bool find(size_t from, bool sticky) {
    if (const VmReJitFn fn = ascii ? eng.codeIfAny(false) : nullptr)
      if (const int64_t r = fn(s.data(), s.size(), from, sticky, grps); __builtin_expect(r >= -1, 1))
        return r >= 0;
    return findSlow(from, sticky);
  }
  [[gnu::noinline]] bool findSlow(size_t from, bool sticky) {
    if (__builtin_expect(eng.looks > 16 && !rt->stackHas(eng.looks * ReEngine::kLookStack), 0))
      rt->throwRangeError("Maximum call stack size exceeded");
    if (ascii)
      return eng.search(s, from, sticky, true, rt->jitEnabled, grps, reHostOf(rt), rt->verifyIr);
    const JSRuntime::MatchText& t = text();
    s = t.text;
    return eng.search(s, from, sticky, false, rt->jitEnabled && t.valid, grps, reHostOf(rt), rt->verifyIr);
  }
  // Of the match. Two loads: one for both would wait, as the matcher has just stored them one by one
  size_t start() const { return (size_t)*const_cast<const volatile int32_t*>(grps); }
  size_t end() const { return (size_t)*const_cast<const volatile int32_t*>(grps + 1); }
  size_t units() const { return ascii ? s.size() : text().units(); }
  size_t unitOf(size_t byte) const {
    if (ascii)
      return byte;
    JSRuntime::MatchText& t = text();
    return t.unitOf(byte);
  }
  // With /u the second half of a character counts as the character
  size_t byteOf(size_t unit) const {
    if (ascii)
      return unit;
    JSRuntime::MatchText& t = text();
    return t.byteOf(unit).byte;
  }
  size_t step(size_t byte) {
    if (ascii || byte >= s.size())
      return byte + 1;
    s = text().text;
    return byte + reCharLen((const u8*)s.data() + byte, (const u8*)s.data() + s.size());
  }
  JSVal sub(int32_t from, int32_t to);
  JSVal group(u32 i) { return sub(grps[i * 2], grps[i * 2 + 1]); }
  JSVal finish(const std::string& out, bool isAscii) {
    if (out.size() > kMaxStrLen)
      rt->throwRangeError("Invalid string length");
    return fromPtr(TAG_STR, rt->newStringRaw(out.data(), (u32)out.size(), false, isAscii));
  }
};

// The group with the name that took part in the match, or -1
template <typename Start>
int findMatchedGroupIdx(const ReEngine& eng, const std::string& name, Start&& start) {
  if (auto it = eng.groupNameMap.find(name); it != eng.groupNameMap.end())
    for (u32 idx : it->second)
      if (start(idx) >= 0)
        return (int)idx;
  return -1;
}

template <typename Start, typename Make>
JSVal makeGroupsObj(JSRuntime* rt, const ReEngine& eng, Start&& start, Make&& make) {
  if (eng.uniqueGroupNames.empty())
    return JS_UNDEF;
  JSObject* go = rt->newObject(0, nullptr);
  go->proto = nullptr;
  JSVal gv = fromPtr(TAG_OBJ, go);
  GcFrame gf{rt->gcTop, &gv, 1};
  rt->gcTop = &gf;
  for (const auto& name : eng.uniqueGroupNames) {
    const int idx = findMatchedGroupIdx(eng, name, start);
    rt->setObjProp(go, rt->internProp(name), idx < 0 ? JS_UNDEF : make((u32)idx));
  }
  rt->gcTop = gf.prev;
  return gv;
}

JSVal makeMatchArray(JSRuntime* rt, const JSRegExp& re, ReRun& run, JSVal inputStrV);

JSVal natRegExpEscape(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

JSVal natRegExpCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal constructRegExp(JSRuntime* rt, JSVal newTarget, const JSVal* a, u32 n);
// For RegExp.$1 and the like
inline void recordLegacyReMatch(ReRun& run, size_t start, size_t end) {
  JSRuntime* rt = run.rt;
  rt->lastReInputVal = fromPtr(TAG_STR, run.str);
  rt->lastReUnits = !run.ascii && !run.eng.uni;
  rt->lastReStart = start;
  rt->lastReEnd = end;
  const u32 nCaps = std::min<u32>(run.ngrps - 1, 9u);
  rt->lastReNCaps = nCaps;
  if (nCaps)
    std::memcpy(rt->lastReGrps, run.grps + 2, (size_t)nCaps * 2 * sizeof(int32_t));
}
inline bool isSimpleReObj(const JSRuntime* rt, JSVal v) {
  if (!isTag(v, TAG_OBJ))
    return false;
  const JSObject* o = asPtr<JSObject>(v);
  return JSRuntime::bareRe(o) && o->proto == rt->reProto;
}
inline bool isDefaultReProtoFn(JSRuntime* rt, u32 pid, JSVal (*expected)(JSRuntime*, JSVal, const JSVal*, u32),
                                      JSRuntime::ReProtoFn& c) {
  if (c.epoch == rt->protoEpoch)
    return c.isDefault;
  JSVal fn = rt->getProp(fromPtr(TAG_OBJ, rt->reProto), pid);
  c.isDefault = isTag(fn, TAG_FUNC) && asPtr<JSClosure>(fn)->native == expected;
  c.epoch = rt->protoEpoch;
  return c.isDefault;
}
inline JSVal toStrVal(JSRuntime* rt, JSVal v) {
  if (isTag(v, TAG_STR))
    return v;
  if (isObjectLike(v))
    v = rt->toPrimitive(v, "string");
  if (isSym(v))
    rt->throwTypeError("Cannot convert a Symbol value to a string");
  return isTag(v, TAG_STR) ? v : fromPtr(TAG_STR, rt->newString(rt->toString(v)));
}
inline bool sameValEq(JSRuntime* rt, JSVal x, JSVal y);
inline double toLengthNum(JSRuntime* rt, JSVal v) {
  const double d = rt->toNumberVal(v);
  return !(d > 0) ? 0 : std::min(std::trunc(d), 9007199254740991.0);
}
inline double toIntegerNum(JSRuntime* rt, JSVal v) {
  const double d = rt->toNumberVal(v);
  return std::isnan(d) ? 0 : std::trunc(d);
}

inline double reLastIndex(JSRuntime* rt, JSVal rx) {
  return isSimpleReObj(rt, rx) ? asNativeVal<JSRegExp, NK_REGEXP>(rx)->lastIndex : toLengthNum(rt, rt->getProp(rx, rt->propLastIndex));
}
inline void setReLastIndex(JSRuntime* rt, JSVal rx, double v) {
  if (isSimpleReObj(rt, rx))
    asNativeVal<JSRegExp, NK_REGEXP>(rx)->lastIndex = (u32)std::min(v, 4294967295.0);
  else
    rt->setProp(rx, rt->propLastIndex, fromNum(v), nullptr, true);
}

// Holds the compiled expression while scripts run that may call compile() on the object
inline JSVal holdEngine(JSRuntime* rt, JSVal rx) {
  const JSRegExp* re = asNativeVal<JSRegExp, NK_REGEXP>(rx);
  if (re->rawCompiled || !re->engPtr())
    return rx;
  JSObject* o = rt->newObject(0, rt->reProto);
  JSRegExp* copy = rt->attachRecord<JSRegExp, NK_REGEXP>(o);
  copy->ownText().compiled = asNativeVal<JSRegExp, NK_REGEXP>(rx)->own->compiled;
  return fromPtr(TAG_OBJ, o);
}

// ECMA-262 RegExpBuiltinExec up to the match; roots: expression, string, free. `done` gets the match
template <typename Done>
JSVal reBuiltinExec(JSRuntime* rt, JSVal* roots, JSVal none, Done&& done) {
  JSRegExp* re = asNativeVal<JSRegExp, NK_REGEXP>(roots[0]);
  const bool simple = isSimpleReObj(rt, roots[0]);
  if (simple && (asPtr<JSString>(roots[1])->flags & (STR_ASCII | STR_ROPE)) == STR_ASCII) {  // in units, no script can run
    const bool useLast = re->global | re->sticky;
    ReRun run(rt, *re, roots[1]);
    const u32 from = useLast ? re->lastIndex : 0;
    if (from > run.s.size() || !run.find(from, re->sticky)) {
      if (useLast)
        re->lastIndex = 0;
      return none;
    }
    const size_t end = run.end();
    recordLegacyReMatch(run, run.start(), end);
    if (useLast)
      re->lastIndex = (u32)end;
    return done(*re, run);
  }
  const double li = !simple || re->global || re->sticky ? reLastIndex(rt, roots[0]) : 0;
  const bool useLast = re->global || re->sticky;
  ReRun run(rt, *re, roots[1]);
  if (useLast && li > 0 && li > (double)run.units()) {
    setReLastIndex(rt, roots[0], 0);
    return none;
  }
  if (!run.find(useLast ? run.byteOf((size_t)li) : 0, re->sticky)) {
    if (useLast)
      setReLastIndex(rt, roots[0], 0);
    return none;
  }
  recordLegacyReMatch(run, run.start(), run.end());
  if (useLast && !simple)
    roots[2] = holdEngine(rt, roots[0]);
  if (useLast)
    setReLastIndex(rt, roots[0], (double)run.unitOf(run.end()));
  return done(*re, run);
}

inline JSVal natReExec(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (!asNativeVal<JSRegExp, NK_REGEXP>(th))
    rt->throwTypeError("Method RegExp.prototype.exec called on incompatible receiver");
  JSVal roots[3] = {th, n > 0 ? a[0] : JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  roots[1] = toStrVal(rt, roots[1]);
  JSVal res = reBuiltinExec(rt, roots, JS_NULL, [&](const JSRegExp& re, ReRun& run) { return makeMatchArray(rt, re, run, roots[1]); });
  rt->gcTop = gf.prev;
  return res;
}

// ECMA-262 RegExpExec; the string is one already
inline JSVal reExec(JSRuntime* rt, JSVal rx, JSVal strV) {
  JSVal exec = rt->getProp(rx, rt->propExec);
  if (JSRuntime::isCallableTarget(exec) && !(isTag(exec, TAG_FUNC) && asPtr<JSClosure>(exec)->native == natReExec)) {
    JSVal res = rt->call(exec, rx, &strV, 1);
    if (res != JS_NULL && !isObjectLike(res))
      rt->throwTypeError("The exec method of a RegExp must return an object or null");
    return res;
  }
  return natReExec(rt, rx, &strV, 1);
}

JSVal natReTest(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
[[gnu::noinline, gnu::cold]] JSVal natReCompile(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline JSVal natReLegacySet(JSRuntime*, JSVal, const JSVal*, u32) { return JS_UNDEF; }  // ignored, but no error in strict code
template <int Which>
JSVal natReLegacyProp(JSRuntime* rt, JSVal, const JSVal*, u32) {
  if (!isTag(rt->lastReInputVal, TAG_STR))
    return fromPtr(TAG_STR, rt->newString(""));
  if constexpr (Which == 0)
    return rt->lastReInputVal;
  const std::string_view inp = rt->lastReUnits ? rt->matchText(asPtr<JSString>(rt->lastReInputVal), true).text : strView(asPtr<JSString>(rt->lastReInputVal));
  size_t from = 0, to = 0;
  if constexpr (Which == 1)
    from = rt->lastReStart, to = rt->lastReEnd;
  else if constexpr (Which == 3)
    to = rt->lastReStart;
  else if constexpr (Which == 4)
    from = rt->lastReEnd, to = inp.size();
  else if (const u32 i = Which == 2 ? rt->lastReNCaps - 1 : (u32)(Which - 5); i < rt->lastReNCaps && rt->lastReGrps[i * 2] >= 0)
    from = (size_t)rt->lastReGrps[i * 2], to = (size_t)rt->lastReGrps[i * 2 + 1];
  return fromPtr(TAG_STR, rt->newString(std::string(inp.substr(from, to - from))));
}
std::string reSourceText(const std::string& pattern);
inline JSVal natReGetSource(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (!isTag(th, TAG_OBJ))
    rt->throwTypeError("RegExp.prototype.source getter called on non-object");
  auto* re = asNativeVal<JSRegExp, NK_REGEXP>(th);
  if (!re) {
    if (asPtr<JSObject>(th) == rt->reProto)
      return fromPtr(TAG_STR, rt->newString("(?:)"));
    rt->throwTypeError("RegExp.prototype.source getter called on incompatible receiver");
  }
  return fromPtr(TAG_STR, rt->newString(reSourceText(re->patStr())));
}
[[gnu::noinline, gnu::cold]] JSVal natReGetFlags(JSRuntime* rt, JSVal th, const JSVal*, u32);
inline JSVal natReToString(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (!isObjectLike(th))
    rt->throwTypeError("RegExp.prototype.toString requires that 'this' be an Object");
  std::string src = rt->toString(rt->getProp(th, rt->internProp("source")));
  std::string fl = rt->toString(rt->getProp(th, rt->internProp("flags")));
  return fromPtr(TAG_STR, rt->newString("/" + src + "/" + fl));
}
template <bool JSRegExp::* F>
JSVal natReFlag(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (!isTag(th, TAG_OBJ))
    rt->throwTypeError("RegExp.prototype flag getter called on non-object");
  auto* re = asNativeVal<JSRegExp, NK_REGEXP>(th);
  if (!re) {
    if (asPtr<JSObject>(th) == rt->reProto)
      return JS_UNDEF;
    rt->throwTypeError("RegExp.prototype flag getter called on incompatible receiver");
  }
  return (re->*F) ? JS_TRUE : JS_FALSE;
}

JSVal natReSymMatch(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natReSymMatchAll(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natReSymSearch(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natReSymReplace(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natReSymSplit(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

[[gnu::cold]] bool findDefaultReFlags(JSRuntime* rt);
// An expression whose methods and flags nobody has changed
inline bool isPlainRe(JSRuntime* rt, JSVal v) {
  return isSimpleReObj(rt, v) && asNativeVal<JSRegExp, NK_REGEXP>(v) && isDefaultReProtoFn(rt, rt->propExec, natReExec, rt->reExecFn) &&
         (rt->reFlagFns.epoch == rt->protoEpoch ? rt->reFlagFns.isDefault : findDefaultReFlags(rt));
}
inline void checkReMethod(JSRuntime* rt, JSVal fn) {
  if (!JSRuntime::isCallableTarget(fn))
    rt->throwTypeError(rt->toString(fn) + " is not a function");
}
// The method of an argument that takes over a method of String, or JS_UNDEF
inline JSVal stringDelegate(JSRuntime* rt, const JSVal* a, u32 n, u32 sym) {
  if (n == 0 || !isObjectLike(a[0]))
    return JS_UNDEF;
  JSVal fn = rt->getProp(a[0], sym);
  if (isNullish(fn))
    return JS_UNDEF;
  checkReMethod(rt, fn);
  return fn;
}
inline JSVal stringToRe(JSRuntime* rt, const JSVal* a, u32 n, const char* flags) {
  return makeRegExpObj(rt, n > 0 && a[0] != JS_UNDEF ? rt->toString(a[0]) : std::string(), flags);
}
struct ReFlagBits {
  bool global = false, uni = false, sticky = false;
};
inline ReFlagBits reFlagBits(JSRuntime* rt, JSVal rx) {
  const std::string f = rt->toString(rt->getProp(rx, rt->internProp("flags")));
  return {f.find('g') != f.npos, f.find_first_of("uv") != f.npos, f.find('y') != f.npos};
}
// A match without characters does not end a search for all: the next begins one character later
inline void stepReLastIndex(JSRuntime* rt, JSVal rx, JSVal strV, bool uni) {
  const double li = toLengthNum(rt, rt->getProp(rx, rt->propLastIndex));
  double next = li + 1;
  if (JSString* s = asPtr<JSString>(strV); uni && (strView(s), !(s->flags & STR_ASCII))) {
    JSRuntime::MatchText& t = rt->matchText(s, false);
    if (li + 1 < (double)t.units() && t.byteOf((size_t)li + 1).low)
      next++;
  }
  rt->setProp(rx, rt->propLastIndex, fromNum(next), nullptr, true);
}

JSVal natReSymMatch(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natStrMatch(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

JSVal natMatchAllNext(JSRuntime* rt, JSVal, const JSVal*, u32);
// A new expression from one with other flags, by what speciesCtor() says about the old one
inline JSVal reSpeciesNew(JSRuntime* rt, JSVal species, JSVal rx, JSVal flags) {
  JSVal roots[3] = {rx, flags, species == JS_UNDEF ? fromPtr(TAG_FUNC, rt->reCtor) : species};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  JSVal res = rt->construct(roots[2], roots, 2);
  rt->gcTop = gf.prev;
  return res;
}
JSVal natReSymMatchAll(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natStrMatchAll(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

JSVal natReSymSearch(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natStrSearch(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

JSVal natReSymSplit(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natStrSplit(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

// Before the text of a result grows beyond all memory
inline void checkTextSize(JSRuntime* rt, std::string& out) {
  if (__builtin_expect(out.size() <= kMaxStrLen, 1))
    return;
  std::string().swap(out);  // the error does not come back here
  rt->throwRangeError("Invalid string length");
}

// ECMA-262 GetSubstitution. group(i) and named(name) append and return false if there is no such group.
// Ends early when the text is too long, which the caller reports
template <typename Matched, typename Before, typename After, typename Group, typename Named>
void expandReplacement(std::string& out, std::string_view repl, u32 ngroups, bool hasNames, Matched&& matched, Before&& before, After&& after,
                              Group&& group, Named&& named) {
  for (size_t i = 0; i < repl.size() && out.size() <= kMaxStrLen;) {
    const char* d = (const char*)std::memchr(repl.data() + i, '$', repl.size() - i);
    const size_t at = d ? (size_t)(d - repl.data()) : repl.size();
    out.append(repl, i, at - i);
    if (!d)
      return;
    i = at + 1;
    const char c = i < repl.size() ? repl[i] : 0;
    auto digit = [&](size_t k) { return k < repl.size() && repl[k] >= '0' && repl[k] <= '9' ? (u32)(repl[k] - '0') : 100u; };
    if (c == '$') {
      out += '$';
      i++;
    } else if (c == '&') {
      matched();
      i++;
    } else if (c == '`') {
      before();
      i++;
    } else if (c == '\'') {
      after();
      i++;
    } else if (c >= '0' && c <= '9') {
      const u32 one = digit(i), two = digit(i + 1) < 10 ? one * 10 + digit(i + 1) : 100;
      if (two >= 1 && two <= 99 && two <= ngroups) {
        group(two);
        i += 2;
      } else if (one >= 1 && one <= ngroups) {
        group(one);
        i++;
      } else {
        out += '$';
      }
    } else if (size_t close; c == '<' && hasNames && (close = repl.find('>', i)) != repl.npos) {
      named(std::string(repl.substr(i + 1, close - i - 1)));
      i = close + 1;
    } else {
      out += '$';
    }
  }
}

JSVal rePlainReplace(JSRuntime* rt, JSVal* roots);

JSVal natReSymReplace(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

template <bool All>
JSVal natStrReplaceImpl(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (isNullish(th))
    rt->throwTypeError(All ? "String.prototype.replaceAll called on null or undefined" : "String.prototype.replace called on null or undefined");
  JSVal roots[4] = {n > 0 ? a[0] : JS_UNDEF, th, n > 1 ? a[1] : JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  JSVal res;
  if (isObjectLike(roots[0])) {
    if (All && isRegExpArg(rt, roots[0])) {
      JSVal flV = rt->getProp(roots[0], rt->internProp("flags"));
      if (isNullish(flV) || rt->toString(flV).find('g') == std::string::npos)
        rt->throwTypeError("replaceAll must be called with a global RegExp");
    }
    JSVal fn = JS_UNDEF;
    if (!isPlainRe(rt, roots[0]) || !isDefaultReProtoFn(rt, rt->propSymReplace, natReSymReplace, rt->reReplaceFn))
      fn = stringDelegate(rt, roots, 1, rt->propSymReplace);
    else {
      res = natReSymReplace(rt, roots[0], &roots[1], 2);
      rt->gcTop = gf.prev;
      return res;
    }
    if (fn != JS_UNDEF) {
      res = rt->call(fn, roots[0], &roots[1], 2);
      rt->gcTop = gf.prev;
      return res;
    }
  }
  roots[1] = toStrVal(rt, roots[1]);
  roots[0] = toStrVal(rt, roots[0]);
  const bool isFn = JSRuntime::isCallableTarget(roots[2]);
  if (!isFn)
    roots[2] = toStrVal(rt, roots[2]);
  JSString* str = asPtr<JSString>(roots[1]);
  std::string_view pat = strView(asPtr<JSString>(roots[0]));
  std::string_view s = strView(str);
  const bool ascii = (str->flags & STR_ASCII) != 0;
  const bool units = !ascii && ((All && pat.empty()) || vmStartsWithLow(pat) || vmEndsWithHigh(pat));
  std::string halves;
  if (units) {
    s = rt->matchText(str, true).text;
    pat = halves = vmSplitSurrogates(pat);
  }
  auto findNext = [&](size_t pos) {
    return vmFind(s, pat, pos);
  };
  auto after = [&](size_t at) {
    return !All ? s.npos : at + (!pat.empty() ? pat.size() : at == s.size() ? 1
                                                                            : reCharLen((const u8*)s.data() + at, (const u8*)s.data() + s.size()));
  };
  size_t at = findNext(0);
  if (at == s.npos) {
    rt->gcTop = gf.prev;
    return roots[1];
  }
  JSArray* results = nullptr;
  if (isFn) {
    results = rt->newArray(0);
    roots[3] = fromPtr(TAG_ARR, results);
    for (size_t p = at; p != s.npos; p = findNext(after(p))) {
      JSVal args[3] = {roots[0], fromNum((double)(ascii ? p : rt->matchText(str, units).unitOf(p))), roots[1]};
      rt->arrAppend(results, toStrVal(rt, rt->call(roots[2], JS_UNDEF, args, 3)));
      if (units)
        s = rt->matchText(str, true).text;
    }
  }
  std::string out;
  size_t copied = 0;
  for (u32 i = 0; at != s.npos; at = findNext(after(at)), i++) {
    out.append(s, copied, at - copied);
    copied = at + pat.size();
    if (isFn)
      out += strView(asPtr<JSString>(results->data[i]));
    else
      expandReplacement(
          out, strView(asPtr<JSString>(roots[2])), 0, false, [&] { out += pat; }, [&] { out.append(s, 0, at); }, [&] { out.append(s, copied); }, [](u32) {},
          [](const std::string&) {});
    checkTextSize(rt, out);
  }
  out.append(s, copied);
  res = fromPtr(TAG_STR, rt->newString(out));
  rt->gcTop = gf.prev;
  return res;
}
inline JSVal natStrReplace(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return natStrReplaceImpl<false>(rt, th, a, n); }
inline JSVal natStrReplaceAll(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return natStrReplaceImpl<true>(rt, th, a, n); }

// --- JSON.parse & JSON.stringify ---

// Which names of an object with slots are not enumerable, with one look into the tables for all of them
struct HiddenNames {
  const JSRuntime& rt;
  const Shape& sh;
  const std::unordered_map<u32, PropMeta>* meta = nullptr;
  u32 ctor = ~0u;
  HiddenNames(const JSRuntime& r, const JSObject* o) : rt(r), sh(r.shapes[o->shapeId]) {
    if (o->flags & OBJ_HAS_META)
      if (const auto it = r.propMeta.find(const_cast<JSObject*>(o)); it != r.propMeta.end())
        meta = &it->second;
    if (o->flags & OBJ_CTOR_META)
      ctor = r.propConstructor;
  }
  bool operator()(u32 pid) const {
    if (pid == ctor)
      return true;
    if (!meta)
      return sh.hides(pid);
    const auto it = meta->find(pid);
    return it != meta->end() && !it->second.enumerable;
  }
};

// ECMA-262 CreateDataProperty on an ordinary object, `__proto__` and other members of its prototype have no effect
inline void createDataProp(JSRuntime& rt, JSObject* o, u32 pid, JSVal v) {
  const auto inherits = [&] {
    for (JSObject* p = o; p; p = p->proto)
      if (rt.objHasOwnAny(p, pid) || (p->flags & OBJ_EXOTIC_PROTO))
        return true;
    return false;
  };
  if (__builtin_expect(rt.hasAnyAccessor(pid) || rt.hasAnyRO(pid) || rt.anyFrozenObj, 0) && inherits())
    js_def_accessor(&rt, fromPtr(TAG_OBJ, o), pid, v, 3);
  else
    rt.setObjProp(o, pid, v);
}

struct JsonParser {
  JSRuntime& rt;
  std::string_view s;
  size_t pos = 0;
  // Small direct-mapped property-name & shape-transition caches avoiding repeated lookups
  static constexpr size_t KCACHE = 256, VCACHE = 64, TCACHE = 256;
  struct KEnt {
    uint32_t hash = 0;
    u32 pid = ~0u;
  };
  struct TEnt {
    u32 prevSid = ~0u;
    uint32_t hash = 0;
    u32 pid = ~0u;
    u32 nextSid = 0;
    u32 slot = 0;
  };
  KEnt kcache[KCACHE];
  JSVal* vcache = nullptr;  // GC-rooted short string value cache owned by caller frame
  TEnt tcache[TCACHE];
  JSJsonSource* src = nullptr;  // for parseVal<true>()

  inline JSVal internShortVal(std::string_view sv) {
    u32 n = (u32)sv.size();
    if (n == 0 && rt.emptyStr)
      return fromPtr(TAG_STR, rt.emptyStr);
    if (n == 1 && (uint8_t)sv[0] < 128 && rt.asciiStrs[(uint8_t)sv[0]])
      return fromPtr(TAG_STR, rt.asciiStrs[(uint8_t)sv[0]]);
    if (vcache && n <= STR_INLINE_MAX) {
      u32 h = vmHashBytes(sv.data(), n);
      JSVal& slot = vcache[h & (VCACHE - 1)];
      if (isTag(slot, TAG_STR)) {
        const JSString* s = asPtr<JSString>(slot);
        if (s->hash == h && s->len == n && vmStrBytesEq(s->inlineBuf, sv.data(), n))
          return slot;
      }
      JSVal nv = fromPtr(TAG_STR, rt.newStringRawHash(sv.data(), n, h));
      slot = nv;
      return nv;
    }
    return fromPtr(TAG_STR, rt.newString(sv));
  }

  inline u32 internKeyView(std::string_view sv) {
    uint32_t h = vmHashBytes(sv.data(), sv.size());
    KEnt& e = kcache[h & (KCACHE - 1)];
    if (e.pid != ~0u && e.hash == h) {
      const std::string& nm = rt.propNames[e.pid];
      if (nm.size() == sv.size() && vmStrBytesEq(nm.data(), sv.data(), nm.size()))
        return e.pid;
    }
    u32 pid = rt.internPropView(sv.data(), (u32)sv.size(), h);
    e = KEnt{h, pid};
    return pid;
  }
  inline void skipWs() {
    const char* d = s.data();
    size_t n = s.size();
    while (pos < n && (unsigned char)d[pos] <= ' ' && (d[pos] == ' ' || d[pos] == '\t' || d[pos] == '\n' || d[pos] == '\r'))
      pos++;
  }
  bool tryParseSimpleStr(std::string_view& out);
  [[noreturn, gnu::cold, gnu::noinline]] void fail(const char* what, size_t at, const char* in = " in JSON");
  [[noreturn, gnu::cold, gnu::noinline]] void failEscape();
  [[noreturn, gnu::cold, gnu::noinline]] void failName();
  [[noreturn, gnu::cold, gnu::noinline]] void unexpected(size_t at);
  std::string parseRawStr();
  template <bool KEEP>
  inline JSVal parseMember(u32 pid) {
    if constexpr (!KEEP)
      return parseVal<false>();
    skipWs();
    const size_t at = src->recs.size(), start = pos;
    src->recs.push_back({JS_UNDEF, pid, (u32)start, 0, 0});
    const JSVal v = parseVal<true>();
    JSJsonSource::Rec& r = src->recs[at];
    r.val = v;
    r.len = (u32)(pos - start);
    r.next = (u32)src->recs.size();
    return v;
  }
  void dropRepeated(size_t first);
  template <bool KEEP>
  JSVal parseVal() {
    rt.checkStack();
    skipWs();
    if (pos >= s.size())
      rt.throwSyntaxError("Unexpected end of JSON input");
    char c = s[pos];
    if (c == '"') {
      std::string_view sv;
      if (tryParseSimpleStr(sv))
        return internShortVal(sv);
      return fromPtr(TAG_STR, rt.newString(parseRawStr()));
    }
    if (c == '{') {
      pos++;
      JSObject* o = rt.newObject(0, rt.objProto);
      JSVal ov = fromPtr(TAG_OBJ, o);
      if (__builtin_expect(rt.vtop >= rt.vstack.size(), 0))
        rt.vstack.resize(std::max<size_t>(rt.vstack.size() * 2, rt.vtop + 64), JS_UNDEF);
      rt.vstack[rt.vtop++] = ov;
      skipWs();
      if (pos < s.size() && s[pos] == '}') {
        pos++;
        rt.vtop--;
        return ov;
      }
      u32 sid = 0;
      const size_t firstRec = KEEP ? src->recs.size() : 0;
      bool repeated = false;
      for (;;) {
        skipWs();
        if (pos >= s.size() || s[pos] != '"')
          failName();
        std::string_view ksv;
        bool simpleKey = tryParseSimpleStr(ksv);
        uint32_t kh = simpleKey ? vmHashBytes(ksv.data(), ksv.size()) : 0u;
        TEnt* te = nullptr;
        u32 pid = ~0u, hitSid = 0, hitSlot = 0;
        bool tHit = false;
        if (simpleKey) {
          te = &tcache[(sid * 2654435761u ^ kh) & (TCACHE - 1)];
          if (te->prevSid == sid && te->hash == kh && te->pid != ~0u) {
            const std::string& nm = rt.propNames[te->pid];
            if (nm.size() == ksv.size() && vmStrBytesEq(nm.data(), ksv.data(), nm.size())) {
              pid = te->pid;
              hitSid = te->nextSid;  // the value may reuse the entry
              hitSlot = te->slot;
              tHit = true;
            }
          }
        }
        if (!tHit) {
          if (simpleKey) {
            KEnt& e = kcache[kh & (KCACHE - 1)];
            if (e.pid != ~0u && e.hash == kh) {
              const std::string& nm = rt.propNames[e.pid];
              if (nm.size() == ksv.size() && vmStrBytesEq(nm.data(), ksv.data(), nm.size()))
                pid = e.pid;
            }
            if (pid == ~0u) {
              pid = rt.internPropView(ksv.data(), (u32)ksv.size(), kh);
              e = KEnt{kh, pid};
            }
          } else {
            pid = rt.internProp(parseRawStr());
          }
        }
        skipWs();
        if (pos >= s.size() || s[pos] != ':')
          fail("Expected ':' after property name", pos);
        pos++;
        JSVal v = parseMember<KEEP>(pid);
        if (tHit) {
          if (__builtin_expect(rt.shapes[sid].objSlotTargetWatched, 0))
            rt.invalidateObjSlotTarget(sid);
          o->shapeId = sid = hitSid;
          o->inlineSlots[hitSlot] = v;
          if (isHeapVal(v)) {
            o->flags |= OBJ_HAS_HEAP;
            JSRuntime::wbObj(o);
          }
          rt.noteShapeWrite(hitSid, hitSlot, v, true);
        } else {
          // Fast direct inline-slot transition when key is new and fits in INLINE_SLOTS
          const Shape& sh = rt.shapes[sid];
          u32 nsid = sh.trans.find(pid);
          if (nsid != SmallU32Map::EMPTY && rt.shapes[nsid].nslots <= INLINE_SLOTS) {
            u32 slot = rt.shapes[nsid].nslots - 1;
            if (te)
              *te = TEnt{sid, kh, pid, nsid, slot};
            if (__builtin_expect(rt.shapes[sid].objSlotTargetWatched, 0))
              rt.invalidateObjSlotTarget(sid);
            o->shapeId = sid = nsid;
            o->inlineSlots[slot] = v;
            if (isHeapVal(v)) {
              o->flags |= OBJ_HAS_HEAP;
              JSRuntime::wbObj(o);
            }
            rt.noteShapeWrite(nsid, slot, v, true);
          } else {
            if constexpr (KEEP)
              repeated |= rt.objHasOwn(o, pid);
            createDataProp(rt, o, pid, v);
            sid = o->shapeId;
          }
        }
        skipWs();
        if (pos < s.size() && s[pos] == ',') {
          pos++;
          continue;
        }
        if (pos < s.size() && s[pos] == '}') {
          pos++;
          break;
        }
        fail("Expected ',' or '}' after property value", pos);
      }
      if (KEEP && repeated)
        dropRepeated(firstRec);
      rt.vtop--;
      return ov;
    }
    if (c == '[') {
      pos++;
      JSArray* a = rt.newArray(0);
      JSVal av = fromPtr(TAG_ARR, a);
      if (__builtin_expect(rt.vtop >= rt.vstack.size(), 0))
        rt.vstack.resize(std::max<size_t>(rt.vstack.size() * 2, rt.vtop + 64), JS_UNDEF);
      rt.vstack[rt.vtop++] = av;
      skipWs();
      if (pos < s.size() && s[pos] == ']') {
        pos++;
        rt.vtop--;
        return av;
      }
      for (;;) {
        JSVal v = parseMember<KEEP>(JSJsonSource::kNone);
        if (a->len >= a->cap)
          rt.arrEnsure(a, a->len + 1);
        a->data[a->len++] = v;
        a->flags |= arrValFlags(v);
        JSRuntime::wbArrVal(a, v);
        skipWs();
        if (pos < s.size() && s[pos] == ',') {
          pos++;
          continue;
        }
        if (pos < s.size() && s[pos] == ']') {
          pos++;
          break;
        }
        fail("Expected ',' or ']' after array element", pos);
      }
      rt.vtop--;
      return av;
    }
    if (c == 't' && s.compare(pos, 4, "true") == 0) {
      pos += 4;
      return JS_TRUE;
    }
    if (c == 'f' && s.compare(pos, 5, "false") == 0) {
      pos += 5;
      return JS_FALSE;
    }
    if (c == 'n' && s.compare(pos, 4, "null") == 0) {
      pos += 4;
      return JS_NULL;
    }
    // RFC 8259 §6: number = [ minus ] int [ frac ] [ exp ]
    const char* d = s.data();
    size_t n = s.size(), p = pos;
    bool neg = false;
    if (d[p] == '-') {
      neg = true;
      p++;
      if (p >= n || d[p] < '0' || d[p] > '9')
        fail("No number after minus sign", p);
    }
    if (d[p] < '0' || d[p] > '9')
      unexpected(pos);
    size_t startD = p;
    int64_t val = 0;
    bool hasFracOrExp = false;
    if (d[p] == '0') {
      p++;
      if (p < n && d[p] >= '0' && d[p] <= '9')
        fail("Unexpected number", p);
    } else {
      while (p < n && d[p] >= '0' && d[p] <= '9') {
        if ((p - startD) < 15)
          val = val * 10 + (d[p] - '0');
        p++;
      }
    }
    size_t intDigits = p - startD;
    if (p < n && d[p] == '.') {
      hasFracOrExp = true;
      p++;
      if (p >= n || d[p] < '0' || d[p] > '9')
        fail("Unterminated fractional number", p);
      while (p < n && d[p] >= '0' && d[p] <= '9')
        p++;
    }
    if (p < n && (d[p] == 'e' || d[p] == 'E')) {
      hasFracOrExp = true;
      p++;
      if (p < n && (d[p] == '+' || d[p] == '-'))
        p++;
      if (p >= n || d[p] < '0' || d[p] > '9')
        fail("Exponent part is missing a number", p);
      while (p < n && d[p] >= '0' && d[p] <= '9')
        p++;
    }
    if (!hasFracOrExp && intDigits <= 15) {
      pos = p;
      return fromNum(neg ? -(double)val : (double)val);
    }
    size_t numLen = p - pos;
    double dv = 0.0;
    size_t consumed = 0;
    if (vmFastParseDecimal(d + pos, numLen, dv, &consumed, false) && consumed == numLen) {
      pos = p;
      return fromNum(dv);
    }
    if (numLen < 128) {
      char buf[128];
      memcpy(buf, d + pos, numLen);
      buf[numLen] = '\0';
      dv = std::strtod(buf, nullptr);
    } else {
      std::string tmp(d + pos, numLen);
      dv = std::strtod(tmp.c_str(), nullptr);
    }
    pos = p;
    return fromNum(dv);
  }
  template <bool KEEP>
  JSVal parseAll() {
    const JSVal v = parseMember<KEEP>(JSJsonSource::kNone);
    skipWs();
    if (pos != s.size())
      fail("Unexpected non-whitespace character after JSON", pos, "");
    return v;
  }
};

inline void jsonEscapeStr(std::string_view s, std::string& out) {
  static constexpr uint8_t kEsc[256] = {
      1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
      0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
      0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0,
      0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
      0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
      0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
      0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
      0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  const char* p = s.data();
  size_t n = s.size();
  size_t i = 0;
  for (; i < n; i++)
    if (kEsc[(unsigned char)p[i]])
      break;
  if (i == n) {
    if (n <= 30) {
      char buf[32];
      buf[0] = '"';
      if (n)
        memcpy(buf + 1, p, n);
      buf[n + 1] = '"';
      out.append(buf, n + 2);
    } else {
      out.push_back('"');
      out.append(p, n);
      out.push_back('"');
    }
    return;
  }
  out.push_back('"');
  if (i > 0)
    out.append(p, i);
  for (; i < n; i++) {
    unsigned char c = (unsigned char)p[i];
    if (c == '"')
      out += "\\\"";
    else if (c == '\\')
      out += "\\\\";
    else if (c == '\b')
      out += "\\b";
    else if (c == '\f')
      out += "\\f";
    else if (c == '\n')
      out += "\\n";
    else if (c == '\r')
      out += "\\r";
    else if (c == '\t')
      out += "\\t";
    else if (c < 0x20) {
      char buf[8];
      snprintf(buf, sizeof buf, "\\u%04x", c);
      out += buf;
    } else if (c == 0xed && i + 2 < n && ((unsigned char)p[i + 1] & 0xe0) == 0xa0 &&
               ((unsigned char)p[i + 2] & 0xc0) == 0x80) {
      uint32_t cp = ((uint32_t)(c & 0x0f) << 12) | ((uint32_t)((unsigned char)p[i + 1] & 0x3f) << 6) |
                    (uint32_t)((unsigned char)p[i + 2] & 0x3f);
      char buf[8];
      snprintf(buf, sizeof buf, "\\u%04x", cp);
      out += buf;
      i += 2;
    } else
      out.push_back((char)c);
  }
  out.push_back('"');
}

inline const std::string& jsonPropKey(JSRuntime* rt, u32 pid) {
  if (pid >= rt->propJsonKeys.size())
    rt->propJsonKeys.resize(rt->propNames.size());
  std::string& k = rt->propJsonKeys[pid];
  if (k.empty()) {
    jsonEscapeStr(rt->propNames[pid], k);
    k.push_back(':');
  }
  return k;
}

JSVal natBufToJSON(JSRuntime* rt, JSVal th, const JSVal*, u32);

// ECMA-262 §25.5.2.1 SerializeJSONProperty step 4: unbox Number/String/Boolean/BigInt wrappers.
// Caller must root `v` across this call (ToNumber / ToString may execute user JS).
inline JSVal jsonUnboxPrimitive(JSRuntime* rt, JSVal v) {
  if (auto* pb = asNativeVal<JSPrimBox, NK_PRIM_BOX>(v)) {
    JSVal inner = pb->val;
    if (isNum(inner))
      return fromNum(rt->toNumberVal(v));
    if (isTag(inner, TAG_STR)) {
      JSVal prim = rt->toPrimitive(v, "string");
      if (isSym(prim))
        rt->throwTypeError("Cannot convert a Symbol value to a string");
      return isTag(prim, TAG_STR) ? prim : fromPtr(TAG_STR, rt->newString(rt->toString(prim)));
    }
    if (inner == JS_TRUE || inner == JS_FALSE || isBigInt(inner))
      return inner;
  }
  return v;
}
[[gnu::noinline, gnu::cold]] JSVal hostListToObject(JSRuntime* rt, JSVal list);

inline bool isRawJson(JSVal v) {
  return isTag(v, TAG_OBJ) && (asPtr<JSObject>(v)->flags & OBJ_NATIVE) && asPtr<JSObject>(v)->nativeKind == NK_RAW_JSON;
}
inline void appendRawJson(JSRuntime* rt, JSVal v, std::string& out) {
  out += strView(asPtr<JSString>(rt->getObjProp(asPtr<JSObject>(v), rt->internProp("rawJSON"))));
}

bool jsonStringifyVal(JSRuntime* rt, JSVal v, std::string& out, size_t baseDepth, JSVal keyVal, int64_t keyIdx);

inline JSVal natObjectFreeze(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal makeDataDesc(JSRuntime* rt, JSVal val, bool w, bool e, bool c);
bool definePropertyCore(JSRuntime* rt, JSVal objVal, JSVal keyVal, JSVal descVal, bool throwOnFail);

// ECMA-262 25.5.1.1 InternalizeJSONProperty
struct JsonReviver {
  static constexpr u32 kNone = JSJsonSource::kNone;
  JSRuntime* rt;
  JSVal reviver, text;    // the caller holds both, and the object of `src`
  JSJsonSource* src;      // null if the reviver can not see its third argument
  std::vector<u32> pids;  // keys of the objects on the way to the current value
  const u32 pidSource = rt->internProp("source");

  static constexpr u32 kPlain = OBJ_DICT | OBJ_CONST_FOLDED;
  static bool isPlain(const JSObject* o) { return !(o->flags & ((OBJ_SLOW_SET | OBJ_KEPT_META) & ~kPlain)); }
  bool addKeys(const JSObject* o);

  static bool wantsContext(JSRuntime* rt, JSVal reviver) {
    JSProto* p = isTag(reviver, TAG_FUNC) ? asPtr<JSClosure>(reviver)->proto : nullptr;
    if (p && p->isLazy)
      rt->materializeLazyProto(p);
    return !p || p->nparams > 2 || p->hasRest || p->hasArguments || !p->evalSites.empty();
  }
  void put(JSVal obj, JSVal key, u32 idx, JSVal v);
  u32 member(u32 at, u32& cur, u32 pid, bool& indexed);
  JSVal walk(JSVal holder, JSVal name, u32 at);
};

struct JsonStringifyOpts {
  JSVal replacerFn = JS_UNDEF;
  bool hasPropList = false;
  std::vector<std::string> propList;
  std::string gap;
  std::vector<JSVal> stack;
};

[[gnu::noinline, gnu::cold]] bool jsonStringifyFull(JSRuntime* rt, const JsonStringifyOpts& opts, std::vector<JSVal>& stk,
                                                           size_t baseDepth, JSVal holder, JSVal key, JSVal v, const std::string& indent, std::string& out);

JSVal natJsonParse(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natJsonRawJson(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natJsonIsRawJson(JSRuntime*, JSVal, const JSVal* a, u32 n) { return n && isRawJson(a[0]) ? JS_TRUE : JS_FALSE; }
JSVal natJsonStringify(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

// --- Map & Set Builtins ---

template <class T, NativeKind K>
inline T* thisOf(JSRuntime* rt, JSVal th, const char* method) {
  T* const p = asNativeVal<T, K>(th);
  if (__builtin_expect(!p, 0))
    rt->throwTypeError(std::string("Method ") + method + " called on incompatible receiver");
  return p;
}
JSVal seqIterStep(JSRuntime* rt, JSSeqIter* si);
inline bool isPlainNext(const JSSeqIter* si, JSVal next);
inline JSVal natMapSet(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline JSVal natSetAdd(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline JSVal natWeakMapSet(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline JSVal natWeakSetAdd(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
// Calls fn for each value of an iterable, as the loops of ECMA-262 with IteratorStepValue do: an error of fn closes the iterator.
// `method` is the one of Symbol.iterator if the caller has it
template <class Fn>
void forEachItem(JSRuntime* rt, JSVal iterable, Fn&& fn, JSVal method = JS_UNDEF) {
  JSVal roots[4] = {iterable, JS_UNDEF, JS_UNDEF, JS_UNDEF};  // iterator, next, result
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  if (isNullish(iterable))
    rt->throwNotIterable(iterable);
  roots[1] = method == JS_UNDEF ? rt->getProp(iterable, rt->propSymIterator) : method;
  if (!rt->isCallable(roots[1]))
    rt->throwNotIterable(iterable);
  roots[1] = rt->call(roots[1], iterable, nullptr, 0);
  if (!isObjectLike(roots[1]))
    rt->throwTypeError("Result of the Symbol.iterator method is not an object");
  roots[2] = rt->getProp(roots[1], rt->propNext);
  JSSeqIter* const si = asNativeVal<JSSeqIter, NK_SEQ_ITER>(roots[1]);
  const bool plain = si && isPlainNext(si, roots[2]);  // steps without an object for the result
  volatile bool inItem = false;
  ErrFrame ef;
  rt->pushErrFrame(ef);
  if (setjmp(ef.env) != 0) {
    rt->errTop = ef.prev;
    if (inItem && !rt->execTimedOut)
      rt->closeIterator(roots[1], true);
    rt->throwVal(rt->thrownVal);
  }
  for (;;) {
    if (plain) {
      if ((roots[3] = seqIterStep(rt, si)) == JS_RET_SENTINEL) {
        roots[3] = JS_UNDEF;
        break;
      }
    } else {
      rt->checkStack();
      roots[3] = rt->call(roots[2], roots[1], nullptr, 0);
      if (!isObjectLike(roots[3]))
        rt->throwIterResult(roots[3]);
      if (isTruthy(rt->getProp(roots[3], rt->propDone)))
        break;
      roots[3] = rt->getProp(roots[3], rt->propValue);
    }
    inItem = true;
    fn(roots[3]);
    inItem = false;
  }
  rt->errTop = ef.prev;
  rt->gcTop = gf.prev;
}
void fillCollection(JSRuntime* rt, JSVal coll, JSVal items);
[[gnu::noinline, gnu::cold]] JSVal natMapCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natMapSet(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (auto* m = thisOf<JSMap, NK_MAP>(rt, th, "Map.prototype.set")) {
    if (!m->room())
      rt->throwRangeError("Map maximum size exceeded");
    JSVal k = n > 0 ? a[0] : JS_UNDEF, v = n > 1 ? a[1] : JS_UNDEF;
    m->set(k, v);
    if (isHeapVal(k) || isHeapVal(v))
      JSRuntime::wbObj(asPtr<JSObject>(th));
  }
  return th;
}
inline JSVal natMapGet(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* m = thisOf<JSMap, NK_MAP>(rt, th, "Map.prototype.get");
  int64_t idx = m->findIdx(n > 0 ? a[0] : JS_UNDEF);
  return idx >= 0 ? m->entries[(size_t)idx].second : JS_UNDEF;
}
inline JSVal natMapHas(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* m = thisOf<JSMap, NK_MAP>(rt, th, "Map.prototype.has");
  return (m->has(n > 0 ? a[0] : JS_UNDEF)) ? JS_TRUE : JS_FALSE;
}
inline JSVal natMapDelete(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* m = thisOf<JSMap, NK_MAP>(rt, th, "Map.prototype.delete");
  return (m->erase(n > 0 ? a[0] : JS_UNDEF)) ? JS_TRUE : JS_FALSE;
}
inline JSVal natMapClear(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (auto* m = thisOf<JSMap, NK_MAP>(rt, th, "Map.prototype.clear"))
    m->clear();
  return JS_UNDEF;
}
[[gnu::noinline, gnu::cold]] JSVal natMapGetOrInsert(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
[[gnu::noinline, gnu::cold]] JSVal natMapGetOrInsertComputed(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline JSVal natMapSize(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  auto* m = thisOf<JSMap, NK_MAP>(rt, th, "get Map.prototype.size");
  return fromNum((double)m->count);
}
JSVal mapEntriesArr(JSRuntime* rt, JSVal th);
inline JSVal mapIter(JSRuntime* rt, JSVal th, u8 mode, const char* name) {
  if (!asNativeVal<JSMap, NK_MAP>(th))
    rt->throwTypeError("Map.prototype." + std::string(name) + " called on incompatible receiver");
  return rt->makeSeqIter(th, mode, SIK_MAP);
}
inline JSVal natMapEntries(JSRuntime* rt, JSVal th, const JSVal*, u32) { return mapIter(rt, th, 2, "entries"); }
inline JSVal natMapKeys(JSRuntime* rt, JSVal th, const JSVal*, u32) { return mapIter(rt, th, 1, "keys"); }
inline JSVal natMapValues(JSRuntime* rt, JSVal th, const JSVal*, u32) { return mapIter(rt, th, 0, "values"); }
JSVal natMapForEach(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

JSVal natMapGroupBy(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

inline JSVal natSetCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  rt->maybeGC();
  JSObject* o = rt->newObject(0, rt->setProto);
  attachNative<JSSet, NK_SET>(o);
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  if (n && !isNullish(a[0]))
    fillCollection(rt, ov, a[0]);
  rt->gcTop = gf.prev;
  return ov;
}
inline JSVal natSetAdd(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (auto* s = thisOf<JSSet, NK_SET>(rt, th, "Set.prototype.add")) {
    if (!s->room())
      rt->throwRangeError("Set maximum size exceeded");
    JSVal v = n > 0 ? a[0] : JS_UNDEF;
    s->add(v);
    JSRuntime::wbObjVal(asPtr<JSObject>(th), v);
  }
  return th;
}
inline JSVal natSetHas(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* s = thisOf<JSSet, NK_SET>(rt, th, "Set.prototype.has");
  return (s->has(n > 0 ? a[0] : JS_UNDEF)) ? JS_TRUE : JS_FALSE;
}
inline JSVal natSetDelete(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* s = thisOf<JSSet, NK_SET>(rt, th, "Set.prototype.delete");
  return (s->erase(n > 0 ? a[0] : JS_UNDEF)) ? JS_TRUE : JS_FALSE;
}
inline JSVal natSetClear(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (auto* s = thisOf<JSSet, NK_SET>(rt, th, "Set.prototype.clear"))
    s->clear();
  return JS_UNDEF;
}
inline JSVal natSetSize(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  auto* s = thisOf<JSSet, NK_SET>(rt, th, "get Set.prototype.size");
  return fromNum((double)s->count);
}
inline JSVal setValuesArr(JSRuntime* rt, JSVal th) {
  JSArray* out = rt->newArray(0);
  if (auto* s = asNativeVal<JSSet, NK_SET>(th)) {
    rt->arrEnsure(out, s->count);
    for (u32 i = 0; i < s->entLen; i++)
      if (s->alive[i])
        rt->arrAppend(out, s->entries[i]);
  }
  return fromPtr(TAG_ARR, out);
}
inline JSVal setIter(JSRuntime* rt, JSVal th, u8 mode, const char* name) {
  if (!asNativeVal<JSSet, NK_SET>(th))
    rt->throwTypeError("Set.prototype." + std::string(name) + " called on incompatible receiver");
  return rt->makeSeqIter(th, mode, SIK_SET);
}
inline JSVal natSetValues(JSRuntime* rt, JSVal th, const JSVal*, u32) { return setIter(rt, th, 0, "values"); }
inline JSVal natSetEntries(JSRuntime* rt, JSVal th, const JSVal*, u32) { return setIter(rt, th, 2, "entries"); }
JSVal natSetForEach(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

JSVal natSetUnion(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natSetIntersection(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natSetDifference(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natSetSymmetricDifference(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natSetIsSubsetOf(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natSetIsSupersetOf(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natSetIsDisjointFrom(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

// --- Object.values / Object.entries / Object.fromEntries / Array.from ---

[[gnu::noinline, gnu::cold]] JSVal objectEnumOwnProps(JSRuntime* rt, const JSVal* a, u32 n, bool entries);
inline JSVal natObjectValues(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return objectEnumOwnProps(rt, a, n, false);
}
inline JSVal natObjectEntries(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return objectEnumOwnProps(rt, a, n, true);
}
JSVal natObjectFromEntries(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natObjectGroupBy(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natArrIter(JSRuntime* rt, JSVal th, const JSVal*, u32);
inline JSVal natTaIter(JSRuntime* rt, JSVal th, const JSVal*, u32);
inline JSVal natStrIter(JSRuntime* rt, JSVal th, const JSVal*, u32);
inline JSVal natMapIter(JSRuntime* rt, JSVal th, const JSVal*, u32);
inline JSVal natSetIter(JSRuntime* rt, JSVal th, const JSVal*, u32);
[[gnu::noinline, gnu::cold]] JSVal natArrayFrom(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

// --- Object Meta-API, Symbol, BigInt, WeakMap/WeakSet, ArrayBuffer/DataView, Proxy/Reflect ---

inline bool sameValEq(JSRuntime* rt, JSVal x, JSVal y) {
  if (isNum(x) && isNum(y)) {
    double dx = asNum(x), dy = asNum(y);
    if (std::isnan(dx) && std::isnan(dy))
      return true;
    if (dx == 0.0 && dy == 0.0)
      return vmF64Bits(dx) == vmF64Bits(dy);
    return dx == dy;
  }
  return rt->evalBin(B_SEQ, x, y) == JS_TRUE;
}
inline std::string briefText(JSRuntime* rt, JSVal v);
// A property descriptor; the caller of readPropDesc() holds the values
struct PropDesc {
  enum : u8 { kGet, kSet, kValue, kValues };
  JSVal v[kValues] = {JS_UNDEF, JS_UNDEF, JS_UNDEF};
  bool hasGet = false, hasSet = false, hasVal = false, hasW = false, hasEnum = false, hasConf = false, w = false, e = false, c = false;
};
void readPropDesc(JSRuntime* rt, JSVal from, PropDesc& d);
JSVal propDescObject(JSRuntime* rt, const PropDesc& d);
bool definePropertyAs(JSRuntime* rt, JSVal objVal, JSVal keyVal, const PropDesc& desc, bool throwOnFail);
[[gnu::noinline, gnu::cold]] bool definePropertyCore(JSRuntime* rt, JSVal objVal, JSVal keyVal, JSVal descVal, bool throwOnFail);
[[gnu::noinline, gnu::cold]] bool definePropertyAs(JSRuntime* rt, JSVal objVal, JSVal keyVal, const PropDesc& desc, bool throwOnFail);
inline bool defineArrAccessor(JSRuntime* rt, JSVal arr, JSVal key, JSVal fn, bool isSet) {
  PropDesc d;
  (isSet ? d.hasSet : d.hasGet) = d.hasEnum = d.hasConf = d.e = d.c = true;
  d.v[isSet ? PropDesc::kSet : PropDesc::kGet] = fn;
  return definePropertyAs(rt, arr, key, d, true);
}
inline JSVal natObjectDefineProperty(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 3)
    rt->throwTypeError(n && isObjectLike(a[0]) ? "Property description must be an object: undefined" : "Object.defineProperty called on non-object");
  if (!isObjectLike(a[0]))
    rt->throwTypeError("Object.defineProperty called on non-object");
  JSVal key = isObjectLike(a[1]) ? rt->propKeyToVal(rt->propKeyId(a[1])) : a[1];
  GcFrame gf{rt->gcTop, &key, 1};
  rt->gcTop = &gf;
  definePropertyCore(rt, a[0], key, a[2], true);
  rt->gcTop = gf.prev;
  return a[0];
}

JSVal makeDataDesc(JSRuntime* rt, JSVal val, bool w, bool e, bool c);
[[gnu::noinline, gnu::cold]] JSVal natObjectGetOwnPropDesc(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

JSVal natObjectGetOwnPropSyms(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal objectOwnKeys(JSRuntime* rt, JSVal v);

JSVal natObjectGetOwnPropDescs(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

[[gnu::noinline, gnu::cold]] void restrictProxy(JSRuntime* rt, JSVal proxy, bool frozen);
[[gnu::noinline, gnu::cold]] bool isProxyRestricted(JSRuntime* rt, JSVal proxy, bool frozen);
// ECMAScript, IsTypedArrayFixedLength
inline bool taFixedLength(const JSTypedArray* t) {
  return !(t->flags & TA_RESIZABLE) || (!(t->flags & TA_TRACKS) && asNative<JSArrayBuffer, NK_ARRAYBUFFER>(t->bufferObj)->shared);
}
JSVal objRestrictImpl(JSRuntime* rt, const JSVal* a, u32 n, u32 objFl, u32 arrFl, const char* proxyErr);
JSVal objIsRestrictedImpl(JSRuntime* rt, const JSVal* a, u32 n, bool frozen);
inline JSVal natObjectFreeze(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return objRestrictImpl(rt, a, n, OBJ_FROZEN | OBJ_SEALED, ARR_FROZEN | ARR_SEALED, "Cannot freeze proxy");
}
inline JSVal natObjectIsFrozen(JSRuntime* rt, JSVal, const JSVal* a, u32 n) { return objIsRestrictedImpl(rt, a, n, true); }
inline JSVal natObjectSeal(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return objRestrictImpl(rt, a, n, OBJ_SEALED, ARR_SEALED, "Cannot seal proxy");
}
inline JSVal natObjectIsSealed(JSRuntime* rt, JSVal, const JSVal* a, u32 n) { return objIsRestrictedImpl(rt, a, n, false); }
inline JSVal natObjectPreventExtensions(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return objRestrictImpl(rt, a, n, OBJ_NONEXT, ARR_NONEXT, "Proxy 'preventExtensions' trap returned falsy");
}
JSVal natObjectIsExtensible(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

// --- Global structuredClone(val) with Cycle Preservation ---
JSObject* newBufferOfSameMemory(JSRuntime* rt, JSObject* of);
JSVal structuredCloneRec(JSRuntime* rt, JSVal v, std::unordered_map<JSVal, JSVal>& seen);
JSVal natStructuredClone(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natObjectGetProto(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || isNullish(a[0]))
    rt->throwTypeError("Cannot convert undefined or null to object");
  return rt->getProtoVal(a[0]);
}
bool setProtoCore(JSRuntime* rt, JSVal objVal, JSVal protoVal, bool throwOnFail);
inline JSVal natObjectSetProto(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2)
    rt->throwTypeError("Object.setPrototypeOf requires 2 arguments");
  if (isNullish(a[0]))
    rt->throwTypeError("Object.setPrototypeOf called on null or undefined");
  setProtoCore(rt, a[0], a[1], true);
  return a[0];
}
inline JSVal natObjGetProtoAcc(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (isNullish(th))
    rt->throwTypeError("Cannot convert undefined or null to object");
  return natObjectGetProto(rt, JS_UNDEF, &th, 1);
}
inline JSVal natObjSetProtoAcc(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (isNullish(th))
    rt->throwTypeError("Cannot convert undefined or null to object");
  if (n > 0 && (a[0] == JS_NULL || isObjectLike(a[0])))
    setProtoCore(rt, th, a[0], true);
  return JS_UNDEF;
}
inline JSVal natObjectIs(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSVal x = n > 0 ? a[0] : JS_UNDEF, y = n > 1 ? a[1] : JS_UNDEF;
  if (isNum(x) && isNum(y)) {
    double dx = asNum(x), dy = asNum(y);
    if (std::isnan(dx) && std::isnan(dy))
      return JS_TRUE;
    if (dx == 0.0 && dy == 0.0)
      return vmF64Bits(dx) == vmF64Bits(dy) ? JS_TRUE : JS_FALSE;
    return dx == dy ? JS_TRUE : JS_FALSE;
  }
  return rt->evalBin(B_SEQ, x, y);
}

// --- Symbol Builtins ---
inline JSVal natSymCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  bool hasDesc = n > 0 && a[0] != JS_UNDEF;
  std::string desc = hasDesc ? rt->toText(a[0]) : "";
  return fromSym(rt->newSymbol(std::move(desc), hasDesc));
}
inline JSVal natSymFor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  std::string key = n > 0 ? rt->toText(a[0]) : "undefined";
  auto it = rt->symRegistry.find(key);
  if (it != rt->symRegistry.end())
    return fromSym(it->second);
  u32 id = rt->newSymbol(key, true);
  rt->symRegistry[key] = id;
  rt->symKeyById[id] = key;
  return fromSym(id);
}
inline JSVal natSymKeyFor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || !isSym(a[0]))
    rt->throwTypeError("Symbol.keyFor requires a symbol");
  auto it = rt->symKeyById.find(asSym(a[0]));
  return it != rt->symKeyById.end() ? fromPtr(TAG_STR, rt->newString(it->second)) : JS_UNDEF;
}
inline JSVal thisSymbol(JSRuntime* rt, JSVal th, const char* what) {
  const JSVal v = unwrapPrimBox(th);
  if (!isSym(v))
    rt->throwTypeError("Symbol.prototype" + std::string(what) + " requires that 'this' be a Symbol");
  return v;
}
inline JSVal natSymToString(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return fromPtr(TAG_STR, rt->newString(rt->toString(thisSymbol(rt, th, ".toString"))));
}
inline JSVal natSymValueOf(JSRuntime* rt, JSVal th, const JSVal*, u32) { return thisSymbol(rt, th, ".valueOf"); }
inline JSVal natSymToPrimitive(JSRuntime* rt, JSVal th, const JSVal*, u32) { return thisSymbol(rt, th, " [ @@toPrimitive ]"); }
inline JSVal natSymDescription(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSSymbol& s = rt->symbols[asSym(thisSymbol(rt, th, ".description"))];
  return s.hasDesc ? fromPtr(TAG_STR, rt->newString(s.desc)) : JS_UNDEF;
}

// --- BigInt Builtins ---
JSVal natBigIntWrapImpl(JSRuntime* rt, const JSVal* a, u32 n, bool isSigned);
template <bool Signed>
JSVal natBigIntWrapN(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return natBigIntWrapImpl(rt, a, n, Signed);
}
JSVal natBigIntCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natBigIntToString(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
[[gnu::noinline, gnu::cold]] JSVal natBigIntToLocaleString(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline JSVal natBigIntValueOf(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  JSVal pv = unwrapPrimBox(th);
  if (!isBigInt(pv))
    rt->throwTypeError("BigInt.prototype.valueOf requires that 'this' be a BigInt");
  return pv;
}

// --- WeakMap & WeakSet Builtins ---
[[gnu::noinline, gnu::cold]] JSVal natWeakMapCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
// Objects and the symbols that are not in the registry (ECMA-262 9.14)
inline bool canBeHeldWeakly(JSRuntime* rt, JSVal v) {
  if (isObjectLike(v))
    return true;
  if (!isSym(v))
    return false;
  const u32 id = asSym(v);
  const auto it = rt->symRegistry.find(rt->symbols[id].desc);
  return it == rt->symRegistry.end() || it->second != id;
}
inline JSVal natWeakMapSet(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* wm = thisOf<JSWeakMap, NK_WEAKMAP>(rt, th, "WeakMap.prototype.set");
  JSVal k = n > 0 ? a[0] : JS_UNDEF, v = n > 1 ? a[1] : JS_UNDEF;
  if (!canBeHeldWeakly(rt, k))
    rt->throwTypeError("Invalid value used as weak map key");
  wm->entries[k] = v;
  return th;
}
inline JSVal natWeakMapGet(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* wm = thisOf<JSWeakMap, NK_WEAKMAP>(rt, th, "WeakMap.prototype.get");
  if (n == 0 || !canBeHeldWeakly(rt, a[0]))
    return JS_UNDEF;
  auto fit = wm->entries.find(a[0]);
  return fit != wm->entries.end() ? fit->second : JS_UNDEF;
}
inline JSVal natWeakMapHas(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* wm = thisOf<JSWeakMap, NK_WEAKMAP>(rt, th, "WeakMap.prototype.has");
  return (n > 0 && canBeHeldWeakly(rt, a[0]) && wm->entries.count(a[0])) ? JS_TRUE : JS_FALSE;
}
inline JSVal natWeakMapDelete(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* wm = thisOf<JSWeakMap, NK_WEAKMAP>(rt, th, "WeakMap.prototype.delete");
  return (n > 0 && canBeHeldWeakly(rt, a[0]) && wm->entries.erase(a[0])) ? JS_TRUE : JS_FALSE;
}
[[gnu::noinline, gnu::cold]] JSVal natWeakMapGetOrInsert(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
[[gnu::noinline, gnu::cold]] JSVal natWeakMapGetOrInsertComputed(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natWeakSetCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natWeakSetAdd(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* ws = thisOf<JSWeakSet, NK_WEAKSET>(rt, th, "WeakSet.prototype.add");
  JSVal k = n > 0 ? a[0] : JS_UNDEF;
  if (!canBeHeldWeakly(rt, k))
    rt->throwTypeError("Invalid value used in weak set");
  ws->entries.insert(k);
  return th;
}
inline JSVal natWeakSetHas(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* ws = thisOf<JSWeakSet, NK_WEAKSET>(rt, th, "WeakSet.prototype.has");
  return (n > 0 && canBeHeldWeakly(rt, a[0]) && ws->entries.count(a[0])) ? JS_TRUE : JS_FALSE;
}
inline JSVal natWeakSetDelete(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* ws = thisOf<JSWeakSet, NK_WEAKSET>(rt, th, "WeakSet.prototype.delete");
  return (n > 0 && canBeHeldWeakly(rt, a[0]) && ws->entries.erase(a[0])) ? JS_TRUE : JS_FALSE;
}

// --- WeakRef & FinalizationRegistry Builtins ---
inline JSVal natWeakRefCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || !canBeHeldWeakly(rt, a[0]))
    rt->throwTypeError("WeakRef: invalid target");
  rt->maybeGC();
  JSObject* o = rt->newObject(0, rt->weakRefProto);
  attachNative<JSWeakRef, NK_WEAKREF>(o, JSWeakRef{a[0]});
  rt->liveWeakRefs.push_back(o);
  return fromPtr(TAG_OBJ, o);
}
inline JSVal natWeakRefDeref(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  auto* wr = asNativeVal<JSWeakRef, NK_WEAKREF>(th);
  if (!wr)
    rt->throwTypeError("WeakRef.prototype.deref called on incompatible receiver");
  return wr->target;
}
inline JSVal natFinRegCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  const JSVal cb = n ? rt->asFunc(a[0]) : JS_UNDEF;
  if (cb == JS_UNDEF)
    rt->throwTypeError("FinalizationRegistry: cleanup must be a function");
  rt->maybeGC();
  JSObject* o = rt->newObject(0, rt->finRegProto);
  attachNative<JSFinalizationReg, NK_FINALIZATION_REG>(o)->cleanupCb = cb;
  rt->liveFinRegs.push_back(o);
  return fromPtr(TAG_OBJ, o);
}
JSVal natFinRegRegister(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline JSVal natFinRegUnregister(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* fr = asNativeVal<JSFinalizationReg, NK_FINALIZATION_REG>(th);
  if (!fr)
    rt->throwTypeError("FinalizationRegistry.prototype.unregister called on incompatible receiver");
  JSVal token = n > 0 ? a[0] : JS_UNDEF;
  if (!canBeHeldWeakly(rt, token))
    rt->throwTypeError("FinalizationRegistry.prototype.unregister: invalid unregister token");
  return fr->unregister(token) ? JS_TRUE : JS_FALSE;
}

// --- ArrayBuffer & DataView Builtins (with ES2024 Resizable/Growable & transfer) ---
// Length and, in `max`, the maxByteLength for a new buffer; a negative `max` is none
inline double bufferLengths(JSRuntime* rt, const JSVal* a, u32 n, double& max) {
  const double len = toIndexNum(rt, n > 0 ? a[0] : JS_UNDEF, "Invalid array buffer length");
  const JSVal mv = n > 1 && isObjectLike(a[1]) ? rt->getProp(a[1], rt->internProp("maxByteLength")) : JS_UNDEF;
  max = mv == JS_UNDEF ? -1 : toIndexNum(rt, mv, "Invalid array buffer max length");
  if (mv != JS_UNDEF && len > max)
    rt->throwRangeError("Invalid array buffer max length");
  return len;
}
// The prototype comes from a new.target that is not the constructor, before there is memory for the bytes
template <bool Shared>
JSVal natBufferCtor(JSRuntime* rt, JSVal newTarget, const JSVal* a, u32 n) {
  double max;
  const double len = bufferLengths(rt, a, n, max);
  JSVal proto = JS_UNDEF;
  GcFrame gf{rt->gcTop, &proto, 1};
  rt->gcTop = &gf;
  if (newTarget != JS_UNDEF)
    proto = rt->protoOfNewTarget(newTarget, fromPtr(TAG_OBJ, Shared ? rt->sabProto : rt->abProto));
  if (std::max(len, max) > UINT32_MAX)
    rt->throwRangeError("Array buffer allocation failed");
  rt->maybeGC();
  JSVal ab = fromPtr(TAG_OBJ, rt->newArrayBuffer((u32)len, Shared, max >= 0, max >= 0 ? (u32)max : (u32)len));
  if (newTarget != JS_UNDEF)
    ab = rt->giveProto(ab, proto);
  rt->gcTop = gf.prev;
  return ab;
}
inline JSVal natAbCtor(JSRuntime* rt, JSVal newTarget, const JSVal* a, u32 n) { return natBufferCtor<false>(rt, newTarget, a, n); }
inline JSVal natAbIsView(JSRuntime*, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    return JS_FALSE;
  if (isTag(a[0], TAG_TYPED) || asNativeVal<JSDataView, NK_DATAVIEW>(a[0]))
    return JS_TRUE;
  return JS_FALSE;
}
template <bool Shared>
JSArrayBuffer* abThis(JSRuntime* rt, JSVal th) {
  auto* ab = asNativeVal<JSArrayBuffer, NK_ARRAYBUFFER>(th);
  if (!ab || ab->shared != Shared)
    rt->throwTypeError(Shared ? "Not a SharedArrayBuffer" : "Not an ArrayBuffer");
  if (ab->hostLength)
    rt->syncHostLengths();
  return ab;
}
template <bool Shared>
JSVal natAbByteLength(JSRuntime* rt, JSVal th, const JSVal*, u32) { return fromNum((double)abThis<Shared>(rt, th)->byteLen); }
template <bool Shared>
[[gnu::noinline, gnu::cold]] JSVal natAbMaxByteLength(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const auto* ab = abThis<Shared>(rt, th);
  return fromNum(ab->detached ? 0.0 : (double)ab->maxByteLen);
}
[[gnu::noinline, gnu::cold]] JSVal natAbResizable(JSRuntime* rt, JSVal th, const JSVal*, u32);
[[gnu::noinline, gnu::cold]] JSVal natAbDetached(JSRuntime* rt, JSVal th, const JSVal*, u32);
[[gnu::noinline, gnu::cold]] JSVal natAbResize(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
[[gnu::noinline, gnu::cold]] JSVal abTransferImpl(JSRuntime* rt, JSVal th, const JSVal* a, u32 n, bool toFixed);
[[gnu::noinline, gnu::cold]] JSVal natAbTransfer(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
[[gnu::noinline, gnu::cold]] JSVal natAbTransferToFixedLength(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
template <bool Shared>
JSVal natAbSlice(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* ab = abThis<Shared>(rt, th);
  if (ab->detached)
    rt->throwTypeError("Cannot slice a detached ArrayBuffer");
  const int64_t len = ab->byteLen;
  const int64_t s = n > 0 && a[0] != JS_UNDEF ? clampIdx(idxFromNum(rt->toNumberVal(a[0])), len) : 0;
  const int64_t e = n > 1 && a[1] != JS_UNDEF ? clampIdx(idxFromNum(rt->toNumberVal(a[1])), len) : len;
  const u32 cnt = e > s ? (u32)(e - s) : 0;
  JSVal out;
  if (const JSVal sp = speciesCtor(rt, th, Shared ? rt->sabCtor : rt->abCtor); sp == JS_UNDEF) {
    out = fromPtr(TAG_OBJ, rt->newArrayBuffer(cnt, Shared));
  } else {
    const JSVal arg = fromNum((double)cnt);
    out = rt->construct(sp, &arg, 1);
  }
  auto* to = asNativeVal<JSArrayBuffer, NK_ARRAYBUFFER>(out);
  if (!to || to->shared != Shared || to->detached || to == ab || to->data == ab->data || to->byteLen < cnt)
    rt->throwTypeError("The constructor of the species did not return another buffer of the length");
  if (ab->detached)  // by the code that ran, which can also have made it shorter
    rt->throwTypeError("Cannot slice a detached ArrayBuffer");
  if (const int64_t now = std::min<int64_t>(e, ab->byteLen) - s; now > 0)
    memcpy(to->data, ab->data + s, std::min((size_t)now, (size_t)cnt));
  return out;
}
inline JSVal natSabCtor(JSRuntime* rt, JSVal newTarget, const JSVal* a, u32 n) { return natBufferCtor<true>(rt, newTarget, a, n); }
[[gnu::noinline, gnu::cold]] JSVal natSabGrowable(JSRuntime* rt, JSVal th, const JSVal*, u32);
[[gnu::noinline, gnu::cold]] JSVal natSabGrow(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

// --- Atomics (backed by C11/__atomic_* sequential-consistency ops) ---
enum AtomicOpKind : u8 {
  AT_LOAD = 0,
  AT_STORE = 1,
  AT_ADD = 2,
  AT_SUB = 3,
  AT_AND = 4,
  AT_OR = 5,
  AT_XOR = 6,
  AT_EXCHANGE = 7,
  AT_CMPXCHG = 8,
};

// Not __atomic_fetch_and/or/xor: GCC 16.1 loses the operand when the result goes to the same variable
template <class T, class Fn>
T atomicUpdate(T* p, Fn next) {
  T old = __atomic_load_n(p, __ATOMIC_SEQ_CST);
  while (!__atomic_compare_exchange_n(p, &old, (T)next(old), true, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
  }
  return old;
}
template <class T>
T execAtomicPrim(T* p, AtomicOpKind op, T val, T rep) {
  switch (op) {
  case AT_LOAD: return __atomic_load_n(p, __ATOMIC_SEQ_CST);
  case AT_STORE: __atomic_store_n(p, val, __ATOMIC_SEQ_CST); return val;
  case AT_ADD: return __atomic_fetch_add(p, val, __ATOMIC_SEQ_CST);
  case AT_SUB: return __atomic_fetch_sub(p, val, __ATOMIC_SEQ_CST);
  case AT_AND: return atomicUpdate(p, [&](T old) { return old & val; });
  case AT_OR: return atomicUpdate(p, [&](T old) { return old | val; });
  case AT_XOR: return atomicUpdate(p, [&](T old) { return old ^ val; });
  case AT_EXCHANGE: return __atomic_exchange_n(p, val, __ATOMIC_SEQ_CST);
  case AT_CMPXCHG: {
    T expected = val;
    __atomic_compare_exchange_n(p, &expected, rep, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return expected;
  }
  }
  return T{};
}

inline JSTypedArray* atomicsArray(JSRuntime* rt, JSVal v) {
  if (!isTag(v, TAG_TYPED))
    rt->throwTypeError("Atomics requires an integer TypedArray");
  if (asPtr<JSTypedArray>(v)->flags & TA_OOB)
    rt->throwTypeError("Cannot perform an operation of Atomics on a detached or out-of-bounds ArrayBuffer");
  return asPtr<JSTypedArray>(v);
}
inline size_t atomicsIndex(JSRuntime* rt, const JSTypedArray* t, JSVal v) {
  rt->syncHostLengths();
  const u32 len = t->len;
  const double d = toIndexNum(rt, v, "Atomics index out of range");
  if (d >= len)
    rt->throwRangeError("Atomics index out of range");
  return (size_t)d;
}
// After conversions, which can have changed the buffer
inline void atomicsAgain(JSRuntime* rt, const JSTypedArray* t, size_t idx) {
  atomicsArray(rt, fromPtr(TAG_TYPED, const_cast<JSTypedArray*>(t)));
  if (idx >= t->len)
    rt->throwRangeError("Atomics index out of range");
}
JSVal runAtomicsOp(JSRuntime* rt, AtomicOpKind op, const JSVal* a, u32 n);
template <AtomicOpKind Op>
JSVal natAtomicsOp(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return runAtomicsOp(rt, Op, a, n);
}
inline JSVal natAtomicsIsLockFree(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  int32_t sz = n > 0 ? toInt32(fromNum(rt->toNumberVal(a[0]))) : 0;
  return (sz == 1 || sz == 2 || sz == 4 || sz == 8) ? JS_TRUE : JS_FALSE;
}
[[gnu::noinline, gnu::cold]] const void* validateAtomicsWaitTarget(JSRuntime* rt, const JSVal* a, u32 n,
                                                                          bool requireShared, JSTypedArray*& outTa,
                                                                          size_t& outIdx, bool& isShared);
[[gnu::noinline, gnu::cold]] bool atomicsMatchesExpected(JSRuntime* rt, JSTypedArray* t, size_t idx,
                                                                JSVal expVal);
[[gnu::noinline, gnu::cold]] JSVal natAtomicsWait(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
[[gnu::noinline, gnu::cold]] JSVal natAtomicsWaitTimeoutCb(JSRuntime* rt, JSVal, const JSVal*, u32);
[[gnu::noinline, gnu::cold]] JSVal natAtomicsWaitAsync(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
[[gnu::noinline, gnu::cold]] JSVal natAtomicsNotify(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
[[gnu::noinline, gnu::cold]] JSVal natAtomicsPause(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natDvCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natTaBuffer(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (!isTag(th, TAG_TYPED))
    rt->throwTypeError("TypedArray.prototype.buffer requires a TypedArray");
  return fromPtr(TAG_OBJ, rt->getTypedBuffer(asPtr<JSTypedArray>(th)));
}
inline JSVal natTaByteLength(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (!isTag(th, TAG_TYPED))
    rt->throwTypeError("TypedArray.prototype.byteLength requires a TypedArray");
  JSTypedArray* t = asPtr<JSTypedArray>(th);
  return fromNum((double)t->len * taElemSize(t->kind));
}
inline JSVal natTaByteOffset(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (!isTag(th, TAG_TYPED))
    rt->throwTypeError("TypedArray.prototype.byteOffset requires a TypedArray");
  JSTypedArray* t = asPtr<JSTypedArray>(th);
  return fromNum((double)t->byteOffset);
}
inline JSVal natTaLength(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (!isTag(th, TAG_TYPED))
    rt->throwTypeError("TypedArray.prototype.length requires a TypedArray");
  return fromNum((double)asPtr<JSTypedArray>(th)->len);
}
inline JSVal natTaToStringTag(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (!isTag(th, TAG_TYPED))
    return JS_UNDEF;
  static constexpr const char* kNames[12] = {
      "Float64Array", "Int32Array", "Uint8Array", "Float32Array",
      "Uint32Array", "Int16Array", "Uint16Array", "Int8Array",
      "BigInt64Array", "BigUint64Array", "Float16Array", "Uint8ClampedArray"};
  u32 k = asPtr<JSTypedArray>(th)->kind;
  return fromPtr(TAG_STR, rt->newString(k < 12u ? kNames[k] : "TypedArray", true));
}
inline JSDataView* dvThis(JSRuntime* rt, JSVal th) {
  auto* dv = asNativeVal<JSDataView, NK_DATAVIEW>(th);
  if (!dv)
    rt->throwTypeError("Not a DataView");
  return dv;
}
inline JSDataView* dvInBounds(JSRuntime* rt, JSDataView* dv) {
  if (dv->oob)
    rt->throwTypeError("The DataView is out of the bounds of its buffer, or this is detached");
  return dv;
}
inline JSVal natDvBuffer(JSRuntime* rt, JSVal th, const JSVal*, u32) { return fromPtr(TAG_OBJ, dvThis(rt, th)->bufferObj); }
inline JSVal natDvByteOffset(JSRuntime* rt, JSVal th, const JSVal*, u32) { return fromNum((double)dvThis(rt, th)->byteOffset); }
inline JSVal natDvByteLength(JSRuntime* rt, JSVal th, const JSVal*, u32) { return fromNum((double)dvThis(rt, th)->byteLen); }
inline bool hostIsLittleEndian() {
  uint16_t x = 1;
  return *(uint8_t*)&x == 1;
}
inline constexpr const char* kDvRange = "Offset is outside the bounds of the DataView";
// The bytes at an index, after all conversions: these can have changed the buffer
inline uint8_t* dvBytes(JSRuntime* rt, JSDataView* dv, double at, size_t sz) {
  if (at + (double)sz > dvInBounds(rt, dv)->byteLen)
    rt->throwRangeError(kDvRange);
  return dv->data + (size_t)at;
}
inline void copyEndian(void* dst, const void* src, size_t sz, bool le) {
  memcpy(dst, src, sz);
  if (sz > 1 && le != hostIsLittleEndian())
    std::reverse((uint8_t*)dst, (uint8_t*)dst + sz);
}
template <class T>
T dvGet(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSDataView* dv = dvThis(rt, th);
  const double at = toIndexNum(rt, n > 0 ? a[0] : JS_UNDEF, kDvRange);
  T v{};
  copyEndian(&v, dvBytes(rt, dv, at, sizeof(T)), sizeof(T), n > 1 && isTruthy(a[1]));
  return v;
}
// `bits` converts the value, which may run code
template <class T, class Conv>
JSVal dvSet(JSRuntime* rt, JSVal th, const JSVal* a, u32 n, Conv bits) {
  JSDataView* dv = dvThis(rt, th);
  const double at = toIndexNum(rt, n > 0 ? a[0] : JS_UNDEF, kDvRange);
  const T v = bits(n > 1 ? a[1] : JS_UNDEF);
  copyEndian(dvBytes(rt, dv, at, sizeof(T)), &v, sizeof(T), n > 2 && isTruthy(a[2]));
  return JS_UNDEF;
}
template <class T>
JSVal dvGetImpl(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return fromNum((double)dvGet<T>(rt, th, a, n)); }
template <class T>
JSVal dvSetImpl(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return dvSet<T>(rt, th, a, n, [&](JSVal v) {
    const double d = rt->toNumberVal(v);
    if constexpr (std::is_floating_point_v<T>)
      return (T)d;
    else
      return (T)toInt32(fromNum(d));
  });
}
template <bool Signed>
JSVal dvGetBig64Impl(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const uint64_t u = dvGet<uint64_t>(rt, th, a, n);
  return rt->newBigInt(Signed ? VmBigInt::fromI64((int64_t)u) : VmBigInt::fromU64(u));
}
inline JSVal natDvGetFloat16(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return fromNum(vmF16ToF64(dvGet<uint16_t>(rt, th, a, n))); }
inline JSVal natDvSetFloat16(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return dvSet<uint16_t>(rt, th, a, n, [&](JSVal v) { return vmF64ToF16(rt->toNumberVal(v)); });
}
inline JSVal natDvSetBig64(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return dvSet<uint64_t>(rt, th, a, n, [&](JSVal v) { return (uint64_t)bigFromVal(rt->toBigIntValue(v)).toI64(); });
}

// --- Proxy & Reflect Builtins ---
JSVal natProxyCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natProxyRevokeFn(JSRuntime* rt, JSVal, const JSVal*, u32);
JSVal natProxyRevocable(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
bool isConstructorVal(const JSRuntime* rt, JSVal v);
JSVal natReflectConstruct(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natReflectGetProtoOf(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || !isObjectLike(a[0]))
    rt->throwTypeError("Reflect.getPrototypeOf called on non-object");
  return natObjectGetProto(rt, JS_UNDEF, a, 1);
}
inline JSVal natReflectSetProtoOf(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2 || !isObjectLike(a[0]))
    rt->throwTypeError("Reflect.setPrototypeOf called on non-object");
  return setProtoCore(rt, a[0], a[1], false) ? JS_TRUE : JS_FALSE;
}
inline JSVal natReflectIsExtensible(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || !isObjectLike(a[0]))
    rt->throwTypeError("Reflect.isExtensible called on non-object");
  return natObjectIsExtensible(rt, JS_UNDEF, a, 1);
}
JSVal natReflectPreventExtensions(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natReflectGetOwnPropDesc(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2 || !isObjectLike(a[0]))
    rt->throwTypeError("Reflect.getOwnPropertyDescriptor called on non-object");
  return natObjectGetOwnPropDesc(rt, JS_UNDEF, a, 2);
}
inline JSVal natReflectDefineProperty(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 3 || !isObjectLike(a[0]))
    rt->throwTypeError("Reflect.defineProperty called on non-object");
  if (!isObjectLike(a[2]))
    rt->throwTypeError("Property description must be an object");
  return definePropertyCore(rt, a[0], a[1], a[2], false) ? JS_TRUE : JS_FALSE;
}
JSVal natReflectGet(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
bool setOnReceiver(JSRuntime* rt, JSVal key, JSVal val, JSVal rec);
bool ordinarySet(JSRuntime* rt, JSVal target, JSVal key, JSVal val, JSVal rec);
inline JSVal natReflectSet(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2 || !isObjectLike(a[0]))
    rt->throwTypeError("Reflect.set called on non-object");
  JSVal val = n > 2 ? a[2] : JS_UNDEF, rec = n > 3 ? a[3] : a[0];
  const JSVal key = isSym(a[1]) ? a[1] : fromPtr(TAG_STR, rt->newString(rt->toString(a[1])));
  return rt->setWithReceiver(a[0], key, val, rec) ? JS_TRUE : JS_FALSE;
}
inline JSVal natReflectHas(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2 || !isObjectLike(a[0]))
    rt->throwTypeError("Reflect.has called on non-object");
  return rt->evalBin(B_IN, a[1], a[0]);
}
inline JSVal natReflectDel(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2 || !isObjectLike(a[0]))
    rt->throwTypeError("Reflect.deleteProperty called on non-object");
  return rt->delElem(a[0], a[1]);
}
inline JSVal natReflectApply(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 3)
    rt->throwTypeError("Reflect.apply requires 3 arguments");
  JSVal target = a[0], thisArg = a[1];
  OnFrame<std::vector<JSVal>> args(rt);
  argsFromArrayLike(rt, a[2], args);
  GcFrame gf{rt->gcTop, args.data(), args.size()};
  rt->gcTop = &gf;
  JSVal r = rt->call(target, thisArg, args.empty() ? nullptr : args.data(), (u32)args.size());
  rt->gcTop = gf.prev;
  return r;
}
inline JSVal natReflectOwnKeys(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || !isObjectLike(a[0]))
    rt->throwTypeError("Reflect.ownKeys called on non-object");
  return objectOwnKeys(rt, a[0]);
}

// --- Builtin Iterators & Generator Prototype ---

// Fulfills the promise of the request that an asynchronous generator answers. Often only what waits for it refers to it
inline JSVal JSRuntime::settleRequest(JSGenObj* gp, JSVal val, bool done) {
  if (JSObject* rp = std::exchange(gp->promiseObj, nullptr)) {
    JSVal root = fromPtr(TAG_OBJ, rp);
    GcFrame gf{gcTop, &root, 1};
    gcTop = &gf;
    resolvePromise(rp, makeIterResult(val, done));
    gcTop = gf.prev;
  }
  return JS_UNDEF;
}

JSVal seqIterStep(JSRuntime* rt, JSSeqIter* si);
template <u8 ExpectedKind>
JSVal natSeqIterNext(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  JSSeqIter* si = asNativeVal<JSSeqIter, NK_SEQ_ITER>(th);
  if (!si || si->kind != ExpectedKind)
    rt->throwTypeError("Iterator.prototype.next called on incompatible receiver");
  const JSVal v = seqIterStep(rt, si);
  return v == JS_RET_SENTINEL ? rt->makeIterResult(JS_UNDEF, true) : rt->makeIterResult(v, false);
}
// Whether `next` of a built-in iterator is the own one, so that seqIterStep() does the same
inline bool isPlainNext(const JSSeqIter* si, JSVal next) {
  const JSNativeFn fn = isTag(next, TAG_FUNC) ? asPtr<JSClosure>(next)->native : nullptr;
  return fn == (si->kind == SIK_ARRAY    ? natSeqIterNext<SIK_ARRAY>
                : si->kind == SIK_STRING ? natSeqIterNext<SIK_STRING>
                : si->kind == SIK_MAP    ? natSeqIterNext<SIK_MAP>
                : si->kind == SIK_SET    ? natSeqIterNext<SIK_SET>
                : si->kind == SIK_PARAMS ? natSeqIterNext<SIK_PARAMS>
                                         : nullptr);
}
// Whether the iterators of that prototype still have their own next()
inline bool hasPlainNext(JSObject* proto, JSNativeFn next, u32 pid, const JSRuntime* rt) {
  JSVal v = JS_UNDEF;
  return proto && rt->objGetOwn(proto, pid, v) && nativeOf(v) == next;
}
inline JSVal natSelfIter(JSRuntime*, JSVal th, const JSVal*, u32) { return th; }

inline JSVal natAsyncWrapResult(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  bool done = rt->curNativeCl->upvals[0]->val == JS_TRUE;
  return rt->makeIterResult(n > 0 ? a[0] : JS_UNDEF, done);
}
JSVal natPromiseResolve(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natPromiseReject(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
// A promise rejected with the error of f(), undefined if it has none
template <class Fn>
JSVal rejectedBy(JSRuntime* rt, Fn&& f) {
  GcFrame* const top = rt->gcTop;
  ErrFrame ef;
  rt->pushErrFrame(ef);
  if (setjmp(ef.env) == 0) {
    f();
    rt->errTop = ef.prev;
    return JS_UNDEF;
  }
  rt->errTop = ef.prev;
  rt->gcTop = top;
  return natPromiseReject(rt, fromPtr(TAG_FUNC, rt->promiseCtor), &rt->thrownVal, 1);
}
// A value of the sync iterator that is a rejected promise ends the iteration, upvalue: the iterator
inline JSVal natAsyncCloseSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSVal reason = n > 0 ? a[0] : JS_UNDEF;
  GcFrame gf{rt->gcTop, &reason, 1};
  rt->gcTop = &gf;
  rt->closeIterator(rt->curNativeCl->upvals[0]->val, true);
  rt->throwVal(reason);
}
JSVal natAsyncFromSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

inline JSVal JSRuntime::makeArrayIter(JSVal src, u8 mode) {
  u8 kind = (isTag(src, TAG_STR) && mode == 0) ? SIK_STRING : SIK_ARRAY;
  return makeSeqIter(src, mode, kind);
}

inline JSVal natArrIter(JSRuntime* rt, JSVal th, const JSVal*, u32);
inline JSVal natTaIter(JSRuntime* rt, JSVal th, const JSVal*, u32);
inline JSVal natStrIter(JSRuntime* rt, JSVal th, const JSVal*, u32);

inline JSVal natTaIter(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  taThis(rt, th, "values");
  return rt->makeSeqIter(th, 0, SIK_ARRAY);
}
inline JSVal natArrIter(JSRuntime* rt, JSVal th, const JSVal*, u32) { return rt->makeSeqIter(isTag(th, TAG_STR) ? th : arrThis(rt, th, "values"), 0, SIK_ARRAY); }
inline JSVal natStrIter(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (isNullish(th))
    rt->throwTypeError("String.prototype[Symbol.iterator] requires that 'this' not be null or undefined");
  JSVal sv = isTag(th, TAG_STR) ? th : fromPtr(TAG_STR, rt->newString(rt->toString(th)));
  return rt->makeSeqIter(sv, 0, SIK_STRING);
}
inline JSVal natMapIter(JSRuntime* rt, JSVal th, const JSVal*, u32) { return mapIter(rt, th, 2, "entries"); }
inline JSVal natSetIter(JSRuntime* rt, JSVal th, const JSVal*, u32) { return setIter(rt, th, 0, "values"); }

// --- ES2025 Iterator Helpers (Iterator.from + Iterator.prototype.*) ---
inline JSVal natIterHelperNext(JSRuntime* rt, JSVal th, const JSVal*, u32);
inline JSVal iterHelperStep(JSRuntime* rt, JSVal self, JSIterHelper* h);
JSVal iterStepValue(JSRuntime* rt, JSVal iter, JSVal next, bool wanted = true);
// Runs f(); an error that leaves it closes the iterator
template <class Fn>
void closingOnError(JSRuntime* rt, JSVal iter, Fn&& f) {
  const size_t below = rt->openIters.size();
  rt->noteOpenIter(iter);
  f();
  rt->openIters.resize(below);
}
inline JSVal iterReturnMethod(JSRuntime* rt, JSVal iter) { return rt->getProp(iter, rt->propReturn); }
// GetIteratorFlattenable (7.4.12)
inline JSVal getIteratorFlattenable(JSRuntime* rt, JSVal obj, bool allowStrings, const char* who) {
  if (!isObjectLike(obj) && !(allowStrings && isTag(obj, TAG_STR)))
    rt->throwTypeError(std::string(who) + " called on non-object");
  const JSVal method = rt->getProp(obj, rt->propSymIterator);
  if (isNullish(method))
    return obj;
  const JSVal it = rt->call(method, obj, nullptr, 0);
  if (!isObjectLike(it))
    rt->throwNotIterable(obj);
  return it;
}
JSVal makeIterHelper(JSRuntime* rt, JSIterHelper::Kind kind, JSVal iter, JSVal fn, double count);
JSVal iterHelperBody(JSRuntime* rt, JSVal self, JSIterHelper* h);
// Runs f() as the code of a helper: it is at its end when an error leaves it, see throwVal()
template <class Fn>
void runIterHelper(JSRuntime* rt, JSVal self, JSIterHelper* h, Fn&& f) {
  if (h->state == JSIterHelper::Running)
    rt->throwTypeError("Generator is already running");
  rt->checkStack();
  GcFrame gf{rt->gcTop, &self, 1};
  rt->gcTop = &gf;
  const size_t below = rt->openIters.size();
  rt->noteOpenIter(self);
  rt->openIters.back().helper = true;
  h->state = JSIterHelper::Running;
  h->state = f();
  rt->openIters.resize(below);
  rt->gcTop = gf.prev;
  if (h->state == JSIterHelper::Done)
    h->iter = h->next = h->fn = h->inner = h->innerNext = JS_UNDEF;
}
inline JSVal iterHelperStep(JSRuntime* rt, JSVal self, JSIterHelper* h) {
  JSVal v = JS_RET_SENTINEL;
  if (h->state != JSIterHelper::Done)
    runIterHelper(rt, self, h, [&] { return (v = iterHelperBody(rt, self, h)) == JS_RET_SENTINEL ? JSIterHelper::Done : JSIterHelper::Ready; });
  return v;
}
inline JSIterHelper* iterHelperThis(JSRuntime* rt, JSVal th, bool wrap, const char* name) {
  auto* h = asNativeVal<JSIterHelper, NK_ITER_HELPER>(th);
  if (!h || (h->kind == JSIterHelper::Wrap) != wrap)
    rt->throwTypeError(std::string("Method ") + (wrap ? "%WrapForValidIteratorPrototype%." : "Iterator Helper.prototype.") + name + " called on incompatible receiver " + rt->shownText(th));
  return h;
}
inline JSVal natIterHelperNext(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSVal v = iterHelperStep(rt, th, iterHelperThis(rt, th, false, "next"));
  return v == JS_RET_SENTINEL ? rt->makeIterResult(JS_UNDEF, true) : rt->makeIterResult(v, false);
}
JSVal natIterHelperReturn(JSRuntime* rt, JSVal th, const JSVal*, u32);
// An iterator from Iterator.from() passes on what the one of the program gives
inline JSVal natIterWrapNext(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSIterHelper* const h = iterHelperThis(rt, th, true, "next");
  return rt->call(h->next, h->iter, nullptr, 0);
}
inline JSVal natIterWrapReturn(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSVal it = iterHelperThis(rt, th, true, "return")->iter, fn = iterReturnMethod(rt, it);
  return isNullish(fn) ? rt->makeIterResult(JS_UNDEF, true) : rt->call(fn, it, nullptr, 0);
}
inline JSVal natReStrIterNext(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const auto* st = asNativeVal<JSIterState, NK_ITER_STATE>(th);
  if (!st)
    rt->throwTypeError("Method RegExp String Iterator.prototype.next called on incompatible receiver " + rt->shownText(th));
  return rt->call(st->next, th, a, n);
}
JSVal natPromiseResolve(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
// Iterator.prototype[Symbol.dispose] and %AsyncIteratorPrototype%[Symbol.asyncDispose]
inline JSVal natIterDispose(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSVal fn = iterReturnMethod(rt, th);
  if (!isNullish(fn))
    rt->call(fn, th, nullptr, 0);
  return JS_UNDEF;
}
JSVal natAsyncIterDispose(JSRuntime* rt, JSVal th, const JSVal*, u32);
inline bool inheritsIterProto(JSRuntime* rt, JSVal v) {
  if (!isTag(v, TAG_OBJ))
    return false;
  JSVal cur = v, iterP = fromPtr(TAG_OBJ, rt->iterProto);
  for (u32 proxies = 0; isObjectLike(cur);) {
    cur = rt->nextProto(cur, proxies);
    if (cur == iterP)
      return true;
  }
  return false;
}
// Iterator.prototype[Symbol.toStringTag]: scripts older than Iterator give objects that inherit from it a tag by assignment
inline JSVal natIterTagGet(JSRuntime* rt, JSVal, const JSVal*, u32) { return fromPtr(TAG_STR, rt->newString("Iterator")); }
inline JSVal natIterCtorGet(JSRuntime* rt, JSVal, const JSVal*, u32) { return rt->curNativeCl->upvals[0]->val; }
JSVal setBelowIterProto(JSRuntime* rt, JSVal th, u32 pid, JSVal v);
inline JSVal natIterTagSet(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return setBelowIterProto(rt, th, rt->propSymToStringTag, n ? a[0] : JS_UNDEF); }
inline JSVal natIterCtorSet(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return setBelowIterProto(rt, th, rt->propConstructor, n ? a[0] : JS_UNDEF); }
inline JSVal natIteratorCtor(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (!isTag(th, TAG_FUNC) || asPtr<JSClosure>(th) == rt->iteratorCtor)
    rt->throwTypeError("Abstract class Iterator cannot be directly constructed");
  JSObject* proto = rt->iterProto;
  JSVal pv = rt->getProp(th, rt->propPrototype);
  if (isTag(pv, TAG_OBJ))
    proto = asPtr<JSObject>(pv);
  return fromPtr(TAG_OBJ, rt->newObject(0, proto));
}
inline JSVal natIteratorFrom(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSVal it = getIteratorFlattenable(rt, n ? a[0] : JS_UNDEF, true, "Iterator.from");
  GcFrame gf{rt->gcTop, &it, 1};
  rt->gcTop = &gf;
  const JSVal res = makeIterHelper(rt, JSIterHelper::Wrap, it, JS_UNDEF, 0.0);
  rt->gcTop = gf.prev;
  return inheritsIterProto(rt, it) ? it : res;
}
JSVal natIteratorConcat(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline void iterThis(JSRuntime* rt, JSVal th, const char* name) {
  if (!isObjectLike(th))
    rt->throwTypeError(std::string("Iterator.prototype.") + name + " called on non-object");
}
// The function of a method of Iterator.prototype; the iterator is closed if it is none
inline JSVal iterCallback(JSRuntime* rt, JSVal th, const JSVal* a, u32 n, const char* name) {
  iterThis(rt, th, name);
  const JSVal fn = n ? rt->asFunc(a[0]) : JS_UNDEF;
  if (fn == JS_UNDEF)
    closingOnError(rt, th, [&] { rt->throwNotCallable(n ? a[0] : JS_UNDEF, false); });
  return fn;
}
inline double iterLimit(JSRuntime* rt, JSVal th, const JSVal* a, u32 n, const char* name) {
  iterThis(rt, th, name);
  double d = 0.0;
  closingOnError(rt, th, [&] {
    const JSVal v = n ? a[0] : JS_UNDEF;
    d = std::trunc(rt->toNumberVal(v));
    if (!(d >= 0.0) || (d > 9007199254740991.0 && !std::isinf(d)))
      rt->throwRangeError(rt->shownText(v) + (d >= 0.0 ? " is too large" : " must be positive"));
  });
  return d;
}
inline JSVal natIterMap(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return makeIterHelper(rt, JSIterHelper::Map, th, iterCallback(rt, th, a, n, "map"), 0.0); }
inline JSVal natIterFilter(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return makeIterHelper(rt, JSIterHelper::Filter, th, iterCallback(rt, th, a, n, "filter"), 0.0); }
inline JSVal natIterFlatMap(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return makeIterHelper(rt, JSIterHelper::FlatMap, th, iterCallback(rt, th, a, n, "flatMap"), 0.0); }
inline JSVal natIterTake(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return makeIterHelper(rt, JSIterHelper::Take, th, JS_UNDEF, iterLimit(rt, th, a, n, "take")); }
inline JSVal natIterDrop(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return makeIterHelper(rt, JSIterHelper::Drop, th, JS_UNDEF, iterLimit(rt, th, a, n, "drop")); }
inline JSVal natIterToArray(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  iterThis(rt, th, "toArray");
  JSVal roots[3] = {th, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  roots[1] = rt->getProp(th, rt->propNext);
  roots[2] = fromPtr(TAG_ARR, rt->newArray(0));
  for (JSVal v; (v = iterStepValue(rt, th, roots[1])) != JS_RET_SENTINEL;)
    rt->arrAppend(asPtr<JSArray>(roots[2]), v);
  rt->gcTop = gf.prev;
  return roots[2];
}
// Calls fn with each value and its index, until use(result, value) says that it is enough: then the iterator is closed
template <class Use>
void forEachStep(JSRuntime* rt, JSVal th, JSVal fn, Use&& use) {
  JSVal roots[4] = {th, fn, JS_UNDEF, JS_UNDEF};  // next, value
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  roots[2] = rt->getProp(th, rt->propNext);
  for (double idx = 0.0; (roots[3] = iterStepValue(rt, th, roots[2])) != JS_RET_SENTINEL; idx++) {
    bool enough = false;
    closingOnError(rt, th, [&] {
      const JSVal args[2] = {roots[3], fromNum(idx)};
      enough = use(rt->call(fn, JS_UNDEF, args, 2), roots[3]);
    });
    if (enough) {
      rt->closeIterator(th, false);
      break;
    }
  }
  rt->gcTop = gf.prev;
}
inline JSVal natIterForEach(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  forEachStep(rt, th, iterCallback(rt, th, a, n, "forEach"), [](JSVal, JSVal) { return false; });
  return JS_UNDEF;
}
inline JSVal natIterSome(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  bool found = false;
  forEachStep(rt, th, iterCallback(rt, th, a, n, "some"), [&](JSVal res, JSVal) { return found = isTruthy(res); });
  return found ? JS_TRUE : JS_FALSE;
}
inline JSVal natIterEvery(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  bool failed = false;
  forEachStep(rt, th, iterCallback(rt, th, a, n, "every"), [&](JSVal res, JSVal) { return failed = !isTruthy(res); });
  return failed ? JS_FALSE : JS_TRUE;
}
JSVal natIterFind(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natIterReduce(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

// --- ES2026 DisposableStack & AsyncDisposableStack ---
inline JSDisposableStack* requireDispStack(JSRuntime* rt, JSVal th, bool expectAsync) {
  auto* ds = asNativeVal<JSDisposableStack, NK_DISPOSABLE_STACK>(th);
  if (!ds || ds->isAsync != expectAsync)
    rt->throwTypeError(expectAsync ? "Expected an AsyncDisposableStack" : "Expected a DisposableStack");
  return ds;
}
inline JSVal makeSuppressedErr(JSRuntime* rt, JSVal err, JSVal suppressed) {
  JSVal a[3] = {err, suppressed, fromPtr(TAG_STR, rt->newString("An error was suppressed during disposal."))};
  return natSuppressedErrorCtor(rt, JS_UNDEF, a, 3);
}
inline JSVal natDispStackCtor(JSRuntime* rt, JSVal, const JSVal*, u32) {
  JSObject* o = rt->newObject(0, rt->dispStackProto);
  attachNative<JSDisposableStack, NK_DISPOSABLE_STACK>(o, JSDisposableStack{{}, false, false});
  return fromPtr(TAG_OBJ, o);
}
inline JSVal natAsyncDispStackCtor(JSRuntime* rt, JSVal, const JSVal*, u32) {
  JSObject* o = rt->newObject(0, rt->asyncDispStackProto);
  attachNative<JSDisposableStack, NK_DISPOSABLE_STACK>(o, JSDisposableStack{{}, false, true});
  return fromPtr(TAG_OBJ, o);
}
inline JSVal natDispStackDisposed(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  auto* ds = asNativeVal<JSDisposableStack, NK_DISPOSABLE_STACK>(th);
  if (!ds)
    rt->throwTypeError("Expected a DisposableStack");
  return ds->disposed ? JS_TRUE : JS_FALSE;
}
JSVal dispUseImpl(JSRuntime* rt, JSVal th, const JSVal* a, u32 n, bool isAsync);
inline JSVal natDispUse(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return dispUseImpl(rt, th, a, n, false); }
inline JSVal natAsyncDispUse(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return dispUseImpl(rt, th, a, n, true); }
inline JSVal dispAdoptImpl(JSRuntime* rt, JSVal th, const JSVal* a, u32 n, bool isAsync) {
  auto* ds = requireDispStack(rt, th, isAsync);
  if (ds->disposed)
    rt->throwRefError("DisposableStack has already been disposed");
  JSVal val = n > 0 ? a[0] : JS_UNDEF;
  JSVal fn = n > 1 ? a[1] : JS_UNDEF;
  if (!rt->isCallable(fn))
    rt->throwTypeError("onDispose must be a function");
  ds->stack.push_back(JSDisposableStack::Entry{val, fn, true, isAsync});
  JSRuntime::wbObj(asPtr<JSObject>(th));
  return val;
}
inline JSVal natDispAdopt(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return dispAdoptImpl(rt, th, a, n, false); }
inline JSVal natAsyncDispAdopt(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return dispAdoptImpl(rt, th, a, n, true); }
inline JSVal dispDeferImpl(JSRuntime* rt, JSVal th, const JSVal* a, u32 n, bool isAsync) {
  auto* ds = requireDispStack(rt, th, isAsync);
  if (ds->disposed)
    rt->throwRefError("DisposableStack has already been disposed");
  JSVal fn = n > 0 ? a[0] : JS_UNDEF;
  if (!rt->isCallable(fn))
    rt->throwTypeError("onDispose must be a function");
  ds->stack.push_back(JSDisposableStack::Entry{JS_UNDEF, fn, false, isAsync});
  JSRuntime::wbObj(asPtr<JSObject>(th));
  return JS_UNDEF;
}
inline JSVal natDispDefer(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return dispDeferImpl(rt, th, a, n, false); }
inline JSVal natAsyncDispDefer(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return dispDeferImpl(rt, th, a, n, true); }
inline JSVal dispMoveImpl(JSRuntime* rt, JSVal th, bool isAsync) {
  auto* ds = requireDispStack(rt, th, isAsync);
  if (ds->disposed)
    rt->throwRefError("DisposableStack has already been disposed");
  JSObject* no = rt->newObject(0, isAsync ? rt->asyncDispStackProto : rt->dispStackProto);
  attachNative<JSDisposableStack, NK_DISPOSABLE_STACK>(no, JSDisposableStack{std::move(ds->stack), false, isAsync});
  ds->stack.clear();
  ds->disposed = true;
  return fromPtr(TAG_OBJ, no);
}
inline JSVal natDispMove(JSRuntime* rt, JSVal th, const JSVal*, u32) { return dispMoveImpl(rt, th, false); }
inline JSVal natAsyncDispMove(JSRuntime* rt, JSVal th, const JSVal*, u32) { return dispMoveImpl(rt, th, true); }
void disposeSyncStack(JSRuntime* rt, JSVal th, bool initHasErr, JSVal initErr);
inline JSVal natDispDispose(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  disposeSyncStack(rt, th, false, JS_UNDEF);
  return JS_UNDEF;
}
inline JSVal natDispDisposeWithErr(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  disposeSyncStack(rt, th, true, n > 0 ? a[0] : JS_UNDEF);
  return JS_UNDEF;
}
// AsyncDisposableStack LIFO sequential promise driver
JSVal natPromiseResolve(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
void asyncDispPump(JSRuntime* rt, JSObject* outP, JSArray* items, u32 idx, bool hasErr, JSVal curErr);
inline JSVal natAsyncDispOk(JSRuntime* rt, JSVal, const JSVal*, u32) {
  JSClosure* cl = rt->curNativeCl;
  asyncDispPump(rt, asPtr<JSObject>(cl->upvals[0]->val), asPtr<JSArray>(cl->upvals[1]->val),
                (u32)asNum(cl->upvals[2]->val), cl->upvals[3]->val == JS_TRUE, cl->upvals[4]->val);
  return JS_UNDEF;
}
inline JSVal natAsyncDispRej(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSClosure* cl = rt->curNativeCl;
  JSVal ne = n > 0 ? a[0] : JS_UNDEF;
  bool hasErr = cl->upvals[3]->val == JS_TRUE;
  JSVal curErr = hasErr ? makeSuppressedErr(rt, ne, cl->upvals[4]->val) : ne;
  asyncDispPump(rt, asPtr<JSObject>(cl->upvals[0]->val), asPtr<JSArray>(cl->upvals[1]->val),
                (u32)asNum(cl->upvals[2]->val), true, curErr);
  return JS_UNDEF;
}
void asyncDispPump(JSRuntime* rt, JSObject* outP, JSArray* items, u32 initIdx, bool initHasErr, JSVal initErr);
JSVal disposeAsyncStackImpl(JSRuntime* rt, JSVal th, bool hasPrevErr, JSVal prevErr);
inline JSVal natAsyncDispDispose(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return disposeAsyncStackImpl(rt, th, false, JS_UNDEF);
}
inline JSVal natAsyncDispDisposeWithErr(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return disposeAsyncStackImpl(rt, th, true, n > 0 ? a[0] : JS_UNDEF);
}

// next(), return() and throw() of generators
template <ResumeKind Kind>
JSVal natGenResume(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* gp = asNativeVal<JSGenObj, NK_GEN>(th);
  if (!gp || gp->isAsyncGen)
    rt->throwTypeError("Not a generator");
  return rt->stepGen(asPtr<JSObject>(th), Kind, n > 0 ? a[0] : JS_UNDEF);
}
// Those of async generators reject
template <ResumeKind Kind>
JSVal natAsyncGenResume(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* gp = asNativeVal<JSGenObj, NK_GEN>(th);
  if (!gp || !gp->isAsyncGen)
    return rejectedBy(rt, [&] { rt->throwTypeError("Not an async generator"); });
  return rt->enqueueAsyncGen(asPtr<JSObject>(th), Kind, n > 0 ? a[0] : JS_UNDEF);
}

// --- Promise, Microtask Queue & Timers ---

inline JSVal natPromiseResolveFn(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSClosure* cl = rt->curNativeCl;
  if (cl->upvals[1]->val == JS_TRUE)
    return JS_UNDEF;
  cl->upvals[1]->val = JS_TRUE;
  rt->resolvePromise(asPtr<JSObject>(cl->upvals[0]->val), n > 0 ? a[0] : JS_UNDEF);
  return JS_UNDEF;
}
inline JSVal natPromiseRejectFn(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSClosure* cl = rt->curNativeCl;
  if (cl->upvals[1]->val == JS_TRUE)
    return JS_UNDEF;
  cl->upvals[1]->val = JS_TRUE;
  rt->rejectPromise(asPtr<JSObject>(cl->upvals[0]->val), n > 0 ? a[0] : JS_UNDEF);
  return JS_UNDEF;
}

JSVal natPromiseThen(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline std::pair<JSVal, JSVal> makeResolveRejectPair(JSRuntime* rt, JSObject* pObj) {
  Upval* settled = rt->newUpval(JS_FALSE);
  Upval* pUv = rt->newUpval(fromPtr(TAG_OBJ, pObj));
  JSClosure* resCl = rt->newClosure(nullptr, natPromiseResolveFn, 2);
  resCl->upvals[0] = pUv;
  resCl->upvals[1] = settled;
  JSClosure* rejCl = rt->newClosure(nullptr, natPromiseRejectFn, 2);
  rejCl->upvals[0] = pUv;
  rejCl->upvals[1] = settled;
  resCl->nativeLen = rejCl->nativeLen = 1;
  return {fromPtr(TAG_FUNC, resCl), fromPtr(TAG_FUNC, rejCl)};
}

inline JSObject* JSRuntime::newPromise() {
  maybeGC();
  JSObject* o = newObject(slowSetShapeFor(rootShapeForProto(promiseProto)), promiseProto);
  o->cap = 0;
  o->flags |= OBJ_NATIVE | OBJ_PACKED;
  o->nativeKind = NK_PROMISE;
  o->nativeData = new (o->inlineSlots) JSPromise;
  return o;
}

inline void JSRuntime::enqueueMicrotask(Microtask& mt) {
  if (mt.alsSnap == JS_UNDEF && alsContext != JS_UNDEF)
    mt.alsSnap = alsContext;
  microtasks.push_back(std::move(mt));
}

inline Microtask& JSRuntime::newJob(JobKind kind, JSVal fn, JSVal arg) {
  Microtask& mt = microtasks.add();
  mt.kind = kind;
  mt.state = 0;
  mt.fn = fn;
  mt.arg = arg;
  mt.onFulfilled = mt.onRejected = JS_UNDEF;
  mt.alsSnap = alsContext;
  mt.child = nullptr;
  return mt;
}

// The jobs of a promise that has got its result
inline void JSRuntime::settleReactions(JSPromise* pr) {
  pr->forEachReaction([&](JobKind kind, JSObject* child, JSVal onFulfilled, JSVal onRejected, JSVal alsSnap) { addReactionJob(pr, child, onFulfilled, onRejected, alsSnap, kind); });
  pr->dropReactions();
}
inline void JSRuntime::addReactionJob(const JSPromise* pr, JSObject* child, JSVal onFulfilled, JSVal onRejected, JSVal als, JobKind kind) {
  Microtask& mt = microtasks.add();
  mt.kind = kind;
  mt.state = pr->state;
  mt.fn = JS_UNDEF;
  mt.arg = pr->result;
  mt.onFulfilled = onFulfilled;
  mt.onRejected = onRejected;
  mt.alsSnap = als;
  mt.child = child;
}

inline JSVal JSRuntime::promiseThen(JSObject* pObj, JSVal onFulfilled, JSVal onRejected) {
  JSVal roots[3] = {fromPtr(TAG_OBJ, pObj), onFulfilled, onRejected};
  GcFrame gf{gcTop, roots, 3};
  gcTop = &gf;
  JSObject* child = newPromise();
  JSVal fFn = asFunc(onFulfilled);
  JSVal rFn = asFunc(onRejected);
  addReaction(pObj, child, fFn, rFn, alsContext);
  gcTop = gf.prev;
  return fromPtr(TAG_OBJ, child);
}

inline void JSRuntime::runEventLoop() {
  syncHostLengths();
  runEventLoopTier1();
}

JSVal natPromiseCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natPromCapExec(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  rt->curNativeCl->upvals[0]->val = n > 0 ? a[0] : JS_UNDEF;
  JSRuntime::wbUpvalVal(rt->curNativeCl->upvals[0], rt->curNativeCl->upvals[0]->val);
  rt->curNativeCl->upvals[1]->val = n > 1 ? a[1] : JS_UNDEF;
  JSRuntime::wbUpvalVal(rt->curNativeCl->upvals[1], rt->curNativeCl->upvals[1]->val);
  return JS_UNDEF;
}
void newPromiseOf(JSRuntime* rt, JSVal ctor, JSVal* out);
// Whether a static method of Promise works for a class that extends it
inline bool isPromiseClass(JSRuntime* rt, JSVal th) { return th != JS_UNDEF && th != fromPtr(TAG_FUNC, rt->promiseCtor) && isConstructorVal(rt, th); }
// NewPromiseCapability (ECMA-262 27.2.1.5) for `this` of a static method: promise, resolve and reject
inline void newCapability(JSRuntime* rt, JSVal ctor, JSVal* out, const char* method) {
  if (ctor != fromPtr(TAG_FUNC, rt->promiseCtor)) {
    if (!isObjectLike(ctor))
      rt->throwTypeError(std::string("Promise.") + method + " called on non-object");
    if (!isConstructorVal(rt, ctor))
      rt->throwTypeError(rt->toString(ctor) + " is not a constructor");
    return newPromiseOf(rt, ctor, out);
  }
  JSObject* p = rt->newPromise();
  out[0] = fromPtr(TAG_OBJ, p);
  std::tie(out[1], out[2]) = makeResolveRejectPair(rt, p);
}
JSVal natPromSpeciesFwd(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
[[gnu::noinline, gnu::cold]] JSVal natPromiseThen(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
// Calls the method `then`, which a class can have of its own
inline JSVal callThen(JSRuntime* rt, JSVal th, JSVal onF, JSVal onR) {
  const JSVal fns[2] = {onF, onR};
  const JSVal then = rt->getProp(th, rt->propThen);
  return isTag(then, TAG_FUNC) && asPtr<JSClosure>(then)->native == natPromiseThen ? natPromiseThen(rt, th, fns, 2) : rt->call(then, th, fns, 2);
}
inline JSVal natPromiseCatch(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return callThen(rt, th, JS_UNDEF, n > 0 ? a[0] : JS_UNDEF);
}
[[gnu::noinline, gnu::cold]] JSVal promiseOfClass(JSRuntime* rt, JSVal th, JSVal v, bool isRej);
JSVal natPromiseResolve(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
// Promise.resolve() of scripts: without a class there is nothing to make
inline JSVal natPromiseResolveOf(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (!isObjectLike(th))
    rt->throwTypeError("PromiseResolve called on non-object");
  if (th != fromPtr(TAG_FUNC, rt->promiseCtor) && !isConstructorVal(rt, th) &&
      !(n && asNativeVal<JSPromise, NK_PROMISE>(a[0]) && rt->getProp(a[0], rt->propConstructor) == th))
    rt->throwTypeError(rt->toString(th) + " is not a constructor");
  return natPromiseResolve(rt, th, a, n);
}
JSVal natPromiseReject(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline JSVal natFinReturnVal(JSRuntime* rt, JSVal, const JSVal*, u32) {
  return rt->curNativeCl->upvals[0]->val;
}
inline JSVal natFinThrowErr(JSRuntime* rt, JSVal, const JSVal*, u32) {
  rt->throwVal(rt->curNativeCl->upvals[0]->val);
}
// The two functions of finally(), upvalues: the callback and the constructor (ECMA-262 27.2.5.3)
template <bool Rejected>
JSVal natFinally(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  const JSClosure* cl = rt->curNativeCl;
  JSVal roots[4] = {cl->upvals[1]->val, n > 0 ? a[0] : JS_UNDEF, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  roots[2] = rt->call(cl->upvals[0]->val, JS_UNDEF, nullptr, 0);
  roots[2] = natPromiseResolve(rt, roots[0], &roots[2], 1);
  JSClosure* const after = rt->newClosure(nullptr, Rejected ? natFinThrowErr : natFinReturnVal, 1);
  roots[3] = fromPtr(TAG_FUNC, after);
  after->upvals[0] = rt->newUpval(roots[1]);
  const JSVal r = callThen(rt, roots[2], roots[3], JS_UNDEF);
  rt->gcTop = gf.prev;
  return r;
}
JSVal natPromiseFinally(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

// The error of Promise.any(); `errors` is rooted by the caller
inline JSVal allRejected(JSRuntime* rt, JSVal errors) {
  JSVal err = rt->newErrorObj("AggregateError", "All promises were rejected");
  GcFrame gf{rt->gcTop, &err, 1};
  rt->gcTop = &gf;
  rt->setHiddenProp(asPtr<JSObject>(err), rt->internProp("errors"), errors);
  rt->gcTop = gf.prev;
  return err;
}
// Promise.all(), allSettled(), any() and race() (ECMA-262 27.2.4)
enum class Join : u8 { All,
                       Settled,
                       Any,
                       Race };
// An item has its result: that goes into the list, and the last one settles the promise.
// Cells: index or -1 after the first call, list, number of items to come, function that takes the list
template <Join K, bool Ok>
JSVal natJoinStep(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSClosure* cl = rt->curNativeCl;
  const double at = asNum(cl->upvals[0]->val);
  if (at < 0)
    return JS_UNDEF;
  cl->upvals[0]->val = fromNum(-1.0);
  JSVal roots[2] = {n > 0 ? a[0] : JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  if (K == Join::Settled) {
    JSObject* entry = rt->newObject(0, rt->objProto);
    roots[1] = fromPtr(TAG_OBJ, entry);
    rt->setObjProp(entry, rt->internProp("status"), fromPtr(TAG_STR, rt->internLitStr(Ok ? "fulfilled" : "rejected")));
    rt->setObjProp(entry, rt->internProp(Ok ? "value" : "reason"), roots[0]);
    roots[0] = roots[1];
  }
  JSArray* list = asPtr<JSArray>(cl->upvals[1]->val);
  list->data[(u32)at] = roots[0];
  list->flags |= arrValFlags(roots[0]);
  JSRuntime::wbArrVal(list, roots[0]);
  const double rest = asNum(cl->upvals[2]->val) - 1.0;
  cl->upvals[2]->val = fromNum(rest);
  JSVal res = JS_UNDEF;
  if (rest == 0.0) {
    roots[0] = cl->upvals[1]->val;
    roots[1] = cl->upvals[3]->val;
    if (K == Join::Any)
      roots[0] = allRejected(rt, roots[0]);
    res = rt->call(roots[1], JS_UNDEF, roots, 1);
  }
  rt->gcTop = gf.prev;
  return res;
}
template <Join K>
JSVal natPromiseJoin(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  enum { CTOR, PROMISE, RESOLVE, REJECT, ITER, MAKE, LIST, REST, DONE, ITEM, ON_OK, ON_BAD, N_ROOTS };
  JSVal roots[N_ROOTS];
  std::fill(roots, roots + N_ROOTS, JS_UNDEF);
  roots[CTOR] = th;
  roots[ITER] = n > 0 ? a[0] : JS_UNDEF;
  GcFrame gf{rt->gcTop, roots, N_ROOTS};
  rt->gcTop = &gf;
  newCapability(rt, th, roots + PROMISE, K == Join::All ? "all" : K == Join::Settled ? "allSettled" : K == Join::Any ? "any" : "race");
  const bool own = th == fromPtr(TAG_FUNC, rt->promiseCtor);
  ErrFrame ef;
  rt->pushErrFrame(ef);
  if (setjmp(ef.env) != 0) {
    rt->errTop = ef.prev;
    if (rt->execTimedOut)
      rt->throwVal(rt->thrownVal);
    roots[ITEM] = rt->thrownVal;
    rt->call(roots[REJECT], JS_UNDEF, roots + ITEM, 1);
    rt->gcTop = gf.prev;
    return roots[PROMISE];
  }
  roots[MAKE] = rt->getProp(th, rt->internProp("resolve"));
  if (!rt->isCallable(roots[MAKE]))
    rt->throwTypeError("Promise resolve or reject function is not callable");
  const bool ownMake = own && nativeOf(roots[MAKE]) == natPromiseResolveOf;
  if (K != Join::Race) {
    roots[LIST] = fromPtr(TAG_UPVAL, rt->newUpval(fromPtr(TAG_ARR, rt->newArray(0))));
    roots[REST] = fromPtr(TAG_UPVAL, rt->newUpval(fromNum(1.0)));
    roots[DONE] = fromPtr(TAG_UPVAL, rt->newUpval(roots[K == Join::Any ? REJECT : RESOLVE]));
  } else {
    roots[ON_OK] = roots[RESOLVE];
    roots[ON_BAD] = roots[REJECT];
  }
  auto list = [&] { return asPtr<JSArray>(asPtr<Upval>(roots[LIST])->val); };
  auto step = [&](JSNativeFn fn, Upval* at) {
    JSVal held = fromPtr(TAG_UPVAL, at);
    GcFrame gfAt{rt->gcTop, &held, 1};
    rt->gcTop = &gfAt;
    JSClosure* cl = rt->newClosure(nullptr, fn, 4);
    cl->upvals[0] = at;
    for (u32 k = 0; k < 3; k++)
      cl->upvals[k + 1] = asPtr<Upval>(roots[LIST + k]);
    rt->gcTop = gfAt.prev;
    return fromPtr(TAG_FUNC, cl);
  };
  double i = 0;
  forEachItem(rt, roots[ITER], [&](JSVal item) {
    roots[ITEM] = item;
    if (K != Join::Race)
      rt->arrAppend(list(), JS_UNDEF);
    roots[ITEM] = ownMake ? natPromiseResolve(rt, th, roots + ITEM, 1) : rt->call(roots[MAKE], th, roots + ITEM, 1);
    if (K != Join::Race) {
      roots[ON_OK] = roots[ON_BAD] = JS_UNDEF;
      Upval* at = rt->newUpval(fromNum(i++));
      roots[ON_OK] = K == Join::Any ? roots[RESOLVE] : step(natJoinStep<K, true>, at);
      roots[ON_BAD] = K == Join::All ? roots[REJECT] : step(natJoinStep<K, false>, K == Join::Any ? at : asPtr<JSClosure>(roots[ON_OK])->upvals[0]);
      Upval* rest = asPtr<Upval>(roots[REST]);
      rest->val = fromNum(asNum(rest->val) + 1.0);
    }
    const JSVal then = rt->getProp(roots[ITEM], rt->propThen);
    if (own && nativeOf(then) == natPromiseThen && asNativeVal<JSPromise, NK_PROMISE>(roots[ITEM]) &&
        rt->peekProp(asPtr<JSObject>(roots[ITEM]), rt->propConstructor) == th)
      rt->addReaction(asPtr<JSObject>(roots[ITEM]), nullptr, roots[ON_OK], roots[ON_BAD], rt->alsContext);  // nobody sees its result
    else
      rt->call(then, roots[ITEM], roots + ON_OK, 2);
  });
  if (K != Join::Race) {
    Upval* rest = asPtr<Upval>(roots[REST]);
    rest->val = fromNum(asNum(rest->val) - 1.0);
    if (asNum(rest->val) == 0.0) {
      roots[ITEM] = fromPtr(TAG_ARR, list());
      if (K == Join::Any)
        rt->throwVal(allRejected(rt, roots[ITEM]));
      rt->call(roots[RESOLVE], JS_UNDEF, roots + ITEM, 1);
    }
  }
  rt->errTop = ef.prev;
  rt->gcTop = gf.prev;
  return roots[PROMISE];
}
JSVal natPromiseWithResolvers(JSRuntime* rt, JSVal th, const JSVal*, u32);
JSVal natPromiseTry(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

// --- URI Encoding/Decoding, Base64 (atob/btoa), TextEncoder/TextDecoder, URL/URLSearchParams ---

inline bool isUriUnescaped(unsigned char c, bool fullUri) {
  if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
      c == '-' || c == '_' || c == '.' || c == '!' || c == '~' || c == '*' || c == '\'' || c == '(' || c == ')')
    return true;
  if (fullUri && (c == ';' || c == ',' || c == '/' || c == '?' || c == ':' || c == '@' || c == '&' || c == '=' ||
                  c == '+' || c == '$' || c == '#'))
    return true;
  return false;
}
std::string uriEncodeImpl(JSRuntime* rt, std::string_view s, bool fullUri);
std::string uriDecodeImpl(JSRuntime* rt, std::string_view s, bool fullUri);
inline JSVal natEncodeURI(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  std::string s = n > 0 ? rt->toText(a[0]) : "undefined";
  return fromPtr(TAG_STR, rt->newString(uriEncodeImpl(rt, s, true)));
}
inline JSVal natDecodeURI(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  std::string s = n > 0 ? rt->toText(a[0]) : "undefined";
  return fromPtr(TAG_STR, rt->newString(uriDecodeImpl(rt, s, true)));
}
inline JSVal natEncodeURIComponent(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  std::string s = n > 0 ? rt->toText(a[0]) : "undefined";
  return fromPtr(TAG_STR, rt->newString(uriEncodeImpl(rt, s, false)));
}
inline JSVal natDecodeURIComponent(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  std::string s = n > 0 ? rt->toText(a[0]) : "undefined";
  return fromPtr(TAG_STR, rt->newString(uriDecodeImpl(rt, s, false)));
}

JSVal natBtoa(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natAtob(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

// TextEncoder & TextDecoder
inline JSVal natTextEncoderCtor(JSRuntime* rt, JSVal, const JSVal*, u32) {
  JSObject* o = rt->newObject(0, rt->textEncoderProto);
  attachNative<JSTextEncoder, NK_TEXT_ENCODER>(o);
  return fromPtr(TAG_OBJ, o);
}
inline JSVal natTextEncEncoding(JSRuntime* rt, JSVal, const JSVal*, u32) {
  return fromPtr(TAG_STR, rt->newString("utf-8"));
}
inline JSVal natTextEncEncode(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  std::string s = (n > 0 && a[0] != JS_UNDEF) ? rt->toText(a[0]) : "";
  vmReplaceHalves(s);
  JSTypedArray* u8 = rt->newTypedArray(TA_U8, (u32)s.size());
  if (!s.empty())
    memcpy(u8->data, s.data(), s.size());
  return fromPtr(TAG_TYPED, u8);
}
JSVal natTextEncEncodeInto(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natTextDecoderCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natTextDecEncoding(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  auto* td = asNativeVal<JSTextDecoder, NK_TEXT_DECODER>(th);
  return fromPtr(TAG_STR, rt->newString(td ? td->encoding : "utf-8"));
}
inline JSVal natTextDecFatal(JSRuntime*, JSVal th, const JSVal*, u32) {
  auto* td = asNativeVal<JSTextDecoder, NK_TEXT_DECODER>(th);
  return (td && td->fatal) ? JS_TRUE : JS_FALSE;
}
JSVal natTextDecDecode(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

// URL & URLSearchParams (backed by shared examples/vm/vm_url.h)
inline std::string formUrlDecode(std::string_view sv) {
  std::string out;
  vmUrlPercentDecode(sv, out, true, false);
  return vmDecodeUtf8(out);
}
void parseQueryIntoParams(JSUrlParams& up, std::string_view q);
inline std::string serializeParams(const JSUrlParams& up) {
  std::string out;
  for (size_t i = 0; i < up.entries.size(); i++) {
    if (i)
      out.push_back('&');
    out += vmUrlEncodeForm(up.entries[i].first, true);
    out.push_back('=');
    out += vmUrlEncodeForm(up.entries[i].second, true);
  }
  return out;
}
inline void syncParamsToUrl(JSUrlParams& up) {
  if (!up.parentUrl)
    return;
  if (auto* u = asNative<JSUrl, NK_URL>(up.parentUrl)) {
    std::string s = serializeParams(up);
    u->hasQuery = !s.empty();
    u->query = std::move(s);
  }
}
inline JSUrlParams* requireUrlParams(JSRuntime* rt, JSVal th) {
  auto* up = asNativeVal<JSUrlParams, NK_URL_PARAMS>(th);
  if (!up)
    rt->throwTypeError("URLSearchParams method called on incompatible receiver");
  return up;
}
[[gnu::noinline, gnu::cold]] JSVal natUrlParamsCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natUrlParamsGet(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* up = requireUrlParams(rt, th);
  std::string k = n > 0 ? rt->toUsv(a[0]) : "undefined";
  for (const auto& kv : up->entries)
    if (kv.first == k)
      return fromPtr(TAG_STR, rt->newString(kv.second));
  return JS_NULL;
}
JSVal natUrlParamsGetAll(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natUrlParamsSet(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline JSVal natUrlParamsAppend(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* up = requireUrlParams(rt, th);
  std::string k = n > 0 ? rt->toUsv(a[0]) : "undefined";
  std::string v = n > 1 ? rt->toUsv(a[1]) : "undefined";
  up->entries.push_back({std::move(k), std::move(v)});
  syncParamsToUrl(*up);
  return JS_UNDEF;
}
inline JSVal natUrlParamsDelete(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* up = requireUrlParams(rt, th);
  std::string k = n > 0 ? rt->toUsv(a[0]) : "undefined";
  bool matchVal = n > 1 && a[1] != JS_UNDEF;
  std::string v = matchVal ? rt->toUsv(a[1]) : "";
  auto it = std::remove_if(up->entries.begin(), up->entries.end(), [&](const auto& kv) {
    return kv.first == k && (!matchVal || kv.second == v);
  });
  up->entries.erase(it, up->entries.end());
  syncParamsToUrl(*up);
  return JS_UNDEF;
}
inline JSVal natUrlParamsHas(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* up = requireUrlParams(rt, th);
  std::string k = n > 0 ? rt->toUsv(a[0]) : "undefined";
  bool matchVal = n > 1 && a[1] != JS_UNDEF;
  std::string v = matchVal ? rt->toUsv(a[1]) : "";
  for (const auto& kv : up->entries)
    if (kv.first == k && (!matchVal || kv.second == v))
      return JS_TRUE;
  return JS_FALSE;
}
JSVal natUrlParamsSort(JSRuntime* rt, JSVal th, const JSVal*, u32);
inline JSVal natUrlParamsToString(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return fromPtr(TAG_STR, rt->newString(serializeParams(*requireUrlParams(rt, th))));
}
inline JSVal natUrlParamsSize(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return fromNum((double)requireUrlParams(rt, th)->entries.size());
}
template <u8 Mode>
JSVal natUrlParamsIter(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  requireUrlParams(rt, th);
  return rt->makeSeqIter(th, Mode, SIK_PARAMS);
}
JSVal natUrlParamsForEach(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

inline VmUrl::ToAscii urlToAscii(JSRuntime* rt) { return rt->hostNameToAscii ? rt->hostNameToAscii : utf8::host_to_ascii; }
inline void updateUrlParams(JSUrl& u) {
  if (u.paramsObj)
    if (auto* up = asNative<JSUrlParams, NK_URL_PARAMS>(u.paramsObj))
      parseQueryIntoParams(*up, u.query);
}
inline JSUrl* requireUrl(JSRuntime* rt, JSVal th) {
  auto* u = asNativeVal<JSUrl, NK_URL>(th);
  if (!u)
    rt->throwTypeError("URL method called on incompatible receiver");
  return u;
}
[[gnu::noinline, gnu::cold]] bool tryParseUrlArgs(JSRuntime* rt, const JSVal* a, u32 n, JSUrl& out);
[[gnu::noinline, gnu::cold]] JSVal makeUrlObjFromParts(JSRuntime* rt, JSUrl&& parsed);
[[gnu::noinline, gnu::cold]] JSVal natUrlCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
[[gnu::noinline, gnu::cold]] JSVal natUrlCanParse(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
[[gnu::noinline, gnu::cold]] JSVal natUrlParse(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natUrlGetProtocol(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSUrl* u = requireUrl(rt, th);
  return fromPtr(TAG_STR, rt->newString(u->scheme + ":"));
}
inline JSVal natUrlSetProtocol(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSUrl* u = requireUrl(rt, th);
  const std::string_view v = strView(asPtr<JSString>(toStrVal(rt, n > 0 ? a[0] : JS_UNDEF)));
  u->setProtocol(v, urlToAscii(rt));
  return JS_UNDEF;
}
inline JSVal natUrlGetUsername(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSUrl* u = requireUrl(rt, th);
  return fromPtr(TAG_STR, rt->newString(u->username));
}
inline JSVal natUrlSetUsername(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSUrl* u = requireUrl(rt, th);
  const std::string_view v = strView(asPtr<JSString>(toStrVal(rt, n > 0 ? a[0] : JS_UNDEF)));
  u->setUsername(v);
  return JS_UNDEF;
}
inline JSVal natUrlGetPassword(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSUrl* u = requireUrl(rt, th);
  return fromPtr(TAG_STR, rt->newString(u->password));
}
inline JSVal natUrlSetPassword(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSUrl* u = requireUrl(rt, th);
  const std::string_view v = strView(asPtr<JSString>(toStrVal(rt, n > 0 ? a[0] : JS_UNDEF)));
  u->setPassword(v);
  return JS_UNDEF;
}
inline JSVal natUrlGetHostname(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSUrl* u = requireUrl(rt, th);
  return fromPtr(TAG_STR, rt->newString(u->host));
}
inline JSVal natUrlSetHostname(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSUrl* u = requireUrl(rt, th);
  const std::string_view v = strView(asPtr<JSString>(toStrVal(rt, n > 0 ? a[0] : JS_UNDEF)));
  u->setHost(v, urlToAscii(rt), true);
  return JS_UNDEF;
}
inline JSVal natUrlGetHost(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSUrl* u = requireUrl(rt, th);
  return fromPtr(TAG_STR, rt->newString(u->hostPort()));
}
inline JSVal natUrlSetHost(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSUrl* u = requireUrl(rt, th);
  const std::string_view v = strView(asPtr<JSString>(toStrVal(rt, n > 0 ? a[0] : JS_UNDEF)));
  u->setHost(v, urlToAscii(rt), false);
  return JS_UNDEF;
}
inline JSVal natUrlGetPort(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSUrl* u = requireUrl(rt, th);
  return fromPtr(TAG_STR, rt->newString(u->port));
}
inline JSVal natUrlSetPort(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSUrl* u = requireUrl(rt, th);
  const std::string_view v = strView(asPtr<JSString>(toStrVal(rt, n > 0 ? a[0] : JS_UNDEF)));
  u->setPort(v, urlToAscii(rt));
  return JS_UNDEF;
}
inline JSVal natUrlGetPathname(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSUrl* u = requireUrl(rt, th);
  return fromPtr(TAG_STR, rt->newString(u->pathname()));
}
inline JSVal natUrlSetPathname(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSUrl* u = requireUrl(rt, th);
  const std::string_view v = strView(asPtr<JSString>(toStrVal(rt, n > 0 ? a[0] : JS_UNDEF)));
  u->setPathname(v, urlToAscii(rt));
  return JS_UNDEF;
}
inline JSVal natUrlGetSearch(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSUrl* u = requireUrl(rt, th);
  return fromPtr(TAG_STR, rt->newString(u->query.empty() ? std::string() : "?" + u->query));
}
inline JSVal natUrlSetSearch(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSUrl* u = requireUrl(rt, th);
  const std::string_view v = strView(asPtr<JSString>(toStrVal(rt, n > 0 ? a[0] : JS_UNDEF)));
  u->setSearch(v, urlToAscii(rt));
  updateUrlParams(*u);
  return JS_UNDEF;
}
inline JSVal natUrlGetHash(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSUrl* u = requireUrl(rt, th);
  return fromPtr(TAG_STR, rt->newString(u->fragment.empty() ? std::string() : "#" + u->fragment));
}
inline JSVal natUrlSetHash(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSUrl* u = requireUrl(rt, th);
  const std::string_view v = strView(asPtr<JSString>(toStrVal(rt, n > 0 ? a[0] : JS_UNDEF)));
  u->setHash(v, urlToAscii(rt));
  return JS_UNDEF;
}
inline JSVal natUrlGetHref(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSUrl* u = requireUrl(rt, th);
  return fromPtr(TAG_STR, rt->newString(u->href()));
}
JSVal natUrlSetHref(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline JSVal natUrlGetOrigin(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSUrl* u = requireUrl(rt, th);
  return fromPtr(TAG_STR, rt->newString(u->origin()));
}
inline JSVal natUrlGetSearchParams(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSUrl* u = requireUrl(rt, th);
  return u->paramsObj ? fromPtr(TAG_OBJ, u->paramsObj) : JS_UNDEF;
}

inline JSVal natQueueMicrotask(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  const JSVal cb = n ? rt->asFunc(a[0]) : JS_UNDEF;
  if (cb == JS_UNDEF)
    rt->throwTypeError("queueMicrotask requires a function");
  Microtask mt;
  mt.kind = JOB_CALL;
  mt.fn = cb;
  rt->enqueueMicrotask(mt);
  return JS_UNDEF;
}
JSVal natSetTimeout(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natSetInterval(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natClearTimeout(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

// --- Node.js & Web Standard Runtime APIs (Buffer, path, fs, process, events, EventTarget/Abort, crypto) ---

inline std::string lowerAscii(std::string_view sv) {
  std::string s(sv);
  for (char& c : s)
    if (c >= 'A' && c <= 'Z')
      c = (char)(c + 32);
  return s;
}

std::string encodeBytes(const uint8_t* data, size_t len, std::string_view encRaw);

std::vector<uint8_t> decodeBytes(std::string_view s, std::string_view encRaw);

bool extractByteView(JSVal v, const uint8_t*& ptr, size_t& len);

// --- Buffer (subclasses Uint8Array via TA_BUFFER flag + bufProto -> taProto) ---
inline JSTypedArray* requireBuffer(JSRuntime* rt, JSVal th) {
  if (!isTag(th, TAG_TYPED) || asPtr<JSTypedArray>(th)->kind != TA_U8)
    rt->throwTypeError("Expected a Buffer or Uint8Array");
  return asPtr<JSTypedArray>(th);
}
inline JSVal natBufferCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (!rt->bufProtoReady)
    rt->initBufProto();
  if (n > 0 && isNum(a[0])) {
    u32 len = (u32)std::max<int64_t>(0, (int64_t)asNum(a[0]));
    return fromPtr(TAG_TYPED, rt->newBuffer(len));
  }
  JSVal res = makeTypedFromArgs(rt, TA_U8, a, n);
  if (isTag(res, TAG_TYPED))
    asPtr<JSTypedArray>(res)->flags |= TA_BUFFER;
  return res;
}
[[gnu::noinline, gnu::cold]] JSVal natBufferFrom(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natBufferAlloc(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natBufferAllocUnsafe(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  int64_t sz = n > 0 ? (int64_t)toNumber(a[0]) : 0;
  if (sz < 0)
    rt->throwRangeError("Invalid Buffer size");
  return fromPtr(TAG_TYPED, rt->newBuffer((u32)sz));
}
JSVal natBufferConcat(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natBufferIsBuffer(JSRuntime*, JSVal, const JSVal* a, u32 n) {
  return (n > 0 && isTag(a[0], TAG_TYPED) && (asPtr<JSTypedArray>(a[0])->flags & TA_BUFFER)) ? JS_TRUE : JS_FALSE;
}
JSVal natBufferByteLength(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline int cmpBytesLex(const uint8_t* a, size_t alen, const uint8_t* b, size_t blen) {
  size_t mn = std::min(alen, blen);
  int c = mn ? memcmp(a, b, mn) : 0;
  if (c != 0)
    return c < 0 ? -1 : 1;
  return alen < blen ? -1 : (alen > blen ? 1 : 0);
}
inline JSVal natBufferStaticCompare(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  const uint8_t *p1 = nullptr, *p2 = nullptr;
  size_t l1 = 0, l2 = 0;
  if (n < 2 || !extractByteView(a[0], p1, l1) || !extractByteView(a[1], p2, l2))
    rt->throwTypeError("Buffer.compare requires two Buffers or Uint8Arrays");
  return fromNum((double)cmpBytesLex(p1, l1, p2, l2));
}
inline JSVal natBufToString(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSTypedArray* b = requireBuffer(rt, th);
  std::string enc = (n > 0 && a[0] != JS_UNDEF) ? rt->toString(a[0]) : "utf8";
  int64_t len = b->len;
  int64_t s = (n > 1 && a[1] != JS_UNDEF) ? clampIdx(idxFromNum(toNumber(a[1])), len) : 0;
  int64_t e = (n > 2 && a[2] != JS_UNDEF) ? clampIdx(idxFromNum(toNumber(a[2])), len) : len;
  size_t cnt = e > s ? (size_t)(e - s) : 0;
  return fromPtr(TAG_STR, rt->newString(encodeBytes((const uint8_t*)b->data + s, cnt, enc)));
}
[[gnu::noinline, gnu::cold]] JSVal natBufWrite(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline JSVal natBufEquals(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSTypedArray* b = requireBuffer(rt, th);
  const uint8_t* p2 = nullptr;
  size_t l2 = 0;
  if (n == 0 || !extractByteView(a[0], p2, l2))
    rt->throwTypeError("Buffer.prototype.equals requires a Buffer or Uint8Array");
  if (b->len != l2)
    return JS_FALSE;
  return (l2 == 0 || memcmp(b->data, p2, l2) == 0) ? JS_TRUE : JS_FALSE;
}
JSVal natBufCompare(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natBufCopy(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natBufToJSON(JSRuntime* rt, JSVal th, const JSVal*, u32);
inline uint8_t* bufBytePtr(JSRuntime* rt, JSVal th, const JSVal* a, u32 n, u32 offIdx, size_t sz, int64_t& offOut) {
  JSTypedArray* b = requireBuffer(rt, th);
  offOut = (n > offIdx && a[offIdx] != JS_UNDEF) ? (int64_t)toNumber(a[offIdx]) : 0;
  if (offOut < 0 || (uint64_t)offOut + sz > b->len)
    rt->throwRangeError("Index out of range in Buffer access");
  return (uint8_t*)b->data + offOut;
}
template <class T, bool LE>
JSVal bufReadNum(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  int64_t off = 0;
  T v{};
  copyEndian(&v, bufBytePtr(rt, th, a, n, 0, sizeof(T), off), sizeof(T), LE);
  return fromNum((double)v);
}
template <class T, bool LE>
JSVal bufWriteNum(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  int64_t off = 0;
  uint8_t* p = bufBytePtr(rt, th, a, n, 1, sizeof(T), off);
  double num = n > 0 ? toNumber(a[0]) : 0.0;
  T v{};
  if constexpr (std::is_floating_point_v<T>)
    v = (T)num;
  else
    v = (T)(int64_t)std::trunc(num);
  copyEndian(p, &v, sizeof(T), LE);
  return fromNum((double)(off + (int64_t)sizeof(T)));
}
template <bool Signed, bool LE>
JSVal bufReadBig64(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  int64_t off = 0;
  uint64_t u = 0;
  copyEndian(&u, bufBytePtr(rt, th, a, n, 0, 8, off), 8, LE);
  return rt->newBigInt(Signed ? VmBigInt::fromI64((int64_t)u) : VmBigInt::fromU64(u));
}
template <bool LE>
JSVal bufWriteBig64(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (n == 0 || !isBigInt(a[0]))
    rt->throwTypeError("Buffer writeBig*64 requires a BigInt value");
  int64_t off = 0;
  uint8_t* p = bufBytePtr(rt, th, a, n, 1, 8, off);
  uint64_t u = (uint64_t)bigFromVal(a[0]).toI64();
  copyEndian(p, &u, 8, LE);
  return fromNum((double)(off + 8));
}

// --- Node.js path module (POSIX) ---
std::string posixNormalizeStr(std::string_view p, bool allowAboveRoot);
std::string posixNormalize(std::string_view p);
std::string posixResolveVec(const std::vector<std::string>& parts);
std::string posixDirname(std::string_view p);
std::string posixBasename(std::string_view p, std::string_view ext);
std::string posixExtname(std::string_view p);
inline JSVal natPathNormalize(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return fromPtr(TAG_STR, rt->newString(posixNormalize(n > 0 ? rt->toString(a[0]) : "")));
}
JSVal natPathJoin(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natPathResolve(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  std::vector<std::string> parts;
  parts.reserve(n);
  for (u32 i = 0; i < n; i++) {
    if (!isTag(a[i], TAG_STR))
      rt->throwTypeError("path.resolve arguments must be strings");
    parts.push_back(std::string(strView(asPtr<JSString>(a[i]))));
  }
  return fromPtr(TAG_STR, rt->newString(posixResolveVec(parts)));
}
inline JSVal natPathIsAbsolute(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || !isTag(a[0], TAG_STR))
    rt->throwTypeError("path.isAbsolute requires a string");
  auto sv = strView(asPtr<JSString>(a[0]));
  return (!sv.empty() && sv[0] == '/') ? JS_TRUE : JS_FALSE;
}
inline JSVal natPathDirname(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || !isTag(a[0], TAG_STR))
    rt->throwTypeError("path.dirname requires a string");
  return fromPtr(TAG_STR, rt->newString(posixDirname(strView(asPtr<JSString>(a[0])))));
}
inline JSVal natPathBasename(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || !isTag(a[0], TAG_STR))
    rt->throwTypeError("path.basename requires a string");
  std::string ext = (n > 1 && a[1] != JS_UNDEF) ? rt->toString(a[1]) : "";
  return fromPtr(TAG_STR, rt->newString(posixBasename(strView(asPtr<JSString>(a[0])), ext)));
}
inline JSVal natPathExtname(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || !isTag(a[0], TAG_STR))
    rt->throwTypeError("path.extname requires a string");
  return fromPtr(TAG_STR, rt->newString(posixExtname(strView(asPtr<JSString>(a[0])))));
}
JSVal natPathRelative(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natPathParse(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natPathFormat(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

// --- Node.js fs & fs/promises ---
inline std::string fsOptEncoding(JSRuntime* rt, const JSVal* a, u32 n, u32 idx) {
  if (n <= idx || isNullish(a[idx]))
    return "";
  if (isTag(a[idx], TAG_STR))
    return rt->toString(a[idx]);
  if (isTag(a[idx], TAG_OBJ)) {
    JSVal ev = rt->getObjProp(asPtr<JSObject>(a[idx]), rt->internProp("encoding"));
    if (!isNullish(ev))
      return rt->toString(ev);
  }
  return "";
}
JSVal natFsReadFileSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal fsWriteImpl(JSRuntime* rt, const JSVal* a, u32 n, const char* mode);
inline JSVal natFsWriteFileSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) { return fsWriteImpl(rt, a, n, "wb"); }
inline JSVal natFsAppendFileSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) { return fsWriteImpl(rt, a, n, "ab"); }
inline JSVal natFsExistsSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    return JS_FALSE;
  std::error_code ec;
  return std::filesystem::exists(rt->toString(a[0]), ec) ? JS_TRUE : JS_FALSE;
}
inline JSVal natStatTrue(JSRuntime*, JSVal, const JSVal*, u32) { return JS_TRUE; }
inline JSVal natStatFalse(JSRuntime*, JSVal, const JSVal*, u32) { return JS_FALSE; }
JSVal natFsStatSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natFsReaddirSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natFsMkdirSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natFsRmSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natFsUnlinkSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.unlinkSync requires a path");
  std::string p = rt->toString(a[0]);
  if (::unlink(p.c_str()) != 0)
    rt->throwVal(rt->newErrorObj("Error", "ENOENT: unlink failed for '" + p + "'"));
  return JS_UNDEF;
}
inline JSVal natFsRenameSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2)
    rt->throwTypeError("fs.renameSync requires oldPath and newPath");
  std::error_code ec;
  std::filesystem::rename(rt->toString(a[0]), rt->toString(a[1]), ec);
  if (ec)
    rt->throwVal(rt->newErrorObj("Error", "rename failed: " + ec.message()));
  return JS_UNDEF;
}
inline JSVal natFsCopyFileSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2)
    rt->throwTypeError("fs.copyFileSync requires src and dest");
  std::error_code ec;
  std::filesystem::copy_file(rt->toString(a[0]), rt->toString(a[1]),
                             std::filesystem::copy_options::overwrite_existing, ec);
  if (ec)
    rt->throwVal(rt->newErrorObj("Error", "copyFile failed: " + ec.message()));
  return JS_UNDEF;
}
JSVal wrapFsPromise(JSRuntime* rt, JSNativeFn syncFn, const JSVal* a, u32 n);
template <JSNativeFn SyncFn>
JSVal natFspWrap(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return wrapFsPromise(rt, SyncFn, a, n);
}

// --- Global objects, see JSRuntime::globalTargetObj() ---
// Gives the global object `obj` a property whose value hostMakeGlobal() makes when something needs it
inline void JSRuntime::addUnmadeGlobal(JSVal obj, u32 pid, PropMeta meta) {
  GcFrame gf{gcTop, &obj, 1};
  gcTop = &gf;
  const u32 scope = scriptScopeFor(obj, JS_UNDEF), gid = globalIdOf(scope, pid);
  if (globalIsProp(gid))
    clearGlobalSlot(gid);
  setTargetOwn(globalTargetObj(scope), pid, JS_UNDEF, meta);
  scriptScopes[scope].unmade.insert(pid);
  gcTop = gf.prev;
}
// Large built-in objects that few scripts use
inline void JSRuntime::addUnmadeBuiltins(u32 scope) {
  const u32 pid = internProp("Temporal");
  if (scriptScopes.empty())
    scriptScopes.resize(1);
  if (objHasOwn(globalTargetObj(scope), pid))
    return;
  setTargetOwn(globalTargetObj(scope), pid, JS_UNDEF, {true, false, true});
  scriptScopes[scope].unmade.insert(pid);
}
// Makes a property that so far has only its name and attributes, or asks the host for it
inline void JSRuntime::makeGlobal(u32 scope, u32 pid) {
  if (scope >= scriptScopes.size() || !scriptScopes[scope].unmade.erase(pid))
    return;
  JSVal v[2] = {JS_UNDEF, scriptScopeObj(scope)};
  GcFrame gf{gcTop, v, 2};
  gcTop = &gf;
  if (propNames[pid] == "Temporal") {
    const RealmOf realm(this, scope);
    v[0] = temporalNamespace();
  } else {
    v[0] = hostMakeGlobal(this, v[1], propKeyToVal(pid));
  }
  JSObject* const t = globalTargetObj(scope);
  setTargetOwn(t, pid, v[0], {isPropWritable(t, pid), isPropEnumerable(t, pid), isPropConfigurable(t, pid)});
  globalFromTarget(scope, pid);
  gcTop = gf.prev;
}
// Completes the property in the target, for what needs all of it. The page makes its built-in globals in the slots
inline void JSRuntime::globalToTarget(u32 scope, u32 pid) {
  makeGlobal(scope, pid);
  const u32 gid = globalIdOf(scope, pid);
  if (!globalIsProp(gid))
    return;
  JSObject* const t = globalTargetObj(scope);
  if (objHasOwn(t, pid))
    setTargetOwn(t, pid, globals[gid], {isPropWritable(t, pid), isPropEnumerable(t, pid), isPropConfigurable(t, pid)});
  else
    setTargetOwn(t, pid, globals[gid], {!globalIsConst[gid], !globalNonEnum[gid], !globalNonConfig[gid]});
}
inline JSVal JSRuntime::globalGet(u32 scope, u32 pid, JSVal receiver) {
  findGlobal(scope, pid);
  makeGlobal(scope, pid);
  const u32 gid = globalIdOf(scope, pid);
  return globalIsProp(gid) ? globals[gid] : getObjProp(globalTargetObj(scope), pid, nullptr, receiver);
}
inline bool JSRuntime::globalHas(u32 scope, u32 pid) {
  findGlobal(scope, pid);
  return globalIsProp(globalIdOf(scope, pid)) || evalBin(B_IN, propKeyToVal(pid), fromPtr(TAG_OBJ, globalTargetObj(scope))) == JS_TRUE;
}
inline bool JSRuntime::globalDelete(u32 scope, u32 pid) {
  if (scope < scriptScopes.size() && isPropConfigurable(globalTargetObj(scope), pid))
    scriptScopes[scope].unmade.erase(pid);
  findGlobal(scope, pid);
  globalToTarget(scope, pid);
  const bool ok = delProp(fromPtr(TAG_OBJ, globalTargetObj(scope)), pid) == JS_TRUE;
  globalFromTarget(scope, pid);
  return ok;
}
inline JSVal JSRuntime::globalGetOwnDesc(u32 scope, JSVal key) {
  const u32 pid = propKeyId(key);
  findGlobal(scope, pid);
  globalToTarget(scope, pid);
  const JSVal a[2] = {fromPtr(TAG_OBJ, globalTargetObj(scope)), key};
  JSVal desc = natObjectGetOwnPropDesc(this, JS_UNDEF, a, 2);
  GcFrame gf{gcTop, &desc, 1};
  gcTop = &gf;
  globalFromTarget(scope, pid);  // the target keeps no value alive
  gcTop = gf.prev;
  return desc;
}
inline bool JSRuntime::globalDefine(u32 scope, JSVal key, JSVal desc, bool throwOnFail) {
  const u32 pid = propKeyId(key);
  findGlobal(scope, pid);
  globalToTarget(scope, pid);
  const bool ok = definePropertyCore(this, fromPtr(TAG_OBJ, globalTargetObj(scope)), key, desc, throwOnFail);
  globalFromTarget(scope, pid);
  return ok;
}
inline bool JSRuntime::globalPreventExtensions(u32 scope) {
  for (u32 gid = 0; !scope && gid < globals.size(); gid++)
    if (!globalScope[gid] && globalIsProp(gid))
      globalToTarget(scope, internProp(globalNames[gid]));
  const JSVal target = fromPtr(TAG_OBJ, globalTargetObj(scope));
  const bool ok = natReflectPreventExtensions(this, JS_UNDEF, &target, 1) == JS_TRUE;
  for (u32 gid = 0; !scope && gid < globals.size(); gid++)
    if (!globalScope[gid] && globalIsProp(gid))
      globalFromTarget(scope, internProp(globalNames[gid]));
  return ok;
}
inline void JSRuntime::storeGlobalName(u32 gid, JSVal val, bool strict) {
  const u32 scope = globalScope[gid], pid = internProp(globalNames[gid]);
  checkGlobalInit(gid);
  if (strict && !globalHas(scope, pid))
    throwRefError(globalNames[gid] + " is not defined");
  if (globalSet(scope, pid, val, scriptScopeObj(scope)) || !strict)
    return;
  const bool data = objHasOwn(globalTargetObj(scope), pid) && !objHasOwnAcc(globalTargetObj(scope), pid);
  throwTypeError(data ? "Cannot assign to read only property '" + globalNames[gid] + "'"
                      : "Cannot set property " + globalNames[gid] + " which has only a getter");
}
// Whether the global object has a property of this name that cannot be deleted
inline bool JSRuntime::globalIsFixed(u32 gid) {
  if (globalIsProp(gid))
    return globalNonConfig[gid] != 0 || isGlobalConstant(globalNames[gid]);
  return hasGlobalTargetProp(gid) && !isPropConfigurable(globalTargetObj(globalScope[gid]), internProp(globalNames[gid]));
}

// --- Node.js process global ---
inline JSVal natEnvGet(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2 || isSym(a[1]))
    return JS_UNDEF;
  std::string k = rt->toString(a[1]);
  const char* v = std::getenv(k.c_str());
  return v ? fromPtr(TAG_STR, rt->newString(v)) : JS_UNDEF;
}
inline JSVal natEnvSet(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 3 || isSym(a[1]))
    return JS_TRUE;
  std::string k = rt->toString(a[1]), v = rt->toString(a[2]);
  ::setenv(k.c_str(), v.c_str(), 1);
  return JS_TRUE;
}
inline JSVal natEnvHas(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2 || isSym(a[1]))
    return JS_FALSE;
  return std::getenv(rt->toString(a[1]).c_str()) ? JS_TRUE : JS_FALSE;
}
inline JSVal natEnvDel(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2 || isSym(a[1]))
    return JS_TRUE;
  ::unsetenv(rt->toString(a[1]).c_str());
  return JS_TRUE;
}
JSVal natEnvOwnKeys(JSRuntime* rt, JSVal, const JSVal*, u32);
inline JSVal natProcCwd(JSRuntime* rt, JSVal, const JSVal*, u32) {
  std::error_code ec;
  return fromPtr(TAG_STR, rt->newString(std::filesystem::current_path(ec).string()));
}
inline JSVal natProcChdir(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("process.chdir requires a directory path");
  std::error_code ec;
  std::filesystem::current_path(rt->toString(a[0]), ec);
  if (ec)
    rt->throwVal(rt->newErrorObj("Error", "chdir failed: " + ec.message()));
  return JS_UNDEF;
}
inline JSVal natProcExit(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  rt->shutdownAsyncJit();
  std::exit(n > 0 ? toInt32(a[0]) : 0);
}
inline uint64_t hrNowNs() {
  return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
inline JSVal natProcHrtime(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  int64_t ns = (int64_t)hrNowNs();
  if (n > 0 && isTag(a[0], TAG_ARR)) {
    JSArray* prev = asPtr<JSArray>(a[0]);
    if (prev->len >= 2)
      ns -= (int64_t)toNumber(rt->arrGetAt(prev, 0)) * 1000000000LL + (int64_t)toNumber(rt->arrGetAt(prev, 1));
  }
  JSArray* out = rt->newArray(2);
  out->data[0] = fromNum((double)(ns / 1000000000LL));
  out->data[1] = fromNum((double)(ns % 1000000000LL));
  return fromPtr(TAG_ARR, out);
}
inline JSVal natProcHrtimeBigInt(JSRuntime* rt, JSVal, const JSVal*, u32) {
  return rt->newBigInt(VmBigInt::fromU64(hrNowNs()));
}
JSVal procWriteStream(JSRuntime* rt, FILE* fp, const JSVal* a, u32 n);
inline JSVal natStdoutWrite(JSRuntime* rt, JSVal, const JSVal* a, u32 n) { return procWriteStream(rt, stdout, a, n); }
inline JSVal natStderrWrite(JSRuntime* rt, JSVal, const JSVal* a, u32 n) { return procWriteStream(rt, stderr, a, n); }
JSVal natProcNextTick(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

// --- Node.js EventEmitter & Web Event / CustomEvent / EventTarget / AbortController / AbortSignal ---
inline JSEventEmitter* ensureEventEmitter(JSRuntime* rt, JSVal th) {
  if (!isTag(th, TAG_OBJ))
    rt->throwTypeError("EventEmitter method called on non-object");
  JSObject* o = asPtr<JSObject>(th);
  if (auto* ee = asNative<JSEventEmitter, NK_EVENT_EMITTER>(o))
    return ee;
  if (o->nativeKind != NK_NONE)
    rt->throwTypeError("Incompatible EventEmitter receiver");
  return attachNative<JSEventEmitter, NK_EVENT_EMITTER>(o);
}
inline JSVal natEventEmitterCtor(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  JSObject* o = isTag(th, TAG_OBJ) ? asPtr<JSObject>(th) : rt->newObject(0, rt->eventEmitterProto);
  if (o->nativeKind == NK_NONE)
    attachNative<JSEventEmitter, NK_EVENT_EMITTER>(o);
  return fromPtr(TAG_OBJ, o);
}
JSVal eeAddImpl(JSRuntime* rt, JSVal th, const JSVal* a, u32 n, bool once);
inline JSVal natEeOn(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return eeAddImpl(rt, th, a, n, false); }
inline JSVal natEeOnce(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) { return eeAddImpl(rt, th, a, n, true); }
JSVal natEeOff(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natEeEmit(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natEeRemoveAll(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline JSVal natEeListenerCount(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* ee = ensureEventEmitter(rt, th);
  if (n == 0)
    return fromNum(0.0);
  for (const auto& kv : ee->events)
    if (jsSameValueZero(kv.first, a[0]))
      return fromNum((double)kv.second.size());
  return fromNum(0.0);
}
inline JSVal natEeEventNames(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  auto* ee = ensureEventEmitter(rt, th);
  JSArray* out = rt->newArray((u32)ee->events.size());
  for (u32 i = 0; i < (u32)ee->events.size(); i++)
    out->data[i] = ee->events[i].first;
  return fromPtr(TAG_ARR, out);
}

JSVal natEventCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline JSVal natCustomEventCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSObject* o = isTag(th, TAG_OBJ) ? asPtr<JSObject>(th) : rt->newObject(0, rt->customEventProto);
  JSVal ov = natEventCtor(rt, fromPtr(TAG_OBJ, o), a, n);
  JSVal detail = (n > 1 && isTag(a[1], TAG_OBJ)) ? rt->getObjProp(asPtr<JSObject>(a[1]), rt->internProp("detail")) : JS_NULL;
  if (detail == JS_UNDEF)
    detail = JS_NULL;
  rt->setObjProp(o, rt->internProp("detail"), detail);
  return ov;
}
inline JSVal natEventPreventDefault(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (isTag(th, TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(th);
    if (isTruthy(rt->getObjProp(o, rt->internProp("cancelable"))))
      rt->setObjProp(o, rt->internProp("defaultPrevented"), JS_TRUE);
  }
  return JS_UNDEF;
}
inline JSVal natEventStopProp(JSRuntime*, JSVal, const JSVal*, u32) { return JS_UNDEF; }
inline JSVal natEventStopImm(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (isTag(th, TAG_OBJ))
    rt->setObjProp(asPtr<JSObject>(th), rt->internProp("__stopImm"), JS_TRUE);
  return JS_UNDEF;
}
inline JSEventTarget* getEventTarget(JSRuntime* rt, JSVal th, bool create) {
  if (!isTag(th, TAG_OBJ))
    rt->throwTypeError("EventTarget method called on non-object");
  JSObject* o = asPtr<JSObject>(th);
  if (auto* et = asNative<JSEventTarget, NK_EVENT_TARGET>(o))
    return et;
  if (auto* as = asNative<JSAbortSignal, NK_ABORT_SIGNAL>(o))
    return &as->target;
  if (create && o->nativeKind == NK_NONE)
    return attachNative<JSEventTarget, NK_EVENT_TARGET>(o);
  return nullptr;
}
inline JSVal natEventTargetCtor(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  JSObject* o = isTag(th, TAG_OBJ) ? asPtr<JSObject>(th) : rt->newObject(0, rt->eventTargetProto);
  if (o->nativeKind == NK_NONE)
    attachNative<JSEventTarget, NK_EVENT_TARGET>(o);
  return fromPtr(TAG_OBJ, o);
}
JSVal natEtAddListener(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natEtRemoveListener(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natEtDispatchEvent(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
void triggerAbortSignal(JSRuntime* rt, JSObject* sigObj, bool hasReason, JSVal reason);
inline JSVal natAbortSignalCtor(JSRuntime* rt, JSVal, const JSVal*, u32) {
  rt->throwTypeError("Illegal constructor");
}
inline JSVal natAbortSignalAborted(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  auto* as = asNativeVal<JSAbortSignal, NK_ABORT_SIGNAL>(th);
  if (!as)
    rt->throwTypeError("Expected an AbortSignal");
  return as->aborted ? JS_TRUE : JS_FALSE;
}
inline JSVal natAbortSignalReason(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  auto* as = asNativeVal<JSAbortSignal, NK_ABORT_SIGNAL>(th);
  if (!as)
    rt->throwTypeError("Expected an AbortSignal");
  return as->reason;
}
inline JSVal natAbortSignalGetOnAbort(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  auto* as = asNativeVal<JSAbortSignal, NK_ABORT_SIGNAL>(th);
  return as ? as->onabort : JS_NULL;
}
inline JSVal natAbortSignalSetOnAbort(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (auto* as = asNativeVal<JSAbortSignal, NK_ABORT_SIGNAL>(th)) {
    as->onabort = (n > 0 && rt->isCallable(a[0])) ? a[0] : JS_NULL;
    JSRuntime::wbObjVal(asPtr<JSObject>(th), as->onabort);
  }
  return JS_UNDEF;
}
inline JSVal natAbortSignalThrowIfAborted(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  auto* as = asNativeVal<JSAbortSignal, NK_ABORT_SIGNAL>(th);
  if (!as)
    rt->throwTypeError("Expected an AbortSignal");
  if (as->aborted)
    rt->throwVal(as->reason);
  return JS_UNDEF;
}
inline JSVal natAbortSignalStaticAbort(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSObject* sig = rt->newObject(0, rt->abortSignalProto);
  auto* as = attachNative<JSAbortSignal, NK_ABORT_SIGNAL>(sig);
  as->aborted = true;
  as->onabort = JS_NULL;
  JSVal sv = fromPtr(TAG_OBJ, sig);
  GcFrame gf{rt->gcTop, &sv, 1};
  rt->gcTop = &gf;
  as->reason = (n > 0 && a[0] != JS_UNDEF) ? a[0] : makeDomError(rt, "AbortError", "This operation was aborted");
  rt->gcTop = gf.prev;
  return sv;
}
inline JSVal natAbortTimeoutCb(JSRuntime* rt, JSVal, const JSVal*, u32) {
  JSObject* sig = asPtr<JSObject>(rt->curNativeCl->upvals[0]->val);
  JSVal err = makeDomError(rt, "TimeoutError", "The operation was aborted due to timeout");
  triggerAbortSignal(rt, sig, true, err);
  return JS_UNDEF;
}
JSVal natAbortSignalTimeout(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
[[gnu::noinline, gnu::cold]] JSVal natAbortSignalAny(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natAbortCtrlCtor(JSRuntime* rt, JSVal, const JSVal*, u32) {
  JSObject* sig = rt->newObject(0, rt->abortSignalProto);
  auto* as = attachNative<JSAbortSignal, NK_ABORT_SIGNAL>(sig);
  as->onabort = JS_NULL;
  JSObject* ctrl = rt->newObject(0, rt->abortCtrlProto);
  JSVal roots[2] = {fromPtr(TAG_OBJ, sig), fromPtr(TAG_OBJ, ctrl)};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  rt->setObjProp(ctrl, rt->internProp("signal"), roots[0]);
  rt->gcTop = gf.prev;
  return roots[1];
}
inline JSVal natAbortCtrlAbort(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (!isTag(th, TAG_OBJ))
    rt->throwTypeError("Expected an AbortController");
  JSVal sigV = rt->getObjProp(asPtr<JSObject>(th), rt->internProp("signal"));
  if (isTag(sigV, TAG_OBJ))
    triggerAbortSignal(rt, asPtr<JSObject>(sigV), n > 0 && a[0] != JS_UNDEF, n > 0 ? a[0] : JS_UNDEF);
  return JS_UNDEF;
}

// --- Crypto Builtins (backed by shared vm_crypto.h) ---
void appendCryptoData(JSRuntime* rt, std::vector<uint8_t>& dst, const JSVal* a, u32 n);
inline JSVal finishDigest(JSRuntime* rt, const std::vector<uint8_t>& dig, const JSVal* a, u32 n) {
  if (n > 0 && a[0] != JS_UNDEF)
    return fromPtr(TAG_STR, rt->newString(encodeBytes(dig.data(), dig.size(), rt->toString(a[0]))));
  JSTypedArray* b = rt->newBuffer((u32)dig.size());
  if (!dig.empty())
    memcpy(b->data, dig.data(), dig.size());
  return fromPtr(TAG_TYPED, b);
}
inline JSVal natCryptoRandomUUID(JSRuntime* rt, JSVal, const JSVal*, u32) {
  return fromPtr(TAG_STR, rt->newString(vmUuidV4()));
}
[[gnu::noinline, gnu::cold]] JSVal natCryptoGetSubtle(JSRuntime* rt, JSVal, const JSVal*, u32);
inline JSVal natCryptoGetRandomValues(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || !isTag(a[0], TAG_TYPED))
    rt->throwTypeError("crypto.getRandomValues requires a TypedArray");
  JSTypedArray* t = asPtr<JSTypedArray>(a[0]);
  if (t->kind == TA_F32 || t->kind == TA_F64 || t->kind == TA_F16)
    rt->throwTypeError("crypto.getRandomValues requires an integer TypedArray");
  size_t blen = (size_t)t->len * taElemSize(t->kind);
  if (blen > 65536)
    rt->throwRangeError("crypto.getRandomValues byteLength exceeds 65536");
  vmFillCryptoRandom((uint8_t*)t->data, blen);
  return a[0];
}
inline JSVal natCryptoRandomBytes(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  int64_t sz = n > 0 ? (int64_t)toNumber(a[0]) : 0;
  if (sz < 0)
    rt->throwRangeError("crypto.randomBytes size must be non-negative");
  JSTypedArray* b = rt->newBuffer((u32)sz);
  vmFillCryptoRandom((uint8_t*)b->data, (size_t)sz);
  return fromPtr(TAG_TYPED, b);
}
inline JSVal natCryptoCreateHash(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (!rt->hashProtosReady)
    rt->initHashProtos();
  if (n == 0)
    rt->throwTypeError("crypto.createHash requires an algorithm");
  int alg = vmParseHashAlg(rt->toString(a[0]));
  if (alg < 0)
    rt->throwVal(rt->newErrorObj("Error", "Digest method not supported: " + rt->toString(a[0])));
  JSObject* o = rt->newObject(0, rt->hashProto);
  attachNative<JSHash, NK_HASH>(o, JSHash{(u8)alg, false, {}});
  return fromPtr(TAG_OBJ, o);
}
inline JSVal natHashUpdate(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* h = asNativeVal<JSHash, NK_HASH>(th);
  if (!h)
    rt->throwTypeError("Expected a Hash");
  if (h->finalized)
    rt->throwVal(rt->newErrorObj("Error", "Digest already called"));
  appendCryptoData(rt, h->buf, a, n);
  return th;
}
inline JSVal natHashDigest(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* h = asNativeVal<JSHash, NK_HASH>(th);
  if (!h)
    rt->throwTypeError("Expected a Hash");
  if (h->finalized)
    rt->throwVal(rt->newErrorObj("Error", "Digest already called"));
  h->finalized = true;
  return finishDigest(rt, vmComputeHash(h->alg, h->buf.data(), h->buf.size()), a, n);
}
JSVal natCryptoCreateHmac(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natHmacUpdate(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* hm = asNativeVal<JSHmac, NK_HMAC>(th);
  if (!hm)
    rt->throwTypeError("Expected an Hmac");
  if (hm->finalized)
    rt->throwVal(rt->newErrorObj("Error", "Digest already called"));
  appendCryptoData(rt, hm->buf, a, n);
  return th;
}
inline JSVal natHmacDigest(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* hm = asNativeVal<JSHmac, NK_HMAC>(th);
  if (!hm)
    rt->throwTypeError("Expected an Hmac");
  if (hm->finalized)
    rt->throwVal(rt->newErrorObj("Error", "Digest already called"));
  hm->finalized = true;
  return finishDigest(rt, vmComputeHmac(hm->alg, hm->key.data(), hm->key.size(), hm->buf.data(), hm->buf.size()), a, n);
}

// --- Node.js os (lazily initialized on require('os')) ---
inline const char* hostPlatformStr() {
#if defined(__APPLE__)
  return "darwin";
#elif defined(_WIN32)
  return "win32";
#else
  return "linux";
#endif
}
const char* hostArchStr();
inline JSVal natOsPlatform(JSRuntime* rt, JSVal, const JSVal*, u32) {
  return fromPtr(TAG_STR, rt->newString(hostPlatformStr()));
}
inline JSVal natOsArch(JSRuntime* rt, JSVal, const JSVal*, u32) {
  return fromPtr(TAG_STR, rt->newString(hostArchStr()));
}
inline JSVal natOsEndianness(JSRuntime* rt, JSVal, const JSVal*, u32) {
  return fromPtr(TAG_STR, rt->newString(hostIsLittleEndian() ? "LE" : "BE"));
}
inline JSVal natOsHostname(JSRuntime* rt, JSVal, const JSVal*, u32) {
  char buf[256] = {};
  if (::gethostname(buf, sizeof(buf) - 1) != 0)
    buf[0] = '\0';
  return fromPtr(TAG_STR, rt->newString(buf));
}
inline JSVal natOsHomedir(JSRuntime* rt, JSVal, const JSVal*, u32) {
  const char* h = std::getenv("HOME");
  if (!h || !*h) {
    struct passwd* pw = ::getpwuid(::getuid());
    h = (pw && pw->pw_dir) ? pw->pw_dir : "/";
  }
  return fromPtr(TAG_STR, rt->newString(h));
}
inline JSVal natOsTmpdir(JSRuntime* rt, JSVal, const JSVal*, u32) {
  const char* t = std::getenv("TMPDIR");
  if (!t || !*t)
    t = "/tmp";
  std::string s(t);
  while (s.size() > 1 && s.back() == '/')
    s.pop_back();
  return fromPtr(TAG_STR, rt->newString(s));
}
inline JSVal natOsUptime(JSRuntime*, JSVal, const JSVal*, u32) {
#ifdef __linux__
  struct sysinfo si{};
  if (::sysinfo(&si) == 0)
    return fromNum((double)si.uptime);
#endif
  return fromNum(0.0);
}
inline JSVal natOsTotalmem(JSRuntime*, JSVal, const JSVal*, u32) {
#ifdef __linux__
  struct sysinfo si{};
  if (::sysinfo(&si) == 0)
    return fromNum((double)si.totalram * (double)si.mem_unit);
#endif
  return fromNum(0.0);
}
inline JSVal natOsFreemem(JSRuntime*, JSVal, const JSVal*, u32) {
#ifdef __linux__
  struct sysinfo si{};
  if (::sysinfo(&si) == 0)
    return fromNum((double)si.freeram * (double)si.mem_unit);
#endif
  return fromNum(0.0);
}
JSVal natOsCpus(JSRuntime* rt, JSVal, const JSVal*, u32);

// --- Node.js zlib Builtins (backed by shared vm_zlib.h) ---
inline std::vector<uint8_t> zlibInputBytes(JSRuntime* rt, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("zlib requires an input Buffer, TypedArray, or string");
  const uint8_t* p = nullptr;
  size_t len = 0;
  if (extractByteView(a[0], p, len))
    return std::vector<uint8_t>(p, p + len);
  if (auto* ab = asNativeVal<JSArrayBuffer, NK_ARRAYBUFFER>(a[0]))
    return std::vector<uint8_t>(ab->data, ab->data + ab->byteLen);
  std::string s = rt->toString(a[0]);
  return std::vector<uint8_t>(s.begin(), s.end());
}
inline JSVal zlibMakeBuf(JSRuntime* rt, const std::vector<uint8_t>& v) {
  JSTypedArray* b = rt->newBuffer((u32)v.size());
  if (!v.empty())
    memcpy(b->data, v.data(), v.size());
  return fromPtr(TAG_TYPED, b);
}
inline JSVal natZlibDeflateRawSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto in = zlibInputBytes(rt, a, n);
  return zlibMakeBuf(rt, vmDeflateRaw(in.data(), in.size()));
}
inline JSVal natZlibInflateRawSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto in = zlibInputBytes(rt, a, n);
  std::vector<uint8_t> out;
  std::string err;
  if (!vmInflateRaw(in.data(), in.size(), out, &err))
    rt->throwVal(rt->newErrorObj("Error", "inflateRawSync failed: " + err));
  return zlibMakeBuf(rt, out);
}
inline JSVal natZlibDeflateSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto in = zlibInputBytes(rt, a, n);
  return zlibMakeBuf(rt, vmZlibCompress(in.data(), in.size()));
}
inline JSVal natZlibInflateSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto in = zlibInputBytes(rt, a, n);
  std::vector<uint8_t> out;
  std::string err;
  if (!vmZlibDecompress(in.data(), in.size(), out, &err))
    rt->throwVal(rt->newErrorObj("Error", "inflateSync failed: " + err));
  return zlibMakeBuf(rt, out);
}
inline JSVal natZlibGzipSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto in = zlibInputBytes(rt, a, n);
  return zlibMakeBuf(rt, vmGzipCompress(in.data(), in.size()));
}
inline JSVal natZlibGunzipSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto in = zlibInputBytes(rt, a, n);
  std::vector<uint8_t> out;
  std::string err;
  if (!vmGzipDecompress(in.data(), in.size(), out, &err))
    rt->throwVal(rt->newErrorObj("Error", "gunzipSync failed: " + err));
  return zlibMakeBuf(rt, out);
}

// --- Node.js child_process (POSIX pipe/fork/execvp) ---
struct SubprocResult {
  int pid = 0;
  int status = -1;
  bool hasStatus = false;
  std::string signalName;
  std::string stdoutData;
  std::string stderrData;
  int spawnErrno = 0;
};

const char* signalToName(int sig);

SubprocResult runPosixSubproc(const std::vector<std::string>& argv, const std::string& cwd,
                                     const std::string* inputData);

void parseCpOpts(JSRuntime* rt, JSVal optsV, std::string& cwd, std::string& encoding, bool& useShell,
                        bool& hasInput, std::string& inputData);
inline JSVal cpEncodeOut(JSRuntime* rt, const std::string& data, const std::string& encoding) {
  if (!encoding.empty() && encoding != "buffer")
    return fromPtr(TAG_STR, rt->newString(encodeBytes((const uint8_t*)data.data(), data.size(), encoding)));
  JSTypedArray* b = rt->newBuffer((u32)data.size());
  if (!data.empty())
    memcpy(b->data, data.data(), data.size());
  return fromPtr(TAG_TYPED, b);
}
JSVal natCpExecSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natCpExecFileSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natCpSpawnSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natCpAsyncRunTick(JSRuntime* rt, JSVal, const JSVal*, u32);
JSVal makeAsyncChildProc(JSRuntime* rt, const std::vector<JSVal>& spawnArgs, JSVal cb, bool isExec);
JSVal natCpExec(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natCpSpawn(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("spawn requires a command");
  std::vector<JSVal> sa(a, a + n);
  return makeAsyncChildProc(rt, sa, JS_UNDEF, false);
}

// --- Low-Level POSIX TCP Primitives (for node:net, node:http, Web fetch) ---
const char* errnoToCode(int e);
inline JSVal makeTcpErrObj(JSRuntime* rt, const char* syscall, int e) {
  JSObject* o = rt->newObject(0, rt->objProto);
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  const char* code = errnoToCode(e);
  rt->setObjProp(o, rt->internProp("error"),
                 fromPtr(TAG_STR, rt->newString(std::string(syscall) + " " + code + ": " + std::strerror(e))));
  rt->setObjProp(o, rt->internProp("code"), fromPtr(TAG_STR, rt->newString(code)));
  rt->gcTop = gf.prev;
  return ov;
}
JSVal natTcpListen(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natTcpAccept(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natTcpConnect(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natTcpSend(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSVal natTcpRecv(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natTcpShutdownWrite(JSRuntime*, JSVal, const JSVal* a, u32 n) {
  if (n > 0)
    ::shutdown(toInt32(a[0]), SHUT_WR);
  return JS_UNDEF;
}
inline JSVal natTcpClose(JSRuntime*, JSVal, const JSVal* a, u32 n) {
  if (n > 0)
    ::close(toInt32(a[0]));
  return JS_UNDEF;
}
inline JSVal natSetIoTick(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  rt->ioTickFn = (n > 0 && isTag(a[0], TAG_FUNC)) ? a[0] : JS_UNDEF;
  return JS_UNDEF;
}

// --- eval, new Function & CommonJS require ---
// What eval() runs: a text, or an object that the host knows one of
inline JSVal evalText(JSRuntime* rt, JSVal v) {
  if (!rt->codeForEval || !isTag(v, TAG_OBJ))
    return v;
  const JSVal text = rt->codeForEval(rt, v);
  return isTag(text, TAG_STR) ? text : v;
}
JSVal natEval(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
inline void checkOneFunction(JSRuntime* rt, const std::string& src);
JSVal makeDynFunc(JSRuntime* rt, const char* prefix, const JSVal* a, u32 n);
inline JSVal natFunctionCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return makeDynFunc(rt, "function", a, n);
}
inline JSVal natAsyncFunctionCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return makeDynFunc(rt, "async function", a, n);
}
inline JSVal natGeneratorFunctionCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return makeDynFunc(rt, "function*", a, n);
}
inline JSVal natAsyncGeneratorFunctionCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return makeDynFunc(rt, "async function*", a, n);
}
inline JSVal natRequire(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (!rt->enableNodeHostAPIs)
    rt->throwVal(rt->newErrorObj("Error", "Host module loading is disabled"));
  if (n == 0)
    rt->throwTypeError("require() expects a module path");
  return rt->requireModule(rt->toString(a[0]));
}
JSVal natRequireResolve(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

struct BuiltinMethodSpec {
  const char* name;
  JSNativeFn fn;
  int8_t len = 0;
};
struct BuiltinAccSpec {
  const char* name;
  JSNativeFn get;
  JSNativeFn set;
};
[[gnu::noinline]] JSObject* newBuiltinObjH(JSRuntime* rt, JSObject* parent, bool isProto = true);
[[gnu::noinline]] void setBuiltinPropH(JSRuntime* rt, JSObject* o, u32 pid, JSVal val);
[[gnu::noinline]] void addBuiltinMethodH(JSRuntime* rt, JSObject* o, const char* name, JSNativeFn fn, int8_t len = 0);
[[gnu::noinline]] void addBuiltinMethodsH(JSRuntime* rt, JSObject* o, std::initializer_list<BuiltinMethodSpec> ms);
[[gnu::noinline]] JSClosure* mkBuiltinCtorH(JSRuntime* rt, const char* name, JSNativeFn fn, JSObject* protoObj);
[[gnu::noinline]] JSClosure* mkHiddenCtorH(JSRuntime* rt, const char* name, JSNativeFn fn, JSObject* protoObj);
[[gnu::noinline]] JSVal newBuiltinAccFn(JSRuntime* rt, u32 pid, JSNativeFn fn, bool isSet);
[[gnu::noinline]] void defineBuiltinAccH(JSRuntime* rt, JSObject* o, u32 pid, JSNativeFn fn, bool isSet);
[[gnu::noinline]] void defBuiltinAccH(JSRuntime* rt, JSObject* o, const char* name, JSNativeFn fn, bool isSet);
[[gnu::noinline]] void addBuiltinAccsH(JSRuntime* rt, JSObject* o, std::initializer_list<BuiltinAccSpec> as);

[[gnu::noinline, gnu::cold]] void hideBuiltinPropsH(JSRuntime* rt, JSObject* o, bool fixed = false);
[[gnu::noinline, gnu::cold]] void hideBuiltinClassH(JSRuntime* rt, JSObject* proto, bool fixed = false);

[[gnu::noinline, gnu::cold]] JSVal natThrowTypeError(JSRuntime* rt, JSVal, const JSVal*, u32);
inline JSVal natExportStarGetter(JSRuntime* rt, JSVal, const JSVal*, u32) {
  JSClosure* cl = rt->curNativeCl;
  if (!cl || cl->nupvals < 2)
    return JS_UNDEF;
  return rt->getProp(cl->upvals[0]->val, rt->propKeyId(cl->upvals[1]->val));
}
JSVal natExportStar(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

#ifdef RIVR_JS_WASM
#include "examples/vm/js_wasm.h"
#endif

inline void JSRuntime::setBuiltinGlobal(const char* name, JSVal v) {
  if (!curRealm) {
    globals[internGlobal(name)] = v;
    return;
  }
  const u32 pid = internProp(name);
  setObjProp(realmGlobals, pid, v);
  setObjSlowFlags(realmGlobals, OBJ_HAS_META);
  propMeta[realmGlobals][pid] = PropMeta{true, false, true};
}

// Seen from realm 0, whose objects scripts have not changed yet
inline void JSRuntime::noteShared(JSVal v) {
  if (!isTag(v, TAG_FUNC) || asPtr<JSClosure>(v)->proto || isOfHost(v) || hostShared.count(v))
    return;
  size_t n = 0;
  each([&](JSObject* o) {
        for (const u32 pid : o && !hostShared.count(v) ? objOwnKeys(o) : std::vector<u32>{})
          if (!objHasOwnAcc(o, pid) && getObjProp(o, pid) == v)
            hostShared.emplace(v, std::pair{n, pid});
        n++;
      }, [](const auto*) {}, [](JSVal) {});
}

inline bool JSRuntime::hasHostMember(JSObject* proto, const JSClosure* ctor) {
  for (JSObject* o : {proto, ctor ? ctor->props : nullptr})
    if (o)
      for (const u32 pid : objOwnKeys(o))
        if (!objHasOwnAcc(o, pid) && isOfHost(getObjProp(o, pid)))
          return true;
  return false;
}

inline void JSRuntime::forgetRealm(u32 n) {
  for (auto it = hostOrigins.begin(); it != hostOrigins.end();) {
    const JSVal v = it->first;
    const bool live = isTag(v, TAG_OBJ) ? ObjSlabPool::isMarkedBit(asPtr<JSObject>(v)) : ClosureSlabPool::isMarkedBit(asPtr<JSClosure>(v));
    it = live ? std::next(it) : hostOrigins.erase(it);
  }
  realms[n].reset();
}

inline JSVal JSRuntime::hostViewIn(u32 scope, JSVal v) {
  const ScopeSwitch in(this, scope);
  return curRealm ? hostView(v) : v;
}

inline bool JSRuntime::isKindOf(JSVal v, JSVal ctor) {
  if (isInstanceOf(v, ctor))
    return true;
  if (hostOrigins.empty() || !isObjectLike(v) || !isTag(ctor, TAG_FUNC))
    return false;
  const JSVal kind = hostOrigin(getProp(ctor, propPrototype));
  for (JSVal p = v; isObjectLike(p) && !(isTag(p, TAG_OBJ) && (asPtr<JSObject>(p)->flags & OBJ_PROXY));)
    if (p = getProtoVal(p); hostOrigin(p) == kind)
      return true;
  return false;
}

inline const char* kStreamBootstrapJs = R"JS(
(() => {
  class Readable extends EventEmitter {
    constructor(opts) {
      super();
      this._buf = [];
      this._ended = false;
      this._eofEmitted = false;
      this._flowing = false;
      this._reading = false;
      this._objectMode = !!(opts && opts.objectMode);
      if (opts && typeof opts.read === 'function') this._read = opts.read;
    }
    _read() {}
    push(chunk) {
      if (chunk === null || chunk === undefined) {
        this._ended = true;
        if (this._flowing) this._drain();
        else if (this._buf.length === 0 && !this._eofEmitted) {
          this._eofEmitted = true;
          this.emit('end');
        }
        return false;
      }
      this._buf.push(chunk);
      if (this._flowing) this._drain();
      return true;
    }
    _drain() {
      while (this._flowing && this._buf.length > 0) {
        const c = this._buf.shift();
        this.emit('data', c);
      }
      if (this._ended && this._buf.length === 0 && !this._eofEmitted) {
        this._eofEmitted = true;
        this.emit('end');
      }
    }
    read() {
      if (this._buf.length === 0 && !this._ended && !this._reading) {
        this._reading = true;
        this._read();
        this._reading = false;
      }
      if (this._buf.length > 0) return this._buf.shift();
      if (this._ended && !this._eofEmitted) {
        this._eofEmitted = true;
        this.emit('end');
      }
      return null;
    }
    on(ev, fn) {
      super.on(ev, fn);
      if (ev === 'data') {
        this._flowing = true;
        queueMicrotask(() => {
          if (!this._ended && !this._reading) {
            this._reading = true;
            this._read();
            this._reading = false;
          }
          this._drain();
        });
      }
      return this;
    }
    pause() { this._flowing = false; return this; }
    resume() { this._flowing = true; this._drain(); return this; }
    pipe(dest) {
      this.on('data', (chunk) => { dest.write(chunk); });
      this.on('end', () => { dest.end(); });
      this.on('error', (err) => { dest.emit('error', err); });
      return dest;
    }
    async *[Symbol.asyncIterator]() {
      const queue = [];
      let done = false;
      let err = null;
      let wake = null;
      const notify = () => { if (wake) { const w = wake; wake = null; w(); } };
      this.on('data', (c) => { queue.push(c); notify(); });
      this.on('end', () => { done = true; notify(); });
      this.on('error', (e) => { err = e; done = true; notify(); });
      while (true) {
        while (queue.length > 0) yield queue.shift();
        if (err) throw err;
        if (done) return;
        await new Promise((r) => { wake = r; });
      }
    }
    static from(iterable) {
      const items = Array.from(iterable);
      let idx = 0;
      return new Readable({
        objectMode: true,
        read() {
          while (idx < items.length) this.push(items[idx++]);
          this.push(null);
        }
      });
    }
  }

  class Writable extends EventEmitter {
    constructor(opts) {
      super();
      this._finished = false;
      this._objectMode = !!(opts && opts.objectMode);
      if (opts && typeof opts.write === 'function') this._write = opts.write;
      if (opts && typeof opts.final === 'function') this._final = opts.final;
    }
    _write(chunk, enc, cb) { if (cb) cb(); }
    _final(cb) { if (cb) cb(); }
    write(chunk, enc, cb) {
      if (typeof enc === 'function') { cb = enc; enc = 'utf8'; }
      if (!enc) enc = 'utf8';
      const done = (err) => {
        if (err) this.emit('error', err);
        if (cb) cb(err);
      };
      this._write(chunk, enc, done);
      return true;
    }
    end(chunk, enc, cb) {
      if (typeof chunk === 'function') { cb = chunk; chunk = undefined; enc = 'utf8'; }
      else if (typeof enc === 'function') { cb = enc; enc = 'utf8'; }
      if (chunk !== undefined) this.write(chunk, enc);
      const finish = (err) => {
        if (err) this.emit('error', err);
        if (!this._finished) {
          this._finished = true;
          this.emit('finish');
        }
        if (cb) cb(err);
      };
      this._final(finish);
      return this;
    }
  }

  class Duplex extends Readable {
    constructor(opts) {
      super(opts);
      this._finished = false;
      if (opts && typeof opts.write === 'function') this._write = opts.write;
      if (opts && typeof opts.final === 'function') this._final = opts.final;
    }
    _write(chunk, enc, cb) { if (cb) cb(); }
    _final(cb) { if (cb) cb(); }
    write(chunk, enc, cb) {
      if (typeof enc === 'function') { cb = enc; enc = 'utf8'; }
      if (!enc) enc = 'utf8';
      this._write(chunk, enc, (err) => {
        if (err) this.emit('error', err);
        if (cb) cb(err);
      });
      return true;
    }
    end(chunk, enc, cb) {
      if (typeof chunk === 'function') { cb = chunk; chunk = undefined; enc = 'utf8'; }
      else if (typeof enc === 'function') { cb = enc; enc = 'utf8'; }
      if (chunk !== undefined) this.write(chunk, enc);
      this._final((err) => {
        if (err) this.emit('error', err);
        if (!this._finished) {
          this._finished = true;
          this.emit('finish');
        }
        if (cb) cb(err);
      });
      return this;
    }
  }

  class Transform extends Duplex {
    constructor(opts) {
      super(opts);
      if (opts && typeof opts.transform === 'function') this._transform = opts.transform;
      if (opts && typeof opts.flush === 'function') this._flush = opts.flush;
    }
    _transform(chunk, enc, cb) { cb(null, chunk); }
    _flush(cb) { cb(); }
    _write(chunk, enc, cb) {
      this._transform(chunk, enc, (err, data) => {
        if (!err && data !== undefined && data !== null) this.push(data);
        if (cb) cb(err);
      });
    }
    _final(cb) {
      this._flush((err, data) => {
        if (!err && data !== undefined && data !== null) this.push(data);
        this.push(null);
        if (cb) cb(err);
      });
    }
  }

  class PassThrough extends Transform {}

  function pipeline(...args) {
    let cb = typeof args[args.length - 1] === 'function' ? args.pop() : null;
    const streams = args.length === 1 && Array.isArray(args[0]) ? args[0] : args;
    let settled = false;
    const done = (err) => {
      if (settled) return;
      settled = true;
      if (cb) cb(err || null);
    };
    for (let i = 0; i < streams.length; i++) {
      streams[i].on('error', done);
      if (i + 1 < streams.length) streams[i].pipe(streams[i + 1]);
    }
    const last = streams[streams.length - 1];
    if (last) {
      last.on('finish', () => done(null));
      last.on('end', () => done(null));
    }
    return last;
  }

  const promises = {
    pipeline(...streams) {
      return new Promise((resolve, reject) => {
        pipeline(...streams, (err) => { if (err) reject(err); else resolve(); });
      });
    }
  };

  class ReadableStreamDefaultReader {
    constructor(stream) {
      if (!(stream instanceof ReadableStream)) throw new TypeError('ReadableStreamDefaultReader requires a ReadableStream');
      if (stream._locked) throw new TypeError('ReadableStream is locked');
      stream._locked = true;
      this._stream = stream;
    }
    read() { return this._stream ? this._stream._readNext() : Promise.reject(new TypeError('Reader has been released')); }
    releaseLock() { if (this._stream) { this._stream._locked = false; this._stream = null; } }
    cancel(reason) { return this._stream ? this._stream.cancel(reason) : Promise.reject(new TypeError('Reader has been released')); }
  }

  class WritableStreamDefaultWriter {
    constructor(stream) {
      if (!(stream instanceof WritableStream)) throw new TypeError('WritableStreamDefaultWriter requires a WritableStream');
      if (stream._locked) throw new TypeError('WritableStream is locked');
      stream._locked = true;
      this._stream = stream;
      this.ready = Promise.resolve();
    }
    write(chunk) {
      if (!this._stream) return Promise.reject(new TypeError('Writer has been released'));
      if (this._stream._closed) return Promise.reject(new TypeError('WritableStream is closed'));
      return typeof this._stream._sink.write === 'function' ? Promise.resolve(this._stream._sink.write(chunk, {})) : Promise.resolve();
    }
    close() {
      if (!this._stream) return Promise.reject(new TypeError('Writer has been released'));
      this._stream._closed = true;
      return typeof this._stream._sink.close === 'function' ? Promise.resolve(this._stream._sink.close()) : Promise.resolve();
    }
    abort(reason) {
      if (!this._stream) return Promise.reject(new TypeError('Writer has been released'));
      this._stream._closed = true;
      return typeof this._stream._sink.abort === 'function' ? Promise.resolve(this._stream._sink.abort(reason)) : Promise.resolve();
    }
    releaseLock() { if (this._stream) { this._stream._locked = false; this._stream = null; } }
  }

  class ReadableStream {
    constructor(source) {
      this._queue = [];
      this._closed = false;
      this._errored = false;
      this._error = null;
      this._locked = false;
      this._waiters = [];
      this._source = source || {};
      const ctrl = {
        enqueue: (chunk) => {
          if (this._closed || this._errored) return;
          if (this._waiters.length > 0) this._waiters.shift().resolve({ value: chunk, done: false });
          else this._queue.push(chunk);
        },
        close: () => {
          this._closed = true;
          while (this._waiters.length > 0) this._waiters.shift().resolve({ value: undefined, done: true });
        },
        error: (e) => {
          this._errored = true;
          this._error = e;
          while (this._waiters.length > 0) this._waiters.shift().reject(e);
        }
      };
      this._ctrl = ctrl;
      if (typeof this._source.start === 'function') this._source.start(ctrl);
    }
    get locked() { return this._locked; }
    _readNext() {
      if (this._queue.length > 0) return Promise.resolve({ value: this._queue.shift(), done: false });
      if (this._errored) return Promise.reject(this._error);
      if (this._closed) return Promise.resolve({ value: undefined, done: true });
      if (typeof this._source.pull === 'function') {
        const pr = this._source.pull(this._ctrl);
        if (this._queue.length > 0) return Promise.resolve({ value: this._queue.shift(), done: false });
        if (this._closed) return Promise.resolve({ value: undefined, done: true });
        if (pr && typeof pr.then === 'function') {
          return pr.then(() => {
            if (this._queue.length > 0) return { value: this._queue.shift(), done: false };
            if (this._closed) return { value: undefined, done: true };
            return new Promise((resolve, reject) => { this._waiters.push({ resolve, reject }); });
          });
        }
      }
      return new Promise((resolve, reject) => { this._waiters.push({ resolve, reject }); });
    }
    getReader() {
      return new ReadableStreamDefaultReader(this);
    }
    cancel(reason) {
      this._closed = true;
      if (typeof this._source.cancel === 'function') return Promise.resolve(this._source.cancel(reason));
      return Promise.resolve();
    }
    pipeThrough(transform) {
      this.pipeTo(transform.writable);
      return transform.readable;
    }
    async pipeTo(dest) {
      const reader = this.getReader();
      const writer = dest.getWriter();
      try {
        while (true) {
          const r = await reader.read();
          if (r.done) break;
          await writer.write(r.value);
        }
        await writer.close();
      } catch (e) {
        await writer.abort(e);
        throw e;
      } finally {
        reader.releaseLock();
        writer.releaseLock();
      }
    }
    async *[Symbol.asyncIterator]() {
      const r = this.getReader();
      try {
        while (true) {
          const step = await r.read();
          if (step.done) return;
          yield step.value;
        }
      } finally {
        r.releaseLock();
      }
    }
  }

  class WritableStream {
    constructor(sink) {
      this._sink = sink || {};
      this._locked = false;
      this._closed = false;
      if (typeof this._sink.start === 'function') this._sink.start({});
    }
    get locked() { return this._locked; }
    getWriter() {
      return new WritableStreamDefaultWriter(this);
    }
  }

  class TransformStream {
    constructor(transformer) {
      const tr = transformer || {};
      let rCtrl = null;
      this.readable = new ReadableStream({
        start(c) { rCtrl = c; }
      });
      this.writable = new WritableStream({
        write(chunk) {
          if (typeof tr.transform === 'function') return tr.transform(chunk, rCtrl);
          rCtrl.enqueue(chunk);
        },
        close() {
          if (typeof tr.flush === 'function') {
            return Promise.resolve(tr.flush(rCtrl)).then(() => rCtrl.close());
          }
          rCtrl.close();
        },
        abort(reason) { rCtrl.error(reason); }
      });
    }
  }

  const streamMod = { Readable, Writable, Duplex, Transform, PassThrough, pipeline, promises };
  return { streamMod, promises, ReadableStream, WritableStream, TransformStream, ReadableStreamDefaultReader, WritableStreamDefaultWriter };
})()
)JS";

[[maybe_unused]] inline const char* kNetHttpFetchBootstrapJs = R"JS(
((tcp) => {
  class Headers {
    constructor(init) {
      this._map = new Map();
      if (!init) return;
      if (init instanceof Headers) {
        for (const [k, v] of init.entries()) this.append(k, v);
      } else if (Array.isArray(init)) {
        for (const pair of init) if (pair && pair.length >= 2) this.append(pair[0], pair[1]);
      } else if (typeof init === 'object') {
        for (const k of Object.keys(init)) this.append(k, init[k]);
      }
    }
    get(name) {
      const k = String(name).toLowerCase();
      return this._map.has(k) ? this._map.get(k) : null;
    }
    has(name) { return this._map.has(String(name).toLowerCase()); }
    set(name, value) { this._map.set(String(name).toLowerCase(), String(value)); }
    append(name, value) {
      const k = String(name).toLowerCase();
      const v = String(value);
      this._map.set(k, this._map.has(k) ? (this._map.get(k) + ', ' + v) : v);
    }
    delete(name) { this._map.delete(String(name).toLowerCase()); }
    keys() { return this._map.keys(); }
    values() { return this._map.values(); }
    entries() { return this._map.entries(); }
    forEach(cb, thisArg) {
      for (const [k, v] of this._map.entries()) cb.call(thisArg, v, k, this);
    }
    [Symbol.iterator]() { return this._map.entries(); }
  }

  function bodyToBytes(body) {
    if (body === null || body === undefined) return new Uint8Array(0);
    if (body instanceof Uint8Array) return new Uint8Array(body);
    if (body instanceof ArrayBuffer) return new Uint8Array(body.slice(0));
    if (ArrayBuffer.isView(body)) return new Uint8Array(body.buffer, body.byteOffset, body.byteLength);
    return new TextEncoder().encode(String(body));
  }

  class Request {
    constructor(input, init) {
      const opts = init || {};
      if (input instanceof Request) {
        this.url = input.url;
        this.method = (opts.method || input.method || 'GET').toUpperCase();
        this.headers = new Headers(opts.headers || input.headers);
        this._bytes = opts.body !== undefined ? bodyToBytes(opts.body) : new Uint8Array(input._bytes);
      } else {
        this.url = String(input);
        this.method = (opts.method || 'GET').toUpperCase();
        this.headers = new Headers(opts.headers);
        this._bytes = bodyToBytes(opts.body);
      }
      this.bodyUsed = false;
    }
    get body() { return this._bytes.length ? this._bytes : null; }
    async bytes() { this.bodyUsed = true; return new Uint8Array(this._bytes); }
    async arrayBuffer() {
      this.bodyUsed = true;
      const copy = new Uint8Array(this._bytes);
      return copy.buffer;
    }
    async text() { this.bodyUsed = true; return new TextDecoder().decode(this._bytes); }
    async json() { return JSON.parse(await this.text()); }
    clone() {
      const r = new Request(this.url, { method: this.method, headers: this.headers });
      r._bytes = new Uint8Array(this._bytes);
      return r;
    }
  }

  class Response {
    constructor(body, init) {
      const opts = init || {};
      this.status = opts.status !== undefined ? Number(opts.status) : 200;
      this.statusText = opts.statusText !== undefined ? String(opts.statusText) : (this.status === 200 ? 'OK' : '');
      this.headers = new Headers(opts.headers);
      this.url = opts.url ? String(opts.url) : '';
      this._bytes = bodyToBytes(body);
      this.bodyUsed = false;
    }
    get ok() { return this.status >= 200 && this.status < 300; }
    get body() { return this._bytes.length ? this._bytes : null; }
    async bytes() { this.bodyUsed = true; return new Uint8Array(this._bytes); }
    async arrayBuffer() {
      this.bodyUsed = true;
      const copy = new Uint8Array(this._bytes);
      return copy.buffer;
    }
    async text() { this.bodyUsed = true; return new TextDecoder().decode(this._bytes); }
    async json() { return JSON.parse(await this.text()); }
    clone() {
      const r = new Response(null, { status: this.status, statusText: this.statusText, headers: this.headers, url: this.url });
      r._bytes = new Uint8Array(this._bytes);
      return r;
    }
    static json(data, init) {
      const opts = Object.assign({}, init || {});
      const h = new Headers(opts.headers);
      if (!h.has('content-type')) h.set('content-type', 'application/json');
      opts.headers = h;
      return new Response(JSON.stringify(data), opts);
    }
    static redirect(url, status) {
      const st = status === undefined ? 302 : status;
      return new Response(null, { status: st, headers: { location: String(url) } });
    }
  }

  // Active socket registry integrated into runEventLoop() via tcp.setIoTick
  const activeServers = [];
  const activeSockets = [];

  function ioTick() {
    for (let i = activeServers.length - 1; i >= 0; i--) {
      const srv = activeServers[i];
      if (srv._closed || srv._fd < 0) { activeServers.splice(i, 1); continue; }
      while (true) {
        const acc = tcp.accept(srv._fd);
        if (!acc) break;
        if (acc.error) { srv.emit('error', new Error(acc.error)); break; }
        const sock = new Socket();
        sock._attach(acc.fd, acc.remoteAddress, acc.remotePort);
        srv.emit('connection', sock);
      }
    }
    for (let i = activeSockets.length - 1; i >= 0; i--) {
      const s = activeSockets[i];
      if (s._closed || s._fd < 0) { activeSockets.splice(i, 1); continue; }
      const chunk = tcp.recv(s._fd, 65536, 0);
      if (chunk === null) continue;
      if (chunk && chunk.error) {
        s.destroy(new Error(chunk.error));
        continue;
      }
      if (chunk.length === 0) {
        s._ended = true;
        s.emit('end');
        s.destroy();
      } else {
        s.emit('data', chunk);
      }
    }
    return activeServers.length > 0 || activeSockets.length > 0;
  }
  function ensureTick() { tcp.setIoTick(ioTick); }

  class Socket extends EventEmitter {
    constructor() {
      super();
      this._fd = -1;
      this._closed = false;
      this._ended = false;
      this.remoteAddress = '';
      this.remotePort = 0;
    }
    _attach(fd, addr, port) {
      this._fd = fd;
      this.remoteAddress = addr || '';
      this.remotePort = port || 0;
      activeSockets.push(this);
      ensureTick();
    }
    connect(opts, cb) {
      let port = 80, host = '127.0.0.1';
      if (typeof opts === 'number') port = opts;
      else if (opts && typeof opts === 'object') {
        port = Number(opts.port || 80);
        host = opts.host || '127.0.0.1';
      }
      if (typeof cb === 'function') this.once('connect', cb);
      queueMicrotask(() => {
        const r = tcp.connect(port, host, 5000);
        if (r && r.error) {
          const e = new Error(r.error);
          e.code = r.code;
          this.emit('error', e);
          return;
        }
        this._attach(r.fd, r.remoteAddress, r.remotePort);
        this.emit('connect');
      });
      return this;
    }
    write(data, cb) {
      if (this._fd >= 0) {
        const r = tcp.send(this._fd, data);
        if (r && r.error) {
          const e = new Error(r.error);
          e.code = r.code;
          this.emit('error', e);
        }
      }
      if (typeof cb === 'function') cb();
      return true;
    }
    end(data, cb) {
      if (typeof data === 'function') { cb = data; data = undefined; }
      if (data !== undefined) this.write(data);
      if (this._fd >= 0) tcp.shutdownWrite(this._fd);
      if (typeof cb === 'function') cb();
      return this;
    }
    destroy(err) {
      if (this._closed) return this;
      this._closed = true;
      if (this._fd >= 0) { tcp.close(this._fd); this._fd = -1; }
      if (err) this.emit('error', err);
      this.emit('close', !!err);
      return this;
    }
  }

  class NetServer extends EventEmitter {
    constructor(listener) {
      super();
      this._fd = -1;
      this._closed = false;
      this._addr = null;
      if (typeof listener === 'function') this.on('connection', listener);
    }
    listen(port, host, cb) {
      if (typeof host === 'function') { cb = host; host = '127.0.0.1'; }
      if (typeof port === 'object' && port !== null) {
        cb = host;
        host = port.host || '127.0.0.1';
        port = port.port || 0;
      }
      if (typeof cb === 'function') this.once('listening', cb);
      const r = tcp.listen(Number(port || 0), host || '127.0.0.1');
      if (r && r.error) {
        const e = new Error(r.error);
        e.code = r.code;
        queueMicrotask(() => this.emit('error', e));
        return this;
      }
      this._fd = r.fd;
      this._addr = { address: r.address, family: r.family, port: r.port };
      activeServers.push(this);
      ensureTick();
      queueMicrotask(() => this.emit('listening'));
      return this;
    }
    address() { return this._addr; }
    close(cb) {
      if (typeof cb === 'function') this.once('close', cb);
      if (!this._closed) {
        this._closed = true;
        if (this._fd >= 0) { tcp.close(this._fd); this._fd = -1; }
        queueMicrotask(() => this.emit('close'));
      }
      return this;
    }
  }

  function createServer(opts, listener) {
    if (typeof opts === 'function') { listener = opts; opts = {}; }
    return new NetServer(listener);
  }
  function connect(opts, host, cb) {
    if (typeof opts === 'number') {
      if (typeof host === 'function') { cb = host; host = '127.0.0.1'; }
      opts = { port: opts, host: host || '127.0.0.1' };
    } else if (typeof host === 'function') {
      cb = host;
    }
    return new Socket().connect(opts, cb);
  }
  const netMod = { Server: NetServer, Socket, createServer, connect, createConnection: connect };

  // --- HTTP/1.1 Parser & Node.js http + Web fetch ---
  const STATUS_CODES = {
    200: 'OK', 201: 'Created', 204: 'No Content', 301: 'Moved Permanently', 302: 'Found',
    304: 'Not Modified', 400: 'Bad Request', 401: 'Unauthorized', 403: 'Forbidden',
    404: 'Not Found', 405: 'Method Not Allowed', 500: 'Internal Server Error', 502: 'Bad Gateway', 503: 'Service Unavailable'
  };

  function findHeaderEnd(buf) {
    for (let i = 0; i + 3 < buf.length; i++) {
      if (buf[i] === 13 && buf[i + 1] === 10 && buf[i + 2] === 13 && buf[i + 3] === 10) return i;
    }
    return -1;
  }

  function decodeChunked(bodyBuf) {
    const parts = [];
    let pos = 0;
    while (pos < bodyBuf.length) {
      let nl = -1;
      for (let i = pos; i + 1 < bodyBuf.length; i++) {
        if (bodyBuf[i] === 13 && bodyBuf[i + 1] === 10) { nl = i; break; }
      }
      if (nl < 0) return null;
      const line = Buffer.from(bodyBuf.subarray(pos, nl)).toString('utf8').split(';')[0].trim();
      const sz = parseInt(line, 16);
      if (isNaN(sz)) return null;
      pos = nl + 2;
      if (sz === 0) {
        if (pos + 2 > bodyBuf.length) return null;
        return Buffer.concat(parts);
      }
      if (pos + sz + 2 > bodyBuf.length) return null;
      parts.push(bodyBuf.subarray(pos, pos + sz));
      pos += sz + 2;
    }
    return null;
  }

  function parseHttpHead(headStr, isReq) {
    const lines = headStr.split('\r\n');
    const first = lines[0] || '';
    const headers = {};
    for (let i = 1; i < lines.length; i++) {
      const col = lines[i].indexOf(':');
      if (col > 0) {
        const k = lines[i].slice(0, col).trim().toLowerCase();
        const v = lines[i].slice(col + 1).trim();
        headers[k] = headers[k] !== undefined ? (headers[k] + ', ' + v) : v;
      }
    }
    if (isReq) {
      const sp = first.split(' ');
      return { method: sp[0] || 'GET', url: sp[1] || '/', httpVersion: (sp[2] || 'HTTP/1.1').replace('HTTP/', ''), headers };
    }
    const m = /^HTTP\/(\S+)\s+(\d+)\s*(.*)$/.exec(first);
    return {
      httpVersion: m ? m[1] : '1.1',
      statusCode: m ? Number(m[2]) : 200,
      statusMessage: m ? m[3] : '',
      headers
    };
  }

  class IncomingMessage extends EventEmitter {
    constructor(meta) {
      super();
      this.method = meta.method || '';
      this.url = meta.url || '';
      this.httpVersion = meta.httpVersion || '1.1';
      this.statusCode = meta.statusCode || 0;
      this.statusMessage = meta.statusMessage || '';
      this.headers = meta.headers || {};
    }
  }

  class ServerResponse extends EventEmitter {
    constructor(socket) {
      super();
      this._socket = socket;
      this.statusCode = 200;
      this.statusMessage = '';
      this._headers = {};
      this._headersSent = false;
      this._chunks = [];
    }
    setHeader(k, v) { this._headers[String(k).toLowerCase()] = String(v); }
    getHeader(k) { return this._headers[String(k).toLowerCase()]; }
    writeHead(code, msg, hdrs) {
      this.statusCode = Number(code);
      if (typeof msg === 'object' && msg !== null) { hdrs = msg; msg = ''; }
      if (msg) this.statusMessage = String(msg);
      if (hdrs) for (const k of Object.keys(hdrs)) this.setHeader(k, hdrs[k]);
      return this;
    }
    write(chunk) {
      this._chunks.push(Buffer.isBuffer(chunk) ? chunk : Buffer.from(String(chunk)));
      return true;
    }
    end(chunk, cb) {
      if (typeof chunk === 'function') { cb = chunk; chunk = undefined; }
      if (chunk !== undefined) this.write(chunk);
      const body = Buffer.concat(this._chunks);
      if (this._headers['content-length'] === undefined && this._headers['transfer-encoding'] === undefined) {
        this._headers['content-length'] = String(body.length);
      }
      if (this._headers['connection'] === undefined) this._headers['connection'] = 'close';
      const stMsg = this.statusMessage || STATUS_CODES[this.statusCode] || 'OK';
      let head = 'HTTP/1.1 ' + this.statusCode + ' ' + stMsg + '\r\n';
      for (const k of Object.keys(this._headers)) head += k + ': ' + this._headers[k] + '\r\n';
      head += '\r\n';
      this._headersSent = true;
      this._socket.write(Buffer.concat([Buffer.from(head), body]));
      this._socket.end();
      this._socket.destroy();
      this.emit('finish');
      if (typeof cb === 'function') cb();
    }
  }

  function createHttpServer(reqListener) {
    const srv = new NetServer((sock) => {
      let buf = Buffer.alloc(0);
      let dispatched = false;
      sock.on('data', (chunk) => {
        if (dispatched) return;
        buf = Buffer.concat([buf, chunk]);
        const hend = findHeaderEnd(buf);
        if (hend < 0) return;
        const headStr = Buffer.from(buf.subarray(0, hend)).toString('utf8');
        const meta = parseHttpHead(headStr, true);
        const rest = buf.subarray(hend + 4);
        let body = null;
        if (meta.headers['transfer-encoding'] && meta.headers['transfer-encoding'].toLowerCase().includes('chunked')) {
          body = decodeChunked(rest);
          if (body === null) return;
        } else {
          const cl = meta.headers['content-length'] ? parseInt(meta.headers['content-length'], 10) : 0;
          if (rest.length < cl) return;
          body = Buffer.from(rest.subarray(0, cl));
        }
        dispatched = true;
        const req = new IncomingMessage(meta);
        const res = new ServerResponse(sock);
        srv.emit('request', req, res);
        queueMicrotask(() => {
          if (body.length > 0) req.emit('data', body);
          req.emit('end');
        });
      });
    });
    if (typeof reqListener === 'function') srv.on('request', reqListener);
    return srv;
  }

  function normalizeHttpOpts(urlOrOpts, opts) {
    let o = {};
    if (typeof urlOrOpts === 'string' || urlOrOpts instanceof URL) {
      const u = urlOrOpts instanceof URL ? urlOrOpts : new URL(urlOrOpts);
      o.hostname = u.hostname;
      o.port = u.port ? Number(u.port) : (u.protocol === 'https:' ? 443 : 80);
      o.path = (u.pathname || '/') + (u.search || '');
      o.protocol = u.protocol;
      if (opts && typeof opts === 'object') Object.assign(o, opts);
    } else if (urlOrOpts && typeof urlOrOpts === 'object') {
      o = Object.assign({}, urlOrOpts);
    }
    o.method = (o.method || 'GET').toUpperCase();
    o.hostname = o.hostname || o.host || '127.0.0.1';
    o.port = Number(o.port || 80);
    o.path = o.path || '/';
    o.headers = Object.assign({}, o.headers || {});
    return o;
  }

  class ClientRequest extends EventEmitter {
    constructor(opts, cb) {
      super();
      this._opts = opts;
      this._chunks = [];
      this._ended = false;
      if (typeof cb === 'function') this.on('response', cb);
    }
    setHeader(k, v) { this._opts.headers[k] = String(v); }
    write(chunk) {
      this._chunks.push(Buffer.isBuffer(chunk) ? chunk : Buffer.from(String(chunk)));
      return true;
    }
    end(chunk, cb) {
      if (typeof chunk === 'function') { cb = chunk; chunk = undefined; }
      if (chunk !== undefined) this.write(chunk);
      if (this._ended) return this;
      this._ended = true;
      const body = Buffer.concat(this._chunks);
      const o = this._opts;
      const hdrs = {};
      for (const k of Object.keys(o.headers)) hdrs[k.toLowerCase()] = o.headers[k];
      if (!hdrs['host']) hdrs['host'] = o.port === 80 ? o.hostname : (o.hostname + ':' + o.port);
      if (!hdrs['connection']) hdrs['connection'] = 'close';
      if (body.length > 0 && !hdrs['content-length']) hdrs['content-length'] = String(body.length);
      let reqStr = o.method + ' ' + o.path + ' HTTP/1.1\r\n';
      for (const k of Object.keys(hdrs)) reqStr += k + ': ' + hdrs[k] + '\r\n';
      reqStr += '\r\n';
      const sock = connect({ port: o.port, host: o.hostname });
      let raw = Buffer.alloc(0);
      sock.on('error', (err) => this.emit('error', err));
      sock.on('connect', () => {
        sock.write(Buffer.concat([Buffer.from(reqStr), body]));
        sock.end();
        if (typeof cb === 'function') cb();
      });
      sock.on('data', (c) => { raw = Buffer.concat([raw, c]); });
      sock.on('end', () => {
        const hend = findHeaderEnd(raw);
        if (hend < 0) {
          this.emit('error', new Error('Invalid HTTP response'));
          return;
        }
        const meta = parseHttpHead(Buffer.from(raw.subarray(0, hend)).toString('utf8'), false);
        const rest = raw.subarray(hend + 4);
        let resBody = rest;
        if (meta.headers['transfer-encoding'] && meta.headers['transfer-encoding'].toLowerCase().includes('chunked')) {
          const dec = decodeChunked(rest);
          if (dec !== null) resBody = dec;
        } else if (meta.headers['content-length'] !== undefined) {
          const cl = parseInt(meta.headers['content-length'], 10);
          if (!isNaN(cl) && rest.length >= cl) resBody = Buffer.from(rest.subarray(0, cl));
        }
        const im = new IncomingMessage(meta);
        this.emit('response', im);
        queueMicrotask(() => {
          if (resBody.length > 0) im.emit('data', resBody);
          im.emit('end');
        });
      });
      return this;
    }
  }

  function httpRequest(urlOrOpts, opts, cb) {
    if (typeof opts === 'function') { cb = opts; opts = undefined; }
    return new ClientRequest(normalizeHttpOpts(urlOrOpts, opts), cb);
  }
  function httpGet(urlOrOpts, opts, cb) {
    const req = httpRequest(urlOrOpts, opts, cb);
    req.end();
    return req;
  }

  function fetch(input, init) {
    return new Promise((resolve, reject) => {
      let reqObj;
      try {
        reqObj = input instanceof Request ? input : new Request(input, init);
      } catch (e) {
        reject(e);
        return;
      }
      let u;
      try {
        u = new URL(reqObj.url);
      } catch (e) {
        reject(new TypeError('Invalid URL: ' + reqObj.url));
        return;
      }
      if (u.protocol !== 'http:') {
        reject(new TypeError('Unsupported protocol: ' + u.protocol));
        return;
      }
      const hdrObj = {};
      reqObj.headers.forEach((v, k) => { hdrObj[k] = v; });
      const creq = httpRequest(u, { method: reqObj.method, headers: hdrObj }, (im) => {
        const chunks = [];
        im.on('data', (c) => chunks.push(c));
        im.on('end', () => {
          const body = Buffer.concat(chunks);
          resolve(new Response(body, {
            status: im.statusCode,
            statusText: im.statusMessage,
            headers: im.headers,
            url: reqObj.url
          }));
        });
      });
      creq.on('error', (err) => reject(new TypeError('fetch failed: ' + err.message)));
      if (reqObj._bytes && reqObj._bytes.length > 0) creq.end(Buffer.from(reqObj._bytes));
      else creq.end();
    });
  }

  const httpMod = {
    createServer: createHttpServer,
    request: httpRequest,
    get: httpGet,
    IncomingMessage,
    ServerResponse,
    ClientRequest,
    STATUS_CODES
  };
  return { netMod, httpMod, Headers, Request, Response, fetch };
})
)JS";

inline void JSRuntime::ensureWebFetch() {
  if (!enableNodeHostAPIs)
    return;
  ensureWebFetchTier1();
}

// --- Host Callbacks Exposed to JIT via JitSym ---

JSVal js_def_accessor(JSRuntime* rt, JSVal obj, uintptr_t pid, JSVal fn, uintptr_t isSet);
inline bool canFlipPropIcMega(const PropIC* ic) {
  return !ic->mega && (!ic->owner || (ic->owner->jitTier >= 2 && ic->owner->icRecompiles >= 2 && !ic->owner->asyncQueued));
}
JSVal js_getprop(JSRuntime* rt, JSVal o, PropIC* ic);
inline void storeDict(JSObject* o, JSDict::Entry* e, JSVal v) {
  if (isHeapVal(v)) {
    o->flags |= OBJ_HAS_HEAP;
    JSRuntime::wbObj(o);
  }
  e->val = v;
}
// Private names, and DefineField of a public one
inline JSVal js_setfield(JSRuntime* rt, JSVal o, PropIC* ic, JSVal v) {
  if (ic->priv != FIELD_DEFINE)
    rt->privSet(o, ic, v);
  else if (JSObject* obj = isTag(o, TAG_OBJ) ? asPtr<JSObject>(o) : nullptr; obj && !(obj->flags & (OBJ_SLOW_SET | OBJ_ODD | OBJ_KEPT_META)))
    rt->storeOwn(obj, ic->propId, v, ic);
  else
    js_def_accessor(rt, o, ic->propId, v, 3);
  if (__builtin_expect(ic->icFlags & 2u, 0))
    rt->noteIcStaleHit(ic->owner);
  return v;
}
JSVal js_setprop(JSRuntime* rt, JSVal o, PropIC* ic, JSVal v);
JSVal js_setprop_strict(JSRuntime* rt, JSVal o, PropIC* ic, JSVal v);
inline JSVal js_delprop(JSRuntime* rt, JSVal o, uintptr_t pid, uintptr_t strict) { return rt->delProp(o, (u32)pid, strict != 0); }
// Compiled code came here with something that it was not compiled for
inline void noteElemHit(JSRuntime* rt, ElemIC* ic) {
  if (__builtin_expect(ic->seen() != ic->compiledFor, 0))
    rt->noteIcStaleHit(ic->owner);
}
inline JSVal js_getelem(JSRuntime* rt, JSVal o, JSVal i, ElemIC* ic) {
  if (isNullish(o))
    rt->throwNullishElem(o, i);
  JSVal r = rt->getElem(o, i, ic);
  // Compiled code that expects numbers leaves with such a value, the next one shall not
  if (r >= (JSVal)TAG_OBJ)
    ic->sawNonNum = true;
  noteElemHit(rt, ic);
  return r;
}
inline JSVal js_setelem(JSRuntime* rt, JSVal o, JSVal i, JSVal v, ElemIC* ic) {
  rt->setElem(o, i, v, ic, false);
  noteElemHit(rt, ic);
  return v;
}
inline JSVal js_setelem_strict(JSRuntime* rt, JSVal o, JSVal i, JSVal v, ElemIC* ic) {
  rt->setElem(o, i, v, ic, true);
  noteElemHit(rt, ic);
  return v;
}
inline JSVal js_throw_tdz(JSRuntime* rt, uintptr_t name) {
  rt->throwTdz((u32)name);
}
inline JSVal js_check_deadline(JSRuntime* rt) {
  rt->checkExecDeadlineSlow();
  return JS_UNDEF;
}
JSVal js_throw_const(JSRuntime* rt, uintptr_t kind);
JSVal js_store_global_tdz(JSRuntime* rt, uintptr_t gid, JSVal val, uintptr_t aux);
inline JSVal js_coerce_sloppy_this(JSRuntime* rt, JSVal tv) { return rt->coerceSloppyThis(tv); }
inline JSVal js_delelem(JSRuntime* rt, JSVal o, JSVal i, uintptr_t strict) { return rt->delElem(o, i, strict != 0); }
inline double js_tonum(JSRuntime* rt, JSVal v) { return rt->toNumberVal(v); }
inline u64 loadSmallBytes(const char* p, u32 n) { return vmLoadSmallBytes(p, n); }
inline u64 combineSmallBytes(u64 wa, u32 na, u64 wb, u32 nb) { return vmCombineSmallBytes(wa, na, wb, nb); }
inline void storeSmallNum4(char* dst, u64 nw, u32 nlen) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
  u32 w32 = (u32)(nw << ((4u - nlen) * 8u));
  memcpy(dst, &w32, 4);
#else
  (void)nlen;
  memcpy(dst, &nw, 4);
#endif
}
// Added to B_ADD and B_SUB for ++ and --, whose right side is 1 in the type of the left one
inline constexpr u32 kBinStep = 256;
JSVal js_binop(JSRuntime* rt, uintptr_t sub, JSVal a, JSVal b);
JSVal js_str_append_owned(JSRuntime* rt, JSVal a, JSVal b);
JSVal js_concat3(JSRuntime* rt, JSVal a, JSVal b, JSVal c);
inline JSVal js_unop(JSRuntime* rt, uintptr_t sub, JSVal v) {
  GcFrame gf{rt->gcTop, &v, 1};
  rt->gcTop = &gf;
  rt->maybeGC();
  JSVal res = rt->evalUn((u32)sub, v);
  rt->gcTop = gf.prev;
  return res;
}
inline double js_fmod(double a, double b) { return vmFastFmod(a, b); }
inline double js_pow(double a, double b) { return vmPowNaN(a, b); }
inline double js_sin(double a) { return std::sin(a); }
inline double js_cos(double a) { return std::cos(a); }
inline double js_tan(double a) { return std::tan(a); }
inline double js_exp(double a) { return std::exp(a); }
inline double js_log(double a) { return std::log(a); }
inline JSVal js_map_set(JSRuntime*, JSVal th, JSVal k, JSVal v) {
  if (auto* m = asNativeVal<JSMap, NK_MAP>(th)) {
    m->set(k, v);
    if (isHeapVal(k) || isHeapVal(v))
      JSRuntime::wbObj(asPtr<JSObject>(th));
  }
  return th;
}
JSVal js_gen_next(JSRuntime* rt, JSVal th, JSVal arg);
inline JSVal js_make_iter_result(JSRuntime* rt, JSVal val, uintptr_t done) {
  return rt->makeIterResult(val, done != 0);
}
JSVal js_call_interp(JSRuntime* rt, JSClosure* cl, JSVal thisVal, const JSVal* args, uintptr_t argc);
JSVal js_try_enter(JSRuntime* rt, ErrFrame* ef, JSProto* p, uintptr_t region);
// After an error: the number of the try whose handler runs now, in the one around it
inline uintptr_t js_try_caught(JSRuntime* rt, ErrFrame* ef) {
  rt->clearDeadStack();
  rt->errTop = ef->prev;
  if (rt->execTimedOut)
    rt->throwVal(rt->thrownVal);
  const u32 region = ef->jitRegion;
  ef->jitRegion = ef->jit->tryRegions[region - 1].outer;
  if (ef->jitRegion)
    rt->errTop = ef;
  return region;
}

inline JSVal js_call_reenter(JSRuntime* rt, JSClosure* cl, JSVal thisVal, const JSVal* args, uintptr_t argc) {
  return rt->runFunc(cl, thisVal, args, (u32)argc);
}
inline JSVal js_call_reenter_0(JSRuntime* rt, JSClosure* cl, JSVal th) { return rt->runFunc(cl, th, nullptr, 0); }
inline JSVal js_call_reenter_1(JSRuntime* rt, JSClosure* cl, JSVal th, JSVal a0) { return rt->runFunc(cl, th, &a0, 1); }
inline JSVal js_call_reenter_2(JSRuntime* rt, JSClosure* cl, JSVal th, JSVal a0, JSVal a1) {
  JSVal a[2] = {a0, a1};
  return rt->runFunc(cl, th, a, 2);
}
inline JSVal js_call_reenter_3(JSRuntime* rt, JSClosure* cl, JSVal th, JSVal a0, JSVal a1, JSVal a2) {
  JSVal a[3] = {a0, a1, a2};
  return rt->runFunc(cl, th, a, 3);
}
inline JSVal js_call_reenter_4(JSRuntime* rt, JSClosure* cl, JSVal th, JSVal a0, JSVal a1, JSVal a2, JSVal a3) {
  JSVal a[4] = {a0, a1, a2, a3};
  return rt->runFunc(cl, th, a, 4);
}
inline JSVal js_call_reenter_5(JSRuntime* rt, JSClosure* cl, JSVal th, JSVal a0, JSVal a1, JSVal a2, JSVal a3, JSVal a4) {
  JSVal a[5] = {a0, a1, a2, a3, a4};
  return rt->runFunc(cl, th, a, 5);
}
inline JSVal js_call_reenter_6(JSRuntime* rt, JSClosure* cl, JSVal th, JSVal a0, JSVal a1, JSVal a2, JSVal a3, JSVal a4, JSVal a5) {
  JSVal a[6] = {a0, a1, a2, a3, a4, a5};
  return rt->runFunc(cl, th, a, 6);
}
inline JSVal js_call_reenter_7(JSRuntime* rt, JSClosure* cl, JSVal th, JSVal a0, JSVal a1, JSVal a2, JSVal a3, JSVal a4, JSVal a5, JSVal a6) {
  JSVal a[7] = {a0, a1, a2, a3, a4, a5, a6};
  return rt->runFunc(cl, th, a, 7);
}
inline JSVal js_call_reenter_8(JSRuntime* rt, JSClosure* cl, JSVal th, JSVal a0, JSVal a1, JSVal a2, JSVal a3, JSVal a4, JSVal a5, JSVal a6, JSVal a7) {
  JSVal a[8] = {a0, a1, a2, a3, a4, a5, a6, a7};
  return rt->runFunc(cl, th, a, 8);
}
inline JSVal js_call_reenter_9(JSRuntime* rt, JSClosure* cl, JSVal th, JSVal a0, JSVal a1, JSVal a2, JSVal a3, JSVal a4, JSVal a5, JSVal a6, JSVal a7, JSVal a8) {
  JSVal a[9] = {a0, a1, a2, a3, a4, a5, a6, a7, a8};
  return rt->runFunc(cl, th, a, 9);
}
inline JSVal js_call_reenter_10(JSRuntime* rt, JSClosure* cl, JSVal th, JSVal a0, JSVal a1, JSVal a2, JSVal a3, JSVal a4, JSVal a5, JSVal a6, JSVal a7, JSVal a8, JSVal a9) {
  JSVal a[10] = {a0, a1, a2, a3, a4, a5, a6, a7, a8, a9};
  return rt->runFunc(cl, th, a, 10);
}
inline void* const kJsCallReenterFixed[11] = {
    (void*)&js_call_reenter_0, (void*)&js_call_reenter_1, (void*)&js_call_reenter_2, (void*)&js_call_reenter_3,
    (void*)&js_call_reenter_4, (void*)&js_call_reenter_5, (void*)&js_call_reenter_6, (void*)&js_call_reenter_7,
    (void*)&js_call_reenter_8, (void*)&js_call_reenter_9, (void*)&js_call_reenter_10};
inline void* JSRuntime::reenterFixedFor(u32 nparams) {
  return nparams < countof(kJsCallReenterFixed) ? kJsCallReenterFixed[nparams] : nullptr;
}
// Whether a function still enters c, or will once c is installed
inline bool JSRuntime::isCodeOf(const JitCode& c, const std::pair<JSProto*, u32>& made) const {
  const JSProto* const p = made.first;
  if (!c.img)
    return p->jitProtoEpoch == made.second;
  const auto has = [&](const void* at) { return (uintptr_t)at - (uintptr_t)c.img->base < c.img->size; };
  return has((const void*)p->jitEntry) || has(p->jitFast) || has((const void*)p->baselineEntry) ||
         has(p->baselineFast) || has((const void*)p->jitGen) ||
         (p->osr && std::any_of(p->osr->osrEntries.begin(), p->osr->osrEntries.end(), [&](const auto& e) { return has((const void*)e.second); }));
}
// Nothing calls the compiled code of p any more, neither other code nor the runtime. It can be compiled again
inline void JSRuntime::dropJitEntry(JSProto* p, bool clearBaseline) {
  ++p->jitProtoEpoch;
  if (p->jitEntry || p->jitFast)
    patchOutProto(p);
  p->jitEntry = nullptr;
  p->jitFast = nullptr;
  p->jitFastKey = 0;
  p->jitFastFixed = false;
  p->jitTried = false;
  p->jitTier = 0;
  p->asyncQueued = 0;
  if (clearBaseline) {
    p->baselineEntry = nullptr;
    p->baselineFast = nullptr;
    p->baselineFastFixed = false;
    p->deoptState.baselineEpoch = 0;
  }
}
inline bool JSRuntime::restoreBaselineOrDrop(JSProto* p) {
  if (p && p->deoptState.shouldDropToBaseline(p->baselineEntry != nullptr, jitInvalidEpoch) &&
      p->baselineEntry != p->jitEntry) {
    ++p->jitProtoEpoch;
    p->jitEntry = p->baselineEntry;
    p->jitFast = p->baselineFast;
    p->jitFastFixed = p->baselineFastFixed;
    p->jitTier = 1;
    p->jitTried = true;
    p->asyncQueued = 0;
    p->updateJitFastKey();
    void* ffb = (p->jitFast && p->jitFastFixed) ? p->jitFast : reenterFixedFor(p->nparams);
    patchJitCallers(p, (void*)p->jitEntry, ffb);
    return true;
  }
  dropJitEntry(p, false);
  return false;
}
// The same for code that is entered in the middle: in a loop, or as a step of a generator
inline void JSRuntime::dropJitLoops(JSProto* p) {
  if (p->osr) {
    p->osr->osrEntries.clear();
    p->osr->osrTried.clear();
  }
  if (p->suspends()) {  // what is being made for it relies on the same
    ++p->jitProtoEpoch;
    p->asyncQueued = 0;
  }
  p->jitGen = nullptr;
  p->jitGenTried = false;
}
inline void JSRuntime::dropJitCode(JSProto* p) {
  dropJitEntry(p);
  dropJitLoops(p);
}
inline void JSRuntime::patchOutProto(JSProto* p) {
  if (!p)
    return;
  void* ffb = (p->nparams < countof(kJsCallReenterFixed)) ? kJsCallReenterFixed[p->nparams] : nullptr;
  patchJitCallers(p, (void*)&js_call_reenter, ffb);
}
inline PropIC* tableCacheAt(JSProto* p, u32 pc) {
  if (pc >= p->code.size() || (p->code[pc].op != BcOp::GetProp && p->code[pc].op != BcOp::SetProp))
    return nullptr;
  PropIC* const ic = &p->propICs[p->code[pc].imm];
  return ic->dictIdx != ~0u ? ic : nullptr;
}
// Compiled code keeps closures that do not escape, and the cells they capture, in its frame. What may outlive the frame
// gets copies on the heap from here: one for each, so that what was shared stays shared. Does not collect
struct StackMover {
  JSRuntime* rt;
  std::vector<std::pair<const void*, void*>> moved;

  void* find(const void* p) const {
    for (const auto& m : moved)
      if (m.first == p)
        return m.second;
    return nullptr;
  }
  Upval* cell(Upval* u) {
    if (!u || !(u->flags & UV_STACK))
      return u;
    if (void* p = find(u))
      return static_cast<Upval*>(p);
    Upval* n = rt->newUpval(JS_UNDEF);
    moved.emplace_back(u, n);
    n->val = val(u->val);
    return n;
  }
  JSVal val(JSVal v);
  // A captured cell: itself on the heap, and no closure of a frame in it
  Upval* captured(Upval* u) {
    u = cell(u);
    if (isTag(u->val, TAG_FUNC) && (asPtr<JSClosure>(u->val)->flags & CL_STACK)) {
      u->val = val(u->val);
      JSRuntime::wbUpvalVal(u, u->val);
    }
    return u;
  }
};
JSVal js_materialize_cl(JSRuntime* rt, JSVal v);
JSVal js_bailout(JSRuntime* rt, JSClosure* cl, JSVal thisVal, u64 pcAndCounts, const JSVal* buf);
JSVal js_str_le32_slow(JSRuntime* rt, JSVal sVal, JSVal pVal, uintptr_t isBE);
JSVal js_u8_le32_slow(JSRuntime* rt, JSVal uVal, JSVal pVal, uintptr_t isBE);
inline JSVal js_typeof(JSRuntime* rt, JSVal v) { return rt->evalTypeof(v); }
inline uintptr_t js_truthy(JSVal v) { return isTruthy(v) ? 1 : 0; }
inline JSVal js_new_inst(JSRuntime* rt, JSObject* protoObj) {
  JSVal pr = protoObj ? fromPtr(TAG_OBJ, protoObj) : JS_UNDEF;
  GcFrame gf{rt->gcTop, &pr, 1};
  rt->gcTop = &gf;
  JSVal res = fromPtr(TAG_OBJ, rt->newObject(rt->rootShapeForProto(protoObj), protoObj));
  rt->gcTop = gf.prev;
  return res;
}
JSVal js_new_obj(JSRuntime* rt, JSProto* pr, uintptr_t lit, JSVal* vals);
JSVal js_new_arr(JSRuntime* rt, uintptr_t n, JSVal* vals);
inline JSVal js_new_typed(JSRuntime* rt, uintptr_t k, JSVal len) {
  GcFrame gf{rt->gcTop, &len, 1};
  rt->gcTop = &gf;
  rt->maybeGC();
  JSVal res = makeTypedFromArgs(rt, (u32)k, &len, 1);
  rt->gcTop = gf.prev;
  return res;
}
inline JSVal js_alloc_upval(JSRuntime* rt) {
  rt->maybeGC();
  return fromPtr(TAG_UPVAL, rt->newUpval(JS_UNDEF));
}
JSVal js_closure(JSRuntime* rt, JSClosure* curCl, JSProto* sub, JSVal* locals);
JSVal js_materialize_cl(JSRuntime* rt, JSVal v);
// A value in the message of an error, without calls of the program
inline std::string briefText(JSRuntime* rt, JSVal v) {
  if (isTag(v, TAG_FUNC))
    return rt->toString(fnText(rt, asPtr<JSClosure>(v)));
  return isObjectLike(v) ? "#<Object>" : rt->toString(v);
}
JSVal js_set_class_proto(JSRuntime* rt, JSVal ctorV, JSVal baseV);
inline JSVal js_set_home_obj(JSRuntime*, JSVal home, JSVal fnV) {
  if (isTag(fnV, TAG_FUNC)) {
    asPtr<JSClosure>(fnV)->homeObj = home;
    JSRuntime::wbClosureVal(asPtr<JSClosure>(fnV), home);
  }
  return fnV;
}
JSObject* resolveSuperProto(JSRuntime* rt, JSClosure* cl);
// In place of a name: gives a reference to `super`, on which assignments and other keys work as on an object
inline constexpr u32 kSuperRef = UINT32_MAX;
[[gnu::noinline, gnu::cold]] JSVal makeSuperRef(JSRuntime* rt, JSObject* proto, JSVal thisVal);
inline JSVal js_get_super_prop(JSRuntime* rt, JSClosure* cl, JSVal thisVal, uintptr_t pid) {
  JSObject* sp = resolveSuperProto(rt, cl);
  if (__builtin_expect((u32)pid == kSuperRef, 0))
    return makeSuperRef(rt, sp, thisVal);
  return rt->superGet(sp ? fromPtr(TAG_OBJ, sp) : JS_NULL, (u32)pid, thisVal);
}
inline JSVal js_get_super_elem(JSRuntime* rt, JSClosure* cl, JSVal thisVal, JSVal key) {
  JSObject* sp = resolveSuperProto(rt, cl);
  return rt->superGet(sp ? fromPtr(TAG_OBJ, sp) : JS_NULL, rt->propKeyId(key), thisVal);
}
JSVal natThrowTypeError(JSRuntime* rt, JSVal th, const JSVal*, u32);
// The promises of asynchronous functions that never wait
JSVal natAsyncReturned(JSRuntime* rt, JSVal, const JSVal* a, u32);
JSVal natAsyncThrew(JSRuntime* rt, JSVal, const JSVal* a, u32);
[[gnu::noinline, gnu::cold]] u32 makeArgsShape(JSRuntime* rt, u32 argc, bool strict);
[[gnu::noinline, gnu::cold]] JSVal js_make_arguments(JSRuntime* rt, JSClosure* cl, JSVal* paramCells, const JSVal* args, uintptr_t argc);
[[gnu::noinline, gnu::cold]] JSVal js_args_elem_slow(JSRuntime* rt, JSClosure* cl, JSVal* paramCells, const JSVal* args, uintptr_t argc, JSVal idx);
inline JSVal js_del_global(JSRuntime* rt, uintptr_t gid64) {
  u32 gid = (u32)gid64;
  if (gid >= rt->globals.size())
    return JS_TRUE;
  return !rt->globalLexical[gid] && rt->globalDelete(rt->globalScope[gid], rt->internProp(rt->globalNames[gid])) ? JS_TRUE : JS_FALSE;
}
inline JSVal js_get_new_target(JSRuntime* rt, JSClosure* cl) {
  // Compiled code calls a derived constructor without a pending one if it is its own new.target
  JSVal nt = (rt->pendingNewTargetCl == cl) ? rt->pendingNewTarget : cl->proto->isDerivedCtor ? fromPtr(TAG_FUNC, cl)
                                                                                              : JS_UNDEF;
  rt->pendingNewTargetCl = nullptr;
  return nt;
}
// Calls a built-in function of the realm that runs
[[gnu::always_inline]] inline JSVal JSRuntime::callNative(JSClosure* cl, JSVal thisVal, const JSVal* args, u32 argc) {
  const InCompiled in(this);
  ++callDepth;
  JSClosure* prev = curNativeCl;
  JSVal natRoots[3] = {fromPtr(TAG_FUNC, cl), thisVal, prev ? fromPtr(TAG_FUNC, prev) : JS_UNDEF};
  GcFrame gfNat{gcTop, natRoots, 3};
  gcTop = &gfNat;
  const JSVal* vbase = vstack.data();
  bool argsInVstack = args && args >= vbase && args < vbase + vstack.size();
  GcFrame gfArgs{gcTop, const_cast<JSVal*>(args), (!argsInVstack && args) ? argc : 0};
  if (!argsInVstack && args && argc)
    gcTop = &gfArgs;
  if (cl->nupvals)
    curNativeCl = cl;
  JSVal r = cl->native(this, thisVal, args, argc);
  if (cl->nupvals)
    curNativeCl = prev;
  gcTop = gfNat.prev;
  --callDepth;
  return r;
}
JSVal js_call_val(JSRuntime* rt, JSVal callee, JSVal thisVal, uintptr_t argc, JSVal* args, CallIC* ic);
inline JSVal js_call_val_scope(JSRuntime* rt, JSVal callee, JSVal thisVal, uintptr_t argc, JSVal* args, CallIC* ic) {
  return js_call_val(rt, callee, rt->thisOfCall(callee, thisVal, rt->curScope), argc, args, ic);
}
inline JSVal js_call_apply_args(JSRuntime* rt, JSVal callee, JSVal tv, JSVal thisArg, JSClosure* curCl,
                                const JSVal* origArgs, uint64_t origArgc) {
  if (__builtin_expect(callee == rt->fnFnApply && isTag(tv, TAG_FUNC), 1))
    return callWithCopy(rt, tv, thisArg, origArgs, (u32)origArgc);
  JSVal roots[4] = {callee, tv, thisArg, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  roots[3] = js_make_arguments(rt, curCl, nullptr, origArgs, origArgc);
  JSVal callArgs[2] = {roots[2], roots[3]};
  JSVal r = rt->call(roots[0], roots[1], callArgs, 2);
  rt->gcTop = gf.prev;
  return r;
}
inline bool isDirectT3Ta(const JSProto* p) {
  if (!p || p->propICs.size() > 4u || p->elemICs.empty())
    return false;
  if (p->hasLoops ? (p->code.size() > 6000u) : (p->elemICs.size() < 16u || p->code.size() > 2000u))
    return false;
  for (const ElemIC& ic : p->elemICs)
    if (ic.kind >= 1u && ic.kind < EK_ARR)
      return true;
  return false;
}
uintptr_t js_promote_tier2(JSRuntime* rt, JSProto* p);
uintptr_t js_promote_tier3(JSRuntime* rt, JSProto* p);
inline JSVal js_call_apply_args_jit(JSRuntime* rt, JSVal* info, JSClosure* curCl,
                                    const JSVal* origArgs, uintptr_t origArgc, CallIC* ic) {
  rt->checkCallee(info[0], false, ic);
  rt->recCall(ic, info[0]);
  if (__builtin_expect(ic && (ic->icFlags & 2u), 0))
    rt->noteIcStaleHit(ic->owner);
  return js_call_apply_args(rt, info[0], info[1], info[2], curCl, origArgs, origArgc);
}
inline JSVal js_construct(JSRuntime* rt, JSVal ctor, uintptr_t argc, JSVal* args, CallIC* ic) {
  rt->checkCallee(ctor, true, ic);
  rt->recCall(ic, ctor);
  if (__builtin_expect(ic && (ic->icFlags & 2u), 0))
    rt->noteIcStaleHit(ic->owner);
  return rt->construct(ctor, args, (u32)argc);
}
// Runs fn with a copy of the elements, which the program cannot change
template <class Fn>
JSVal withItemsOf(JSRuntime* rt, JSArray* a, Fn&& fn) {
  constexpr u32 kFew = 16;  // on the stack
  JSVal few[kFew];
  const u32 n = a->len;
  OnFrame<std::vector<JSVal>> many(n > kFew ? rt : nullptr);
  if (n > kFew)
    many.resize(n);
  JSVal* const args = n > kFew ? many.data() : few;
  if (a->flags & (ARR_BIG_SPARSE | ARR_SPARSE | ARR_I32))
    for (u32 i = 0; i < n; i++)
      args[i] = rt->arrGetAt(a, i);
  else if (n > kFew)
    std::copy_n(a->data, n, args);
  else
    copyFewVals(a->data, n, args);
  GcFrame gf{rt->gcTop, args, n};
  rt->gcTop = &gf;
  const JSVal r = fn(args, n);
  rt->gcTop = gf.prev;
  return r;
}
JSVal js_call_super(JSRuntime* rt, JSClosure* cl, JSVal thisVal, uintptr_t argc, JSVal* args, JSVal curNT);
inline JSVal js_call_super_spread(JSRuntime* rt, JSClosure* cl, JSVal thisVal, JSVal argArr, JSVal curNT) {
  JSVal roots[4] = {fromPtr(TAG_FUNC, cl), thisVal, argArr, curNT};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  const JSVal r = isTag(argArr, TAG_ARR) ? withItemsOf(rt, asPtr<JSArray>(argArr), [&](JSVal* p, u32 n) { return js_call_super(rt, cl, thisVal, n, p, curNT); })
                                         : js_call_super(rt, cl, thisVal, 0, nullptr, curNT);
  rt->gcTop = gf.prev;
  rt->takePlainCtor(cl);
  return r;
}
// Operands of CallSpread: 0 a call, 1 one of a method, 2 `new`, 3 super()
inline constexpr u32 SPREAD_ITEMS = 4;  // an array, a value and whether it is a hole become the array with the items of the value
JSVal js_spread(JSRuntime* rt, JSVal into, JSVal v, JSVal isHole);
JSVal js_call_spread(JSRuntime* rt, uintptr_t mode, JSVal callee, JSVal thisVal, JSVal argArr, CallIC* ic);
inline JSVal js_call_spread_scope(JSRuntime* rt, uintptr_t mode, JSVal callee, JSVal thisVal, JSVal argArr, CallIC* ic) {
  return js_call_spread(rt, mode, callee, mode == 2 ? thisVal : rt->thisOfCall(callee, thisVal, rt->curScope), argArr, ic);
}
inline void js_mark_non_num(JSRuntime* rt, uintptr_t sid, u64 bits) {
  if (bits & ~rt->shapes[(u32)sid].nonNumMask)
    rt->markShapeNonNum((u32)sid, bits);
}
inline void js_mark_obj_slot_poly(JSRuntime* rt, uintptr_t sid, uintptr_t slot) {
  rt->markShapeObjSlotPoly((u32)sid, (u32)slot);
}
inline JSVal js_collect_rest(JSRuntime* rt, const JSVal* args, uintptr_t argc, uintptr_t nfixed) {
  u32 n = argc > nfixed ? (u32)(argc - nfixed) : 0;
  GcFrame gf{rt->gcTop, const_cast<JSVal*>(args + nfixed), n};
  if (args && n)
    rt->gcTop = &gf;
  JSArray* a = rt->newArray(n);
  for (u32 i = 0; i < n; i++)
    a->data[i] = args[nfixed + i];
  if (args && n)
    rt->gcTop = gf.prev;
  return fromPtr(TAG_ARR, JSRuntime::arrTyped(a));
}
inline JSVal js_arr_foreach_get(JSRuntime* rt, JSVal th, uintptr_t idx) {
  JSVal v;
  return elemIfAny(rt, th, (int64_t)idx, v) ? v : JS_HOLE;
}
JSVal js_arr_cb_out(JSRuntime* rt, JSVal th, uintptr_t isMap);
void js_arr_map_hole(JSRuntime* rt, JSVal out, uintptr_t i);
JSVal js_arr_push(JSRuntime* rt, JSVal arr, JSVal v);
inline void js_pack_i32_arr(JSRuntime* rt, JSArray* a) {
  rt->slowCallEpoch++;
  rt->arrPackI32(a);
}
double js_sincos(double x, double* outCos);
inline uintptr_t js_stamp_arr_obj_mono(JSRuntime* rt, JSArray* a, uintptr_t expectedSid) {
  return rt->probeArrObjMono(a) == (u32)expectedSid ? 1u : 0u;
}
uintptr_t js_arr_fill_i32(JSRuntime* rt, JSVal arrVal, JSVal ctrVal, intptr_t fillVal, ElemIC* ic);
uintptr_t js_ta_copy_fwd(JSRuntime* rt, JSVal dstVal, JSVal srcVal, JSVal ctrVal, JSVal boundVal);
uintptr_t js_arr_copy_i32(JSRuntime* rt, JSVal dstVal, JSVal srcVal, JSVal ctrVal, ElemIC* ic);
inline JSString* allocStrFast(JSRuntime* rt) {
  return rt->allocStrSlot();
}
[[gnu::noinline]] JSVal hostStrSlice8(JSRuntime* rt, const char* p, u32 n);
[[gnu::noinline]] JSVal hostStrSlice16(JSRuntime* rt, const char* p, u32 n);
[[gnu::noinline]] JSVal hostStrSlice23(JSRuntime* rt, const char* p, u32 n);
inline JSVal hostStrSliceAscii(JSRuntime* rt, const char* p, uintptr_t n64, JSVal of) {
  u32 n = (u32)n64;
  if (n <= 8)
    return hostStrSlice8(rt, p, n);
  if (n <= 16)
    return hostStrSlice16(rt, p, n);
  if (__builtin_expect(n <= STR_INLINE_MAX, 1))
    return hostStrSlice23(rt, p, n);
  return fromPtr(TAG_STR, rt->partOf(asPtr<JSString>(of), (u32)(p - asPtr<JSString>(of)->data), n));
}
JSVal js_str_slice(JSRuntime* rt, JSVal strVal, JSVal a0, JSVal a1, uintptr_t isSubstr);
JSVal js_str_charcodeat(JSRuntime* rt, JSVal strVal, JSVal idxVal);
JSVal js_str_charat(JSRuntime* rt, JSVal strVal, JSVal idxVal);
JSVal js_str_indexof(JSRuntime* rt, JSVal strVal, JSVal subVal, JSVal posVal);
inline JSVal js_re_exec(JSRuntime* rt, JSVal reV, JSVal strV) { return natReExec(rt, reV, &strV, 1); }
inline JSVal js_re_test(JSRuntime* rt, JSVal reV, JSVal strV) { return natReTest(rt, reV, &strV, 1); }
inline JSVal js_str_replace(JSRuntime* rt, JSVal strV, JSVal a0, JSVal a1) {
  JSVal args[2] = {a0, a1};
  return natStrReplace(rt, strV, args, 2);
}
inline constexpr u32 kForInOther = OBJ_PROXY | OBJ_EXOTIC_PROTO | OBJ_NATIVE | OBJ_DICT;
bool noForInKeys(JSRuntime* rt, const JSObject* p);
bool plainForInKeys(JSRuntime* rt, JSArray* a, JSArray* out);
bool plainForInKeys(JSRuntime* rt, JSObject* o, JSArray* out);
[[gnu::noinline, gnu::cold]] JSVal js_get_keys(JSRuntime* rt, JSVal obj);
u32 findSeqPlain(JSRuntime* rt);
enum IterFor : u8 { IF_ALL,   // all elements at once, or a pattern in which no other code runs
                    IF_LOOP,  // code of the page can run between the steps
                    IF_PATTERN };
[[gnu::noinline, gnu::cold]] JSVal js_iter_start(JSRuntime* rt, JSVal v, uintptr_t what);
JSVal js_iter_len(JSRuntime* rt, JSVal v);
JSVal patternStep(JSRuntime* rt, JSVal iter, PatStep what, bool first);
// mode: 0 iterator, 1 async iterator, else a step of a pattern
inline constexpr u32 kIterStep = ~0u;  // operand of GetIter
inline JSVal js_get_iter(JSRuntime* rt, JSVal v, uintptr_t mode) {
  if (mode == kIterStep)
    return seqIterStep(rt, asNativeVal<JSSeqIter, NK_SEQ_ITER>(v));
  if (mode > 1)
    return patternStep(rt, v, (PatStep)((mode - 2) >> 1), (mode & 1) != 0);
  return mode ? rt->getAsyncIterator(v) : rt->getIterator(v);
}
JSVal js_direct_eval(JSRuntime* rt, JSClosure* cl, JSVal thisVal, JSVal* locals, uintptr_t siteIdx, JSVal* args2);
enum IterMode : u32 { kIterOpen, kIterLeave, kIterClose, kIterCloseOpen, kIterCheckResult };
JSVal js_iter_track(JSRuntime* rt, JSVal iter, uintptr_t mode);
inline JSVal js_with_obj(JSRuntime* rt, JSVal v) {
  if (v == JS_TDZ) {  // for the variables of evals
    JSObject* o = rt->newObject(0, nullptr);
    o->proto = nullptr;
    return fromPtr(TAG_OBJ, o);
  }
  if (isNullish(v))
    rt->throwTypeError("Cannot convert undefined or null to object");
  return isObjectLike(v) ? v : rt->boxPrimitive(v);
}
// Kinds of WithHas, in its operand beside the property id
inline constexpr u32 WITH_VARS = 1u << 31;  // object with the variables of evals: no Symbol.unscopables
inline constexpr u32 WITH_PID = WITH_VARS - 1;
JSVal js_with_lookup(JSRuntime* rt, JSVal obj, u32 pid, PropIC* ic, bool isWith);
inline JSVal js_with_has(JSRuntime* rt, JSVal obj, uintptr_t pid, PropIC* ic) {
  const u32 id = (u32)pid & WITH_PID;
  return js_with_lookup(rt, obj, id, ic, !(pid & WITH_VARS));
}
JSVal js_slice_rest(JSRuntime* rt, JSVal src, uintptr_t from);
inline JSVal js_obj_rest(JSRuntime* rt, JSVal src, JSProto* pr, uintptr_t exclLit) {
  JSVal roots[2] = {src, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  JSObject* out = rt->newObject(0, rt->objProto);
  roots[1] = fromPtr(TAG_OBJ, out);
  const auto& excl = pr->objLits[(size_t)exclLit];
  copyOwnEnumProps(rt, roots[1], roots[0], &excl, false);
  rt->gcTop = gf.prev;
  return roots[1];
}
// Rest of a pattern with computed keys: the object, then the keys it leaves out
inline JSVal natObjRest(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSVal roots[2] = {a[0], JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  OnFrame<std::vector<u32>> excl(rt);
  for (u32 i = 1; i < n; i++)
    excl.push_back(rt->propKeyId(a[i]));
  roots[1] = fromPtr(TAG_OBJ, rt->newObject(0, rt->objProto));
  copyOwnEnumProps(rt, roots[1], roots[0], &excl, false);
  rt->gcTop = gf.prev;
  return roots[1];
}
JSVal js_def_accessor(JSRuntime* rt, JSVal obj, uintptr_t pid, JSVal fn, uintptr_t isSet);
// dst: undefined for a new object
inline JSVal js_copy_props(JSRuntime* rt, JSVal dst, JSVal src) {
  JSVal roots[2] = {dst, src};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  if (!isTag(src, TAG_OBJ) || !copyPlainProps(rt, roots[0], asPtr<JSObject>(src), nullptr, false)) {
    if (roots[0] == JS_UNDEF)
      roots[0] = fromPtr(TAG_OBJ, rt->newObject(0, rt->objProto));
    copyOwnEnumProps(rt, roots[0], src, nullptr, false);
  }
  rt->gcTop = gf.prev;
  return roots[0];
}
void setFuncName(JSRuntime* rt, JSVal fn, u32 pid, const char* prefix);
JSVal js_def_accessor_dyn(JSRuntime* rt, JSVal obj, JSVal key, JSVal fn, uintptr_t isSet);
inline JSVal js_dyn_import(JSRuntime* rt, JSVal spec, uintptr_t referrer) {
  return rt->dynImport(spec, (u32)referrer);
}
inline JSVal js_has_priv(JSRuntime* rt, JSVal obj, uintptr_t pid) {
  if (!isObjectLike(obj))
    rt->throwTypeError("Cannot use 'in' operator to search for '" + rt->propKeyText((u32)pid) + "' in " +
                       (isSym(obj) ? rt->propKeyText(rt->symbols[asSym(obj)].propId) : rt->toString(obj)));
  return rt->privHas(obj, (u32)pid) ? JS_TRUE : JS_FALSE;
}
JSVal js_new_regex(JSRuntime* rt, JSProto* pr, uintptr_t idx);
// ToPropertyKey, but numbers stay as they are
inline JSVal js_tokey(JSRuntime* rt, JSVal v) {
  return isNum(v) || isTag(v, TAG_STR) || isSym(v) ? v : rt->propKeyToVal(rt->propKeyId(v));
}
inline JSVal js_tostr(JSRuntime* rt, JSVal v) {
  if (isTag(v, TAG_STR))
    return v;
  return fromPtr(TAG_STR, rt->newString(rt->toText(v)));
}
JSVal js_concat(JSRuntime* rt, uintptr_t n, JSVal* vals);
inline JSVal js_throw(JSRuntime* rt, JSVal v) { rt->throwStmt(v); }

// --- Lexer ---

inline constexpr int
    T_EOF = 0,
    T_ID = 128, T_NUM = 129, T_STR = 130, T_TPL_FULL = 131, T_TPL_HEAD = 132, T_TPL_MID = 133, T_TPL_TAIL = 134,
    T_LET = 135, T_CONST = 136, T_VAR = 137, T_FN = 138, T_RET = 139, T_IF = 140, T_ELSE = 141,
    T_WHILE = 142, T_DO = 143, T_FOR = 144, T_OF = 145, T_IN = 146, T_SWITCH = 147, T_CASE = 148,
    T_DEFAULT = 149, T_BREAK = 150, T_CONT = 151, T_TRY = 152, T_CATCH = 153, T_FINALLY = 154,
    T_THROW = 155, T_CLASS = 156, T_EXTENDS = 157, T_SUPER = 158, T_NEW = 159, T_THIS = 160,
    T_TYPEOF = 161, T_INSTANCEOF = 162, T_DELETE = 163, T_VOID = 164, T_TRUE = 165, T_FALSE = 166,
    T_NULL = 167, T_UNDEF = 168,
    T_PLUSEQ = 170, T_MINUSEQ = 171, T_STAREQ = 172, T_SLASHEQ = 173, T_MODEQ = 174, T_POWEQ = 175,
    T_OREQ = 176, T_ANDEQ = 177, T_XOREQ = 178, T_SHLEQ = 179, T_SHREQ = 180, T_USHREQ = 181,
    T_INC = 182, T_DEC = 183, T_EQ = 184, T_NE = 185, T_SEQ = 186, T_SNE = 187, T_LE = 188, T_GE = 189,
    T_SHL = 190, T_SHR = 191, T_USHR = 192, T_ANDAND = 193, T_OROR = 194, T_NULLISH = 195,
    T_POW = 196, T_ARROW = 197, T_DOT3 = 198, T_QDOT = 199, T_REGEX = 200,
    T_BIGINT = 201, T_IMPORT = 202, T_EXPORT = 203,
    T_ANDANDEQ = 204, T_OROREQ = 205, T_NULLISHEQ = 206, T_PRIV_ID = 207,
    T_USING = 208, T_AWAIT_USING = 209,
    T_ESC_KW = 210,  // a keyword with an escape in it: only good as the name of a property
    T_BAD = 211, T_DEBUGGER = 212;

// Where the lexer is, to go back to
struct LexState {
  std::string_view src;
  size_t pos = 0, tokStart = 0, prevEnd = 0, lineStart = 0, prevLineStart = 0;
  u32 line = 1, tokLine = 1, tokCol = 1, prevLine = 1;
  int kind = T_EOF;
  bool hadNewline = false, allowRegex = true;
  bool legacy = false;     // the token has an octal number or escape that strict code must not have
  bool badEscape = false;  // in the last part of a template
  bool module = false;     // without HTML-like comments, and `await` is no name
  std::string_view text, rawText, flagsStr;  // parts of `src`, or of Lexer::cooked
  double num = 0.0;
};
struct Lexer : LexState {
  std::deque<std::string> cooked;  // tokens that are not written as they read
  std::string buf, rawBuf;

  Lexer(const Lexer&) = delete;
  Lexer& operator=(const LexState& s) {
    static_cast<LexState&>(*this) = s;
    return *this;
  }
  // At a word that is a keyword here but a name elsewhere, which has to be written without escapes
  bool isWord(std::string_view w) const { return kind == T_ID && text == w && pos - tokStart == w.size(); }
  std::string_view keep(const std::string& s, size_t from) {
    const std::string_view here = src.substr(from, s.size());
    return here == s ? here : std::string_view(cooked.emplace_back(s));
  }

  bool isLineTermAt(size_t i) const {
    if (i >= src.size())
      return false;
    char c = src[i];
    if (c == '\n' || c == '\r')
      return true;
    return (unsigned char)c == 0xe2 && i + 2 < src.size() && (unsigned char)src[i + 1] == 0x80 &&
           ((unsigned char)src[i + 2] == 0xa8 || (unsigned char)src[i + 2] == 0xa9);
  }
  explicit Lexer(std::string_view s, bool isModule = false) {
    src = s;
    module = isModule;
    if (src.size() >= 2 && src[0] == '#' && src[1] == '!')
      while (pos < src.size() && !isLineTermAt(pos))
        pos++;
    next();
  }
  // Starts within a source
  Lexer(std::string_view s, size_t pos_, u32 line_, size_t lineStart_, bool isModule) {
    src = s;
    pos = pos_;
    line = line_;
    lineStart = lineStart_;
    module = isModule;
    next();
  }
  static bool canStartRegexAfter(int k) {
    return !(k == T_ID || k == T_PRIV_ID || k == T_NUM || k == T_BIGINT || k == T_STR || k == T_REGEX ||
             k == T_TRUE || k == T_FALSE || k == T_NULL || k == T_UNDEF || k == T_THIS ||
             k == ')' || k == ']' || k == '}' || k == T_INC || k == T_DEC || k == T_TPL_FULL || k == T_TPL_TAIL);
  }
  static void appendUtf8(std::string& out, uint32_t cp) {
    if (cp <= 0x10ffff)
      utf8::append(out, cp);
  }
  int peekPast() {
    const LexState here = *this;
    const int k = next();
    *this = here;
    return k;
  }
  char peek(size_t o = 0) const { return pos + o < src.size() ? src[pos + o] : '\0'; }
  static bool idChar(u32 c, bool first) {
    return c < 128 ? (first ? id0Ascii((u8)c) : id1Ascii((u8)c))
                   : utf8::has(c, first ? utf8::Property::ID_Start : utf8::Property::ID_Continue) || (!first && (c == 0x200c || c == 0x200d));
  }
  int readIdent(size_t skip, int kw);
  static int hexVal(char c) { return vmHexVal((uint8_t)c); }

  void nextLine() {
    line++;
    lineStart = pos;
  }
  // Hexadecimal digits at i, at most `most` of them; false if there are not that many
  bool hexDigits(size_t i, size_t most, u32& v) const {
    v = 0;
    for (size_t k = 0; k < most; k++) {
      const int h = i + k < src.size() ? hexVal(src[i + k]) : -1;
      if (h < 0)
        return false;
      v = v << 4 | (u32)h;
    }
    return true;
  }
  bool readEscape(std::string& out, std::string* rawOut = nullptr);
  void templateEscape() {
    badEscape |= !readEscape(buf, &rawBuf) || legacy;
    legacy = false;
  }

  bool digits(int base, std::string& to);
  // Neither a name nor a digit can start right behind a number
  int numberEnd(int k) const {
    if (pos >= src.size())
      return k;
    const u8 *p = (const u8*)src.data() + pos, *end = (const u8*)src.data() + src.size();
    if (*p < 128)
      return id1Ascii(*p) || *p == '\\' ? T_BAD : k;
    const u8* q = p;
    const u32 c = reTakeChar(q, end);
    return q - p > 1 && idChar(c, true) ? T_BAD : k;
  }
  int scanNumber();

  int scanTemplate(int atEnd, int atHole);
  int scanTemplateTail() {
    hadNewline = legacy = badEscape = false;
    kind = scanTemplate(T_TPL_TAIL, T_TPL_MID);
    if (kind != T_BAD)
      allowRegex = kind == T_TPL_MID;
    return kind;
  }

  static inline bool id0Ascii(unsigned char uc) {
    return (uc >= 'a' && uc <= 'z') || (uc >= 'A' && uc <= 'Z') || uc == '_' || uc == '$';
  }
  static inline bool id1Ascii(unsigned char uc) {
    return id0Ascii(uc) || (uc >= '0' && uc <= '9');
  }
  static inline int matchKeyword(const char* p, size_t len) {
    switch (len) {
    case 2:
      if (p[0] == 'i')
        return p[1] == 'f' ? T_IF : p[1] == 'n' ? T_IN
                                                : T_ID;
      if (p[0] == 'd' && p[1] == 'o')
        return T_DO;
      return T_ID;
    case 3:
      if (p[0] == 'v' && p[1] == 'a' && p[2] == 'r')
        return T_VAR;
      if (p[0] == 'f' && p[1] == 'o' && p[2] == 'r')
        return T_FOR;
      if (p[0] == 'n' && p[1] == 'e' && p[2] == 'w')
        return T_NEW;
      if (p[0] == 'l' && p[1] == 'e' && p[2] == 't')
        return T_LET;
      if (p[0] == 't' && p[1] == 'r' && p[2] == 'y')
        return T_TRY;
      return T_ID;
    case 4:
      if (p[0] == 't') {
        if (std::memcmp(p, "this", 4) == 0)
          return T_THIS;
        if (std::memcmp(p, "true", 4) == 0)
          return T_TRUE;
      } else if (p[0] == 'n' && std::memcmp(p, "null", 4) == 0)
        return T_NULL;
      else if (p[0] == 'e' && std::memcmp(p, "else", 4) == 0)
        return T_ELSE;
      else if (p[0] == 'c' && std::memcmp(p, "case", 4) == 0)
        return T_CASE;
      else if (p[0] == 'v' && std::memcmp(p, "void", 4) == 0)
        return T_VOID;
      return T_ID;
    case 5:
      if (p[0] == 'f' && std::memcmp(p, "false", 5) == 0)
        return T_FALSE;
      if (p[0] == 'c') {
        if (std::memcmp(p, "const", 5) == 0)
          return T_CONST;
        if (std::memcmp(p, "catch", 5) == 0)
          return T_CATCH;
        if (std::memcmp(p, "class", 5) == 0)
          return T_CLASS;
      } else if (p[0] == 'w' && std::memcmp(p, "while", 5) == 0)
        return T_WHILE;
      else if (p[0] == 'b' && std::memcmp(p, "break", 5) == 0)
        return T_BREAK;
      else if (p[0] == 't' && std::memcmp(p, "throw", 5) == 0)
        return T_THROW;
      else if (p[0] == 's' && std::memcmp(p, "super", 5) == 0)
        return T_SUPER;
      return T_ID;
    case 6:
      if (p[0] == 'r' && std::memcmp(p, "return", 6) == 0)
        return T_RET;
      if (p[0] == 't' && std::memcmp(p, "typeof", 6) == 0)
        return T_TYPEOF;
      if (p[0] == 's' && std::memcmp(p, "switch", 6) == 0)
        return T_SWITCH;
      if (p[0] == 'd' && std::memcmp(p, "delete", 6) == 0)
        return T_DELETE;
      if (p[0] == 'i' && std::memcmp(p, "import", 6) == 0)
        return T_IMPORT;
      if (p[0] == 'e' && std::memcmp(p, "export", 6) == 0)
        return T_EXPORT;
      return T_ID;
    case 7:
      if (p[0] == 'd' && std::memcmp(p, "default", 7) == 0)
        return T_DEFAULT;
      if (p[0] == 'f' && std::memcmp(p, "finally", 7) == 0)
        return T_FINALLY;
      if (p[0] == 'e' && std::memcmp(p, "extends", 7) == 0)
        return T_EXTENDS;
      return T_ID;
    case 8:
      if (p[0] == 'f' && std::memcmp(p, "function", 8) == 0)
        return T_FN;
      if (p[0] == 'c' && std::memcmp(p, "continue", 8) == 0)
        return T_CONT;
      if (p[0] == 'd' && std::memcmp(p, "debugger", 8) == 0)
        return T_DEBUGGER;
      return T_ID;
    case 10:
      if (p[0] == 'i' && std::memcmp(p, "instanceof", 10) == 0)
        return T_INSTANCEOF;
      return T_ID;
    default:
      return T_ID;
    }
  }

  int next();
};

// --- AST & Recursive-Descent Parser ---

enum class AstKind : u8 {
  Num,
  BigInt,
  Str,
  Regex,
  Bool,
  Null,
  Undef,
  This,
  Super,
  NewTarget,
  DynImport,
  Ident,
  PrivIdent,
  Template,
  TaggedTemplate,
  ArrLit,
  ObjLit,
  ArrPat,
  ObjPat,
  RestPat,
  AssignPat,
  Func,
  Class,
  Unary,
  Update,
  Binary,
  Logical,
  Ternary,
  Assign,
  Member,
  Index,
  Call,
  New,
  Seq,
  Spread,
  Await,
  Yield,
  Block,
  VarDecl,
  ExprStmt,
  If,
  While,
  DoWhile,
  For,
  ForOf,
  ForIn,
  Switch,
  Case,
  Break,
  Continue,
  Return,
  Throw,
  Try,
  Labeled,
  With,
  Import,
  Export
};

struct ImportSpec {
  std::string imported, local;
  bool isDefault = false, isNamespace = false;
  u32 pos = ~0u;
};
// The string behind `from`, or that of an import without names
struct ImportSource {
  u32 pos = ~0u;
  std::vector<std::pair<std::string, std::string>> attributes;
  bool star = false;  // export * from
};
struct Param {
  AstStr name;
  struct Ast* pat = nullptr;
  struct Ast* def = nullptr;
  bool isRest = false;
};
struct ObjProp {
  AstStr key;
  struct Ast* keyExpr = nullptr;
  struct Ast* val = nullptr;
  bool isSpread = false;
  bool isMethod = false;
  bool isShorthand = false;
  u8 accKind = 0;  // 0=normal, 1=get, 2=set
};
struct VarItem {
  AstStr name;
  struct Ast* pat = nullptr;
  struct Ast* init = nullptr;
};
struct MethodDef {
  AstStr name;
  struct Ast* keyExpr = nullptr;
  struct Ast* fn = nullptr;
  bool isStatic = false;
  u8 accKind = 0;   // 0=method, 1=get, 2=set
  u8 elemKind = 0;  // 0=method, 1=field, 2=staticBlock
  bool isPrivate = false;
  bool isCtor() const { return !isStatic && elemKind == 0 && accKind == 0 && !isPrivate && !keyExpr && name == "constructor"; }
};

struct NameUses;
struct AstExtra {
  AstStr str2;  // also the name that an anonymous function or class gets from its context
  u32 nameOff = 0;   // see JSProto
  const std::shared_ptr<const std::string>* src = nullptr;
  u32 srcOff = 0, srcLen = 0;
  bool hostScript = false;
  bool evaluatedOften = false;                            // a class with private names in a function or a loop
  const NameUses* uses = nullptr;                         // of a function: where it has the numbers from `fnFirst` to `fnLast`
  u32 fnFirst = 0, fnLast = 0;
  const std::shared_ptr<const LazyBody>* lazy = nullptr;  // instead of the body
  AstVec<AstStr> strList, rawList;
  AstVec<bool> notCooked;  // of a tagged template: parts with a wrong escape
  AstVec<Param> params;
  AstVec<ObjProp> props;
  AstVec<VarItem> vars;
  AstVec<MethodDef> methods;
  std::vector<ImportSpec>* imports = nullptr;
};
inline const std::vector<ImportSpec> kEmptyAstImports;
inline const std::shared_ptr<const std::string> kNoSource;

struct Ast {
  AstKind kind;
  bool flag = false, flag2 = false;  // prefix/post, isArrow, isOptional, isDelegate, isDefaultExport, isForAwait, isPrivate, isParen
  bool isAsync = false, isGen = false;
  bool paren = false;  // in parentheses, where an optional chain ends
  u16 scanFlags = 0;   // see Compiler::SF_*
  int op = 0;
  u32 startLine = 1, startCol = 1;  // of a call: offsets of start and end of the callee
  u32 pos = ~0u;                    // offset that an error in it is reported at
  double num = 0.0;
  AstStr str;
  Ast *a = nullptr, *b = nullptr, *c = nullptr, *d = nullptr;
  AstVec<Ast*> list;
  AstExtra* ext = nullptr;

  AstStr str2() const { return ext ? ext->str2 : AstStr(); }
  AstVec<AstStr> strList() const { return ext ? ext->strList : AstVec<AstStr>(); }
  AstVec<AstStr> rawList() const { return ext ? ext->rawList : AstVec<AstStr>(); }
  AstVec<Param> params() const { return ext ? ext->params : AstVec<Param>(); }
  AstVec<ObjProp> props() const { return ext ? ext->props : AstVec<ObjProp>(); }
  AstVec<VarItem> vars() const { return ext ? ext->vars : AstVec<VarItem>(); }
  AstVec<MethodDef> methods() const { return ext ? ext->methods : AstVec<MethodDef>(); }
  const std::vector<ImportSpec>& imports() const { return ext && ext->imports ? *ext->imports : kEmptyAstImports; }
  const LazyBody* lazy() const { return ext && ext->lazy ? ext->lazy->get() : nullptr; }
  const std::shared_ptr<const std::string>& srcBuf() const { return ext && ext->src ? *ext->src : kNoSource; }
};

// Walks over the syntax tree end where the stack does; the compiler then gives up with a RangeError
inline thread_local bool astCut = false;
inline bool atStackEnd() {
  if (!vmStackOverflow(vmCurrentStackPtr(), vmGetStackLimit()))
    return false;
  return astCut = true;
}

// The functions in which each name of a syntax tree occurs. Functions are numbered in the order of their start, so that
// those inside one are a range
struct NameUses {
  std::vector<u32> table;  // by hash: number of the name + 1
  std::vector<const AstName*> names;
  std::vector<std::pair<u32, u32>> all;  // name and function
  std::vector<u32> start, fns;           // those of name i, in ascending order: fns[start[i]] up to fns[start[i + 1]]
  std::vector<u32> last;                 // function of the last entry of a name
  u32 nfns = 0;

  size_t slotOf(std::string_view s, size_t hash, const AstName* n = nullptr) const {
    size_t i = hash & (table.size() - 1);
    while (table[i] && names[table[i] - 1] != n && (names[table[i] - 1]->hash != hash || names[table[i] - 1]->text != s))
      i = (i + 1) & (table.size() - 1);
    return i;
  }
  void add(const AstName& s, u32 fn);
  void finish();
  // Whether a function from `first` to `end` has the name
  bool in(std::string_view s, u32 first, u32 end) const {
    const u32 t = table.empty() || first > end ? 0 : table[slotOf(s, std::hash<std::string_view>()(s))];
    if (!t)
      return false;
    const auto stop = fns.begin() + start[t], it = std::lower_bound(fns.begin() + start[t - 1], stop, first);
    return it != stop && *it <= end;
  }
};

void appendCalleeText(const Ast* e, std::string& out, int depth = 0);

// The chain that ends with `e`, which goes back to the first parentheses
inline bool hasOptInChain(const Ast* e) {
  for (const Ast* p = e; p && (p->kind == AstKind::Member || p->kind == AstKind::Index || p->kind == AstKind::Call); p = p->a) {
    if (p != e && p->paren)
      break;
    if (p->flag)
      return true;
  }
  return false;
}

inline std::string regexError(const std::string& pat, const std::string& flags);
struct Parser {
  Lexer lex;
  JSRuntime* rt = nullptr;
  bool inAsync = false, inGen = false;
  bool strict = false;
  // What the code around allows. A function has its own, an arrow function that of the code around it, except for `return`
  struct Allowed {
    bool ret = true, newTarget = true, superProp = true, superCall = true, arguments = true, awaitName = true;
    u8 forEval() const { return newTarget | superProp << 1 | superCall << 2 | arguments << 3; }
    static Allowed inEval(u8 b) { return {false, (b & 1) != 0, (b & 2) != 0, (b & 4) != 0, (b & 8) != 0, true}; }
  } allowed;
  struct Label {
    std::string name;
    bool loop;
  };
  // Where break and continue can go to
  struct Jumps {
    std::vector<Label> labels;
    u32 loops = 0, switches = 0;
  } jumps;
  size_t ownLabels = 0;               // labels right in front of the next statement
  bool listItem = false;              // the next statement is one of a list, not the body of another one
  bool caseItem = false;              // ... and right in a clause of a switch
  bool atTop = false;                 // ... of the program
  bool hostModule = false;            // the next body is a module, which the host has put in a function
  bool inHostModule = false;          // within such a body
  bool noIn = false;                  // `in` ends the expression: the head of a for statement
  bool cover = false;                 // there was a = 1 in an object literal, which has to become a pattern
  size_t arrowFrom = SIZE_MAX;        // a parenthesis here can start the parameters of an arrow function
  size_t arrowSeen = SIZE_MAX;        // the last one that did
  std::unordered_set<size_t> arrows;  // all that did, so that nested ones are not tried again
  int fnDepth = 0;
  const bool reread = false;  // a part that was read without errors before
  AstArena mem;
  NameTable texts;                                 // property names and literals
  std::deque<std::vector<ImportSpec>> importLists;
  std::deque<NameUses> uses;
  // For a program, or a function that is read by itself. Nothing of the tree changes any more when it is compiled
  void numberFunctions(Ast* root);
  std::shared_ptr<const std::string> sharedSrc;
  size_t lazyMinSource = 4096;
  std::shared_ptr<LazyNames> lazyNames;
  std::string hiddenPrefix;  // of a script of the host: goes before each member name with one leading underscore
  // Of the host: its functions show as native code, methods and accessors of its classes are enumerable, as Web IDL has them
  bool hostScript = false;
  std::unordered_map<u32, std::shared_ptr<const LazyBody>> lazyKnown;  // by offset
  std::vector<std::shared_ptr<const LazyBody>> lazyInner;              // of the current function
  bool keepBody = false;                                               // (function, it is probably called at once
  struct ParamPlace {
    u32 off = 0, line = 1;
    size_t lineStart = 0, inner = 0;  // number of lazyInner before it
  } lastParams;
  size_t arrowCalled = SIZE_MAX;                                       // the same for an arrow function that starts here
  AstExtra& extOf(Ast* n) {
    if (!n->ext)
      n->ext = mem.make<AstExtra>();
    return *n->ext;
  }
  AstStr text(std::string_view s) { return {texts.add(s)}; }
  // Names of variables are also known to the functions that are compiled later
  AstStr ident(std::string_view s) {
    if (!lazyNames) {
      lazyNames = std::make_shared<LazyNames>();
      lazyNames->hiddenPrefix = hiddenPrefix;
      lazyNames->hostScript = hostScript;
      lazyNames->module = lex.module;
    }
    return {lazyNames->add(s)};
  }
  std::vector<ImportSpec>& importsOf(Ast* n) {
    AstExtra& ex = extOf(n);
    if (!ex.imports)
      ex.imports = &importLists.emplace_back();
    return *ex.imports;
  }
  void setFuncSource(Ast* fn, size_t st, size_t en) {
    if (en > st && en <= lex.src.size()) {
      if (!sharedSrc)
        sharedSrc = std::make_shared<const std::string>(lex.src);
      AstExtra& ex = extOf(fn);
      ex.src = &sharedSrc;
      ex.srcOff = (u32)st;
      ex.hostScript = hostScript;
      ex.srcLen = (u32)(en - st);
    }
  }
  struct DepthScope {
    explicit DepthScope(Parser* p) {
      if (!vmStackOverflow(vmCurrentStackPtr(), p->stackLimit))
        return;
      if (p->rt)
        p->rt->throwRangeError("Maximum call stack size exceeded");
      p->err("Maximum call stack size exceeded");
    }
  };
  int loopDepth = 0;  // with the heads of the loops
  struct LoopScope {
    int& depth;
    const int by;
    LoopScope(Parser& p, bool loop) : depth(p.loopDepth), by(loop) { depth += by; }
    ~LoopScope() { depth -= by; }
  };
  const uintptr_t stackLimit = rt ? rt->cStackLimit : vmGetStackLimit();
  bool sawTagged = false;  // a tagged template, which has an object of its own each time the text is evaluated
  bool inEval = false;  // no modules and no `await` there
  bool allowAwait() const { return inAsync || (fnDepth == 0 && !inEval); }

  explicit Parser(std::string_view src, JSRuntime* r = nullptr, bool isModule = false) : lex(src, isModule), rt(r), strict(isModule) {
    astCut = false;
    if (isModule)
      allowed = {false, false, false, false, true, true};
    if (r)
      lazyMinSource = r->lazyMinSource;
  }
  // For the body of a function that was skipped, or from its parameters on, with known ends of the functions in it
  Parser(const std::shared_ptr<const std::string>& buf, const LazyBody& b, JSRuntime* r, bool params)
      : lex(std::string_view(*buf).substr(0, b.end), params ? b.parOff : b.off, params ? b.parLine : b.line, params ? b.parLineStart : b.lineStart, b.names && b.names->module), rt(r), inAsync(b.isAsync), inGen(b.isGen), fnDepth(1), reread(true), sharedSrc(buf),
        lazyMinSource(0), lazyNames(b.names), hiddenPrefix(b.names ? b.names->hiddenPrefix : std::string()), hostScript(b.names && b.names->hostScript) {
    for (const auto& i : b.inner)
      lazyKnown.emplace(i->off, i);
  }
  Ast* mk(AstKind k) {
    Ast* n = mem.make<Ast>();
    n->kind = k;
    n->pos = (u32)lex.tokStart;
    return n;
  }
  Ast* mk(AstKind k, size_t pos) {
    Ast* n = mk(k);
    n->pos = (u32)pos;
    return n;
  }
  [[noreturn]] void err(const char* msg);
  [[noreturn]] void fail(std::string text) {
    if (rt) {
      const JSVal e = errorHere(text);
      std::string().swap(text);
      rt->throwVal(e);
    }
    fprintf(stderr, "jsjit: parse error (%s) at %u:%u\n", text.c_str(), lex.tokLine, lex.tokCol);
    exit(1);
  }
  JSVal errorHere(const std::string& text);
  void expect(int k) {
    if (lex.kind != k)
      err("unexpected token");
    lex.next();
  }
  bool match(int k) { return lex.kind == k ? (lex.next(), true) : false; }
  // The end of a statement: a semicolon, or a place where one can be left out
  void eatSemi() {
    if (!match(';') && lex.kind != '}' && lex.kind != T_EOF && !lex.hadNewline)
      err("unexpected token");
  }
  bool isPropName() const {
    return lex.kind == T_ID || (lex.kind >= T_LET && lex.kind <= T_UNDEF) ||
           lex.kind == T_IMPORT || lex.kind == T_EXPORT || lex.kind == T_ESC_KW || lex.kind == T_DEBUGGER;
  }
  struct AllowIn {
    Parser& p;
    const bool prev;
    explicit AllowIn(Parser& q) : p(q), prev(std::exchange(q.noIn, false)) {}
    ~AllowIn() { p.noIn = prev; }
  };
  // Code of its own in a class: a field or a static block
  struct ClassCode {
    Parser& p;
    const bool async, gen;
    const Allowed prev;
    Jumps jumps;
    ClassCode(Parser& q, bool block) : p(q), async(std::exchange(q.inAsync, false)), gen(std::exchange(q.inGen, false)), prev(q.allowed) {
      p.allowed = {false, true, true, false, false, !block && prev.awaitName};
      std::swap(p.jumps, jumps);
      p.fnDepth++;
    }
    ~ClassCode() {
      p.fnDepth--;
      std::swap(p.jumps, jumps);
      p.allowed = prev;
      p.inAsync = async;
      p.inGen = gen;
    }
  };
  static constexpr const char* kNoArguments = "'arguments' is not allowed in class field initializer or static initialization block";
  static bool isEvalOrArgs(const std::string& s) { return s == "eval" || s == "arguments"; }
  // Words that are no names, at least not here
  bool isReserved(const std::string& s) const {
    switch (s.size()) {
    case 3: return strict && s == "let";
    case 4: return s == "enum" || s == "with";
    case 5: return s == "yield" ? strict || inGen : s == "await" && (inAsync || lex.module || !allowed.awaitName);
    case 6: return strict && (s == "public" || s == "static");
    case 7: return strict && (s == "package" || s == "private");
    case 9: return strict && (s == "interface" || s == "protected");
    case 10: return strict && s == "implements";
    default: return false;
    }
  }
  void checkName(const std::string& s) {
    if (s == "with")
      fail("Unexpected token 'with'");
    if (isReserved(s))
      fail(s == "enum" || s == "await" ? "Unexpected reserved word" : "Unexpected strict mode reserved word");
  }
  void checkBinding(const std::string& s) {
    checkName(s);
    if (strict && isEvalOrArgs(s))
      fail("Unexpected eval or arguments in strict mode");
  }
  void checkTarget(const Ast* e, bool call, const char* msg = "Invalid left-hand side in assignment");
  static bool isPatternLit(const Ast* e) { return !e->paren && (e->kind == AstKind::ArrLit || e->kind == AstKind::ObjLit); }
  void checkPattern(const Ast* lit);
  // Left of = and in the head of for-in and for-of
  void checkAssigned(const Ast* e, bool call) {
    if (!isPatternLit(e))
      return checkTarget(e, call);
    checkPattern(e);
    cover = false;
  }

  void checkLegacy() {
    if (lex.legacy && strict)
      err(lex.kind == T_STR ? "Octal escape sequences are not allowed in strict mode" : "Octal literals are not allowed in strict mode");
  }
  void parseBody(Ast* blk, int end);
  Ast* parseFuncBody();
  // {a} and {a = 1}: the key is a name as well
  void keyIsName(int kind, const std::string& key) {
    if ((kind != T_ID && kind != T_LET && kind != T_OF && kind != T_UNDEF) || key == "enum")
      err("the key is no name");
  }
  // The property behind a name in the source; functions keep the name of the source
  AstStr memberName(const AstStr& name) {
    return !hiddenPrefix.empty() && name.size() > 1 && name[0] == '_' && name[1] != '_' ? text(hiddenPrefix + name.s()) : name;
  }
  AstStr eatPropName();

  Ast* parseProgram() {
    Ast* blk = mk(AstKind::Block);
    parseBody(blk, T_EOF);
    if (!sharedSrc)
      sharedSrc = std::make_shared<const std::string>(lex.src);
    extOf(blk).src = &sharedSrc;
    numberFunctions(blk);
    return blk;
  }

  [[gnu::noinline, gnu::cold]] Ast* parsePattern();

  AstVec<Param> parseParamList();

  Ast* parseBlock() {
    Ast* blk = mk(AstKind::Block);
    expect('{');
    while (lex.kind != '}' && lex.kind != T_EOF) {
      listItem = true;
      blk->list.add(mem, parseStmt());
    }
    expect('}');
    return blk;
  }

  // ECMA-262 NamedEvaluation: an anonymous function or class takes the name of its binding or property
  void nameAnon(Ast* v, const AstStr& name) {
    if (!v || (v->kind != AstKind::Func && v->kind != AstKind::Class) || (!v->str.empty() && !v->flag) || !v->str2().empty())
      return;
    extOf(v).str2 = name;
    for (const auto& m : v->methods())
      if (m.isCtor())
        nameAnon(m.fn, name);
  }

  void skipKnownBody(Ast* fn, const std::shared_ptr<const LazyBody>& b) {
    extOf(fn).lazy = &b;
    lazyInner.push_back(b);
    lex.pos = b->end;
    lex.line = b->endLine;
    lex.lineStart = b->endLineStart;
    lex.allowRegex = false;
    lex.kind = '}';
    lex.next();
  }
  // A short expression is compiled sooner than it is skipped
  static constexpr u32 kSkipExpr = 64;
  Ast* parseBodyTree(bool concise) {
    if (!concise)
      return parseFuncBody();
    Ast* ret = mk(AstKind::Return);
    ret->a = parseAssign();
    Ast* blk = mk(AstKind::Block);
    blk->list.add(mem, ret);
    return blk;
  }
  // `params`: lastParams has the place of them
  void parseBodyOf(Ast* fn, bool keep = false, bool params = true) {
    bool simple = true;
    for (const auto& par : fn->params())
      simple &= !par.pat && !par.def;
    const bool concise = fn->flag && lex.kind != '{';
    if (!keep && (simple || params) && (concise || lex.kind == '{') && lex.src.size() >= lazyMinSource &&
        (!reread || lazyKnown.count((u32)lex.tokStart)))
      parseLazyBody(fn, concise, !simple);
    else
      fn->a = parseBodyTree(concise);
  }
  void parseLazyBody(Ast* fn, bool concise, bool withParams);
  static bool scanLazyBody(const Ast* fn, LazyBody& b);
  static bool bindsLet(const Ast* pat);
  static bool suspends(const Ast* n);

  [[gnu::noinline, gnu::cold]] Ast* parseFunc(bool needName, bool isAsync = false, size_t srcStart = SIZE_MAX, u32 sln = 0, u32 scol = 0);

  [[gnu::noinline, gnu::cold]] Ast* parseClass(bool needName, size_t srcStart = SIZE_MAX);

  Ast* parseVarDecl(bool eatS, int forceOp = 0);
  VarItem parseVarTarget(int op);
  void parseVarInit(Ast* n, VarItem& vi) {
    if (!vi.init && match('=')) {
      vi.init = parseAssign();
      nameAnon(vi.init, vi.name);
    } else if (!vi.init && (vi.pat || (n->op != T_VAR && n->op != T_LET))) {
      fail(vi.pat ? "Missing initializer in destructuring declaration" : "Missing initializer in const declaration");
    }
    extOf(n).vars.add(mem, vi);
  }

  std::unordered_map<const Ast*, ImportSource> importSources;
  void parseImportSource(Ast* n);
  void eatFrom() {
    if (!lex.isWord("from"))
      err("unexpected token");
    lex.next();
  }
  std::string importLocal() {
    if (lex.kind != T_ID && lex.kind != T_OF && lex.kind != T_UNDEF)
      err("unexpected token");
    std::string name(lex.text);
    lex.next();
    return name;
  }
  void parseImportNames(Ast* n);

  [[gnu::noinline, gnu::cold]] Ast* parseImport();

  [[gnu::noinline, gnu::cold]] Ast* parseExport();

  // `fn`: a function can be declared here in sloppy code
  enum class Sub { Loop,
                   If,
                   Label };  // where a function can stand without a block in sloppy code
  Ast* parseSubStmt(Sub where = Sub::Loop);
  Ast* parseLoopBody() {
    jumps.loops++;
    Ast* s = parseSubStmt();
    jumps.loops--;
    return s;
  }
  void checkJump(const Ast* n);

  [[gnu::noinline, gnu::cold]] Ast* parseStmt();

  Ast* parseExpr() { return parseSeq(parseAssign()); }
  Ast* parseSeq(Ast* e, bool inLiteral = false) {
    if (lex.kind != ',')
      return e;
    Ast* seq = mk(AstKind::Seq);
    seq->list.add(mem, e);
    while (match(',') && !(inLiteral && (lex.kind == ')' || lex.kind == T_DOT3)))
      seq->list.add(mem, parseAssign(inLiteral));
    return seq;
  }

  [[gnu::noinline, gnu::cold]] Ast* parseArrow(bool isAsync, size_t st, u32 line, u32 col, const std::string* name = nullptr);

  static bool isAssignOp(int k) {
    return k == '=' || (k >= T_PLUSEQ && k <= T_USHREQ) || k == T_ANDANDEQ || k == T_OROREQ || k == T_NULLISHEQ;
  }

  Ast* parseAssign(bool inLiteral = false);

  static int binPrec(int k, bool& rightAssoc);

  Ast* parseBin(int minP);

  Ast* parseUnary();

  void parseArgList(AstVec<Ast*>& out, bool inLiteral = false);

  Ast* parseTaggedTemplate(Ast* tag);

  Ast* parseNewCallee();
  Ast* parseNew();

  // As V8 has it: a call is where the name of the callee is, without a name at the parenthesis
  static size_t callPos(const Ast* callee, size_t paren) {
    return callee->kind == AstKind::Ident || callee->kind == AstKind::Member || callee->kind == AstKind::Super ? callee->pos : paren;
  }
  [[gnu::noinline, gnu::cold]] Ast* parsePostfix();

  [[gnu::noinline, gnu::cold]] Ast* parsePrimary();
};

// --- Bytecode Compiler (AST -> JSProto with Lexical Closures, Classes & Loop Hints) ---

inline JSVal natImportWith(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natDefineLiveExport(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal natObjRest(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
JSProto* copyProto(JSRuntime* rt, const JSProto* s, const std::shared_ptr<PrivSet>& set);
JSVal natEvalClass(JSRuntime* rt, JSVal, const JSVal* a, u32);
inline JSVal natToPropKey(JSRuntime* rt, JSVal, const JSVal* a, u32) { return rt->propKeyToVal(rt->propKeyId(a[0])); }
struct Compiler {
  JSRuntime& rt;
  struct LoopCtx {
    bool isSwitch = false;
    bool isBlock = false;
    u32 tryDepth = 0;
    size_t finDepth = 0;
    std::vector<std::string> labels;
    std::vector<u32> breaks, conts;
    size_t contFinDepth = SIZE_MAX;
  };
  struct FieldInit {
    const MethodDef* def = nullptr;
    std::string computedKeyVar;  // non-empty if computed instance field key was pre-evaluated
  };
  struct ClassScope {
    std::unordered_map<std::string, PrivName> privPids;
  };
  // A way out of a block: a return, or a jump to the end or the next round of fc->loops[loop]
  struct Exit {
    enum Kind : u8 { Return, Break, Continue } kind = Return;
    size_t loop = 0;
    bool operator==(const Exit& o) const { return kind == o.kind && loop == o.loop; }
  };
  // Its code is there once: `way` is 0 for the end of the block, 1 for an error and 2 + n for exits[n]
  struct Finally {
    u32 way = 0, val = 0;  // locals; val is the error or the value of the return
    std::vector<Exit> exits;
    std::vector<u32> jumps;
  };
  struct CleanupItem {
    Finally* fin = nullptr;
    u32 dispSlot = UINT32_MAX;
    bool isAsync = false;
    u32 iterSlot = UINT32_MAX;
    u32 iterLenSlot = UINT32_MAX;
    u32 tryDepth = 0;  // around it
  };
  struct FnCtx {
    FnCtx* parent = nullptr;
    JSProto* proto = nullptr;
    bool isGlobal = false, isArrow = false, boxAllLocals = false, isEval = false, evalParentGlobal = false;
    std::unordered_set<std::string> evalLocalUpvals;
    u32 thisCellSlot = UINT32_MAX;
    u32 evalResSlot = UINT32_MAX;
    std::string derivedFieldsInitVar;
    std::vector<std::unordered_map<std::string, u32>> scopes;
    std::vector<bool> localCaptured;
    std::vector<u8> localIsConst;
    std::vector<bool> localReassigned;
    std::vector<bool> localIsLexical;
    std::vector<bool> localInitDone;
    std::unordered_map<std::string, u32> upvalMap;
    std::vector<u8> upvalIsConst;
    std::vector<bool> upvalMayTdz;
    std::unordered_set<std::string_view> capturedNames;  // what functions inside use, or without this set:
    const NameUses* uses = nullptr;                      // what those with the numbers `usesFrom` to `usesTo` use
    u32 usesFrom = 1, usesTo = 0;
    bool captures(std::string_view name) const { return uses ? uses->in(name, usesFrom, usesTo) : capturedNames.count(name) != 0; }
    std::vector<LoopCtx> loops;
    std::vector<std::string> pendingLabels;
    std::vector<CleanupItem> activeFinallies;
    std::vector<u32> activeDispSlots;
    struct WithBinding {
      std::string name;
      u32 slot = 0;
      size_t scopeDepth = 0;
    };
    std::vector<WithBinding> withSlots;
    const EvalSite* evalSite = nullptr;  // of an eval in `with`
    const EvalVars* evalVars = nullptr;
    bool inParams = false;     // in the parameter list, whose names an eval there can not declare again
    bool ownEvalVars = false;
    std::vector<u32> withTemps;  // locals of emitWithBase() and emitStoreWith(), used as a stack
    size_t withTempsUsed = 0;
    struct LiveImportRef {
      std::string modVar;
      u32 propId = 0;
      bool isDefault = false;
      bool isNamespace = false;
    };
    std::unordered_map<std::string, LiveImportRef> liveImports;
    std::unordered_map<const Ast*, std::string> preImpModVars;
    std::unordered_set<const Ast*> preEmittedEsm;
    u32 tryDepth = 0;
    u32 pos = ~0u;                    // offset in the source of what is being compiled
    u32 posNoted = ~0u, pcNoted = 0;  // the last entry of JSProto::places
    const Ast* prog = nullptr;        // script or eval body
    const Ast* scopeRoot = nullptr;   // outermost statement of a script that has a scope
    bool scopeRefsPending = false;
    std::unordered_set<const Ast*> blockFns;  // see noteBlockFns()
  };
  FnCtx* fc = nullptr;
  AstArena mem;     // for the nodes that the compiler makes
  NameTable texts;  // ... and their strings
  AstStr text(std::string_view s) { return {texts.add(s)}; }
  std::vector<ClassScope> classScopes;
  u32 computedKeySeq = 0;
  // Anonymous classes that take their name from a computed key: the local variable that holds it, or the number of one
  struct ClassKey {
    std::string var;
    u32 local = 0;
  };
  std::unordered_map<const Ast*, ClassKey> classKeys;
  static bool evaluatedOften(const Ast* cl) { return cl->ext && cl->ext->evaluatedOften; }
  static bool isAnon(const Ast* v, AstKind kind) { return v && v->kind == kind && (v->str.empty() || v->flag) && v->str2().empty(); }
  static u32 namesFunc(const Ast* v) { return isAnon(v, AstKind::Func) ? DEF_NAMES : 0u; }
  void emitPropKey(const Ast* key) {
    emitNative(natToPropKey);
    compileExpr(key);
    emit(BcOp::CallVal, addCallIC(), 1);
  }
  u32 importSeq = 0;
  const FnCtx* moduleBody = nullptr;  // its parent has the names that other functions of the module can see
  bool nextIsModuleBody = false;
  std::vector<bool> moduleNameSet;  // of the parent: a declaration has set it

  bool hasAnyWith() const {
    for (const FnCtx* cur = fc; cur; cur = cur->parent)
      if (!cur->withSlots.empty() || cur->evalSite)
        return true;
    return false;
  }

  const PrivName& resolvePriv(const std::string& name) {
    for (int i = (int)classScopes.size() - 1; i >= 0; i--) {
      auto it = classScopes[(size_t)i].privPids.find(name);
      if (it != classScopes[(size_t)i].privPids.end())
        return it->second;
    }
    rt.throwSyntaxError("Private field '" + name + "' must be declared in an enclosing class");
  }

  // The functions of a program that does not compile are seen by nothing
  struct NewProtos {
    JSRuntime& rt;
    size_t before;
    explicit NewProtos(JSRuntime& r) : rt(r), before(r.protos.size()) { rt.compiling++; }
    NewProtos(const NewProtos&) = delete;
    NewProtos& operator=(const NewProtos&) = delete;
    ~NewProtos() { rt.compiling--; }
    friend void failed(NewProtos* n) {
      auto& roots = n->rt.rootProtos;
      roots.erase(std::remove_if(roots.begin(), roots.end(), [&](const JSProto* p) { return p->id >= n->before; }), roots.end());
      auto& dirty = n->rt.minorDirtyProtos;
      dirty.erase(std::remove_if(dirty.begin(), dirty.end(), [&](const JSProto* p) { return p->id >= n->before; }), dirty.end());
      n->rt.protos.resize(n->before);
      n->rt.forgetProtos();
    }
  };
  explicit Compiler(JSRuntime& r) : rt(r) {}
  std::shared_ptr<PrivSet> privSet;  // of the function that evaluates this code

  JSProto* newProto(const std::string& name) {
    rt.protos.push_back(std::make_unique<JSProto>());
    JSProto* p = rt.protos.back().get();
    p->referrer = rt.compileReferrer != ~0u ? rt.compileReferrer : rt.currentParseFile.empty() ? ~0u
                                                                                               : rt.internProp(rt.currentParseFile);
    p->scope = p->callScope = rt.compileScope;
    p->privSet = privSet;
    p->name = name;
    p->id = (u32)rt.protos.size() - 1;
    noteCode(sizeof(JSProto));
    return p;
  }
  // Counts for the next collections, too
  void noteCode(size_t bytes) {
    rt.codeMade += bytes;
    tableGrowth += bytes;
    oldTextGrowth += bytes;
  }
  JSProto* newProgram(const char* name, const Ast* prog) {
    JSProto* p = newProto(name);
    p->held = true;
    p->fileName = rt.currentParseFile;
    if (prog->srcBuf()) {
      p->sourceBuf = prog->srcBuf();
      noteCode(p->sourceBuf->size());
    }
    return p;
  }
  u32 curPc() const { return (u32)fc->proto->code.size(); }
  u32 emit(BcOp op, u32 imm = 0, u32 aux = 0);
  static bool mayThrow(BcOp op);
  void notePlace() {
    JSProto* p = fc->proto;
    const u32 pc = curPc(), from = p->places.empty() ? 0 : fc->posNoted;
    putVarint(p->places, pc - fc->pcNoted);
    putVarint(p->places, zigzag((i32)(fc->pos - from)));
    fc->pcNoted = pc;
    fc->posNoted = fc->pos;
  }
  // What is compiled while it exists belongs to this place of the source
  struct PlaceScope {
    FnCtx* const fc;
    const u32 prev;
    PlaceScope(Compiler* c, u32 pos) : fc(c->fc), prev(fc->pos) {
      if (pos != ~0u)
        fc->pos = pos;
    }
    ~PlaceScope() { fc->pos = prev; }
  };
  void patch(u32 pc, u32 tgt) { fc->proto->code[pc].imm = tgt; }
  u32 emitNum(double d) {
    fc->proto->nums.push_back(d);
    return emit(BcOp::PushNum, (u32)fc->proto->nums.size() - 1);
  }
  u32 emitVal(JSVal v) {
    fc->proto->vals.push_back(v);
    if (isHeapVal(v) && !(isTag(v, TAG_STR) && (asPtr<JSString>(v)->flags & GC_PIN)) &&
        !(isBigIntPtr(v) && (asBigIntPtr(v)->flags & GC_PIN)) &&
        !(isTag(v, TAG_ARR) && (asPtr<JSArray>(v)->flags & GC_PIN))) {
      fc->proto->hasUnpinnedVals = true;
      rt.noteRootProto(fc->proto);
    }
    return emit(BcOp::PushVal, (u32)fc->proto->vals.size() - 1);
  }
  // Reading and writing a member, which can be a private one
  struct MemberRef {
    u32 ic = ~0u;
    PrivName priv;  // without `ic`: a method or an accessor
  };
  MemberRef memberRef(const Ast* m) {
    if (!m->flag2)
      return {addPropIC(rt.internProp(m->str)), {}};
    const PrivName& n = resolvePriv(m->str);
    return n.kind == PrivName::Field ? MemberRef{addPropIC(n.pid, PRIV_ACCESS), {}} : MemberRef{~0u, n};
  }
  // Takes the object from the stack
  void emitGetMember(const MemberRef& r) {
    if (r.ic != ~0u) {
      emit(BcOp::GetProp, r.ic);
      return;
    }
    if (r.priv.kind == PrivName::Accessor)
      emit(BcOp::Dup);
    emit(BcOp::GetProp, addPropIC(r.priv.brand, PRIV_ACCESS));
    emit(BcOp::GetProp, addPropIC(r.priv.pid, PRIV_ACCESS));
    if (r.priv.kind == PrivName::Accessor)
      emit(BcOp::CallMethod, addCallIC(), 0);
  }
  void emitSetMember(const MemberRef& r);
  u32 addPropIC(u32 pid, u8 priv = 0) {
    u32 idx = (u32)fc->proto->propICs.size();
    PropIC ic;
    ic.propId = pid;
    ic.priv = priv;
    ic.owner = fc->proto;
    fc->proto->propICs.push_back(std::move(ic));
    return idx;
  }
  // Stack: a result of next() -> its `done`
  void emitIterDone() {
    const u32 idx = addPropIC(rt.propDone);
    fc->proto->propICs[idx].iterResult = true;
    emit(BcOp::GetProp, idx);
  }
  // Stack: this, next
  void emitIterNext(u32 iterS, u32 nextS) {
    emit(BcOp::LoadLocal, iterS);
    emit(BcOp::LoadLocal, nextS);
  }
  void emitReadNext(u32 iterS, u32 nextS) {
    emit(BcOp::LoadLocal, iterS);
    emit(BcOp::GetProp, addPropIC(rt.propNext));
    emit(BcOp::StoreLocal, nextS);
    emit(BcOp::Pop);
  }
  u32 addElemIC() {
    u32 idx = (u32)fc->proto->elemICs.size();
    fc->proto->elemICs.emplace_back().owner = fc->proto;
    return idx;
  }
  u32 addCallIC(const Ast* call = nullptr);
  u32 allocLocal(const std::string& name = "", bool captured = false, bool isConst = false, bool isLex = false, bool initDone = true) {
    u32 s = fc->proto->nlocals++;
    fc->localCaptured.push_back(captured);
    fc->localIsConst.push_back(isConst);
    fc->localReassigned.push_back(false);
    fc->localIsLexical.push_back(isLex);
    fc->localInitDone.push_back(initDone);
    if (!name.empty() && !fc->scopes.empty())
      fc->scopes.back()[name] = s;
    return s;
  }

  void compileLoopHead(const Ast* s);

  // Declarations of a script are globals only outside of every block, loop, switch and catch
  bool atGlobalScope() const { return fc->isGlobal && fc->scopes.empty(); }
  bool inBlockScope() const { return fc->scopes.size() > (fc->isGlobal ? 0u : 1u); }
  bool isVarGlobal(const std::string& name) const {
    return fc->isGlobal || (fc->isEval && !fc->proto->isStrict && fc->evalParentGlobal && !fc->evalLocalUpvals.count(name));
  }
  void setScopeRoot(const Ast* s) {
    fc->scopeRoot = s;
    fc->scopeRefsPending = true;
  }
  void pushScope(const Ast* s) {
    if (atGlobalScope())
      setScopeRoot(s);
    fc->scopes.emplace_back();
  }

  bool shouldBox(const std::string& name) {
    if (fc->scopeRefsPending) {
      fc->scopeRefsPending = false;
      u8 fl = precomputeAstFlags(const_cast<Ast*>(fc->scopeRoot));
      fc->boxAllLocals = (fl & SF_EVAL) != 0;
      fc->capturedNames.clear();
      fc->uses = nullptr;
      if (fl & SF_FUNC)
        collectRefs(fc->scopeRoot, fc->capturedNames, false);
    }
    return fc->boxAllLocals || fc->captures(name);
  }
  static constexpr u16 SF_EVAL = 1, SF_ARGS = 2, SF_NT = 4, SF_SCANNED = 8, SF_USER_NT = 16, SF_FUNC = 32, SF_AWAIT = 64, SF_OWN_EVAL = 128;
  static constexpr u16 SF_SUPER = 256;  // of a function that is no arrow function: it has one itself
  static u16 precomputeAstFlags(Ast* n);
  // Of this function, not of one inside it
  static bool hasOwnEval(const Ast* n) { return hasDirectEval(n) && (n->scanFlags & SF_OWN_EVAL); }
  // Whether `super` can be in this method: then it needs its object
  static bool needsHome(const Ast* fn) { return (precomputeAstFlags(const_cast<Ast*>(fn)) & (SF_SUPER | SF_EVAL)) != 0; }
  static bool hasDirectEval(const Ast* n) {
    if (!n)
      return false;
    if (n->scanFlags & SF_SCANNED)
      return (n->scanFlags & SF_EVAL) != 0;
    return (precomputeAstFlags(const_cast<Ast*>(n)) & SF_EVAL) != 0;
  }

  static void noteUses(const Ast* n, NameUses& uses, u32 fn, NameTable& texts);
  static void useNumbers(const Ast* root, FnCtx& ctx);

  // Names that the functions in a part of a tree use, with `inInner` the part itself as well
  static void collectRefs(const Ast* n, std::unordered_set<std::string_view>& refs, bool inInner) {
    eachRef(n, [&](std::string_view nm) { refs.insert(nm); }, inInner);
  }
  template <typename F>
  static void eachRef(const Ast* n, const F& f, bool inInner) {
    if (!n || atStackEnd())
      return;
    if (n->kind == AstKind::Ident && inInner)
      f(n->str);
    if (n->kind == AstKind::This && inInner)
      f("<this>");
    if (n->kind == AstKind::NewTarget && inInner)
      f("<new.target>");
    if (n->kind == AstKind::Super && inInner)
      f("<this>");
    if (n->kind == AstKind::Call && n->a && n->a->kind == AstKind::Super && inInner) {
      f("<new.target>");
      f("<this>");
    }
    if (n->kind == AstKind::Func) {
      if (!n->str.empty() && inInner)
        f(n->str);
      for (const auto& p : n->params()) {
        eachRef(p.pat, f, true);
        eachRef(p.def, f, true);
      }
      if (const LazyBody* b = n->lazy())
        for (LazyBody::FreeName nm : b->freeNames)
          f(b->names->names[nm.id].text);
      eachRef(n->a, f, true);
      return;
    }
    if (n->kind == AstKind::Class) {
      inInner |= evaluatedOften(n);  // by a function of its own
      eachRef(n->a, f, inInner);
      for (const auto& m : n->methods()) {
        eachRef(m.keyExpr, f, inInner);
        eachRef(m.fn, f, true);
      }
      return;
    }
    if (n->kind == AstKind::Export && n->str.empty()) {
      if (!n->imports().empty()) {
        for (const auto& sp : n->imports())
          f(sp.local);
      } else if (n->a && n->a->kind == AstKind::VarDecl) {
        for (const auto& vi : n->a->vars())
          if (vi.pat)
            forEachPatName(vi.pat, [&](const std::string& nm) { f(nm); });
          else if (!vi.name.empty())
            f(vi.name);
      } else if (n->a && (n->a->kind == AstKind::Func || n->a->kind == AstKind::Class) && !n->a->str.empty()) {
        f(n->a->str);
      }
    }
    eachRef(n->a, f, inInner);
    eachRef(n->b, f, inInner);
    eachRef(n->c, f, inInner);
    eachRef(n->d, f, inInner);
    for (const Ast* ch : n->list)
      eachRef(ch, f, inInner);
    for (const auto& p : n->props()) {
      eachRef(p.keyExpr, f, inInner);
      eachRef(p.val, f, inInner);
    }
    for (const auto& v : n->vars()) {
      eachRef(v.pat, f, inInner);
      eachRef(v.init, f, inInner);
    }
  }
  // Names that a pattern binds, in the order of evaluation; `refs` gets what its defaults and computed keys used so far
  template <class Fn>
  static void walkPatBinds(const Ast* pat, std::unordered_set<std::string_view>& refs, bool& eval, Fn& fn) {
    if (!pat || atStackEnd())
      return;
    auto use = [&](const Ast* e) {
      collectRefs(e, refs, true);
      eval |= hasDirectEval(e);
    };
    if (pat->kind == AstKind::Ident) {
      if (!pat->str.empty())
        fn(pat->str);
    } else if (pat->kind == AstKind::ObjPat || pat->kind == AstKind::ObjLit) {
      for (const auto& p : pat->props()) {
        use(p.keyExpr);
        walkPatBinds(p.val, refs, eval, fn);
      }
    } else if (pat->kind == AstKind::ArrPat || pat->kind == AstKind::ArrLit) {
      for (const Ast* el : pat->list)
        walkPatBinds(el, refs, eval, fn);
    } else {
      if (pat->kind == AstKind::AssignPat || pat->kind == AstKind::Assign)
        use(pat->b);
      walkPatBinds(pat->a, refs, eval, fn);
    }
  }
  template <typename F>
  static void eachPatVar(const Ast* pat, const F& f) {
    if (!pat || atStackEnd())
      return;
    if (pat->kind == AstKind::Ident && !pat->str.empty()) {
      f(pat->str);
    } else if (pat->kind == AstKind::Assign || pat->kind == AstKind::AssignPat) {
      eachPatVar(pat->a, f);
    } else if (pat->kind == AstKind::ArrLit || pat->kind == AstKind::ArrPat) {
      for (const auto* el : pat->list)
        if (el)
          eachPatVar((el->kind == AstKind::Spread || el->kind == AstKind::RestPat) ? el->a : el, f);
    } else if (pat->kind == AstKind::ObjLit || pat->kind == AstKind::ObjPat) {
      for (const auto& pr : pat->props())
        eachPatVar(pr.val, f);
    }
  }
  template <typename F>
  static void eachVarDecl(const Ast* n, const F& f, int depth = 0, bool includeTopFn = false) {
    if (!n || atStackEnd() || n->kind == AstKind::Class ||
        n->kind == AstKind::ExprStmt || n->kind == AstKind::Return || n->kind == AstKind::Throw)
      return;
    if (n->kind == AstKind::Func) {
      if (includeTopFn && depth <= 1 && !n->str.empty())
        f(n->str);
      return;
    }
    if (n->kind < AstKind::Block || n->kind == AstKind::ExprStmt || n->kind == AstKind::Return ||
        n->kind == AstKind::Throw || n->kind == AstKind::Break || n->kind == AstKind::Continue)
      return;
    if (n->kind == AstKind::VarDecl && n->op == T_VAR) {
      for (const auto& v : n->vars())
        if (v.pat)
          eachPatVar(v.pat, f);
        else if (!v.name.empty())
          f(v.name);
      return;
    }
    if ((n->kind == AstKind::ForIn || n->kind == AstKind::ForOf) && n->op == T_VAR) {
      if (n->c)
        eachPatVar(n->c, f);
      else if (!n->str.empty())
        f(n->str);
    }
    eachVarDecl(n->a, f, depth + 1, includeTopFn);
    eachVarDecl(n->b, f, depth + 1, includeTopFn);
    eachVarDecl(n->c, f, depth + 1, includeTopFn);
    eachVarDecl(n->d, f, depth + 1, includeTopFn);
    for (const auto* ch : n->list)
      eachVarDecl(ch, f, depth + 1, includeTopFn);
  }
  static void collectPatNames(const Ast* pat, std::vector<std::string>& out) {
    eachPatVar(pat, [&](const AstStr& nm) { out.push_back(nm); });
  }
  static void hoistVarDecls(const Ast* n, std::vector<std::string>& out, int depth = 0, bool includeTopFn = false) {
    eachVarDecl(n, [&](const AstStr& nm) { out.push_back(nm); }, depth, includeTopFn);
  }

  // A node with lexical declarations; the outermost one is the body of the function or the script
  struct LexScope {
    const LexScope* up;
    const Ast* node;
  };
  static bool declaresLexical(const LexScope& sc, const std::string& name);
  // ECMA-262 B.3.2.1: calls f() for each function in a block that could be a `var` around it without an error
  template <typename F>
  static void eachBlockFn(const Ast* n, const LexScope* up, const F& f) {
    if (!n || atStackEnd())
      return;
    auto walk = [&](const Ast* c, const LexScope* in) { eachBlockFn(c, in, f); };
    const LexScope own{up, n};
    switch (n->kind) {
    case AstKind::Func:
      if (n->isAsync || n->isGen || n->str.empty())
        return;
      for (; up; up = up->up)
        if (declaresLexical(*up, n->str))
          return;
      f(n);
      return;
    case AstKind::Block:
    case AstKind::Case:
      // The block that has the function has no other lexical declaration of that name
      for (const Ast* s : n->list)
        if (!s || s->kind != AstKind::Func)
          walk(s, n->kind == AstKind::Block ? &own : up);
        else if (up)
          walk(s, n->kind == AstKind::Block ? up : up->up);
      return;
    case AstKind::Try:
      walk(n->a, up);
      walk(n->b, &own);
      walk(n->c, up);
      return;
    case AstKind::For:
    case AstKind::ForIn:
    case AstKind::ForOf:
    case AstKind::Switch:
      up = &own;
      [[fallthrough]];
    case AstKind::If:
    case AstKind::While:
    case AstKind::DoWhile:
    case AstKind::Labeled:
    case AstKind::With:
      for (const Ast* c : {n->a, n->b, n->c, n->d})
        if (c && (c->kind == AstKind::Func || c->kind >= AstKind::Block))
          walk(c, up);
      for (const Ast* c : n->list)
        walk(c, up);
      return;
    default: return;
    }
  }
  // Notes the functions in blocks that are variables around them, too, and calls add() with their names
  template <typename N, typename F>
  void noteBlockFns(const Ast* body, const N& isTaken, const F& add) {
    if (fc->proto->isStrict || !body || body->kind != AstKind::Block || !(precomputeAstFlags(const_cast<Ast*>(body)) & SF_FUNC))
      return;
    eachBlockFn(body, nullptr, [&](const Ast* fn) {
      if (!isTaken(fn->str)) {
        fc->blockFns.insert(fn);
        add(fn->str);
      }
    });
  }

  enum class VarKind { Local,
                       Cell,
                       Upval,
                       Global,
                       With,      // property of an object of `with`, or what the name is without them
                       Import };  // binding of another module, read only
  struct WithRef;
  struct VarRef {
    VarKind kind;
    u32 idx;          // With: property id
    u32 tdzName = 0;  // property id + 1 if it may be read before its declaration
    std::shared_ptr<const WithRef> with = nullptr;
    bool evalVars = false;      // cell with the variables of evals
    const FnCtx::LiveImportRef* import = nullptr;
  };
  struct WithRef {
    std::vector<VarRef> objs;  // innermost first
    std::vector<std::string> names;
    VarRef inner;
  };
  u32 tdzNameOf(const std::string& name, bool mayTdz) { return mayTdz && !name.empty() && (name[0] != '<' || name == "<this>") ? rt.internProp(name) + 1 : 0; }

  int findLocalIn(FnCtx* ctx, const std::string& name) {
    for (int i = (int)ctx->scopes.size() - 1; i >= 0; i--)
      if (auto it = ctx->scopes[(size_t)i].find(name); it != ctx->scopes[(size_t)i].end())
        return (int)it->second;
    if (!ctx->withSlots.empty() && !name.empty() && name[0] == '\x01') {
      for (int i = (int)ctx->withSlots.size() - 1; i >= 0; i--)
        if (ctx->withSlots[(size_t)i].name == name)
          return (int)ctx->withSlots[(size_t)i].slot;
    }
    return -1;
  }

  WithRef collectWithChain(const std::string& identName);
  u8 constUpval(u32 idx) const { return idx < fc->upvalIsConst.size() ? fc->upvalIsConst[idx] : (u8)0; }
  // What a name of the program refers to
  VarRef resolveRef(const std::string& name) {
    if (const FnCtx::LiveImportRef* li = findLiveImport(name))
      return VarRef{VarKind::Import, 0, 0, nullptr, false, li};
    if (WithRef w = collectWithChain(name); !w.objs.empty()) {
      w.inner = resolveVar(name);
      return VarRef{VarKind::With, rt.internProp(name), 0, std::make_shared<const WithRef>(std::move(w))};
    }
    return resolveVar(name);
  }
  u32 takeWithTemp() {
    if (fc->withTempsUsed == fc->withTemps.size())
      fc->withTemps.push_back(allocLocal());
    return fc->withTemps[fc->withTempsUsed++];
  }
  // Emits hit(object) for the first object that has the name, else miss()
  template <typename Hit, typename Miss>
  void emitWithLookup(const VarRef& r, Hit hit, Miss miss) {
    OnFrame<std::vector<u32>> done(&rt);
    for (const VarRef& obj : r.with->objs) {
      emitLoadVar(obj);
      emit(BcOp::WithHas, r.idx | (obj.evalVars ? WITH_VARS : 0u), addPropIC(r.idx));
      const u32 jMiss = emit(BcOp::JmpFalse);
      hit(obj);
      done.push_back(emit(BcOp::Jmp));
      patch(jMiss, curPc());
    }
    miss();
    for (u32 j : done)
      patch(j, curPc());
  }
  // The object of an assignment is found before its value: puts it, or undefined, in a local
  u32 emitWithBase(const VarRef& r) {
    if (r.kind != VarKind::With)
      return UINT32_MAX;
    emitWithLookup(r, [&](const VarRef& obj) { emitLoadVar(obj); }, [&] { emitVal(JS_UNDEF); });
    const u32 base = takeWithTemp();
    emit(BcOp::StoreLocal, base);
    emit(BcOp::Pop);
    return base;
  }
  void emitLoadRef(const VarRef& r, u32 base) {
    if (base == UINT32_MAX)
      return emitLoadVar(r);
    emit(BcOp::LoadLocal, base);
    const u32 jMiss = emit(BcOp::JmpFalse);
    emit(BcOp::LoadLocal, base);
    emit(BcOp::GetProp, addPropIC(r.idx));
    const u32 jEnd = emit(BcOp::Jmp);
    patch(jMiss, curPc());
    emitLoadVar(r.with->inner);
    patch(jEnd, curPc());
  }
  void emitAssignRef(const VarRef& r, u32 base);
  // Whether a call of this name can have a `this`
  bool nameGivesThis(const std::string& name) { return hasAnyWith() && !findLiveImport(name) && resolveRef(name).kind == VarKind::With; }
  void emitLoadCallee(const VarRef& r);

  // 1 const, 2 the own name of a function expression, 3 an import that its module may set again
  static bool neverChanges(u8 isConst) { return isConst && isConst != 3; }
  int resolveUpvalIn(FnCtx* ctx, const std::string& name);

  VarRef resolveVar(const std::string& name) {
    if (name == "BigInt")
      rt.markHasBigInt();
    int loc = findLocalIn(fc, name);
    if (loc >= 0)
      return {fc->localCaptured[(size_t)loc] ? VarKind::Cell : VarKind::Local, (u32)loc,
              tdzNameOf(name, (size_t)loc < fc->localInitDone.size() && !fc->localInitDone[(size_t)loc])};
    if (!fc->isGlobal)
      if (int uv = resolveUpvalIn(fc, name); uv >= 0)
        return {VarKind::Upval, (u32)uv, tdzNameOf(name, (size_t)uv < fc->upvalMayTdz.size() && fc->upvalMayTdz[(size_t)uv])};
    return {VarKind::Global, rt.internScopeGlobal(name)};
  }

  void emitNative(JSNativeFn fn) { emitVal(fromPtr(TAG_FUNC, rt.newClosure(nullptr, fn))); }
  // What a module exports to. A host whose modules have no CommonJS names calls the parameter __rv_exports
  VarRef exportsVar() {
    const bool hidden = findLocalIn(fc, "__rv_exports") >= 0 || (!fc->isGlobal && resolveUpvalIn(fc, "__rv_exports") >= 0);
    return resolveVar(hidden ? "__rv_exports" : "exports");
  }

  void emitLoadVar(const VarRef& r, bool forTypeof = false);
  void emitStoreVar(const VarRef& r);
  void emitAssignVar(const VarRef& r);

  [[gnu::noinline, gnu::cold]] static void forEachPatNameRaw(const Ast* pat, void (*cb)(void*, const AstStr&), void* ud);
  template <class Fn>
  static inline void forEachPatName(const Ast* pat, Fn&& fn) {
    using F = std::remove_reference_t<Fn>;
    forEachPatNameRaw(pat, [](void* ud, const AstStr& s) { (*static_cast<F*>(ud))(s); }, &fn);
  }

  static void ownIdents(const Ast* n, std::unordered_set<std::string_view>& out);
  static void patIdents(const Ast* pat, std::unordered_set<std::string_view>& out);

  // Whether code of this function in n, arrow functions included, may use `this` or leave the function
  static bool mayUseThis(const Ast* n) {
    return anyOwn(n, [](const Ast* k) {
      return k->kind == AstKind::This || k->kind == AstKind::Super || k->kind == AstKind::Return || isDirectEval(k) || (k->kind == AstKind::Func && arrowRefs(k, "<this>"));
    });
  }
  static bool isDirectEval(const Ast* n) { return n->kind == AstKind::Call && n->a && n->a->kind == AstKind::Ident && n->a->str == "eval"; }
  static bool isSuperCall(const Ast* n) { return n->kind == AstKind::Call && n->a && n->a->kind == AstKind::Super; }
  static bool arrowRefs(const Ast* fn, std::string_view name) {
    bool found = false;
    if (fn->flag)
      eachRef(fn, [&](std::string_view nm) { found |= nm == name || nm == "eval"; }, true);
    return found;
  }
  template <typename F>
  static bool anyOwn(const Ast* n, const F& is) {
    if (!n)
      return false;
    if (atStackEnd() || is(n))
      return true;
    if (n->kind == AstKind::Func)
      return false;
    for (const Ast* ch : {n->a, n->b, n->c, n->d})
      if (anyOwn(ch, is))
        return true;
    for (const Ast* ch : n->list)
      if (anyOwn(ch, is))
        return true;
    for (const auto& p : n->props())
      if (anyOwn(p.keyExpr, is) || anyOwn(p.val, is))
        return true;
    for (const auto& v : n->vars())
      if (anyOwn(v.init, is) || anyOwn(v.pat, is))
        return true;
    for (const auto& m : n->methods())
      if (anyOwn(m.keyExpr, is))
        return true;
    return false;
  }
  enum class SuperAt : u8 { None, Done, Unclear };
  static SuperAt superAt(const Ast* n);
  // Whether a constructor of a derived class needs no checks that super() has run, and only once
  static bool callsSuperFirst(const Ast* fn) {
    for (const auto& p : fn->params())
      if (mayUseThis(p.pat) || mayUseThis(p.def))
        return false;
    if (superAt(fn->a) != SuperAt::Done)
      return false;
    u32 calls = 0;
    return !anyOwn(fn->a, [&](const Ast* k) {
      return isSuperCall(k) ? ++calls > 1 : isDirectEval(k) || (k->kind == AstKind::Func && arrowRefs(k, "<new.target>"));
    });
  }

  static bool isStrictBadIdent(const std::string& s) { return s == "eval" || s == "arguments"; }
  // Names of a function and its parameters, which come before its "use strict"
  static bool isStrictReserved(std::string_view s) {
    for (std::string_view w : {"let", "yield", "static", "public", "private", "protected", "package", "interface", "implements"})
      if (s == w)
        return true;
    return false;
  }
  void checkStrictName(const std::string& s) {
    if (isStrictBadIdent(s))
      rt.throwSyntaxError("Unexpected eval or arguments in strict mode");
    if (isStrictReserved(s))
      rt.throwSyntaxError("Unexpected strict mode reserved word");
  }
  static void splitLocals(JSProto* p);
  void finish(JSProto* p) {
    if (std::exchange(astCut, false))
      rt.throwRangeError("Maximum call stack size exceeded");
    splitLocals(p);
    p->shrinkVectors();
  }
  static u32 lengthOf(const Ast* fn) {
    u32 n = 0;
    for (const auto& par : fn->params()) {
      if (par.isRest || par.def)
        break;
      n++;
    }
    return n;
  }

  static bool astHasOpKind(const Ast* n, AstKind k);

  [[gnu::noinline, gnu::cold]] void validateBlockEarlyErrors(const Ast* blk, const std::unordered_set<std::string>* outerForbid = nullptr);

  void checkLoopNames(const Ast* s, const Ast* body);

  const FnCtx::LiveImportRef* findLiveImport(const std::string& name) {
    if (importSeq == 0)
      return nullptr;
    for (FnCtx* ctx = fc; ctx; ctx = ctx->parent) {
      if (findLocalIn(ctx, name) >= 0)
        return nullptr;
      if (auto it = ctx->liveImports.find(name); it != ctx->liveImports.end())
        return &it->second;
    }
    return nullptr;
  }

  void emitLoadLiveImport(const FnCtx::LiveImportRef& ref);

  void emitLiveExportGetter(const std::string& expName, const std::string& locName);

  void emitReexportGetter(const std::string& expName, const std::string& modVar, const std::string& srcProp, bool isNamespace);

  // Whether a declaration of this name sets a cell of the module instead of a local
  bool isModuleName(const std::string& name, bool isVar) const {
    return moduleBody && fc == moduleBody && (isVar || fc->scopes.size() == 1) && fc->parent->scopes[0].count(name);
  }
  void emitSetModuleName(const std::string& name) {
    const u32 uv = (u32)resolveUpvalIn(fc, name), slot = fc->parent->scopes[0].at(name);
    emit(BcOp::StoreUpval, uv);
    emit(BcOp::Pop);
    if (moduleNameSet[slot] || !fc->loops.empty())
      fc->parent->localReassigned[slot] = true;
    moduleNameSet[slot] = true;
    fc->parent->localInitDone[slot] = true;
    fc->upvalMayTdz[uv] = false;
  }

  void declareFn(const std::string& name);

  void emitBlockFnVar(const Ast* fn);

  // Stores to the variable of the function, past all bindings of blocks and objects of `with`
  void emitStoreFnVar(const std::string& name) {
    if (isEvalVar(name)) {
      emit(BcOp::StoreUpval, fc->upvalMap.find(name)->second);
    } else if (const auto it = fc->scopes[0].find(name); it != fc->scopes[0].end()) {
      fc->localReassigned[it->second] = true;
      emit(fc->localCaptured[it->second] ? BcOp::StoreCell : BcOp::StoreLocal, it->second);
    }
    emit(BcOp::Pop);
  }

  void emitStoreDeclGlobal(u32 gid, u32 aux = 0) {
    if (fc->loops.empty() && rt.globalConst[gid] == 0)
      rt.globalConst[gid] = 1;
    else
      rt.markGlobalConstMut(gid);
    emit(BcOp::StoreGlobal, gid, aux);
  }

  // A variable of the function around this eval
  bool isEvalVar(const std::string& name) const {
    return fc->isEval && !fc->proto->isStrict && fc->evalLocalUpvals.count(name) && fc->upvalMap.count(name);
  }
  static const Ast* isHoistedFn(const Ast* s) {
    if (s->kind == AstKind::Func && !s->str.empty())
      return s;
    if (s->kind == AstKind::Export && s->a && s->a->kind == AstKind::Func && !s->a->str.empty())
      return s->a;
    return nullptr;
  }
  void hoistBlockDecls(const Ast* blk);

  static bool hasLexicalRef(const Ast* n, bool checkArgs, bool checkNT, bool userNTOnly = false) {
    if (!n)
      return false;
    u16 fl = (n->scanFlags & SF_SCANNED) ? n->scanFlags : precomputeAstFlags(const_cast<Ast*>(n));
    return (checkArgs && (fl & SF_ARGS)) || (checkNT && (fl & (userNTOnly ? SF_USER_NT : SF_NT)));
  }

  static bool hasUseStrictDirective(const Ast* blk);

  static bool isAwaitNode(const Ast* n) {
    return n->kind == AstKind::Await || (n->kind == AstKind::ForOf && (n->flag || n->op == T_AWAIT_USING)) ||
           (n->kind == AstKind::VarDecl && n->op == T_AWAIT_USING);
  }
  static bool findTopLevelAwait(const Ast* n, bool yield = false);
  static bool hasTopLevelAwait(const Ast* n) { return (precomputeAstFlags(const_cast<Ast*>(n)) & SF_AWAIT) != 0; }

  [[gnu::noinline, gnu::cold]] JSProto* compileEval(const Ast* prog, const std::vector<std::string>& envNames, bool parentStrict, bool parentGlobal,
                                                    const std::unordered_set<std::string>& localEnvNames = {},
                                                    const std::unordered_set<std::string>& lexEnvNames = {},
                                                    const EvalSite* site = nullptr, const EvalVars* evalVars = nullptr,
                                                    const std::vector<Upval*>& envCells = {});

  // What a program declares, by global id. It appears when the program has compiled without an error and runs then
  struct NewGlobal {
    u32 gid;
    bool isFn, stays;  // only those of eval code can be deleted
  };
  std::vector<NewGlobal> newGlobals;
  std::unordered_map<u32, bool> newLexicals;  // whether it is a const
  void planGlobals(const Ast* prog);
  void planGlobalVars(const Ast* prog, bool stays, const std::unordered_set<std::string>& locals, const std::unordered_set<std::string>& lexical);
  void makeGlobals() {
    for (const NewGlobal& g : newGlobals)
      g.isFn ? rt.declareGlobalFn(g.gid, g.stays, true) : rt.declareGlobalVar(g.gid, g.stays, true);
    for (const auto& [gid, isConst] : newLexicals) {
      rt.makeGlobalLexical(gid);
      if (isConst && rt.globalJitMut[gid])
        rt.invalidateAllJit("const of a later script");
      rt.globalIsConst[gid] = isConst;
    }
    newGlobals.clear();
    newLexicals.clear();
  }
  JSProto* compileProgram(const Ast* prog, bool returnLastExpr = false);

  void emitProgramThis() { emitVal(rt.compileScope ? rt.scriptScopes[rt.compileScope].self : rt.globalThisVal); }
  void emitPushThis();
  // The object that super() fills, which `this` is only after it. Without the checks they are the same
  void emitLoadNewThis() {
    if (checksSuper())
      emitLoadVar(resolveVar("<new.this>"));
    else
      emitLoadThis();
  }
  void emitBindThis();
  // The constructor of a derived class, which returns `this` for undefined
  bool givesThis() const { return !fc->isArrow && fc->proto && fc->proto->isDerivedCtor && checksSuper(); }
  void emitThisIfUndef() {
    emit(BcOp::Dup);
    emitVal(JS_UNDEF);
    emit(BcOp::BinOp, B_SEQ);
    const u32 jKeep = emit(BcOp::JmpFalse);
    emit(BcOp::Pop);
    emitLoadThis();
    patch(jKeep, curPc());
  }
  void emitLoadThis() {
    if (fc->isArrow || (fc->proto && fc->proto->isDerivedCtor) || (fc->isEval && checksSuper())) {
      VarRef r = resolveVar("<this>");
      if (r.kind == VarKind::Global)
        emitProgramThis();
      else
        emitLoadVar(r);
    } else
      emitPushThis();
  }

  // super.name, or a reference to super. Arrow functions and constructors of derived classes have `this` in a variable;
  // loaded: it is on the stack and stays there
  void emitSuperProp(u32 pid, bool loaded = false) {
    if (fc->isArrow || (fc->proto && fc->proto->isDerivedCtor)) {
      if (loaded)
        emit(BcOp::Dup);
      else
        emitLoadThis();
      emit(BcOp::GetSuperElem, pid, 1);
    } else {
      emit(BcOp::GetSuperProp, pid);
    }
  }
  void emitSuperElem(const Ast* key, bool loaded = false) {
    if (fc->isArrow || (fc->proto && fc->proto->isDerivedCtor)) {
      emitSuperProp(kSuperRef, loaded);
      compileExpr(key);
      emit(BcOp::GetElem, addElemIC());
    } else {
      compileExpr(key);
      emit(BcOp::GetSuperElem);
    }
  }
  // The object and the function of a call with super[..] or super.name
  void emitSuperMethod(const Ast* m) {
    emitLoadThis();
    if (m->kind == AstKind::Member)
      emitSuperProp(rt.internProp(m->str), true);
    else
      emitSuperElem(m->b, true);
  }

  // Whether the code in an eval can see it
  bool isEvalName(const std::string& s) const {
    return !s.empty() && (s[0] != '<' || s == "<new.target>" || (checksSuper() && (s == "<this>" || s == "<new.this>" || s == "<super.called>")));
  }
  // Whether this function, or the constructor around this arrow function or eval, looks if super() has run
  bool checksSuper() const {
    const FnCtx* c = fc;
    while (c->isArrow && c->parent)
      c = c->parent;
    return c->upvalMap.count("<super.called>") || (!c->scopes.empty() && c->scopes[0].count("<super.called>"));
  }

  void emitInstanceFields(const std::vector<FieldInit>& fields, const std::string& methods, u32 brand);

  [[gnu::noinline, gnu::cold]] void compileInstanceFieldsClosure(const std::vector<FieldInit>& fields, const std::string& cPrefix,
                                                                 const std::string& methods, u32 brand);

  void emitCallFieldsInit(const std::string& initVar) {
    emitLoadThis();
    emitLoadVar(resolveVar(initVar));
    emit(BcOp::CallMethod, addCallIC(), 0);
    emit(BcOp::Pop);
  }

  void markConstUpvals(JSProto* child, const std::vector<bool>& fixed, bool direct, bool once);

  // A name of a module that its functions or other modules use
  struct ModuleName {
    std::string name;
    u8 isConst = 0;        // see neverChanges()
    bool lexical = false;  // let, const, class and imports
    bool ready = true;     // has its value before any code of the module runs
    bool isImport = false;
    bool fixed = false;  // result: is set once
  };
  [[gnu::noinline, gnu::cold]] void compileModule(const Ast* prog, std::vector<ModuleName>& names, JSProto*& init, JSProto*& body);

  [[gnu::noinline, gnu::cold]] JSProto* compileFuncBody(const Ast* fnAst, bool isCtor = false,
                                                        const std::string& baseFieldsInitVar = {},
                                                        const std::string& derivedFieldsInitVar = {},
                                                        bool isDerivedCtor = false, bool isIife = false,
                                                        JSProto* reuseProto = nullptr,
                                                        const LazyFuncInfo* lazyInfo = nullptr);

  void compileFuncExpr(const Ast* fnAst, bool isCtor = false,
                       const std::string& baseFieldsInitVar = {},
                       const std::string& derivedFieldsInitVar = {},
                       bool isDerivedCtor = false, bool bindSelfName = false, bool isIife = false);

  // Pops a value every evaluation of the class keeps for its constructor into a cell of its own.
  u32 emitBindClassCell(const Ast* cl, const std::string& name) {
    if (atGlobalScope())
      pushScope(cl);
    u32 slot = allocLocal(name, true), tmp = allocLocal();
    emit(BcOp::StoreLocal, tmp);
    emit(BcOp::Pop);
    emit(BcOp::AllocUpval, slot);
    emit(BcOp::LoadLocal, tmp);
    emit(BcOp::StoreCell, slot);
    emit(BcOp::Pop);
    return slot;
  }

  void emitPrivMethods(const Ast* cl, bool isStatic);

  // What a class with private names is compiled as if it can be evaluated more than once: a call of a function that does it.
  // So the names are in functions only, and each evaluation can have a copy of them with others
  const Ast *classInside = nullptr, *classCall = nullptr;
  bool callGen = false;
  void emitClassCall(const Ast* cl, bool gen, bool async);
  void compileOftenClass(const Ast* cl);
  // Then it needs the constant name inside of it also as a declaration, whose own name can get another value
  static bool namesItself(const Ast* cl) {
    if (cl->str.empty())
      return false;
    if (precomputeAstFlags(const_cast<Ast*>(cl)) & SF_EVAL)
      return true;
    bool found = false;
    eachRef(cl, [&](std::string_view nm) { found |= nm == cl->str; }, false);
    return found;
  }
  void bindClass(const Ast* cl, bool atGlobal);

  [[gnu::noinline, gnu::cold]] void compileClass(const Ast* cl, bool asExpr);

  void emitDisposeSlot(u32 dispSlot, bool isAsync) {
    emit(BcOp::LoadLocal, dispSlot);
    emit(BcOp::Dup);
    emit(BcOp::GetProp, addPropIC(rt.internProp(isAsync ? "disposeAsync" : "dispose")));
    emit(BcOp::CallMethod, addCallIC(), 0);
    if (isAsync)
      emit(BcOp::Await);
    emit(BcOp::Pop);
  }

  void emitDisposeSlotWithErr(u32 dispSlot, bool isAsync, u32 errSlot) {
    emit(BcOp::LoadLocal, dispSlot);
    emitVal(fromPtr(TAG_FUNC, rt.newClosure(nullptr, isAsync ? natAsyncDispDisposeWithErr : natDispDisposeWithErr)));
    emit(BcOp::LoadLocal, errSlot);
    emit(BcOp::CallMethod, addCallIC(), 1);
    if (isAsync)
      emit(BcOp::Await);
    emit(BcOp::Pop);
  }

  // The promise of a function that never waits, for what the next instruction pushes
  template <class Fn>
  void emitSettled(JSNativeFn how, Fn&& value) {
    emitVal(JS_UNDEF);
    emitVal(rt.settleFn(how));
    value();
    emit(BcOp::CallMethod, addCallIC(), 1);
  }
  void addCleanup(CleanupItem item) {
    item.tryDepth = fc->tryDepth;
    fc->activeFinallies.push_back(item);
  }
  void emitWay(u32 slot, u32 way) {
    emitNum(way);
    emit(BcOp::StoreLocal, slot);
    emit(BcOp::Pop);
  }
  void emitAsyncClose(u32 iterS, bool afterError);
  void emitDelegate(u32 itS, u32 sentS, u32 stepS, u32 gotStep, u32 pass, bool isAG);
  void emitExit(Exit ex, u32 retSlot = UINT32_MAX);

  void compileBlockBody(const Ast* blk, bool isProgramRoot);
  template <class Body>
  void compileWithDisposal(bool isAsyncUsing, Body&& body);
  const Ast* disposedFor = nullptr;  // the statement whose own `using` is being compiled

  // var a = 1 in `with` assigns to the property a, if there is one
  bool emitVarInWith(const std::string& name) {
    if (!hasAnyWith())
      return false;
    const VarRef r = resolveRef(name);
    if (r.kind != VarKind::With)
      return false;
    emitAssignVar(r);
    emit(BcOp::Pop);
    return true;
  }
  void emitBindName(const std::string& name, bool isDecl, int declOp);

  // Pops top-of-stack value and binds it into a destructuring pattern or assignment target.
  // A member that a pattern assigns to: its object and key are found before the value is read
  struct PatTarget {
    u32 obj = UINT32_MAX, key = UINT32_MAX;
  };
  static const Ast* patTargetOf(const Ast* pat) {
    return pat && (pat->kind == AstKind::AssignPat || (pat->kind == AstKind::Assign && pat->op == '=')) ? pat->a : pat;
  }
  static bool hasPatTarget(const Ast* pat) {
    pat = patTargetOf(pat);
    return pat && (pat->kind == AstKind::Member || pat->kind == AstKind::Index);
  }
  PatTarget preparePatTarget(const Ast* pat);
  // A name that is not declared is undefined for typeof
  void compileTypeofArg(const Ast* e) {
    if (e->kind == AstKind::Ident)
      emitLoadVar(resolveRef(e->str), true);
    else
      compileExpr(e);
  }
  [[gnu::noinline, gnu::cold]] void compilePatBind(const Ast* pat, bool isDecl, int declOp);
  [[gnu::noinline, gnu::cold]] void compilePatBind(const Ast* pat, bool isDecl, int declOp, PatTarget target);

  void compileVarDecl(const Ast* s);

  static bool hasOwnValue(AstKind k);
  void clearResult() {
    if (fc->evalResSlot == UINT32_MAX)
      return;
    emitVal(JS_UNDEF);
    emit(BcOp::StoreLocal, fc->evalResSlot);
    emit(BcOp::Pop);
  }
  // The value of a `finally` is not that of the statement
  void compileFinally(const Ast* s) {
    const u32 res = fc->evalResSlot;
    if (res != UINT32_MAX)
      fc->evalResSlot = allocLocal();
    compileStmt(s);
    fc->evalResSlot = res;
  }

  [[gnu::noinline, gnu::cold]] void compileStmt(const Ast* s);

  static u32 tokToBinSub(int k);

  bool hasSpread(const AstVec<Ast*>& args) const {
    for (const Ast* a : args)
      if (a && a->kind == AstKind::Spread)
        return true;
    return false;
  }

  static bool goesOnIn(const Ast* e) { return !e->paren && hasOptInChain(e); }

  std::vector<u32> compileDelBase(const Ast* member);
  void endDelete(const std::vector<u32>& shortJmps) {
    if (shortJmps.empty())
      return;
    const u32 jEnd = emit(BcOp::Jmp);
    for (u32 j : shortJmps)
      patch(j, curPc());
    emitVal(JS_TRUE);
    patch(jEnd, curPc());
  }
  void compileOptNode(const Ast* e, std::vector<u32>& shortJmps);

  [[gnu::noinline, gnu::cold]] void compileSpreadArray(const AstVec<Ast*>& items, bool forCall = false);

  [[gnu::noinline, gnu::cold]] void compileExpr(const Ast* e);
};

// --- Bytecode VM Interpreter & Loop-Header OSR ---

// The value or error that an asynchronous function or generator waited for is there
inline void JSRuntime::resumeAwait(JSObject* genObj, bool ok, JSVal v, bool ofReturn) {
  auto* gp = asNative<JSGenObj, NK_GEN>(genObj);
  gp->awaiting = false;
  gp->returnAwaited = ok && ofReturn;
  const bool requests = gp->isAsyncGen;
  stepGen(genObj, !ok ? RESUME_THROW : ofReturn ? RESUME_RETURN : RESUME_NEXT, v);
  if (requests && !gp->awaiting)
    pumpAsyncGen(genObj);
}

template <bool IsGen, bool SetsJmp>
JSVal JSRuntime::execBytecode(JSClosure* cl, JSVal thisVal, const JSVal* argv, u32 argc, JSObject* genObj, JSGenObj* gp,
                              ErrFrame* genEf, size_t locBase, size_t stBase, size_t savedTop, size_t startPc) {
  // Moves with the stack, also between setjmp() and longjmp()
  std::conditional_t<SetsJmp, const JSVal* volatile, const JSVal*> args = argv;
  JSProto* proto = cl->proto;
  const BcInst* const code = proto->code.data();
  const size_t codeSize = proto->code.size();
  const bool seesCopies = curRealm && proto->callScope == kAnyScope;
  std::conditional_t<SetsJmp, volatile size_t, size_t> pc = IsGen ? gp->pc : startPc;
  callStack.back().at = (uintptr_t)&pc;
  interpLoops->from = vmFrameBottom();

  auto push = [&](JSVal v) {
    if constexpr (IsGen) {
      gp->stack.push_back(v);
    } else {
      JSVal* const to = vstack.data() + vtop;
      if (to < &*vstack.end()) {
        *to = v;
      } else {
        const JSVal* base = vstack.data();
        const bool inVstack = args && args >= base && args < base + vstack.size();
        const ptrdiff_t off = inVstack ? (args - base) : 0;
        vstack.resize(vstack.size() * 2, JS_UNDEF);
        if (inVstack)
          args = vstack.data() + off;
        vstack[vtop] = v;
      }
      vtop++;
    }
  };
  auto pop = [&]() -> JSVal {
    if constexpr (IsGen) {
      if (gp->stack.empty())
        return JS_UNDEF;
      JSVal v = gp->stack.back();
      gp->stack.pop_back();
      return v;
    } else {
      return vtop > stBase ? vstack[--vtop] : JS_UNDEF;
    }
  };
  auto top = [&]() -> JSVal& {
    if constexpr (IsGen) {
      if (gp->stack.empty())
        gp->stack.push_back(JS_UNDEF);
      return gp->stack.back();
    } else {
      return vstack[vtop - 1];
    }
  };
  auto peek = [&](size_t off) -> JSVal& {
    if constexpr (IsGen) {
      if (gp->stack.size() < off)
        gp->stack.resize(off, JS_UNDEF);
      return gp->stack[gp->stack.size() - off];
    } else {
      return vstack[vtop - off];
    }
  };
  auto localRef = [&](u32 idx) -> JSVal& {
    if constexpr (IsGen)
      return gp->locals[idx];
    else
      return vstack[locBase + idx];
  };
  auto withArgs = [&](u32 n, u32 extraPop, auto&& fn) -> JSVal {
    if constexpr (IsGen) {
      u32 total = n + extraPop;
      JSVal small[18];
      std::vector<JSVal> big;
      JSVal* base = nullptr;
      if (total > 0) {
        base = total <= countof(small) ? small : (big.resize(total), big.data());
        memcpy(base, gp->stack.data() + (gp->stack.size() - total), total * sizeof(JSVal));
      }
      gp->stack.resize(gp->stack.size() - total);
      GcFrame gf{gcTop, base, total};
      if (total > 0)
        gcTop = &gf;
      JSVal r = fn(n > 0 ? (base + extraPop) : nullptr);
      if (total > 0)
        gcTop = gf.prev;
      return r;
    } else {
      JSVal r = fn(n ? &vstack[vtop - n] : nullptr);
      vtop -= (n + extraPop);
      return r;
    }
  };

  struct LocalTry {
    ErrFrame ef;
    size_t depth;
  };
  // Made by the first try; an error that passes this frame frees it
  struct TryStack : std::unique_ptr<std::deque<LocalTry>> {
    JSRuntime* rt = nullptr;
    Unwind link;
    void make(JSRuntime* r) {
      this->reset(new std::deque<LocalTry>());
      rt = r;
      link = {rt->unwindTop, this, [](void* p) { static_cast<TryStack*>(p)->~TryStack(); }};
      rt->unwindTop = &link;
    }
    ~TryStack() {
      if (rt)
        rt->unwindTop = link.prev;
    }
  } tryStack;
  while (pc < codeSize) {
    const BcInst& in = code[pc++];
    if constexpr (IsGen)
      gp->pc = (u32)pc;
    switch (in.op) {
    case BcOp::PushNum: push(fromNum(proto->nums[in.imm])); break;
    case BcOp::PushVal: push(proto->vals[in.imm]); break;
    case BcOp::PushThis: push(thisVal); break;
    case BcOp::Pop: pop(); break;
    case BcOp::Dup: {
      JSVal v = top();
      push(v);
      break;
    }
    case BcOp::Dup2: {
      JSVal a = peek(2), b = peek(1);
      push(a);
      push(b);
      break;
    }
    case BcOp::Swap: std::swap(peek(1), peek(2)); break;
    case BcOp::LoadLocal: push(localRef(in.imm)); break;
    case BcOp::StoreLocal:
      localRef(in.imm) = top();
      if (__builtin_expect(in.aux, 0))
        for (u32 l : proto->splits[in.aux - 1])
          localRef(l) = JS_UNDEF;
      break;
    case BcOp::AllocUpval:
      maybeGC();
      if (!(isTag(localRef(in.imm), TAG_UPVAL) && asPtr<Upval>(localRef(in.imm))->val == JS_TDZ))
        localRef(in.imm) = fromPtr(TAG_UPVAL, newUpval(JS_UNDEF));
      break;
    case BcOp::LoadCell:
      if (!isTag(localRef(in.imm), TAG_UPVAL))
        push(JS_TDZ);
      else
        push(asPtr<Upval>(localRef(in.imm))->val);
      break;
    case BcOp::StoreCell: {
      if (!isTag(localRef(in.imm), TAG_UPVAL))
        localRef(in.imm) = fromPtr(TAG_UPVAL, newUpval(JS_UNDEF));
      Upval* uv = asPtr<Upval>(localRef(in.imm));
      if (isTag(uv->val, TAG_TYPED) || isTag(top(), TAG_TYPED))
        taEpoch++;
      uv->val = top();
      wbUpvalVal(uv, uv->val);
      break;
    }
    case BcOp::LoadUpval: {
      const JSVal v = cl->upvals[in.imm] ? cl->upvals[in.imm]->val : JS_TDZ;
      push(__builtin_expect(seesCopies, 0) ? hostView(v) : v);
      break;
    }
    case BcOp::StoreUpval:
      if (!cl->upvals[in.imm]) {
        cl->upvals[in.imm] = newUpval(JS_UNDEF);
        wbClosure(cl);
      }
      if (isTag(cl->upvals[in.imm]->val, TAG_TYPED) || isTag(top(), TAG_TYPED))
        taEpoch++;
      cl->upvals[in.imm]->val = top();
      wbUpvalVal(cl->upvals[in.imm], top());
      break;
    case BcOp::LoadGlobal: {
      JSVal gv = globals[in.imm];
      if (gv == JS_TDZ) {
        if (!loadGlobalFallback(in.imm, gv)) {
          if (in.aux == 1)
            gv = JS_UNDEF;
          else
            throwRefError(in.imm < globalNames.size() ? (globalNames[in.imm] + " is not defined") : "ReferenceError");
        }
      }
      push(__builtin_expect(seesCopies, 0) ? hostGlobal(internProp(globalNames[in.imm]), gv) : gv);
      break;
    }
    case BcOp::StoreGlobal:
      if (__builtin_expect(globalIsConst[in.imm], 0) && isLexicalConst(in.imm) && in.aux != STORE_INIT)
        js_store_global_tdz(this, in.imm, top(), in.aux);
      if (in.aux == 2) {
        declareGlobalVar(in.imm, false, true);
        break;
      }
      if (globals[in.imm] == JS_TDZ && in.aux != STORE_INIT) {
        storeGlobalName(in.imm, top(), in.aux == 1);
        break;
      }
      if (in.imm < globalFolded.size() && globalFolded[in.imm]) {
        if (globals[in.imm] != top()) {
          markGlobalConstMut(in.imm);
          if (in.imm < globalMutInFn.size())
            globalMutInFn[in.imm] = 255;
        }
      } else if (in.imm < globalConst.size() && globalConst[in.imm] == 1 && globals[in.imm] != JS_UNDEF && globals[in.imm] != JS_TDZ &&
                 globals[in.imm] != top())
        markGlobalConstMut(in.imm);
      if (in.imm < globalMutCount.size() && globals[in.imm] != top() && globalMutCount[in.imm] < 255)
        globalMutCount[in.imm]++;
      if (isTag(globals[in.imm], TAG_TYPED) || isTag(top(), TAG_TYPED))
        taEpoch++;
      if (in.imm < globalWatched.size() && globalWatched[in.imm]) {
        globalMutInFn[in.imm] = 255;
        invalidateGlobalWatched(in.imm);
      }
      if (in.imm < globalSpecFail.size()) {
        if (!isNum(top()))
          globalSpecFail[in.imm] |= 3u;
        else if (!isInt32Val(top()))
          globalSpecFail[in.imm] |= 1u;
      }
      globals[in.imm] = top();
      break;
    case BcOp::BinOp: {
      JSVal b = peek(1), a = peek(2);
      if (__builtin_expect(isNum(a) && isNum(b) && in.imm <= B_GE, 1)) {
        pop();
        top() = evalBinNum(in.imm, a, b);
        break;
      }
      if (in.imm == B_ADD)
        proto->sawStrAdd = true;
      else if (in.imm >= B_LT && in.imm <= B_GE)
        proto->sawNonNumCmp = true;
      else if (in.imm < B_EQ)
        proto->sawNonNumArith = true;
      JSVal r = in.aux ? evalStep(in.imm, a) : evalBin(in.imm, a, b);
      pop();
      top() = r;
      break;
    }
    case BcOp::UnOp:
      if ((in.imm == U_NEG || in.imm == U_POS || in.imm == U_TONUMERIC || in.imm == U_BNOT) && !isNum(top()))
        proto->sawNonNumArith = true;
      top() = evalUn(in.imm, top());
      break;
    case BcOp::Jmp: {
      u32 tgt = in.imm;
      if (tgt <= pc)
        checkExecDeadline();
      if (tgt < pc && __builtin_expect(isGcDue(), 0))
        collectDue();
      if constexpr (!IsGen) {
        if (tgt < pc) {
          proto->totalBackedges++;
          if (vtop == stBase && jitEnabled && canJitTry(proto)) {
            JSVal osrRes;
            if (const JitOsrFn entry = osrEntryAt(proto, tgt)) {
              clearStackBelow();   // what earlier calls left there would be in the frame of the loop
              vmClearRegisters();  // they would stay saved for as long as the loop runs
              if (runOsrEntry(entry, proto, cl, thisVal, locBase, savedTop, osrRes))
                return osrRes;
            }
          }
        }
      } else if (tgt < pc && jitEnabled && canEnterGenLoop(proto, tgt)) {
        gp->pc = tgt;
        vmClearRegisters();
        callStack.back().at |= 1;
        return stepJitGen(genObj, gp, genEf);
      }
      pc = tgt;
      break;
    }
    case BcOp::JmpFalse:
      if (!isTruthy(pop())) {
        if (in.imm <= pc)
          checkExecDeadline();
        pc = in.imm;
      }
      break;
    case BcOp::JmpTrue:
      if (isTruthy(pop())) {
        if (in.imm <= pc)
          checkExecDeadline();
        pc = in.imm;
      }
      break;
    case BcOp::JmpNotNullish:
      if (!isNullish(pop())) {
        if (in.imm <= pc)
          checkExecDeadline();
        pc = in.imm;
      }
      break;
    case BcOp::Switch: {
      JSVal v = pop();
      const SwitchTable& sw = proto->switches[in.imm];
      u32 tgt = sw.defPc;
      if (sw.isCharSwitch) {
        if (isTag(v, TAG_STR)) {
          JSString* s = asPtr<JSString>(v);
          if (s->len == 1 && (s->flags & STR_ASCII)) {
            i32 cv = (i32)(uint8_t)s->data[0];
            if (cv >= sw.minVal) {
              u32 off = (u32)(cv - sw.minVal);
              if (off < sw.targets.size())
                tgt = sw.targets[off];
            }
          }
        }
      } else if (isNum(v)) {
        double d = asNum(v);
        i32 iv = (i32)d;
        if ((double)iv == d && iv >= sw.minVal) {
          u32 off = (u32)(iv - sw.minVal);
          if (off < sw.targets.size())
            tgt = sw.targets[off];
        }
      }
      if (tgt <= pc)
        checkExecDeadline();
      pc = tgt;
      break;
    }
    case BcOp::PushTry:
      if constexpr (IsGen) {
        gp->tryStack().push_back(JSGenObj::TryEntry{in.imm, gp->stack.size(), in.aux != 0});
      } else if constexpr (SetsJmp) {
        if (!tryStack)
          tryStack.make(this);
        tryStack->emplace_back();
        LocalTry& lt = tryStack->back();
        lt.depth = tryStack->size() - 1;
        pushErrFrame(lt.ef);
        lt.ef.catchPc = in.imm;
        if (setjmp(lt.ef.env) != 0) {
          clearAfterError();
          ErrFrame* cur = errTop;
          errTop = cur->prev;
          pc = cur->catchPc;
          while (!tryStack->empty() && &tryStack->back().ef != cur)
            tryStack->pop_back();
          if (!tryStack->empty())
            tryStack->pop_back();
          if (execTimedOut)
            throwVal(thrownVal);
        }
      } else {
        __builtin_trap();  // JSProto::hasTry is missing
      }
      break;
    case BcOp::PopTry:
      if constexpr (IsGen) {
        if (gp->tries())
          gp->tryStack().pop_back();
      } else if (tryStack && !tryStack->empty()) {
        errTop = tryStack->back().ef.prev;
        tryStack->pop_back();
      }
      break;
    case BcOp::Throw:
      if (in.imm)
        throwVal(pop());
      throwStmt(pop());
    case BcOp::GetThrown: push(std::exchange(thrownVal, JS_UNDEF)); break;
    case BcOp::NewObj: {
      u32 n = (u32)proto->objLits[in.imm].size();
      push(withArgs(n, 0, [&](JSVal* p) { return js_new_obj(this, proto, in.imm, p); }));
      break;
    }
    case BcOp::NewArr:
      push(withArgs(in.imm, 0, [&](JSVal* p) { return js_new_arr(this, in.imm, p); }));
      break;
    case BcOp::Closure: {
      JSProto* sub = proto->subProtos[in.imm];
      JSVal* lptr = IsGen ? gp->locals.data() : &vstack[locBase];
      push(js_closure(this, cl, sub, lptr));
      break;
    }
    case BcOp::GetProp: {
      JSVal o = top();
      PropIC& ic = proto->propICs[in.imm];
      if (__builtin_expect(seesCopies, 0)) {
        checkIterResult(o, ic);
        if (isNullish(o) && !ic.priv)
          throwNullishProp(o, ic.propId);
        const JSVal v = ic.priv ? privGet(o, &ic) : getProp(o, ic.propId, &ic);
        top() = o == globalThisVal ? hostGlobal(ic.propId, v) : hostView(v);
        break;
      }
      if (__builtin_expect(isTag(o, TAG_OBJ) && !ic.mega && ic.count > 0, 1)) {
        JSObject* obj = asPtr<JSObject>(o);
        const PropICEntry& e = ic.entries[0];
        if (__builtin_expect(e.kind == PK_OWN && obj->shapeId == e.shapeId && !(obj->flags & (OBJ_HAS_ACC | OBJ_ODD)), 1)) {
          top() = obj->slots[e.slot];
          break;
        }
        if (e.kind == PK_PROTO && obj->shapeId == e.shapeId && obj->proto == e.proto && e.epoch == propProtoEp(ic.propId) &&
            !(obj->flags & (OBJ_HAS_ACC | OBJ_ODD | OBJ_DICT | OBJ_EXOTIC_PROTO))) {
          top() = e.cachedVal;
          break;
        }
      }
      if (__builtin_expect(ic.priv, 0)) {
        top() = privGet(o, &ic);
        break;
      }
      if (isTag(o, TAG_OBJ))
        if (const JSDict::Entry* e = dictHit(asPtr<JSObject>(o), &ic)) {
          top() = e->val;
          break;
        }
      checkIterResult(o, ic);
      if (isNullish(o))
        throwNullishProp(o, ic.propId);
      top() = getProp(o, ic.propId, &ic);
      break;
    }
    case BcOp::SetProp: {
      JSVal v = peek(1), o = peek(2);
      PropIC& ic = proto->propICs[in.imm];
      if (__builtin_expect(isTag(o, TAG_OBJ) && !ic.mega && ic.count > 0, 1)) {
        JSObject* obj = asPtr<JSObject>(o);
        const PropICEntry& e = ic.entries[0];
        if (__builtin_expect(e.kind == PK_OWN && obj->shapeId == e.shapeId && !isSlowWrite(obj, ic.propId), 1)) {
          u32 sl = e.slot;
          const Shape& esh = shapes[e.shapeId];
          if (__builtin_expect(sl >= MAX_NUM_TRACK_SLOTS ||
                                   ((isNum(v) || isShapeSlotNonNum(e.shapeId, sl)) &&
                                    (sl >= 64u || ((v == JS_TRUE || v == JS_FALSE || (esh.nonBoolMask & (1ULL << sl))) &&
                                                   !(esh.objSlotMonoMask & (1ULL << sl))))),
                               1)) {
            obj->slots[sl] = v;
            if (isHeapVal(v)) {
              obj->flags |= OBJ_HAS_HEAP;
              wbObj(obj);
            }
            pop();
            top() = v;
            break;
          }
        } else if (__builtin_expect(e.kind == PK_TRANS && obj->shapeId == e.shapeId &&
                                        !(obj->flags & (OBJ_SLOW_SET | OBJ_ODD)) && e.slot < obj->cap &&
                                        !hasAnyAccessor(ic.propId) && !anyFrozenObj && !hasAnyRO(ic.propId) &&
                                        ic.propId != propSymHasInstance && !shapes[e.shapeId].objSlotTargetWatched,
                                    1)) {
          u32 sl = e.slot;
          const Shape& nsh = shapes[e.newShapeId];
          if (__builtin_expect(sl >= MAX_NUM_TRACK_SLOTS ||
                                   ((isNum(v) || isShapeSlotNonNum(e.newShapeId, sl)) &&
                                    (sl >= 64u || ((v == JS_TRUE || v == JS_FALSE || (nsh.nonBoolMask & (1ULL << sl))) &&
                                                   !(nsh.objSlotMonoMask & (1ULL << sl))))),
                               1)) {
            obj->shapeId = e.newShapeId;
            obj->slots[sl] = v;
            objMetaEpoch++;
            valArr = nullptr;
            if (isHeapVal(v)) {
              obj->flags |= OBJ_HAS_HEAP;
              wbObj(obj);
            }
            pop();
            top() = v;
            break;
          }
        }
      }
      if (__builtin_expect(ic.priv, 0)) {
        js_setfield(this, o, &ic, v);
        pop();
        top() = v;
        break;
      }
      if (isTag(o, TAG_OBJ))
        if (JSDict::Entry* e = dictStoreHit(asPtr<JSObject>(o), &ic)) {
          storeDict(asPtr<JSObject>(o), e, v);
          pop();
          top() = v;
          break;
        }
      if (isNullish(o))
        throwNullishProp(o, ic.propId, true);
      setProp(o, ic.propId, v, &ic, proto->isStrict);
      pop();
      top() = v;
      break;
    }
    case BcOp::GetElem: {
      JSVal idx = peek(1), o = peek(2);
      ElemIC& eic = proto->elemICs[in.imm];
      if (__builtin_expect(isNum(idx) && !seesCopies, 1)) {
        double di = asNum(idx);
        u32 ui = (u32)(int64_t)di;
        if (__builtin_expect((double)ui == di, 1)) {
          if (isTag(o, TAG_ARR)) {
            JSArray* a = asPtr<JSArray>(o);
            if (__builtin_expect(ui < a->len && ui < a->cap && !(a->flags & (ARR_SPARSE | ARR_BIG_SPARSE)), 1)) {
              if (a->flags & ARR_I32) {
                recElem(&eic, EK_ARR);
                eic.sawI32 = true;
                pop();
                top() = fromNum((double)reinterpret_cast<const int32_t*>(a->data)[ui]);
                break;
              }
              JSVal v = a->data[ui];
              if (__builtin_expect(v != JS_HOLE, 1)) {
                recElem(&eic, EK_ARR);
                recElemArrObj(&eic, a);
                if (v >= (JSVal)TAG_OBJ)
                  eic.sawNonNum = true;
                pop();
                top() = v;
                break;
              }
            }
          } else if (isTag(o, TAG_TYPED)) {
            JSTypedArray* t = asPtr<JSTypedArray>(o);
            if (__builtin_expect(!t->bufferObj && ui < t->len && t->kind <= TA_U32, 1)) {
              recElem(&eic, t->kind);
              u32 tk = t->kind;
              pop();
              top() = (tk == TA_U8 || tk == TA_U8C) ? fromNum((double)((uint8_t*)t->data)[ui])
                      : (tk == TA_I32)              ? fromNum((double)((int32_t*)t->data)[ui])
                      : (tk == TA_F64)              ? fromNum(((double*)t->data)[ui])
                      : (tk == TA_F32)              ? fromNum((double)((float*)t->data)[ui])
                                                    : fromNum((double)((uint32_t*)t->data)[ui]);
              break;
            }
          }
        }
      }
      if (isNullish(o))
        throwNullishElem(o, idx);
      JSVal r = getElem(o, idx, &eic);
      pop();
      top() = __builtin_expect(seesCopies, 0) ? hostView(r) : r;
      break;
    }
    case BcOp::SetElem: {
      JSVal v = peek(1), idx = peek(2), o = peek(3);
      setElem(o, idx, v, &proto->elemICs[in.imm], proto->isStrict);
      pop();
      pop();
      top() = v;
      break;
    }
    case BcOp::CallVal: {
      u32 n = in.aux;
      JSVal callee = peek(n + 1);
      checkCallee(callee, false, &proto->callICs[in.imm]);
      recCall(&proto->callICs[in.imm], callee);
      if (__builtin_expect(seesCopies, 0))
        peek(n + 1) = callee = hostCallee(callee);
      push(withArgs(n, 1, [&](JSVal* p) {
        const JSVal self = thisOfCall(callee, JS_UNDEF, proto->callScope);
        vmClearRegisters();  // the last values used here would stay saved on the stack for as long as the function runs
        return call(callee, self, p, n);
      }));
      break;
    }
    case BcOp::CallMethod: {
      u32 n = in.aux;
      JSVal tv = peek(n + 2), callee = peek(n + 1);
      checkCallee(callee, false, &proto->callICs[in.imm]);
      recCall(&proto->callICs[in.imm], callee);
      if (__builtin_expect(seesCopies, 0)) {
        if (const JSClosure* c = isTag(callee, TAG_FUNC) ? asPtr<JSClosure>(callee) : nullptr; c && (c->native == natFnCall || c->native == natFnApply))
          peek(n + 2) = tv = hostCallee(tv);
        peek(n + 1) = callee = hostCallee(callee);
      }
      if (n == 2 && proto->elideArgsLocal != UINT32_MAX && pc >= 2 &&
          code[pc - 2].op == BcOp::LoadLocal && code[pc - 2].imm == proto->elideArgsLocal) {
        JSVal thisArg = peek(2);
        vtop -= 4;
        push(js_call_apply_args(this, callee, tv, thisArg, cl, args, argc));
        break;
      }
      push(withArgs(n, 2, [&](JSVal* p) {
        const JSVal self = thisOfCall(callee, tv, proto->callScope);
        vmClearRegisters();
        return call(callee, self, p, n);
      }));
      break;
    }
    case BcOp::Construct: {
      u32 n = in.aux;
      JSVal ctor = peek(n + 1);
      checkCallee(ctor, true, &proto->callICs[in.imm]);
      recCall(&proto->callICs[in.imm], ctor);
      if (__builtin_expect(seesCopies, 0))
        peek(n + 1) = ctor = hostCallee(ctor);
      push(withArgs(n, 1, [&](JSVal* p) {
        vmClearRegisters();
        return construct(ctor, p, n);
      }));
      break;
    }
    case BcOp::ArrPush: {
      JSVal v = pop();
      top() = js_arr_push(this, top(), v);
      break;
    }
    case BcOp::Yield:
      if constexpr (IsGen) {
        JSVal yv = pop();
        gp->state = in.aux ? JSGenObj::GEN_SUSPENDED_START : JSGenObj::GEN_SUSPENDED_YIELD;
        if (genEf)
          errTop = genEf->prev;
        if (in.aux)
          return JS_UNDEF;
        if (gp->isAsyncGen) {
          return settleRequest(gp, yv, false);
        }
        return makeIterResult(yv, false);
      }
      break;
    case BcOp::Await:
      if constexpr (IsGen) {
        JSVal av = pop();
        if (isObjectLike(av))
          av = natPromiseResolve(this, fromPtr(TAG_FUNC, promiseCtor), &av, 1);  // its errors are those of this step
        gp->state = JSGenObj::GEN_SUSPENDED_YIELD;
        if (gp->isAsyncGen)
          gp->awaiting = true;
        if (genEf)
          errTop = genEf->prev;
        awaitInGen(genObj, av);
        return JS_UNDEF;
      }
      break;
    case BcOp::Ret: {
      JSVal rv = pop();
      if constexpr (IsGen) {
        gp->state = JSGenObj::GEN_COMPLETED;
        if (genEf)
          errTop = genEf->prev;
        if (gp->isAsyncGen) {
          return settleRequest(gp, rv, true);
        }
        if (gp->isAsync) {
          resolvePromise(gp->promiseObj, rv);
          return JS_UNDEF;
        }
        return makeIterResult(rv, true);
      } else {
        if (tryStack)
          while (!tryStack->empty()) {
            errTop = tryStack->back().ef.prev;
            tryStack->pop_back();
          }
        vtop = savedTop;
        return rv;
      }
    }
    default:
      execColdOp(IsGen, gp, locBase, cl, thisVal, args, argc, in);
      break;
    }
  }
  if constexpr (IsGen) {
    gp->state = JSGenObj::GEN_COMPLETED;
    if (genEf)
      errTop = genEf->prev;
    if (gp->isAsyncGen) {
      return settleRequest(gp, JS_UNDEF, true);
    }
    if (gp->isAsync) {
      resolvePromise(gp->promiseObj, JS_UNDEF);
      return JS_UNDEF;
    }
    return makeIterResult(JS_UNDEF, true);
  } else {
    if (tryStack)
      while (!tryStack->empty()) {
        errTop = tryStack->back().ef.prev;
        tryStack->pop_back();
      }
    vtop = savedTop;
    return JS_UNDEF;
  }
}

// The generator goes on with the result of a promise, for return(v) as its result
inline void JSRuntime::awaitInGen(JSObject* genObj, JSVal promise, bool ofReturn) {
  if (!isObjectLike(promise)) {  // as after a promise that has this value
    Microtask& mt = newJob(ofReturn ? JOB_AWAIT_RETURN : JOB_AWAIT, JS_UNDEF, promise);
    mt.state = JSPromise::P_FULFILLED;
    mt.child = genObj;
    return;
  }
  JSVal roots[2] = {fromPtr(TAG_OBJ, genObj), promise};
  GcFrame gf{gcTop, roots, 2};
  gcTop = &gf;
  addReaction(asPtr<JSObject>(promise), genObj, JS_UNDEF, JS_UNDEF, alsContext, ofReturn ? JOB_AWAIT_RETURN : JOB_AWAIT);
  gcTop = gf.prev;
}

// Whether the next step is one of compiled code, which is made after some steps
inline bool JSRuntime::canStepJit(const JSGenObj* gp) {
  JSProto* p = gp->cl->proto;
  if (!mayRunCompiled(p))
    return false;
  if (__builtin_expect(p->asyncQueued && jitCodeReady(), 0))
    installAsyncJit();
  if (!p->jitGen && !p->jitGenTried && !p->asyncQueued && jitEnabled && ++p->genSteps >= 32)
    jitCompileBatch(p, UINT32_MAX, false, 2, false, true);
  return p->jitGen && (gp->pc || !(p->hasRest || p->hasArguments || p->bindsAtCall));  // it has no arguments
}

inline void JSRuntime::stepAsync(JSObject* asyncObj, ResumeKind kind, JSVal arg) {
  stepGen(asyncObj, kind, arg);
}

inline void JSRuntime::pumpAsyncGen(JSObject* genObj) {
  auto* gp = asNative<JSGenObj, NK_GEN>(genObj);
  if (!gp || !gp->isAsyncGen)
    return;
  while (gp->rarely && !gp->rarely->reqQueue.empty() && !gp->awaiting && gp->state != JSGenObj::GEN_EXECUTING) {
    const auto req = gp->rarely->reqQueue.take();
    gp->promiseObj = req.promiseObj;
    wbObj(genObj);
    stepGen(genObj, req.kind, req.arg);
  }
}

// Finds the free names of a function body. `keep` asks for the tree: the compiler has to report an error in it
// before the script runs, or eval code needs all variables
struct LazyScan {
  using C = Compiler;
  static constexpr u32 kStrictOnly = 1u << 31;  // of lexFunc: a conflict in strict code only
  LazyNames& t;
  bool keep = false, strictKeep = false;
  bool strict = false, superOk = false;
  bool ownThis = false;  // `this` and new.target are not those of the code around
  std::vector<u32> freeIds;
  struct Undo {
    u32 id, lexFunc, lexScope;
  };
  std::vector<Undo> undo;
  u32 fnSerial = 0, scopeSerial = 0;
  struct Label {
    const std::string* name;
    bool loop;
  };
  struct Jumps {
    std::vector<Label> labels;
    u32 pending = 0;  // labels directly before the current statement
    u32 loops = 0, switches = 0;
  } jumps;
  std::vector<std::unordered_set<std::string_view>> priv;
  AstArena mem;

  explicit LazyScan(LazyNames& names) : t(names) {}

  struct Scope {
    LazyScan& s;
    size_t mark;
    u32 outer;
    explicit Scope(LazyScan& s_) : s(s_), mark(s_.undo.size()), outer(s_.scopeSerial) { s.scopeSerial = ++s.t.serial; }
    ~Scope() {
      for (; s.undo.size() > mark; s.undo.pop_back()) {
        const Undo& u = s.undo.back();
        s.t.declared[u.id]--;
        s.t.lexFunc[u.id] = u.lexFunc;
        s.t.lexScope[u.id] = u.lexScope;
      }
      s.scopeSerial = outer;
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
  };
  // State that does not reach into a function
  struct FuncState {
    LazyScan& s;
    u32 fnSerial;
    bool strict, superOk, ownThis;
    Jumps jumps;
    explicit FuncState(LazyScan& s_) : s(s_), fnSerial(s_.fnSerial), strict(s_.strict), superOk(s_.superOk), ownThis(s_.ownThis), jumps(std::move(s_.jumps)) {
      s.fnSerial = ++s.t.serial;
      s.jumps = {};
    }
    ~FuncState() {
      s.fnSerial = fnSerial;
      s.strict = strict;
      s.superOk = superOk;
      s.ownThis = ownThis;
      s.jumps = std::move(jumps);
    }
    FuncState(const FuncState&) = delete;
    FuncState& operator=(const FuncState&) = delete;
  };

  void strictError() { (strict ? keep : strictKeep) = true; }
  void bindName(const std::string& nm) {
    if (C::isStrictBadIdent(nm))
      strictError();
  }
  // Name or parameter of a function, which was read before its directive
  void ownName(const std::string& nm, bool directive) {
    bindName(nm);
    if (directive && (C::isStrictBadIdent(nm) || C::isStrictReserved(nm)))
      keep = true;
  }
  void use(u32 id, bool assigned) {
    if (t.declared[id])
      return;
    if (!t.freeUse[id])
      freeIds.push_back(id);
    t.freeUse[id] |= assigned ? 3 : 1;
  }
  void declare(u32 id) {
    undo.push_back({id, t.lexFunc[id], t.lexScope[id]});
    t.declared[id]++;
  }
  void declareLexical(const AstStr& nm) {
    if (nm.empty())
      return;
    bindName(nm);
    u32 id = t.id(nm);
    if (t.lexScope[id] == scopeSerial)
      keep = true;
    declare(id);
    t.lexFunc[id] = fnSerial;
    t.lexScope[id] = scopeSerial;
  }
  void varName(const AstStr& nm) {
    if (nm.empty())
      return;
    bindName(nm);
    u32 lf = t.lexFunc[t.id(nm)];
    if (lf == fnSerial)
      keep = true;
    else if (lf == (fnSerial | kStrictOnly))
      strictError();
  }
  void assignName(const AstStr& nm) {
    if (nm.empty())
      return;
    bindName(nm);
    use(t.id(nm), true);
  }
  void hoistVars(const Ast* body) {
    C::eachVarDecl(body, [&](const AstStr& v) { declare(t.id(v)); }, 0, true);
  }

  void pattern(const Ast* p, int decl);

  void func(const Ast* f, bool method);

  void block(const AstVec<Ast*>& list, const std::vector<u32>* noLexical = nullptr, bool top = false);

  void classBody(const Ast* c);

  void privateName(const std::string& nm) {
    for (const auto& names : priv)
      if (names.count(nm))
        return;
    keep = true;
  }

  void loopBody(const Ast* s) {
    for (size_t i = jumps.labels.size() - jumps.pending; i < jumps.labels.size(); i++)
      jumps.labels[i].loop = true;
    jumps.pending = 0;
    jumps.loops++;
    visit(s);
    jumps.loops--;
  }

  void visit(const Ast* n) {
    if (!n || keep)
      return;
    if (vmStackOverflow(vmCurrentStackPtr(), vmGetStackLimit()))
      keep = true;
    else
      node(n);
  }
  void node(const Ast* n);
  void loopNames(const Ast* d) {
    if (d->op == T_VAR)
      return;
    for (const auto& v : d->vars())
      if (v.pat)
        C::forEachPatName(v.pat, [&](const AstStr& nm) { declareLexical(nm); });
      else
        declareLexical(v.name);
  }
  // A single statement can be a function, too
  void subStmt(const Ast* s) {
    if (s && s->kind == AstKind::Func) {
      use(t.id(s->str), true);
      func(s, false);
    } else {
      visit(s);
    }
  }

  static const std::string kArguments, kThis, kNewTarget;
};
inline const std::string LazyScan::kArguments = "arguments", LazyScan::kThis = "<this>", LazyScan::kNewTarget = "<new.target>";

inline void Parser::numberFunctions(Ast* root) {
  NameUses& u = uses.emplace_back();
  Compiler::noteUses(root, u, 0, texts);
  u.finish();
  if (root->kind != AstKind::Func) {
    AstExtra& ex = extOf(root);
    ex.uses = &u;
    ex.fnFirst = 0;
    ex.fnLast = u.nfns;
  }
}
inline bool Parser::suspends(const Ast* n) { return Compiler::astHasOpKind(n, AstKind::Yield) || Compiler::astHasOpKind(n, AstKind::Await); }
inline bool Parser::bindsLet(const Ast* pat) {
  std::vector<std::string> names;
  Compiler::collectPatNames(pat, names);
  return std::find(names.begin(), names.end(), "let") != names.end();
}
inline bool Parser::scanLazyBody(const Ast* fn, LazyBody& b) {
  LazyScan s(*b.names);
  s.func(fn, false);
  b.strict = Compiler::hasUseStrictDirective(fn->a);
  b.strictKeep = s.strictKeep;
  b.isAsync = fn->isAsync;
  b.isGen = fn->isGen;
  b.freeNames.reserve(s.freeIds.size());
  for (u32 id : s.freeIds)
    b.freeNames.push_back({id, (std::exchange(b.names->freeUse[id], (u8)0) & 2u) ? 1u : 0u});
  return !s.keep;
}

inline void JSRuntime::checkEvalAllowed(std::string_view src) {
  if (!hostAllowsEval)
    return;
  JSVal sv = fromPtr(TAG_STR, newString(src));
  GcFrame gf{gcTop, &sv, 1};
  gcTop = &gf;
  bool ok = hostAllowsEval(this, sv);
  gcTop = gf.prev;
  if (!ok)
    throwVal(newErrorObj("EvalError", "Code generation from strings disallowed for this context"));
}
inline JSVal JSRuntime::evalSource(std::string_view src, bool returnLastExpr, std::string_view referrer, JSVal globalObject, JSVal thisValue) {
  return evalInScope(src, returnLastExpr, referrer.empty() ? ~0u : internProp(referrer), scriptScopeFor(globalObject, thisValue));
}
// Whether the program is only "(function ...)", from the first byte to the last
inline void needOneFunction(JSRuntime* rt, const Ast* prog, size_t size) {
  const Ast* st = prog->list.size() == 1 ? prog->list[0] : nullptr;
  const Ast* fn = st && st->kind == AstKind::ExprStmt ? st->a : nullptr;
  if (!fn || fn->kind != AstKind::Func || !fn->ext || fn->ext->srcOff != 1 || fn->ext->srcLen + 2 != size)
    rt->throwSyntaxError("Unexpected end of arg string");
}
inline void checkOneFunction(JSRuntime* rt, const std::string& src) {
  OnFrame<Parser> parser(rt, src, rt);
  parser.allowed = {false, false, false, false, true, true};
  parser.inEval = true;
  needOneFunction(rt, parser.parseProgram(), src.size());
}

inline JSVal natEvalVarGet(JSRuntime* rt, JSVal, const JSVal*, u32) { return rt->curNativeCl->upvals[0]->val; }
inline JSVal natEvalVarSet(JSRuntime* rt, JSVal, const JSVal* a, u32) {
  Upval* uv = rt->curNativeCl->upvals[0];
  uv->val = a[0];
  JSRuntime::wbUpvalVal(uv, a[0]);
  return JS_UNDEF;
}
JSVal js_direct_eval(JSRuntime* rt, JSClosure* cl, JSVal thisVal, JSVal* locals, uintptr_t siteIdx, JSVal* args2);

inline JSVal natDynImportFinish(JSRuntime* rt, JSVal, const JSVal*, u32) {
  JSVal modV = rt->curNativeCl->upvals[0]->val;
  return rt->getProp(modV, rt->internProp("exports"));
}

inline std::string JSRuntime::resolveModulePath(std::string_view reqPath, const std::string& fromDir) {
  return resolveModulePathTier1(reqPath, fromDir, false);
}

inline JSVal JSRuntime::loadModuleImpl(std::string_view reqPath, JSObject** outAsyncPromise) {
  return loadModuleTier1(reqPath, outAsyncPromise, false);
}

inline JSVal JSRuntime::requireModule(std::string_view reqPath) {
  return loadModuleImpl(reqPath, nullptr);
}

#include "examples/vm/js_modules.h"

inline JSVal natImportWith(JSRuntime* rt, JSVal, const JSVal* a, u32) {
  return rt->dynImport(a[0], (u32)asNum(a[2]), a[1]);
}

// The object of `realm` that is there what `v` is in the running one
inline JSVal JSRuntime::intrinsicOfRealm(JSVal v, u32 realm) const {
  if (realm == curRealm || !isTag(v, TAG_OBJ))
    return v;
  size_t at = 0, n = 0;
  const auto none = [](const auto&) {};
  each([&](JSObject* o) { if (++n; o == asPtr<JSObject>(v) && !at) at = n; }, none, none);
  n = 0;
  if (at)
    intrinsics(realm).each([&](JSObject* o) { if (++n == at) v = fromPtr(TAG_OBJ, o); }, none, none);
  return v;
}

// Whether f() ends without an exception; a function of its own, as setjmp() endangers the locals around it
template <typename F>
[[gnu::noinline, gnu::cold]] bool runCaught(JSRuntime& rt, const F& f) {
  ErrFrame ef;
  rt.pushErrFrame(ef);
  if (setjmp(ef.env) != 0) {
    rt.errTop = ef.prev;
    return false;
  }
  f();
  rt.errTop = ef.prev;
  return true;
}

#include "examples/vm/js_node_tier1.h"

bool hostHasOpenSSL();

// The units of a text that has none above U+00FF; false if it has
inline bool latin1Units(std::string_view s, size_t units, std::vector<uint8_t>& out) {
  if (std::any_of(s.begin(), s.end(), [](char c) { return (uint8_t)c > 0xc3; }))
    return false;
  out.resize(units);
  size_t n = 0;
  const bool ok = utf8::to_utf16(s.data(), s.size(), [&](uint32_t c) { out[n++] = (uint8_t)c; });
  if (!ok || n != units)
    out = {};
  return !out.empty();
}
inline const VmUtf16Index& JSRuntime::strU16Index(JSString* s) {
  StrUtf16Info& info = getStrUtf16Info(s, false);
  if (!info.index)
    info.index = std::make_unique<VmUtf16Index>(strView(s));
  return *info.index;
}

inline u32 JSRuntime::strU16Len(JSString* s) {
  if (s->flags & (STR_ASCII | STR_ROPE_ASCII))
    return s->len;
  if (s->len <= 64)
    return utf16LenOfUtf8(strView(s));
  return getStrUtf16Info(s, false).utf16Len;
}

inline VmUtf16Pos JSRuntime::strU16ToByte(JSString* s, size_t unit) {
  std::string_view sv = strView(s);
  if (s->flags & STR_ASCII)
    return {std::min(unit, sv.size()), false};
  return s->len <= 64 ? vmUtf16ToByte(sv, unit) : strU16Index(s).toByte(unit);
}

inline u32 JSRuntime::strByteToU16(JSString* s, VmUtf16Pos at) {
  std::string_view sv = strView(s);
  if (s->flags & STR_ASCII)
    return (u32)at.byte;
  return (u32)(s->len <= 64 ? vmByteToUtf16(sv, at.byte) : strU16Index(s).toUnit(at.byte)) + at.low;
}

inline std::string JSRuntime::strU16Slice(JSString* s, int64_t st, int64_t en) {
  if (en <= st)
    return "";
  std::string_view sv = strView(s);
  if (s->len <= 64)
    return utf16SliceStr(sv, st, en);
  const VmUtf16Index& ix = strU16Index(s);
  return vmUtf16Between(sv, ix.toByte((size_t)st), ix.toByte((size_t)en));
}

// --- High-Performance RIR SSA JIT Compiler (using librivr.a) ---

struct BatchEntry {
  JSProto* proto = nullptr;
  u32 fastIdx = 0;  // what calls of it call
  bool fixedArity = false;
  bool canAlloc = false;
  bool hasOsrParam = false;
  bool needsStackCheck = true;
};

// Which locals are read later, as one bit per local for each instruction
struct LocalLiveness {
  const u64* at(u32 pc) {
    if (pc >= pcToBb.size())
      return nullptr;
    u32 b = pcToBb[pc];
    if (b != cached)
      fill(b);
    return &rows[(size_t)(pc - bbStart[b]) * words];
  }
  // leader: the starts of basic blocks; always(l): local l is live everywhere
  template <class Leader, class Always>
  void analyze(const JSProto* jf, const Leader& leader, Always always) {
    const auto& code = jf->code;
    const u32 n = (u32)code.size(), nl = jf->nlocals;
    std::vector<u32> fixed;
    for (const BcInst& bi : code)
      switch (bi.op) {
      case BcOp::DirectEval:
      case BcOp::WithObj:
      case BcOp::WithHas:
      case BcOp::MakeArguments:
      case BcOp::PushTry:
      case BcOp::Await:
      case BcOp::Yield:
      case BcOp::CollectRest:
      case BcOp::SliceRest:
      case BcOp::ObjRest: return;
      case BcOp::Closure:
        for (const UpvalDesc& d : jf->subProtos[bi.imm]->upvalDescs)
          if (d.inLocal && d.idx < nl)
            fixed.push_back(d.idx);
        break;
      default: break;
      }
    fn = jf;
    words = (nl + 63) / 64;
    always_.assign(words, 0);
    for (u32 l : fixed)
      always_[l / 64] |= 1ULL << (l % 64);
    for (u32 l = 0; l < nl; l++)
      if (always(l))
        always_[l / 64] |= 1ULL << (l % 64);
    pcToBb.resize(n);
    for (u32 k = 0; k < n; k++) {
      if (k == 0 || leader[k])
        bbStart.push_back(k);
      pcToBb[k] = (u32)bbStart.size() - 1u;
    }
    const u32 nB = (u32)bbStart.size();
    bbStart.push_back(n);
    std::vector<u64> use((size_t)nB * words), def((size_t)nB * words), in((size_t)nB * words);
    out.assign((size_t)nB * words, 0);
    for (u32 b = 0; b < nB; b++)
      for (u32 k = bbStart[b]; k < bbStart[b + 1]; k++) {
        const u32 l = code[k].imm;
        const size_t w = (size_t)b * words + l / 64;
        if (reads(code[k]) && l < nl)
          use[w] |= (1ULL << (l % 64)) & ~def[w];
        else if (writes(code[k]) && l < nl)
          def[w] |= 1ULL << (l % 64);
      }
    for (bool chg = true; chg;) {
      chg = false;
      for (u32 b = nB; b-- > 0;) {
        u64* o = &out[(size_t)b * words];
        auto from = [&](u32 pc) {
          if (pc < n)
            for (u32 w = 0; w < words; w++)
              o[w] |= in[(size_t)pcToBb[pc] * words + w];
        };
        const u32 last = bbStart[b + 1] - 1;
        const BcInst& bi = code[last];
        if (bi.op == BcOp::Jmp || bi.op == BcOp::JmpFalse || bi.op == BcOp::JmpTrue || bi.op == BcOp::JmpNotNullish) {
          from(bi.imm);
        } else if (bi.op == BcOp::Switch) {
          from(jf->switches[bi.imm].defPc);
          for (u32 t : jf->switches[bi.imm].uniqueTargets)
            from(t);
        }
        if (bi.op != BcOp::Ret && bi.op != BcOp::Throw && bi.op != BcOp::Jmp && bi.op != BcOp::Switch)
          from(last + 1);
        for (u32 w = 0; w < words; w++) {
          const size_t q = (size_t)b * words + w;
          const u64 v = use[q] | (o[w] & ~def[q]);
          chg |= v != in[q];
          in[q] = v;
        }
      }
    }
  }

private:
  static bool reads(const BcInst& bi) { return bi.op == BcOp::LoadLocal || bi.op == BcOp::LoadCell || bi.op == BcOp::StoreCell; }
  static bool writes(const BcInst& bi) { return bi.op == BcOp::StoreLocal || bi.op == BcOp::AllocUpval; }
  void fill(u32 b);
  const JSProto* fn = nullptr;
  u32 words = 0, cached = ~0u;
  std::vector<u32> bbStart, pcToBb;
  std::vector<u64> out, always_, rows;
};

struct JitLower {
  template <class K, class V>
  using FlatMap = VmFlatMap<K, V>;
  JSRuntime& rt;
  IRModule& M;
  const Target& T;
  Vec<JitSym>& syms;
  const std::unordered_map<JSProto*, BatchEntry>& batchMap;
  const std::unordered_map<JSProto*, u32>& numFuncs;
  const std::unordered_map<JSProto*, u32>& extJitSyms;
  const std::unordered_map<JSProto*, bool>& noShapeMut;
  u64 irDone = 0;  // instructions of the functions that are complete
  bool tooLarge = false;
  bool isTooLarge(const IRFunc* f) { return tooLarge |= irDone + f->nextId > rt.jitIrLimit; }
  static constexpr u64 HOME_LOCALS_MIN = 1u << 17;  // byte code times locals
  std::vector<u64> rootSeen;                        // by id of the value: the last call of fillRoots() that stored it
  u64 rootStamp = 0;
  bool batchAllNoProtoMut = false;
  const std::unordered_map<JSProto*, bool>* canElideProtoMap = nullptr;
  const std::unordered_map<JSProto*, bool>* entryProtoGuardMap = nullptr;
  u64 batchSpecShapeGuardSnap = 0;
  bool usedUnboxedLoop = false, usedFloatUnboxedLoop = false, usedObjArrayLoop = false, usedVec2ObjLoop = false, usedSpmdLoop = false, usedTypedArrayLoop = false;
  bool emitDeadline = false;
  u8 emitTierCounter = 0;

  struct SpecCbCtx {
    u32 cbParam = UINT32_MAX;
    JSProto* cbProto = nullptr;
  };
  struct PendingHoSpec {
    JSProto* method = nullptr;
    IRFunc* irFunc = nullptr;
    u32 cbParam = 0;
    JSProto* cbProto = nullptr;
    bool canAlloc = true;
  };
  struct IntArrFastInfo {
    u32 ufIdx = UINT32_MAX;
    u32 intParamMask = 0;
    u8 retBits = 32;
  };
  std::unordered_map<JSProto*, IntArrFastInfo> intArrFast;
  std::unordered_map<u64, std::pair<u32, bool>> specHoFuncs;
  std::vector<PendingHoSpec> pendingHoSpecs;
  u32 jitEntryCallSig = UINT32_MAX;
  u32 jitFastCallSig[7] = {UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};
  u32 wasmCallSig[4] = {UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};

  u32 getWasmCallSig(u8 fastKind);

  static constexpr IType kValTy = kVmValTy;
  static constexpr u8 kPtrSz = kVmPtrSz;
  static constexpr u32 kPtrSh = kVmPtrShift;

  u32 getJitEntryCallSig();

  u32 getJitFastCallSig(u32 argc);

  static bool isSpecializableHoMethod(const JSProto* M, u32 cbParam, int depth = 0, bool allowDeleg = true);

  u32 requestHoSpec(JSProto* method, u32 cbParam, JSProto* cbProto, bool& outCanAlloc);

  // Disjoint TBAA classes for JS VM heap/runtime structures (safe under strictAlias=1)
  enum JsTbaa : u8 {
    TC_LOCAL_W = 40,
    TC_LOCAL_F = 41,
    TC_OBJ_SHAPE = 42,
    TC_OBJ_FLAGS = 43,
    TC_OBJ_PROTO = 44,
    TC_OBJ_SLOTS_PTR = 45,
    TC_OBJ_SLOT = 46,
    TC_ARR_HDR = 47,
    TC_ARR_DATA = 48,
    TC_EPOCH = 49,
    TC_GLOBAL = 50,
    TC_UPVAL_PTR = 51,
    TC_UPVAL_VAL = 52,
    TC_GC_STATE = 53,
    TC_BUMP = 54,
    TC_TA_DATA = 55,
    TC_DICT_META = 56,
    TC_DICT_ENT = 57,
    TC_HASH_META = 58,
    TC_HASH_DATA = 59,
    TC_GC_CARD = 60,
    TC_OBJ_SLOT_BASE = 64,
  };
  template <class Pool>
  static inline void emitSlabWriteBarrier(IRFunc* f, Block* b, Inst* ptr) {
    VmIRBuilder{f}.emitSlabWriteBarrier<Pool>(b, ptr, TC_GC_CARD);
  }
  u8 shapeSlotTbaa(u32 sid, u32 slot) const;
  u8 shapesSlotTbaa(const std::vector<u32>& sids, u32 slot) const;

  enum HostId : u32 {
    H_GETP,
    H_SETP,
    H_SETP_STRICT,
    H_DELP,
    H_GETE,
    H_SETE,
    H_SETE_STRICT,
    H_DELE,
    H_BIN,
    H_CONCAT3,
    H_UNOP,
    H_FMOD,
    H_POW,
    H_SIN,
    H_COS,
    H_SINCOS,
    H_TAN,
    H_EXP,
    H_LOG,
    H_GENNEXT,
    H_MAKEITER,
    H_CALLINTERP,
    H_BAILOUT,
    H_MAPSET,
    H_TONUM,
    H_TYPEOF,
    H_TRUTHY,
    H_NEWINST,
    H_NEWO,
    H_NEWA,
    H_NEWT,
    H_ALLOCUV,
    H_CLOSURE,
    H_MAT_CL,
    H_SETCLS,
    H_SETHOME,
    H_GETSUP,
    H_GETSUPE,
    H_MAKEARGS,
    H_ARGSELEM_SLOW,
    H_GETNT,
    H_CALLV,
    H_CALLV_SCOPE,
    H_CONSTRUCT,
    H_CALLSUP,
    H_CALLSUPSPR,
    H_SPREAD,
    H_CALLSPR,
    H_CALLSPR_SCOPE,
    H_REST,
    H_PUSH,
    H_PACK_I32_ARR,
    H_STAMP_ARR_OBJ_MONO,
    H_STRSLICE,
    H_STRSLICE_ASCII,
    H_STR_APPEND_OWNED,
    H_STR_CHARCODEAT,
    H_STR_CHARAT,
    H_STR_INDEXOF,
    H_RE_EXEC,
    H_RE_TEST,
    H_STR_REPLACE,
    H_STRLE32,
    H_U8LE32,
    H_KEYS,
    H_ITERSTART,
    H_ITERLEN,
    H_GETITER,
    H_DIRECTEVAL,
    H_ITERTRACK,
    H_WITHOBJ,
    H_WITHHAS,
    H_SLICEREST,
    H_OBJREST,
    H_COPYPROPS,
    H_DEFACC,
    H_DEFACCDYN,
    H_DYNIMP,
    H_HASPRIV,
    H_NEWREGEX,
    H_TOSTR,
    H_TOKEY,
    H_CONCAT,
    H_THROW,
    H_THROW_TDZ,
    H_THROW_CONST,
    H_STORE_GLOBAL_TDZ,
    H_COERCE_THIS,
    H_DELGLOBAL,
    H_CALL_APPLY_ARGS,
    H_CHECK_DEADLINE,
    H_PROMOTE_TIER2,
    H_PROMOTE_TIER3,
    H_ARR_FILL_I32,
    H_ARR_COPY_I32,
    H_TA_COPY_FWD,
    H_ARR_FOREACH_GET,
    H_ARR_CB_OUT,
    H_ARR_MAP_HOLE,
    H_MARK_OBJ_POLY,
    H_MARK_NON_NUM,
    H_TRY_ENTER,
    H_TRY_SETJMP,
    H_TRY_CAUGHT,
    H_COUNT
  };
  u32 h[H_COUNT];

  // Gives the calls that lowerFunc() makes their place, by the numbers of the instructions
  std::vector<CodePlace> places;
  std::vector<std::pair<u32, u32>> pmOffs;
  std::vector<std::pair<u32, u32>> pmMarks;
  decltype(JitCode::marks) marksOf;
  struct PlaceMarks {
    JitLower& jl;
    IRFunc* f;
    const JSProto* proto;
    const bool inlined;
    PlaceMarks* const outer;
    const u32 parent;       // place + 1
    const size_t offsBase;  // slice start in jl.pmOffs
    size_t offCur;          // sequential cursor into jl.pmOffs[offsBase..]
    u32 lastOff = ~0u;
    u32 noneId = 0;     // place + 1 for off == ~0u
    SmallU32Map known;  // offset: place + 1 (inline up to 8 entries, zero heap allocs)
    std::vector<std::pair<u32, u32>> around;  // those of the function that is lowered meanwhile
    PlaceMarks(JitLower& jl, IRFunc* f, const JSProto* proto, bool inlined)
        : jl(jl), f(f), proto(proto), inlined(inlined), outer(jl.placeMarks),
          parent(inlined && !jl.pmMarks.empty() ? jl.pmMarks.back().second : 0),
          offsBase(jl.pmOffs.size()), offCur(offsBase) {
      jl.placeMarks = this;
      if (!inlined)
        around.swap(jl.pmMarks);
      u32 pc = 0, off = 0;
      for (size_t i = 0; i < proto->places.size();) {
        pc += getVarint(proto->places, i);
        off += (u32)unzigzag(getVarint(proto->places, i));
        jl.pmOffs.push_back({pc, off});
      }
      mark(~0u);
    }
    void mark(u32 off);
    void at(u32 pc);
    ~PlaceMarks() {
      jl.pmOffs.resize(offsBase);
      jl.placeMarks = outer;
      if (inlined) {
        jl.pmMarks.push_back({f->nextId, parent});
        return;
      }
      jl.marksOf.emplace_back(f, std::move(jl.pmMarks));
      jl.pmMarks = std::move(around);
    }
  };
  PlaceMarks* placeMarks = nullptr;

  JitLower(JSRuntime& r, IRModule& m, const Target& t, Vec<JitSym>& s,
           const std::unordered_map<JSProto*, BatchEntry>& bm, const std::unordered_map<JSProto*, u32>& nf,
           const std::unordered_map<JSProto*, u32>& es, const std::unordered_map<JSProto*, bool>& nsm,
           bool allNoProtoMut = false, const std::unordered_map<JSProto*, bool>* elideMap = nullptr,
           const std::unordered_map<JSProto*, bool>* entryGuardMap = nullptr)
      : rt(r), M(m), T(t), syms(s), batchMap(bm), numFuncs(nf), extJitSyms(es), noShapeMut(nsm),
        batchAllNoProtoMut(allNoProtoMut), canElideProtoMap(elideMap), entryProtoGuardMap(entryGuardMap) {
    std::fill(h, h + H_COUNT, UINT32_MAX);
  }

  const BatchEntry* findCallableBatch(const JSProto* tp) const {
    if (!tp)
      return nullptr;
    auto it = batchMap.find(const_cast<JSProto*>(tp));
    return (it != batchMap.end() && it->second.fastIdx != UINT32_MAX) ? &it->second : nullptr;
  }

  static bool isConstRetMethod(const JSProto* p, JSVal* outVal = nullptr);

  // Built-in functions that run no code of the script with such a `this` and such arguments: compiled code calls them itself
  struct DirectNat {
    enum : u8 { ANY = 0, STR = 255 };  // what `this` is, or a NativeKind
    enum : u8 { NUMS = 1, PRIMS = 2, MAY_ALLOC = 4 };
    const char* name;
    JSNativeFn fn;
    u8 self, flags;
  };
  static const DirectNat* directNat(const JSRuntime& rt, JSVal callee);
  std::unordered_map<const DirectNat*, u32> directIdx;
  u32 directNatIdx(const DirectNat& d) {
    const auto [it, isNew] = directIdx.try_emplace(&d, 0);
    if (isNew)
      it->second = vmRegHost(M, syms, d.name, (void*)d.fn, kValTy, {IT_W, kValTy, IT_W, IT_W}, true);
    return it->second;
  }

  u32 megaStubId[4] = {UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};
  u32 getMegaStub(u32 kind) {
    if (megaStubId[kind] != UINT32_MAX)
      return megaStubId[kind];
    if (!rt.megaGetObjStub)
      rt.ensureMegaStubs();
    static const char* const kNames[4] = {"js_mega_get_obj", "js_mega_get_any", "js_mega_set_num", "js_mega_set_any"};
    void* fns[4] = {rt.megaGetObjStub, rt.megaGetAnyStub, rt.megaSetNumStub, rt.megaSetAnyStub};
    if (!fns[kind])
      return UINT32_MAX;
    if (kind < 2u)
      return megaStubId[kind] = vmRegHost(M, syms, kNames[kind], fns[kind], kValTy, {kValTy, IT_W}, true);
    return megaStubId[kind] = vmRegHost(M, syms, kNames[kind], fns[kind], IT_W, {kValTy, IT_W, kValTy}, true);
  }

  static bool runsNoCode(u32 id);
  bool ranCode = false;           // the code made so far can have run other code of the script
  JSProto* lostShapes = nullptr;  // this function has to do without shapes and arrays of integers known at its entry

  // A helper that allocates: if a collection is due, it comes before
  template <auto Fn, typename... A>
  [[gnu::noinline]] static JSVal callBody(JSRuntime* rt, A... a) { return Fn(rt, a...); }
  template <auto Fn, typename... A>
  static JSVal clean(JSRuntime* rt, A... a) {
    if (__builtin_expect(rt->isGcDue(), 0))
      rt->collectDue();
    return callBody<Fn, A...>(rt, a...);
  }
  template <auto Fn, typename... A>
  static void* cleanOf(JSVal (*)(JSRuntime*, A...)) { return (void*)&clean<Fn, A...>; }
  template <auto Fn>
  static void* fromClean() { return cleanOf<Fn>(Fn); }

  u32 getH(u32 id);

  [[gnu::noinline]] static Inst* kW(IRFunc* f, Block* b, i64 v);
  [[gnu::noinline]] static Inst* kVal(IRFunc* f, Block* b, i64 v);
  [[gnu::noinline]] static Inst* kF(IRFunc* f, Block* b, double d);
  [[gnu::noinline]] static Inst* argW(IRFunc* f, Block* b, u32 i);
  [[gnu::noinline]] static Inst* argVal(IRFunc* f, Block* b, u32 i);
  static inline Inst* truncW(IRFunc* f, Block* b, Inst* x) { return VmIRBuilder{f}.truncW(b, x); }
  static inline Inst* zext64(IRFunc* f, Block* b, Inst* x) { return VmIRBuilder{f}.zext64(b, x); }
  static inline Inst* sext64(IRFunc* f, Block* b, Inst* x) { return VmIRBuilder{f}.sext64(b, x); }
  [[gnu::noinline]] static Inst* unPacked(IRFunc* f, Block* b, Inst* a, u32 opTy);
  static inline Inst* un(IRFunc* f, Block* b, Op op, u8 ty, Inst* a) {
    return unPacked(f, b, a, (u32)op | ((u32)ty << 8));
  }
  [[gnu::noinline]] static Inst* binPacked(IRFunc* f, Block* b, Inst* a, Inst* y, u32 opTy);
  static inline Inst* bin(IRFunc* f, Block* b, Op op, u8 ty, Inst* a, Inst* y) {
    return binPacked(f, b, a, y, (u32)op | ((u32)ty << 8));
  }
  static inline Inst* bitcastW(IRFunc* f, Block* b, Inst* v) { return un(f, b, Op::Bitcast, kValTy, v); }
  static inline Inst* bitcastF(IRFunc* f, Block* b, Inst* v) { return un(f, b, Op::Bitcast, IT_F64, v); }
  [[gnu::noinline]] static Inst* elemPtr(IRFunc* f, Block* b, Inst* base, Inst* idx, u32 sh = 3);
  [[gnu::noinline]] static Inst* ldPacked(IRFunc* f, Block* b, Inst* p, u32 meta);
  static inline Inst* ld(IRFunc* f, Block* b, Inst* p, u8 ty = kValTy, u8 sz = 8, bool sgn = false, u8 tc = TC_ANY) {
    return ldPacked(f, b, p, (u32)ty | ((u32)sz << 8) | ((u32)sgn << 16) | ((u32)tc << 24));
  }
  static inline Inst* ldPtr(IRFunc* f, Block* b, Inst* p, u8 tc = TC_ANY) {
    return ld(f, b, p, IT_W, kPtrSz, false, tc);
  }
  static inline Inst* ldVal(IRFunc* f, Block* b, Inst* p, u8 tc = TC_ANY) {
    return ld(f, b, p, kValTy, 8, false, tc);
  }
  [[gnu::noinline]] static void stPacked(IRFunc* f, Block* b, Inst* p, Inst* v, u32 meta);
  static inline void st(IRFunc* f, Block* b, Inst* p, Inst* v, u8 sz = 8, u8 tc = TC_ANY) {
    stPacked(f, b, p, v, (u32)sz | ((u32)tc << 8));
  }
  static inline void stPtr(IRFunc* f, Block* b, Inst* p, Inst* v, u8 tc = TC_ANY) {
    st(f, b, p, v, kPtrSz, tc);
  }
  static inline void stVal(IRFunc* f, Block* b, Inst* p, Inst* v, u8 tc = TC_ANY) {
    st(f, b, p, v, 8, tc);
  }
  [[gnu::noinline]] static Inst* ldOffPacked(IRFunc* f, Block* b, Inst* p, i64 off, u32 meta);
  static inline Inst* ldOff(IRFunc* f, Block* b, Inst* p, i64 off, u8 ty = kValTy, u8 sz = 8, bool sgn = false, u8 tc = TC_ANY) {
    return ldOffPacked(f, b, p, off, (u32)ty | ((u32)sz << 8) | ((u32)sgn << 16) | ((u32)tc << 24));
  }
  static inline Inst* ldOffPtr(IRFunc* f, Block* b, Inst* p, i64 off, u8 tc = TC_ANY) {
    return ldOff(f, b, p, off, IT_W, kPtrSz, false, tc);
  }
  static inline Inst* ldOffVal(IRFunc* f, Block* b, Inst* p, i64 off, u8 tc = TC_ANY) {
    return ldOff(f, b, p, off, kValTy, 8, false, tc);
  }
  [[gnu::noinline]] static void stOffPacked(IRFunc* f, Block* b, Inst* p, i64 off, Inst* v, u32 meta);
  static inline void stOff(IRFunc* f, Block* b, Inst* p, i64 off, Inst* v, u8 sz = 8, u8 tc = TC_ANY) {
    stOffPacked(f, b, p, off, v, (u32)sz | ((u32)tc << 8));
  }
  static inline void stOffPtr(IRFunc* f, Block* b, Inst* p, i64 off, Inst* v, u8 tc = TC_ANY) {
    stOff(f, b, p, off, v, kPtrSz, tc);
  }
  static inline void stOffVal(IRFunc* f, Block* b, Inst* p, i64 off, Inst* v, u8 tc = TC_ANY) {
    stOff(f, b, p, off, v, 8, tc);
  }
  static inline Inst* binW(IRFunc* f, Block* b, Op op, Inst* a, Inst* y) { return bin(f, b, op, IT_W, a, y); }
  static inline Inst* binVal(IRFunc* f, Block* b, Op op, Inst* a, Inst* y) { return bin(f, b, op, kValTy, a, y); }
  static inline Inst* ldOffW(IRFunc* f, Block* b, Inst* p, i64 off, u8 tc = TC_ANY) {
    return ldOff(f, b, p, off, kValTy, 8, false, tc);
  }
  [[gnu::noinline]] static Inst* binC(IRFunc* f, Block* b, Op op, Inst* a, i64 imm);
  // Whether the array has none of `mask` and the prototype that arrays have in the realm of this code
  Inst* ownArrFlags(IRFunc* f, Block* b, Inst* fl, u32 mask) { return binC(f, b, Op::Eq, binC(f, b, Op::And, fl, (i64)(mask | ARR_CUSTOM_PROTO | ARR_REALM_MASK)), (i64)rt.realmBits()); }
  static Inst* dictEntry(IRFunc* f, Block*& b, Inst* obj, const PropIC* ic, u32 pid, Block* bMiss);
  static inline Inst* flagMaskZero(IRFunc* f, Block* b, Inst* fl, i64 mask) { return binC(f, b, Op::Eq, binC(f, b, Op::And, fl, mask), 0); }
  // JSRuntime::isSlowWrite() of an object with these flags is false for all of the names
  Inst* areFreeWrites(IRFunc* f, Block* b, Inst* fl, const std::vector<u32>& pids) {
    Inst* mask = nullptr;
    for (size_t i = 0; i < pids.size(); i++) {
      if (std::find(pids.begin(), pids.begin() + (ptrdiff_t)i, pids[i]) != pids.begin() + (ptrdiff_t)i)
        continue;
      Inst* m = ld(f, b, kW(f, b, (i64)(uintptr_t)rt.propFoldedAddr(pids[i])), IT_W, 4, false, TC_EPOCH);
      mask = mask ? binW(f, b, Op::Or, mask, m) : m;
    }
    if (!mask)
      return flagMaskZero(f, b, fl, OBJ_SLOW_SET);
    return binC(f, b, Op::Eq, binW(f, b, Op::And, fl, binC(f, b, Op::Or, mask, OBJ_SLOW_SET & ~OBJ_CONST_FOLDED)), 0);
  }
  [[gnu::noinline]] static Inst* emitTaAddr(IRFunc* f, Block* b, Inst* dp, Inst* idx, u32 k);
  [[gnu::noinline]] static Inst* emitTaLoad(IRFunc* f, Block* b, u32 k, Inst* addr, bool rawInt);
  [[gnu::noinline]] static void emitTaStore(IRFunc* f, Block* b, u32 k, Inst* addr, Inst* val);
  [[gnu::noinline, gnu::cold]] static Inst* emitWord32Op(IRFunc* f, Block* b, Inst* addr, bool isSet, bool isSigned,
                                                         bool constLeKnown, bool constLe, Inst* leArg, Inst* valI);
  [[gnu::noinline]] static Inst* emitIntCmp(IRFunc* f, Block* b, u32 sub, Inst* a, Inst* y);
  [[gnu::noinline]] static Inst* emitFpCmp(IRFunc* f, Block* b, u32 sub, Inst* af, Inst* bf);
  struct IvExpr {
    bool valid = false;
    i32 scale = 1;
    int invLoc = -1;
    i32 off = 0;
    u8 rshift = 0;
    bool isUnitPlain() const { return valid && scale == 1 && invLoc < 0 && rshift == 0; }
    bool operator==(const IvExpr& o) const {
      return valid == o.valid && scale == o.scale && invLoc == o.invLoc && off == o.off && rshift == o.rshift;
    }
  };
  [[gnu::noinline, gnu::cold]] static IvExpr foldIvBinOp(u32 sub, const IvExpr& aIv, bool aIsConst, double aVal, int aLoc, bool aCanInv,
                                                         const IvExpr& bIv, bool bIsConst, double bVal, int bLoc, bool bCanInv);

  [[gnu::noinline]] static Inst* br(IRFunc* f, Block* from, Block* to);
  [[gnu::noinline]] static Inst* condBr(IRFunc* f, Block* from, Inst* c, Block* t, Block* e, u32 prob = 0);
  [[gnu::noinline]] static Inst* sel(IRFunc* f, Block* b, Inst* c, Inst* t, Inst* e, u8 ty = 0xff);
  [[gnu::noinline]] static Inst* boxBool(IRFunc* f, Block* b, Inst* c);
  [[gnu::noinline]] static Inst* phi2(IRFunc* f, Block* b, u8 ty, Inst* a, Inst* y);
  static inline Inst* phiN(IRFunc* f, Block* b, const std::vector<Inst*>& vals, u8 ty = 0xff) {
    return VmIRBuilder{f}.phiN(b, vals, ty == 0xff ? vals[0]->ty : ty);
  }
  static inline Inst* phi3(IRFunc* f, Block* b, Inst* a, Inst* y, Inst* z) { return VmIRBuilder{f}.phi3(b, a->ty, a, y, z); }
  [[gnu::noinline]] static Inst* callV(IRFunc* f, Block* b, u32 idx, const std::vector<Inst*>& args, u8 retTy = kValTy, u32 aux = 0);
  [[gnu::noinline]] static Inst* callH(IRFunc* f, Block* b, u32 idx, std::initializer_list<Inst*> args, u8 retTy = kValTy);
  [[gnu::noinline]] static void splitFastSlow(IRFunc* f, Block* cur, Inst* cond, u32 prob, Block*& bF, Block*& bS, Block*& bM);
  [[gnu::noinline]] static Inst* joinFastSlow(IRFunc* f, Block*& cur, Block* eF, Inst* rF, Block* eS, Inst* rS, Block* bM, u8 resTy);
  enum MathNat : u8 { MN_NONE = 0,
                      MN_SQRT,
                      MN_ABS,
                      MN_FLOOR,
                      MN_CEIL,
                      MN_SIN,
                      MN_COS,
                      MN_TAN,
                      MN_EXP,
                      MN_LOG,
                      MN_POW };
  static u8 classifyMathNat(JSNativeFn fn, u32 ac);
  Inst* emitFastPowF64(IRFunc* f, Block*& b, Inst* a0, Inst* a1);
  Inst* emitMathNatCall(IRFunc* f, Block*& b, u8 mn, Inst* a0, Inst* a1 = nullptr);
  // Shared inline probe-0 hash lookup for Map.get / Map.has / Map.set / Set.has.
  struct HashProbeRes {
    Inst* ep = nullptr;
    Inst* bVal = nullptr;
    Inst* bktSlotAddr = nullptr;
    Inst* kPhi = nullptr;
    Block* bHit = nullptr;
    Block* bStrOk = nullptr;
    Block* bEmpty = nullptr;
  };
  [[gnu::noinline, gnu::cold]] HashProbeRes emitHashProbe0(IRFunc* f, Block* bHash, Inst* mp, Inst* key, bool isSet, bool sepStrOk,
                                                           Block* bFallback, u32 nonEmpProb);
  [[gnu::noinline]] static Inst* isNumIR(IRFunc* f, Block* b, Inst* v);
  [[gnu::noinline]] static Inst* isBoolIR(IRFunc* f, Block* b, Inst* v);
  [[gnu::noinline]] static Inst* tagEq(IRFunc* f, Block* b, Inst* v, JSVal t);
  [[gnu::noinline]] static Inst* isObjectLikeIR(IRFunc* f, Block* b, Inst* v);
  [[gnu::noinline]] static Inst* isBigIntPtrIR(IRFunc* f, Block* b, Inst* v);
  [[gnu::noinline]] static Inst* ptrOf(IRFunc* f, Block* b, Inst* v);
  [[gnu::noinline]] static Inst* boxPtr(IRFunc* f, Block* b, Inst* p, JSVal tag);
  [[gnu::noinline]] static Inst* fToI(IRFunc* f, Block* b, Inst* x);
  [[gnu::noinline]] static Inst* fToW(IRFunc* f, Block* b, Inst* x);

  static u32 magBits(const Inst* x, u32 depth = 0);
  bool isWhole(const Inst* x, bool nanOk, u32 depth = 0);
  [[gnu::noinline]] static Inst* fToI32(IRFunc* f, Block* b, Inst* x);
  static void expandToInt32(IRFunc* f);
  [[gnu::noinline]] static Inst* iToF(IRFunc* f, Block* b, Inst* x);
  [[gnu::noinline]] static Inst* uToF(IRFunc* f, Block* b, Inst* x);
  [[gnu::noinline]] static Inst* ext32(IRFunc* f, Block* b, Op op, Inst* x);

  template <class F1, class F2>
  Inst* fastSlow(IRFunc* f, Block*& cur, Inst* cond, F1 fastFn, F2 slowFn, u32 prob = 999, u8 resTy = 0) {
    Block *bF, *bS, *bM;
    splitFastSlow(f, cur, cond, prob, bF, bS, bM);
    Block* eF = bF;
    Inst* rF = fastFn(eF);
    Block* eS = bS;
    Inst* rS = slowFn(eS);
    return joinFastSlow(f, cur, eF, rF, eS, rS, bM, resTy ? resTy : rF->ty);
  }

  [[gnu::noinline]] static Inst* emitFpBinOp(IRFunc* f, Block* b, u32 sub, u8 ty, Inst* a, Inst* y);

  [[gnu::noinline]] static Inst* emitBitwiseInt(IRFunc* f, Block* b, u32 sub, Inst* ai, Inst* bi);

  [[gnu::noinline]] static Inst* emitBinF64(IRFunc* f, Block* b, u32 sub, Inst* af, Inst* bf);

  Inst* emitFmodF64(IRFunc* f, Block*& cur, Inst* af, Inst* bf);

  static Inst* emitMathOp(IRFunc* f, Block* b, u32 sub, u8 ty, Inst* a, Inst* y = nullptr);

  // Shared helpers for counted loop emitters
  static Inst* mkEntrySlot(IRFunc* f, u32 bytes = 8, u32 align = 8) {
    Block* entry = f->blocks[0];
    u32 s = f->slots.n;
    f->slots.push(Slot{bytes, align});
    bool hasTerm = entry->insts.n > 0 && (entry->insts.back()->op == Op::Br || entry->insts.back()->op == Op::CondBr);
    Inst* sp = hasTerm ? f->emitAt(entry, entry->insts.n - 1, Op::Slot, IT_W) : f->emitEnd(entry, Op::Slot, IT_W);
    sp->imm = s;
    return sp;
  }
  static void emitGuard(IRFunc* f, Block*& cur, Block* failB, Inst* c) {
    Block* ok = f->newBlock(nullptr);
    condBr(f, cur, c, ok, failB, 999);
    cur = ok;
  }
  static Inst* loadLocalF64Guarded(IRFunc* f, Block*& cur, Block* failB, u32 loc,
                                   const std::vector<Inst*>& localPtrs, const std::vector<bool>& numLoc,
                                   const std::vector<u8>& intLoc);
  static bool guardCountedIvBound(IRFunc* f, Block*& cur, Block* failB, const ForLoopHint& lp,
                                  const std::vector<Inst*>& localPtrs, const std::vector<bool>& numLoc,
                                  const std::vector<u8>& intLoc, bool checkNonNegIv,
                                  Inst*& ivI, Inst*& bnI, Inst** outIvF = nullptr);
  static void storeBackLocalF64(IRFunc* f, Block* blk, u32 loc, Inst* fv,
                                const std::vector<Inst*>& localPtrs, const std::vector<bool>& numLoc,
                                const std::vector<u8>& intLoc) {
    if (intLoc[loc])
      stVal(f, blk, localPtrs[loc], fToI(f, blk, fv), TC_LOCAL_W);
    else if (numLoc[loc])
      st(f, blk, localPtrs[loc], fv, 8, TC_LOCAL_F);
    else
      stVal(f, blk, localPtrs[loc], bitcastW(f, blk, fv), TC_LOCAL_W);
  }
  static void storeBackLocalInt(IRFunc* f, Block* blk, u32 loc, Inst* iv,
                                const std::vector<Inst*>& localPtrs, const std::vector<bool>& numLoc,
                                const std::vector<u8>& intLoc) {
    if (intLoc[loc])
      stVal(f, blk, localPtrs[loc], sext64(f, blk, iv), TC_LOCAL_W);
    else
      storeBackLocalF64(f, blk, loc, iToF(f, blk, iv), localPtrs, numLoc, intLoc);
  }

  static bool isPureNumeric(const JSProto* p);

  static void emitPureNumeric(const JSProto* jf, IRFunc* f);

  Inst* emitTruthy(IRFunc* f, Block*& cur, Inst* v, bool isBool);

  void emitDeadlineTick(IRFunc* f, Block*& cur, i64 mask = 0xFFFF);

  [[gnu::cold]] bool tryEmitUnboxedLoop(const JSProto* jf, IRFunc* f, const ForLoopHint& lp, Block* pre, Block* genHdr, Block* endBlk,
                                        const std::vector<Inst*>& localPtrs, const std::vector<bool>& numLoc,
                                        const std::vector<u8>& intLoc, const std::vector<u8>& taLoc,
                                        const std::vector<Inst*>& taDataSlots, const std::vector<Inst*>& taLenSlots,
                                        bool& guessedKind);

  [[gnu::cold]] bool tryEmitForOfFastLoop(const JSProto* jf, IRFunc* f, const ForLoopHint& lp, Block* pre, Block* genHdr, Block* endBlk,
                                          const std::vector<Inst*>& localPtrs, const std::vector<bool>& numLoc,
                                          const std::vector<u8>& intLoc, const std::vector<u8>& taLoc,
                                          const std::vector<Inst*>& taDataSlots, const std::vector<Inst*>& taLenSlots,
                                          bool& guessedKind);

  [[gnu::cold]] bool tryEmitLockstepSpmdLoop(const JSProto* jf, IRFunc* f, const ForLoopHint& lp, Block* pre, Block* genHdr,
                                             Block* endBlk, const std::vector<Inst*>& localPtrs,
                                             const std::vector<bool>& numLoc, const std::vector<u8>& intLoc);

  struct ValidatedObjArr {
    u32 endPc = 0, arrLoc = UINT32_MAX, boundLocal = UINT32_MAX, elemShape = UINT32_MAX;
    i64 boundConst = 0;
    bool isLe = false, checkedWritable = false;
    Inst *validSlot = nullptr, *arrDataSlot = nullptr, *bnSlot = nullptr, *startIvSlot = nullptr;
    std::unordered_map<u32, Inst*> invNumSlots;
  };

  [[gnu::cold]] bool tryEmitObjArrayLoop(const JSProto* jf, IRFunc* f, const ForLoopHint& lp, Block* pre, Block* genHdr,
                                         Block* endBlk, const std::vector<Inst*>& localPtrs, const std::vector<bool>& numLoc,
                                         const std::vector<u8>& intLoc, const ValidatedObjArr* prior = nullptr);

  [[gnu::cold]] bool tryEmitNestedObjArrayLoop(const JSProto* jf, IRFunc* f, const ForLoopHint& lp, Block* pre, Block* genHdr,
                                               Block* endBlk, const std::vector<Inst*>& localPtrs, const std::vector<bool>& numLoc,
                                               const std::vector<u8>& intLoc, ValidatedObjArr* outVal = nullptr);

  static int stackDelta(const JSProto* jf, const BcInst& in);

  enum VKind : u8 { VK_ANY = 0,
                    VK_BOOL = 1,
                    VK_NUM = 2,
                    VK_INT = 3,
                    VK_INT_UNDEF = 4 };
  enum IntLocMode : u8 { IL_NONE = 0,
                         IL_EXACT = 1,
                         IL_TA_INT = 2 };

  [[gnu::cold]] static bool protoReturnsBool(const JSProto* p, const JSRuntime* rtPtr = nullptr,
                                             std::vector<std::pair<u32, u64>>* watchBools = nullptr);

  struct LocalTypes {
    std::vector<bool> numLoc;
    std::vector<u8> taLoc;
    std::vector<u8> intLoc;
    std::vector<bool> boolLoc;
    std::vector<u8> intBits;
    std::vector<u8> intNonNeg;
    u32 verifiedNumParams = 0;
    u32 verifiedI32Params = 0;
    u32 verifiedExactI32Params = 0;
  };

  bool arrProtoClean() const;

  static bool noHeapArrStore(const JSProto* p);

  static u32 findBlockConsumer(const JSProto* jf, const std::vector<bool>& leader, u32 prodPc);

  static std::vector<u32> findTryRegions(const JSProto* p, std::vector<JSProto::TryRegion>& regions);

  static u32 findSingleTry(const JSProto* p, const std::vector<JSProto::TryRegion>& regions);

  static std::vector<u64> localsOfHandlers(const JSProto* jf);

  [[gnu::cold]] static LocalTypes inferLocalTypes(const JSProto* jf, bool hasBigInt = false, u32 assumedNumParams = 0,
                                                  u32 entryNumArrMask = 0, u32 coercedI32Params = 0,
                                                  const std::unordered_map<u32, u8>* globalTaKinds = nullptr,
                                                  const std::unordered_map<u32, u8>* upvalTaKinds = nullptr,
                                                  u64 hoistedIntUvMask = 0, u32 assumedI32Params = 0,
                                                  u64 pureIntArrLocMask = 0, JSRuntime* rtPtr = nullptr,
                                                  bool allowWasmI32 = false, bool specTaInBounds = false,
                                                  const std::unordered_set<u32>* specI32Globals = nullptr,
                                                  const std::unordered_set<u32>* specNumGlobals = nullptr,
                                                  bool specWatchedNumProps = false);

  struct InlineSelfCtx {
    Block* entryB = nullptr;
    Block* slotB = nullptr;
    Inst* rtA = nullptr;
    Inst* clA = nullptr;
    Inst* thisA = nullptr;
    Inst* argBuf = nullptr;
    Inst* gcFrameSlot = nullptr;
    Inst* rootBufSlot = nullptr;
    Inst* clValRoot = nullptr;
    const std::vector<Inst*>* inArgs = nullptr;
    const std::vector<Inst*>* inNumArgs = nullptr;
    const std::vector<Inst*>* extraRootSlots = nullptr;
    Block* retMergeB = nullptr;
    Inst* retSlot = nullptr;
    u32 inNumMask = 0;
    bool deferGcFrame = false;
    u32 peelDepth = 0;
  };

  enum SimpleFieldKind : u8 {
    SF_CONST = 0,
    SF_PARAM = 1,
    SF_NEW_ARR = 2,
    SF_NEW_CTOR = 3,
  };
  struct SimpleCtorInfo;
  struct SimpleInitField {
    u32 propId = 0;
    u32 slot = 0;
    u8 kind = SF_CONST;
    int paramIdx = -1;  // >= 0: param index; -1: constVal
    JSVal constVal = JS_UNDEF;
    u8 defMode = 0;  // 0=none, 1=falsy(!p ? def : p), 2=undef(p===undef ? def : p)
    JSVal defVal = JS_UNDEF;
    u32 arrLen = 0;
    std::shared_ptr<SimpleCtorInfo> nestedCtor;
    std::vector<std::pair<int, JSVal>> nestedArgs;  // first >= 0: outer param idx; -1: const JSVal
  };
  struct SimpleCtorInfo {
    JSClosure* tgtCl = nullptr;
    JSObject* protoObj = nullptr;
    u32 finalSid = 0;
    bool isForwardCtor = false;
    bool guardInitNoProps = false;
    Upval* guardSelfUv = nullptr;
    JSVal expectedSelfFn = JS_UNDEF;
    bool hasNestedAlloc = false;
    std::vector<SimpleInitField> fields;
    std::vector<std::pair<u32, JSVal>> globalGuards;
    std::vector<JSObject*> protoMarkObjs;
    std::vector<std::pair<Upval*, JSVal>> extUvGuards;
    std::vector<JSClosure*> noPropsGuards;
    std::vector<std::pair<JSClosure*, JSVal>> superCtorGuards;
    bool needsFnProtoMark = false;
  };

  bool matchSimpleCtorBody(const JSProto* cp, u32 initSid, u32& finalSid, std::vector<SimpleInitField>& fields,
                           SimpleCtorInfo* meta = nullptr, u32 depth = 0,
                           const std::vector<JSVal>* knownArgs = nullptr, u32 knownMask = 0) const;

  bool isForwardCtorAllowed(JSClosure* ccl, JSObject* po, bool markConst, Upval** outSelfUv = nullptr,
                            bool* outStaticNonEmpty = nullptr) const;

  bool resolveSimpleCtorWithProto(JSClosure* ccl, JSObject* po, u32 initSid, SimpleCtorInfo& out, u32 depth = 0,
                                  const std::vector<JSVal>* knownArgs = nullptr, u32 knownMask = 0) const;

  bool resolveSimpleCtor(JSClosure* ccl, SimpleCtorInfo& out, u32 depth = 0,
                         const std::vector<JSVal>* knownArgs = nullptr, u32 knownMask = 0) const {
    if (!ccl || !ccl->props || !ccl->proto || ccl->proto->isLazy || rt.isOtherScope(ccl, callScope))
      return false;
    JSVal pv = rt.peekProp(ccl->props, rt.propPrototype);
    if (!isTag(pv, TAG_OBJ))
      return false;
    JSObject* po = asPtr<JSObject>(pv);
    return resolveSimpleCtorWithProto(ccl, po, rt.rootShapeForProto(po), out, depth, knownArgs, knownMask);
  }

  struct PureMethInfo {
    bool valid = false;
    bool returnsFresh = false;
    bool mutatesThis = false;
    bool mutatesAny = false;
    bool polyProp = false;
    bool usesArr = false;
    u32 mutThisSid = 0;
    std::vector<u32> mutThisPids;
    SimpleCtorInfo retCtor;
    bool thisEscapes = false;
    bool sloppyThis = false;       // reads this, and is no strict code
    bool sloppyThisValue = false;  // uses it as a value: right for an object only
    u32 paramEscMask = 0;
    u32 coldParamPropMask = 0;
    std::vector<std::pair<u32, u32>> coldParamProps;
    std::vector<std::pair<int, u32>> privReads;  // private names that `this` (-2) and parameters must have
    std::vector<u8> mustThrow;
    std::vector<std::pair<u32, JSVal>> globalGuards;
    std::vector<JSObject*> protoMarkObjs;
    std::vector<std::pair<Upval*, JSVal>> extUvGuards;
    std::vector<JSClosure*> noPropsGuards;
    std::vector<std::pair<JSClosure*, JSVal>> superCtorGuards;
    bool needsFnProtoMark = false;
  };

  // Whether objects of a shape have all private names that an inlined method reads of `this` (-2) or a parameter
  bool hasPrivReads(const PureMethInfo& pm, int tag, u32 sid) const {
    return std::all_of(pm.privReads.begin(), pm.privReads.end(), [&](const std::pair<int, u32>& r) {
      return r.first != tag || rt.shapes[sid].propSlot.find(r.second) != SmallU32Map::EMPTY;
    });
  }

  bool analyzePureMethod(const JSProto* mp, PureMethInfo& out, u32 depth = 0) const;

  struct SelfInnerCtx {
    u32 innerIdx = UINT32_MAX;
    u32 numMask = 0;
    u32 i32Mask = 0;
    std::vector<u32> objSid;
    bool sloppyThis = false;
  };

  // The bits of fromNum(): others would be the tag of an object, or a pointer that the script made
  static Inst* cleanNum(IRFunc* f, Block* b, u32& at, Inst* d) {
    Inst* isNumber = f->emitAt(b, at++, Op::FEq, IT_W, IRFunc::zeroLoc, d, d);
    Inst* bits = f->emitConstAt(b, at++, (i64)fromNum(std::numeric_limits<double>::quiet_NaN()), kValTy);
    Inst* nan = f->emitAt(b, at++, Op::Bitcast, IT_F64, IRFunc::zeroLoc, bits);
    return f->emitAt(b, at++, Op::Select, IT_F64, IRFunc::zeroLoc, isNumber, d, nan);
  }
  static void cleanNaNs(IRFunc* f);

  // Whether the code calls functions of the program without the runtime, which would look at the stack itself
  bool callsDirectly(const JSProto* jf) {
    for (const BcInst& bi : jf->code)
      if (bi.op == BcOp::CallVal || bi.op == BcOp::CallMethod || bi.op == BcOp::Construct || bi.op == BcOp::CallSuper)
        return true;
    for (const PropIC& ic : jitUse(jf)->propICs)
      for (u8 i = 0; i < ic.count; i++)
        if (ic.entries[i].kind == PK_GETTER || ic.entries[i].kind == PK_SETTER)
          return true;
    return false;
  }

  // Compiled code has the values of globals as constants. Such code is not entered again after a change, and code that runs looks for
  // one after each operation that can run other code and leaves for the interpreter. Where it cannot leave, FoldTrack finds
  // the instructions that would see an old value, and the function is compiled again with loads there
  bool foldAgain = false;
  u32 callScope = 0;  // of the functions of the batch; what it inlines has the same
  // Calls f() for each instruction that can follow `pc`, without those of exceptions
  template <typename F>
  static void eachNext(const JSProto* p, u32 pc, const F& f) {
    const BcInst& bi = p->code[pc];
    if (bi.op == BcOp::Jmp) {
      f(bi.imm);
    } else if (bi.op == BcOp::Switch) {
      for (const u32 t : p->switches[bi.imm].uniqueTargets)
        f(t);
    } else if (bi.op != BcOp::Ret && bi.op != BcOp::Throw) {
      if (bi.op == BcOp::JmpFalse || bi.op == BcOp::JmpTrue || bi.op == BcOp::JmpNotNullish)
        f(bi.imm);
      f(pc + 1);
    }
  }
  // Adds to `at` the instructions from which one of it can be reached
  static void reachBack(const JSProto* p, std::vector<u8>& at) {
    for (bool chg = true; chg;) {
      chg = false;
      for (u32 k = (u32)at.size(); k-- > 0;)
        if (!at[k]) {
          eachNext(p, k, [&](u32 t) { at[k] |= t < at.size() && at[t]; });
          chg |= at[k] != 0;
        }
    }
  }
  static bool mayUseGlobals(const JSProto* p) {
    return std::any_of(p->code.begin(), p->code.end(), [](const BcInst& bi) {
      return bi.op == BcOp::LoadGlobal || bi.op == BcOp::CallVal || bi.op == BcOp::CallMethod || bi.op == BcOp::Construct;
    });
  }
  struct FoldTrack {
    JitLower& jl;
    JSProto* const jf;
    std::vector<u8> lost;
    const std::vector<u8>* const outer;
    std::vector<u8> ran, looked, fold;  // by instruction: other code can have run, it is followed by a look at the epoch, it has a constant
    std::vector<std::pair<u32, JSProto*>> calls;  // that enter compiled code without a look at its epoch
    bool ranBefore = false;                       // in this operation, before what ends its block
    FoldTrack(JitLower& l, JSProto* p);
    FoldTrack(const FoldTrack&) = delete;
    FoldTrack& operator=(const FoldTrack&) = delete;
    std::vector<u8> reached() const;
    ~FoldTrack();
  };

  // What a JSArray has to be for its kept length to count: the flags of a mask, and the shape of its objects
  struct KeptArr {
    u32 mask, want, sid;
    bool plainProto;  // no elements in Array.prototype
  };
  struct Kept {
    Inst *ptr, *len, *data;
    bool global;  // of a global or captured variable: valid as long as taEpoch is that of the compilation
    bool isArr;
    KeptArr arr;
  };
  [[gnu::noinline, gnu::cold]] void reloadKept(IRFunc* f, Block* slotB, const std::vector<Kept>& kept, Inst* stale, const JSTypedArray* noTa, const JSArray* noArr, u64 epoch);

  struct BumpSite {
    Block *hdrB, *bumpB, *okB, *slowB;
    void* bumpP;
    size_t elemSz, totalSz;
    u32 hdrPrefixEnd;
    Inst *bumpAddr, *ptrVal, *nextInst, *endVal, *ptrStore, *resPhi;
  };
  struct UnswitchShape {
    u32 sid = 0;
    JSObject* proto = nullptr;
  };
  struct UnswitchLoop {
    u32 hdrPc = 0, endPc = 0;
    int recvLoc = -1;
    bool needsWrOk = false;
    Inst* recvPtr = nullptr;
    std::vector<UnswitchShape> shapes;
    std::vector<std::vector<Block*>> clones;
  };
  struct ActiveUnswitch {
    int recvLoc;
    u32 sid;
    Inst* ptr;
    JSObject* proto;
    bool wrOk;
  };
  [[gnu::noinline, gnu::cold]] static void runBumpCoalesce(IRFunc* f, Block* slotB, std::vector<BumpSite>& bumpSites);
  [[gnu::noinline, gnu::cold]] void planUnswitchLoops(
      JSProto* jf, IRFunc* f, const std::vector<u32>& pendingUnswitchLoops,
      const std::unordered_map<u32, Block*>& loopPre, const std::unordered_map<u32, const ForLoopHint*>& loopAt,
      const std::vector<Block*>& bbAt, const std::vector<bool>& leader, const std::vector<u8>& skipDeadLoopPc,
      const std::vector<std::pair<u32, u32>>& fastLoopRanges, const std::vector<int>& eaAtPc,
      const std::vector<int>& pcLoadLocalEa, const std::vector<Inst*>& localPtrs, Inst* thisA,
      const std::vector<bool>& numLoc, const std::vector<u8>& intLoc, const std::vector<bool>& boolLoc,
      const std::vector<u32>& hoistedObjSid, u32 thisObjIdx, u32 osrPc, bool isGen, bool inl,
      std::vector<u8>& bbInPoison, std::vector<u8>& bbTopBool,
      std::vector<UnswitchLoop>& unswitchLoops, std::vector<std::pair<size_t, size_t>>& unswitchJobs);

  [[gnu::cold]] void lowerFunc(JSProto* jf, IRFunc* f, bool fixedArity, bool needsFastGc, u32 osrPc = UINT32_MAX, bool unifiedOsr = false,
                               const InlineSelfCtx* inl = nullptr, bool isGen = false, bool needsStackCheck = true,
                               const SpecCbCtx* spec = nullptr, const SelfInnerCtx* selfIn = nullptr);

  [[gnu::noinline, gnu::cold]] static void emitFixedWrapper(IRFunc* f, JSProto* jf, u32 fastIdx, bool hasOsrParam = false);

  [[gnu::noinline, gnu::cold]] static void emitOsrWrapper(IRFunc* f, JSProto* jf, u32 fastIdx, bool fixedArity);

  static void verifyIrTypes(const IRModule& M);
};

inline bool JSRuntime::canJitTryProto(JSProto* p) {
  if (!p || !p->hasTry || p->isLazy || !p->evalSites.empty() || p->code.empty())
    return false;
  return !JitLower::findTryRegions(p, p->tryRegions).empty();
}

#ifdef RIVR_JS_WASM
void* jsCompileWasmPureHost(JSRuntime* rt, JSProto* p, uint8_t fastKind);

void wasmMakeCall(JSRuntime* rt, JSWasmFunc* wf);

void* jsGetWasmDirectThunk(JSRuntime* rt, uint8_t fastKind);
#endif
