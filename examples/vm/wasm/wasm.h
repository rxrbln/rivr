// rivr - WebAssembly 2.0/3.0 + SIMD + Threads + EH + Memory64 SSA JIT compiler & runtime
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include "codegen/jit.h"
#include "comp/ir.h"
#include "examples/vm/wasm/wasm_calls.h"
#include <atomic>
#include <cassert>
#include <csetjmp>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct VmAsyncJit;

namespace rivr_wasm {

enum class ValType : uint32_t {
  I32 = 0x7F,
  I64 = 0x7E,
  F32 = 0x7D,
  F64 = 0x7C,
  V128 = 0x7B,
  FuncRef = 0x70,
  ExternRef = 0x6F,
  ExnRef = 0x69,
  AnyRef = 0x6E,
  I8 = 0x78,  // these two in fields only
  I16 = 0x77,
};

// The four references above are the nullable ones at the top of their hierarchy, which the lowest 8 bits name. Of the
// others a bit says that they are not null, three bits the kind and the rest the id of an Rtt.
enum class RefKind : uint32_t { Top,
                                Eq,
                                I31,
                                Struct,
                                Array,
                                Bottom,
                                Type };
inline constexpr uint32_t kRefNonNull = 0x100, kRefKindShift = 9, kRefIdShift = 12, kMaxTypes = 1u << 20;

constexpr ValType makeRef(ValType top, RefKind kind, bool nullable = true, uint32_t id = 0) {
  return (ValType)((uint32_t)top | (nullable ? 0 : kRefNonNull) | (uint32_t)kind << kRefKindShift | id << kRefIdShift);
}
constexpr ValType topOf(ValType t) { return (ValType)((uint32_t)t & 0xFF); }
constexpr RefKind refKind(ValType t) { return (RefKind)((uint32_t)t >> kRefKindShift & 7); }
constexpr uint32_t refId(ValType t) { return (uint32_t)t >> kRefIdShift; }
constexpr bool isNullable(ValType t) { return !((uint32_t)t & kRefNonNull); }
constexpr ValType asNonNull(ValType t) { return (ValType)((uint32_t)t | kRefNonNull); }
constexpr ValType asNullable(ValType t) { return (ValType)((uint32_t)t & ~kRefNonNull); }
constexpr bool isFuncRef(ValType t) { return topOf(t) == ValType::FuncRef; }
constexpr bool isRefType(ValType t) {
  const ValType top = topOf(t);
  return top == ValType::FuncRef || top == ValType::ExternRef || top == ValType::ExnRef || top == ValType::AnyRef;
}
// Whether a value type begins with this byte
constexpr bool isValTypeByte(uint8_t b) {
  return (b >= 0x7B && b <= 0x7F) || (b >= 0x69 && b <= 0x74) || b == 0x63 || b == 0x64;
}

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
inline constexpr bool kHostBigEndian = true;
#else
inline constexpr bool kHostBigEndian = false;
#endif

inline uint16_t bswap16(uint16_t v) { return __builtin_bswap16(v); }
inline uint32_t bswap32(uint32_t v) { return __builtin_bswap32(v); }
inline uint64_t bswap64(uint64_t v) { return __builtin_bswap64(v); }

inline uint16_t leToHost16(uint16_t v) { return kHostBigEndian ? bswap16(v) : v; }
inline uint32_t leToHost32(uint32_t v) { return kHostBigEndian ? bswap32(v) : v; }
inline uint64_t leToHost64(uint64_t v) { return kHostBigEndian ? bswap64(v) : v; }
inline uint16_t hostToLe16(uint16_t v) { return kHostBigEndian ? bswap16(v) : v; }
inline uint32_t hostToLe32(uint32_t v) { return kHostBigEndian ? bswap32(v) : v; }
inline uint64_t hostToLe64(uint64_t v) { return kHostBigEndian ? bswap64(v) : v; }

inline uint16_t readLe16(const void* p) {
  uint16_t v = 0;
  std::memcpy(&v, p, 2);
  return leToHost16(v);
}
inline uint32_t readLe32(const void* p) {
  uint32_t v = 0;
  std::memcpy(&v, p, 4);
  return leToHost32(v);
}
inline uint64_t readLe64(const void* p) {
  uint64_t v = 0;
  std::memcpy(&v, p, 8);
  return leToHost64(v);
}
inline float readLeF32(const void* p) {
  uint32_t u = readLe32(p);
  float f = 0.0f;
  std::memcpy(&f, &u, 4);
  return f;
}
inline double readLeF64(const void* p) {
  uint64_t u = readLe64(p);
  double d = 0.0;
  std::memcpy(&d, &u, 8);
  return d;
}
inline void writeLe16(void* p, uint16_t v) {
  uint16_t le = hostToLe16(v);
  std::memcpy(p, &le, 2);
}
inline void writeLe32(void* p, uint32_t v) {
  uint32_t le = hostToLe32(v);
  std::memcpy(p, &le, 4);
}
inline void writeLe64(void* p, uint64_t v) {
  uint64_t le = hostToLe64(v);
  std::memcpy(p, &le, 8);
}
inline void writeLeF32(void* p, float f) {
  uint32_t u = 0;
  std::memcpy(&u, &f, 4);
  writeLe32(p, u);
}
inline void writeLeF64(void* p, double d) {
  uint64_t u = 0;
  std::memcpy(&u, &d, 8);
  writeLe64(p, u);
}

// Canonical 16-byte little-endian WebAssembly v128 representation (lane getters/setters swap on big-endian hosts).
struct alignas(16) V128 {
  union {
    uint8_t u8[16];
    int8_t i8[16];
    uint16_t u16[8];
    int16_t i16[8];
    uint32_t u32[4];
    int32_t i32[4];
    uint64_t u64[2];
    int64_t i64[2];
    float f32[4];
    double f64[2];
  };
  V128() { u64[0] = u64[1] = 0; }

  uint16_t getU16(int i) const { return leToHost16(u16[i]); }
  int16_t getI16(int i) const { return (int16_t)leToHost16(u16[i]); }
  uint32_t getU32(int i) const { return leToHost32(u32[i]); }
  int32_t getI32(int i) const { return (int32_t)leToHost32(u32[i]); }
  uint64_t getU64(int i) const { return leToHost64(u64[i]); }
  int64_t getI64(int i) const { return (int64_t)leToHost64(u64[i]); }
  float getF32(int i) const {
    uint32_t b = leToHost32(u32[i]);
    float f = 0.0f;
    std::memcpy(&f, &b, 4);
    return f;
  }
  double getF64(int i) const {
    uint64_t b = leToHost64(u64[i]);
    double d = 0.0;
    std::memcpy(&d, &b, 8);
    return d;
  }
  void setU16(int i, uint16_t v) { u16[i] = hostToLe16(v); }
  void setI16(int i, int16_t v) { u16[i] = hostToLe16((uint16_t)v); }
  void setU32(int i, uint32_t v) { u32[i] = hostToLe32(v); }
  void setI32(int i, int32_t v) { u32[i] = hostToLe32((uint32_t)v); }
  void setU64(int i, uint64_t v) { u64[i] = hostToLe64(v); }
  void setI64(int i, int64_t v) { u64[i] = hostToLe64((uint64_t)v); }
  void setF32(int i, float v) {
    uint32_t b = 0;
    std::memcpy(&b, &v, 4);
    u32[i] = hostToLe32(b);
  }
  void setF64(int i, double v) {
    uint64_t b = 0;
    std::memcpy(&b, &v, 8);
    u64[i] = hostToLe64(b);
  }
};
static_assert(sizeof(V128) == 16, "V128 must be 16 bytes");

// References have 64 bits: 0 is null, one with the lowest bit an i31, one that ends with 010 a value of the host, any
// other the address of a GcObject, of a FuncCell or of a WasmException, as its type says
static constexpr uint64_t REF_NULL = 0;
constexpr uint64_t makeI31(uint32_t v) { return (uint64_t)(uint32_t)(v << 1) | 1u; }
constexpr bool isI31(uint64_t ref) { return ref & 1; }
constexpr int32_t i31Value(uint64_t ref) { return (int32_t)(uint32_t)ref >> 1; }
constexpr uint64_t makeHostRef(uint64_t idx) { return idx << 3 | 2; }
constexpr bool isHostRef(uint64_t ref) { return (ref & 7) == 2; }
constexpr uint64_t hostRefIdx(uint64_t ref) { return ref >> 3; }

struct Val {
  ValType type = ValType::I32;
  union {
    int32_t i32;
    int64_t i64;
    float f32;
    double f64;
    uint64_t raw;
  } u{0};
  V128 v128;

  static Val makeI32(int32_t v) {
    Val r;
    r.type = ValType::I32;
    r.u.raw = 0;
    r.u.i32 = v;
    return r;
  }
  static Val makeI64(int64_t v) {
    Val r;
    r.type = ValType::I64;
    r.u.i64 = v;
    return r;
  }
  static Val makeF32(float v) {
    Val r;
    r.type = ValType::F32;
    r.u.raw = 0;
    std::memcpy(&r.u.f32, &v, 4);
    return r;
  }
  static Val makeF32Bits(uint32_t bits) {
    Val r;
    r.type = ValType::F32;
    r.u.raw = 0;
    std::memcpy(&r.u.f32, &bits, 4);
    return r;
  }
  static Val makeF64(double v) {
    Val r;
    r.type = ValType::F64;
    r.u.f64 = v;
    return r;
  }
  static Val makeF64Bits(uint64_t bits) {
    Val r;
    r.type = ValType::F64;
    r.u.raw = bits;
    return r;
  }
  uint32_t f32Bits() const {
    uint32_t b = 0;
    std::memcpy(&b, &u.f32, 4);
    return b;
  }
  uint64_t toRawSlot() const {
    if (type == ValType::I32)
      return (uint64_t)(uint32_t)u.i32;
    if (type == ValType::F32)
      return (uint64_t)f32Bits();
    return u.raw;
  }
  static Val fromRawSlot(ValType t, uint64_t raw) {
    if (t == ValType::I32)
      return makeI32((int32_t)(uint32_t)raw);
    if (t == ValType::F32)
      return makeF32Bits((uint32_t)raw);
    Val r;
    r.type = t;
    r.u.raw = raw;
    return r;
  }
  static Val makeV128(const V128& v) {
    Val r;
    r.type = ValType::V128;
    r.v128 = v;
    return r;
  }
  static Val makeFuncRef(uint64_t ref = REF_NULL) {
    Val r;
    r.type = ValType::FuncRef;
    r.u.raw = ref;
    return r;
  }
  static Val makeExternRef(uint64_t ref = REF_NULL) {
    Val r;
    r.type = ValType::ExternRef;
    r.u.raw = ref;
    return r;
  }
  static Val makeExnRef(uint64_t ref = REF_NULL) {
    Val r;
    r.type = ValType::ExnRef;
    r.u.raw = ref;
    return r;
  }
  static Val zeroOf(ValType t) {
    if (isRefType(t)) {
      Val r;
      r.type = t;
      r.u.raw = REF_NULL;
      return r;
    }
    Val r;
    r.type = t;
    r.u.raw = 0;
    return r;
  }
};

struct FuncType {
  std::vector<ValType> params;
  std::vector<ValType> results;
  bool operator==(const FuncType& o) const { return params == o.params && results == o.results; }
};

// A type that a module defines. Equal types of all modules have one for the whole run of the program, so that
// references compare their types by it, and types in it name others by their id.
struct Rtt {
  enum Kind : uint8_t { Func,
                        Struct,
                        Array };
  struct Field {
    ValType type = ValType::I32;
    bool mut_ = false;
    uint32_t offset = 0;  // in the object
  };
  static constexpr size_t kMinChain = 8;  // up to there a look at the chain needs no comparison of its length

  uint32_t id = 0;
  Kind kind = Func;
  bool isFinal = true;
  bool hasRefs = false;             // that a collection has to follow
  uint32_t depth = 0;               // length of the chain
  uint32_t size = 0;                // of a structure with the start of the object, or of an element
  const Rtt* const* chain = nullptr;  // the supertypes from the topmost one to itself, for compiled code
  std::vector<const Rtt*> supers;     // the same
  std::vector<const Rtt*> chainStore;
  FuncType func;
  std::vector<Field> fields;  // one in an array

  bool isA(const Rtt* other) const {
    const size_t depth = other->supers.size();
    return supers.size() >= depth && supers[depth - 1] == other;
  }
};

constexpr bool isPacked(ValType t) { return t == ValType::I8 || t == ValType::I16; }
constexpr ValType unpacked(ValType t) { return isPacked(t) ? ValType::I32 : t; }
constexpr uint32_t sizeOfField(ValType t) {
  switch (t) {
  case ValType::I8: return 1;
  case ValType::I16: return 2;
  case ValType::I32:
  case ValType::F32: return 4;
  case ValType::V128: return 16;
  default: return 8;
  }
}

const Rtt* rttOf(uint32_t id);
bool isSubtype(ValType sub, ValType super);

// A type as the section has it: what it refers to are indices, those of its own group included
struct TypeDef {
  Rtt::Kind kind = Rtt::Func;
  bool isFinal = true;
  int64_t super = -1;
  FuncType func;
  std::vector<Rtt::Field> fields;
};
// Adds the Rtts of types that are defined together behind those that rtts has. Null, or what is wrong with them
const char* addTypeGroup(const std::vector<TypeDef>& group, std::vector<const Rtt*>& rtts);
// The type that `func` is if nothing more is said of it
const Rtt* plainFuncType(FuncType func);

struct Limits {
  uint64_t min = 0;
  uint64_t max = 0;
  bool hasMax = false;
  bool shared = false;
  bool is64 = false;
};

struct ConstExpr {
  std::vector<uint8_t> code;  // raw bytes up to (not including) 0x0B end
};

struct Import {
  std::string module;
  std::string name;
  uint8_t kind = 0;  // 0=func, 1=table, 2=mem, 3=global, 4=tag
  uint32_t typeIdx = 0;
  ValType tableElemType = ValType::FuncRef;
  Limits tableLimits;
  Limits memLimits;
  ValType globalType = ValType::I32;
  bool globalMut = false;
  bool isDirect = false;   // a function that is always called through HostImports::fastFuncs, of any type
  uint16_t builtin = 0;    // of the embedder, which gives the import itself if this is not 0
};

struct TableDef {
  ValType elemType = ValType::FuncRef;
  Limits limits;
  bool hasInit = false;
  ConstExpr init;
};

struct MemDef {
  Limits limits;
};

struct GlobalDef {
  ValType type = ValType::I32;
  bool mut_ = false;
  ConstExpr init;
};

struct Export {
  std::string name;
  uint8_t kind = 0;  // 0=func, 1=table, 2=mem, 3=global, 4=tag
  uint32_t index = 0;
};

struct ElemSeg {
  uint8_t mode = 0;  // 0=active, 1=passive, 2=declarative
  uint32_t tableIdx = 0;
  ValType elemType = ValType::FuncRef;
  ConstExpr offset;
  bool usesExprs = false;
  std::vector<uint32_t> funcIndices;
  std::vector<ConstExpr> elemExprs;
};

struct DataSeg {
  uint8_t mode = 0;  // 0=active, 1=passive
  uint32_t memIdx = 0;
  ConstExpr offset;
  std::vector<uint8_t> bytes;
};

struct FuncBody {
  uint32_t typeIdx = 0;
  std::vector<ValType> locals;
  std::vector<uint8_t> code;
  uint32_t size = 0;  // in the module, with the declarations
};

struct CustomSection {
  std::string name;
  std::vector<uint8_t> bytes;
};

struct CompiledModule;
// Which compiler makes the code of a module: the first one and the optimizing one for what runs often, or one alone for
// tests. The quick one is for what the first one does not know
enum class Tier : uint8_t { Both,
                            First,
                            Quick,
                            Optimized };
struct CodeOptions {
  bool verifyIR = false;
  bool guardMem0 = false;  // memory 0 has pages without access behind it
  bool isPolled = false;   // loops call rivr_wasm_poll() from time to time
  Tier tier = Tier::Both;
  bool operator==(const CodeOptions& o) const {
    return verifyIR == o.verifyIR && guardMem0 == o.guardMem0 && isPolled == o.isPolled && tier == o.tier;
  }
};

struct Module {
  std::vector<FuncType> types;  // empty at the places of structures and arrays
  std::vector<const Rtt*> rtts;  // of each type
  std::vector<uint32_t> canonType;  // the ids of those
  std::vector<Import> imports;
  std::vector<FuncBody> funcs;
  std::vector<TableDef> tables;
  std::vector<MemDef> memories;
  std::vector<GlobalDef> globals;
  std::vector<uint32_t> tags;  // defined tag type indices (section 13)
  std::vector<Export> exports;
  int64_t startFunc = -1;
  std::vector<ElemSeg> elems;
  int64_t dataCount = -1;
  std::vector<DataSeg> datas;
  std::vector<CustomSection> customSections;
  uint32_t numImportedFuncs = 0;
  uint32_t numImportedTables = 0;
  uint32_t numImportedMems = 0;
  uint32_t numImportedGlobals = 0;
  uint32_t numImportedTags = 0;
  bool usesExn = false;  // names a type of exceptions, outside of the bodies

  std::vector<uint8_t> directFuncs;  // Import::isDirect of the imported functions, if there is any
  bool isDirect(uint32_t func) const { return func < directFuncs.size() && directFuncs[func]; }
  bool isFuncType(uint32_t idx) const { return idx < rtts.size() && rtts[idx]->kind == Rtt::Func; }
  std::vector<uint8_t> memsShared;
  bool memIsShared(uint32_t idx) const { return idx < memsShared.size() && memsShared[idx]; }
  std::vector<uint8_t> mems64;  // of each memory, the imported ones first: whether its addresses have 64 bits
  bool memIs64(uint32_t idx) const { return idx < mems64.size() && mems64[idx]; }
  std::vector<uint8_t> tables64;  // the same of the tables
  bool tableIs64(uint32_t idx) const { return idx < tables64.size() && tables64[idx]; }
  uint32_t totalMems() const { return numImportedMems + (uint32_t)memories.size(); }
  uint32_t totalTables() const { return numImportedTables + (uint32_t)tables.size(); }
  uint32_t totalTags() const { return numImportedTags + (uint32_t)tags.size(); }
  uint32_t tagTypeIdx(uint32_t idx) const {
    uint32_t k = 0;
    for (const Import& imp : imports) {
      if (imp.kind == 4) {
        if (k == idx)
          return imp.typeIdx;
        k++;
      }
    }
    uint32_t def = idx - k;
    return def < tags.size() ? tags[def] : 0;
  }

  // The code that the instances of this thread share. Each thread has its own, as calls in it are patched while it runs
  std::shared_ptr<CompiledModule> compiled(const CodeOptions& options, std::string& err);

private:
  struct ThreadCode {
    std::weak_ptr<void> thread;  // gone with it
    CodeOptions options;
    std::shared_ptr<CompiledModule> code;
  };
  struct Codes {
    std::mutex lock;
    std::vector<ThreadCode> list;
  };
  std::unique_ptr<Codes> _codes = std::make_unique<Codes>();
};

// Reads a heap type; concrete(index, type) makes the type of an index
template <class R, class F>
bool readHeapTypeBy(R& r, F&& concrete, bool nullable, ValType& out) {
  int64_t ht = 0;
  if (!r.readS33(ht))
    return false;
  if (ht >= 0) {
    if (!concrete((uint64_t)ht, out))
      return false;
    out = nullable ? asNullable(out) : asNonNull(out);
    return true;
  }
  const auto is = [&](ValType top, RefKind kind) {
    out = makeRef(top, kind, nullable);
    return true;
  };
  switch (ht + 0x80) {
  case 0x70: return is(ValType::FuncRef, RefKind::Top);
  case 0x73: return is(ValType::FuncRef, RefKind::Bottom);
  case 0x6F: return is(ValType::ExternRef, RefKind::Top);
  case 0x72: return is(ValType::ExternRef, RefKind::Bottom);
  case 0x69:
  case 0x74: r.sawExn = true; return is(ValType::ExnRef, ht + 0x80 == 0x69 ? RefKind::Top : RefKind::Bottom);
  case 0x6E: return is(ValType::AnyRef, RefKind::Top);
  case 0x6D: return is(ValType::AnyRef, RefKind::Eq);
  case 0x6C: return is(ValType::AnyRef, RefKind::I31);
  case 0x6B: return is(ValType::AnyRef, RefKind::Struct);
  case 0x6A: return is(ValType::AnyRef, RefKind::Array);
  case 0x71: return is(ValType::AnyRef, RefKind::Bottom);
  default: return false;
  }
}

template <class R, class F>
bool readValTypeBy(R& r, F&& concrete, ValType& out) {
  if (r.pos >= r.n)
    return false;
  const uint8_t b = r.p[r.pos];
  if (!isValTypeByte(b))
    return false;
  if (b == 0x63 || b == 0x64) {
    r.pos++;
    return readHeapTypeBy(r, concrete, b == 0x63, out);
  }
  if (b < 0x7B)
    return readHeapTypeBy(r, concrete, true, out);
  r.pos++;
  out = (ValType)b;
  return true;
}

inline ValType refTo(const Rtt* rtt, bool nullable) {
  return makeRef(rtt->kind == Rtt::Func ? ValType::FuncRef : ValType::AnyRef, RefKind::Type, nullable, rtt->id);
}

// The same with the types of a module
template <class R>
bool readHeapType(R& r, const std::vector<const Rtt*>& rtts, bool nullable, ValType& out) {
  return readHeapTypeBy(
      r, [&](uint64_t idx, ValType& t) { return idx < rtts.size() && (t = refTo(rtts[idx], true), true); }, nullable, out);
}
template <class R>
bool readValType(R& r, const std::vector<const Rtt*>& rtts, ValType& out) {
  return readValTypeBy(
      r, [&](uint64_t idx, ValType& t) { return idx < rtts.size() && (t = refTo(rtts[idx], true), true); }, out);
}
template <class R>
bool readRefType(R& r, const std::vector<const Rtt*>& rtts, ValType& out) {
  return readValType(r, rtts, out) && isRefType(out);
}

// The type of a block: none, one result or a function type
template <class R>
bool readBlockType(R& r, const Module& mod, std::vector<ValType>& params, std::vector<ValType>& results) {
  params.clear();
  results.clear();
  if (r.pos >= r.n)
    return false;
  const uint8_t b = r.p[r.pos];
  if (b == 0x40) {
    r.pos++;
    return true;
  }
  if (isValTypeByte(b)) {
    results.resize(1);
    return readValType(r, mod.rtts, results[0]);
  }
  int64_t idx = 0;
  if (!r.readS33(idx) || idx < 0 || (uint64_t)idx >= mod.types.size() || mod.rtts[(size_t)idx]->kind != Rtt::Func)
    return false;
  params = mod.types[(size_t)idx].params;
  results = mod.types[(size_t)idx].results;
  return true;
}

// Reads the sections; validateModule() checks what they say, with every instruction of the bodies.
bool parseModule(const uint8_t* data, size_t size, Module& out, std::string* err = nullptr);
bool validateModule(const Module& mod, std::string* err = nullptr);
bool validate(const uint8_t* data, size_t size, std::string* err = nullptr);

class Instance;

// Runtime linear memory (supports unshared growable, shared fixed-base atomic, and memory64).
class Memory {
public:
  static constexpr size_t PAGE_SIZE = 65536;
  static constexpr uint64_t MAX_PAGES = 65536;
  static constexpr uint64_t MAX_PAGES_64 = (1ull << 24);           // 1 TiB virtual cap
  static constexpr uint64_t MAX_DECLARED_PAGES_64 = (1ull << 48);  // what a type may say
#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFULL
  static constexpr size_t GUARD_RESERVE = (6ull << 30);  // 4 GiB + 2 GiB guard zone on 64-bit Linux
#else
  static constexpr size_t GUARD_RESERVE = 0;
#endif

  Memory();
  ~Memory();
  Memory(const Memory&) = delete;
  Memory& operator=(const Memory&) = delete;

  bool init(uint64_t initialPages, uint64_t maxPages = MAX_PAGES, bool hasMax = false, bool shared = false,
            bool is64 = false);
  int64_t grow(uint64_t delta);

  uint8_t* data() { return _base; }
  const uint8_t* data() const { return _base; }
  size_t byteSize() const { return (size_t)_pages.load(std::memory_order_acquire) * PAGE_SIZE; }
  uint64_t pages() const { return _pages.load(std::memory_order_acquire); }
  uint64_t maxPages() const { return _maxPages.load(std::memory_order_acquire); }
  // It does not grow beyond, whatever its type says; before init() also the limit for the reserved space
  void limitPages(uint64_t pages) {
    std::lock_guard<std::mutex> lk(_mu);
    _pageLimit = std::min(_pageLimit, pages);
  }
  uint64_t growLimit() const {
    std::lock_guard<std::mutex> lk(_mu);
    return std::min<uint64_t>(_maxPages, _pageLimit);
  }
  const char* mismatch(const Limits& wanted) const;  // why an import of this type does not take it, or null
  bool hasMax() const { return _hasMax; }
  bool isShared() const { return _shared; }
  bool is64() const { return _is64; }
  bool isGuarded() const { return _guarded; }
  size_t reservedBytes() const { return _reservedBytes; }
  void attach(Instance* user);  // which has the place and the size from now on, whoever makes the memory longer
  void detach(Instance* user);

  using GrowCallback = std::function<void(uint8_t* newBase, size_t newBytes, bool shared)>;
  void addGrowCallback(GrowCallback cb);

  int32_t atomicWait32(uint64_t addr, int32_t expected, int64_t timeoutNs,
                       bool (*shouldStop)(void*) = nullptr, void* stopData = nullptr);
  int32_t atomicWait64(uint64_t addr, int64_t expected, int64_t timeoutNs,
                       bool (*shouldStop)(void*) = nullptr, void* stopData = nullptr);
  uint32_t atomicNotify(uint64_t addr, uint32_t count);

private:
  struct WaitState;
  mutable std::mutex _mu;
  uint8_t* _base = nullptr;
  size_t _reservedBytes = 0;
  std::atomic<uint64_t> _pages{0};
  std::atomic<uint64_t> _maxPages{MAX_PAGES};
  uint64_t _pageLimit = MAX_PAGES_64;
  bool _hasMax = false;
  bool _shared = false;
  bool _is64 = false;
  bool _guarded = false;
  std::vector<GrowCallback> _callbacks;
  std::unordered_set<Instance*> _users;  // also those of other threads
  std::unique_ptr<WaitState> _waiters;
};

// Runtime exception tag (nominal identity by pointer address).
struct Tag {
  FuncType type;
  const Rtt* rtt;  // an import has to be of the same type
  explicit Tag(const Rtt* of) : type(of->func), rtt(of) {}
};

// Runtime WebAssembly exception instance (allocated on throw, held by exnref or JS WebAssembly.Exception).
struct WasmException : std::enable_shared_from_this<WasmException> {
  std::shared_ptr<Tag> tag;
  std::vector<Val> payload;
  uint64_t activation = 0;  // the outermost call in which an instance holds it
  const Instance* holder = nullptr;  // the last one that did
  bool isRef = false;       // an exnref may name it from anywhere
  uint64_t host = REF_NULL;  // externref of the JavaScript object that stands for it
};

// Runtime table entry (32 bytes on both 32-bit and 64-bit hosts).
struct alignas(8) TableEntry {
  void* jitFn = nullptr;  // offset 0
#if UINTPTR_MAX < 0xFFFFFFFFFFFFFFFFULL
  uint32_t pad0 = 0;  // offset 4
#endif
  uint64_t rawRef = REF_NULL;  // offset 8
  uint32_t canonType = ~0u;    // offset 16: ~0u sentinel for null/uninitialized entry
  uint32_t func = 0;           // offset 20: its index in the instance of ownerCtx
  void* ownerCtx = nullptr;    // offset 24
#if UINTPTR_MAX < 0xFFFFFFFFFFFFFFFFULL
  uint32_t pad1 = 0;  // offset 28
#endif
};
static_assert(sizeof(TableEntry) == 32);
static_assert(offsetof(TableEntry, jitFn) == 0);
static_assert(offsetof(TableEntry, rawRef) == 8);
static_assert(offsetof(TableEntry, canonType) == 16);
static_assert(offsetof(TableEntry, ownerCtx) == 24);

// What a reference to a function names: the entry that it makes in a table, with rawRef to itself
using FuncCell = TableEntry;
inline uint64_t cellRef(const FuncCell* cell) { return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(cell)); }
inline const FuncCell* funcCell(uint64_t ref) { return reinterpret_cast<const FuncCell*>(static_cast<uintptr_t>(ref)); }
inline TableEntry tableEntry(ValType type, uint64_t ref) {
  if (isFuncRef(type) && ref != REF_NULL)
    return *funcCell(ref);
  TableEntry e;
  e.rawRef = ref;
  return e;
}

class Table {
public:
  static constexpr uint32_t MAX_SIZE = 10000000;  // WebAssembly JavaScript Interface 9

  Table() = default;
  Table(ValType elemType, uint32_t initial, uint64_t max = UINT64_MAX, bool hasMax = false, bool is64 = false)
      : _elemType(elemType), _max(max), _hasMax(hasMax), _is64(is64), _entries(initial) {}

  ValType elemType() const { return _elemType; }
  uint32_t size() const { return (uint32_t)_entries.size(); }
  uint64_t max() const { return _max; }
  bool hasMax() const { return _hasMax; }
  bool is64() const { return _is64; }
  const char* mismatch(ValType wantedElem, const Limits& wanted) const;  // as in Memory
  TableEntry* data() { return _entries.data(); }
  const TableEntry* data() const { return _entries.data(); }
  void attach(Instance* user);  // as in Memory
  void detach(Instance* user) { _users.erase(user); }

  int32_t grow(uint32_t delta, const TableEntry& init);
  bool get(uint32_t idx, TableEntry& out) const;
  bool set(uint32_t idx, const TableEntry& val);
  bool fill(uint32_t d, const TableEntry& val, uint32_t n);
  bool copyFrom(const Table& src, uint32_t d, uint32_t s, uint32_t n);

private:
  ValType _elemType = ValType::FuncRef;
  uint64_t _max = UINT64_MAX;
  bool _hasMax = false;
  bool _is64 = false;
  std::vector<TableEntry> _entries;
  std::unordered_set<Instance*> _users;
};

struct alignas(16) Global {
  uint64_t storage[2] = {0, 0};  // offset 0
  ValType type = ValType::I32;
  bool mut_ = false;

  Global() = default;
  Global(ValType t, bool m, const Val& init) : type(t), mut_(m) { setVal(init); }

  Val getVal() const;
  void setVal(const Val& v);
};
static_assert(offsetof(Global, storage) == 0);

struct alignas(8) MemView {
  uint8_t* base = nullptr;  // offset 0
#if UINTPTR_MAX < 0xFFFFFFFFFFFFFFFFULL
  uint32_t pad0 = 0;  // offset 4
#endif
  uint64_t size = 0;  // offset 8
};
static_assert(sizeof(MemView) == 16);
static_assert(offsetof(MemView, base) == 0);
static_assert(offsetof(MemView, size) == 8);

struct alignas(8) TableView {
  TableEntry* entries = nullptr;  // offset 0
#if UINTPTR_MAX < 0xFFFFFFFFFFFFFFFFULL
  uint32_t pad0 = 0;  // offset 4
#endif
  uint32_t len = 0;  // offset 8
  uint32_t pad = 0;  // offset 12
};
static_assert(sizeof(TableView) == 16);
static_assert(offsetof(TableView, entries) == 0);
static_assert(offsetof(TableView, len) == 8);

// Exception handler frame allocated on the Wasm stack by try_table.
struct alignas(16) ExnFrame {
  jmp_buf env;                // offset 0: _setjmp target
  ExnFrame* prev = nullptr;   // linked list of active try_table frames
  void* caughtExn = nullptr;  // WasmException* caught here
};
static_assert(offsetof(ExnFrame, env) == 0);

enum TrapCode : int32_t {
  TRAP_NONE = 0,
  TRAP_UNREACHABLE = 1,
  TRAP_DIV_ZERO = 2,
  TRAP_INT_OVERFLOW = 3,
  TRAP_INVALID_CONV = 4,
  TRAP_OOB_MEM = 5,
  TRAP_UNDEF_ELEM = 6,
  TRAP_INDIRECT_TYPE = 7,
  TRAP_HOST_ERROR = 8,
  TRAP_UNALIGNED_ATOMIC = 9,
  TRAP_OOB_TABLE = 10,
  TRAP_STACK_OVERFLOW = 11,
  TRAP_EXCEPTION = 12,
  TRAP_NULL_EXN = 13,
  TRAP_COMPILE = 14,
  TRAP_NULL_REF = 15,
  TRAP_CAST = 16,
  TRAP_OOB_ARRAY = 17,
  TRAP_ARRAY_SIZE = 18,
  TRAP_NO_MEMORY = 19,
  TRAP_OOB_SEGMENT = 20,
  TRAP_OOB_STRING = 21,
  TRAP_ENDED = 22,
};

const char* trapMessage(int32_t code);

class GcHeap;

struct FastHost {
  void* fn = nullptr;  // offset 0: direct C-ABI callback (WasmCtx*, void* ud, args...)
  void* ud = nullptr;  // offset sizeof(void*): opaque host user data
};
static_assert(sizeof(FastHost) == 2 * sizeof(void*));
static_assert(offsetof(FastHost, fn) == 0);
static_assert(offsetof(FastHost, ud) == sizeof(void*));

// Runtime context passed as hidden arg 0 to every JIT-compiled Wasm function.
struct alignas(16) WasmCtx {
  uint8_t* memBase = nullptr;           // offset 0: cached memory 0 base
  uint64_t memSize = 0;                 // offset 8: cached memory 0 byte size
  uint64_t** globalPtrs = nullptr;      // offset 16
  TableView* tables = nullptr;          // offset 24
  uint32_t numTables = 0;               // offset 32
  const FuncCell* funcCells = nullptr;  // offset 40: what references to the functions of the instance name
  uint64_t* argBuf = nullptr;           // offset 48
  uint64_t* retBuf = nullptr;           // offset 56
  Instance* inst = nullptr;             // offset 64
  MemView* mems = nullptr;              // offset 72: multi-memory views
  uintptr_t stackLimit = 0;             // offset 80: stack overflow guard limit
  FastHost* fastHosts = nullptr;        // offset 88: direct typed host import callbacks
  void** codeFns = nullptr;             // offset 96: what the stubs call
  uint32_t numMems = 0;                 // offset 104
  uint32_t lazyIdx = 0;                 // offset 108: the function whose stub runs
  void** gcFree = nullptr;              // offset 112: GcHeap::freeCells()
  GcHeap* heap = nullptr;               // offset 120
  int32_t rounds = 0;                   // offset 128: of loops until rivr_wasm_poll() is called, when the module is polled
};

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFULL
static_assert(offsetof(WasmCtx, memBase) == 0);
static_assert(offsetof(WasmCtx, memSize) == 8);
static_assert(offsetof(WasmCtx, globalPtrs) == 16);
static_assert(offsetof(WasmCtx, tables) == 24);
static_assert(offsetof(WasmCtx, numTables) == 32);
static_assert(offsetof(WasmCtx, funcCells) == 40);
static_assert(offsetof(WasmCtx, argBuf) == 48);
static_assert(offsetof(WasmCtx, retBuf) == 56);
static_assert(offsetof(WasmCtx, inst) == 64);
static_assert(offsetof(WasmCtx, mems) == 72);
static_assert(offsetof(WasmCtx, stackLimit) == 80);
static_assert(offsetof(WasmCtx, fastHosts) == 88);
static_assert(offsetof(WasmCtx, codeFns) == 96);
static_assert(offsetof(WasmCtx, numMems) == 104);
static_assert(offsetof(WasmCtx, lazyIdx) == 108);
static_assert(offsetof(WasmCtx, gcFree) == 112);
static_assert(offsetof(WasmCtx, heap) == 120);
static_assert(offsetof(WasmCtx, rounds) == 128);
#else
static_assert(offsetof(WasmCtx, memBase) == 0);
#endif

// Calls the code `fn` of a function: args and res have 16 bytes for each value
using EntryFn = void (*)(WasmCtx* ctx, uint64_t* args, uint64_t* res, void* fn);

struct WasmCode;

// How many functions each compiler has made code for in this process
struct CodeCounts {
  std::atomic<uint32_t> first{0}, quick{0}, optimized{0};
};
extern CodeCounts codeCounts;

// Leaves a call that ended in a trap, and does not return
using TrapExit = void (*)(void* host, Instance* inst, int32_t trap);

struct TrapFrame {
  TrapFrame* prev;
  ExnFrame* exn;
  WasmCtx* activeCtx;
  uintptr_t stack;  // where that of the WebAssembly begins
  TrapExit leave;
  void* host;
};

CallState& callState();

// The functions of a module; each is compiled when it is called for the first time
struct CompiledModule {
  std::vector<Instance*> users;
  std::atomic<bool>* hasReady = nullptr;  // a compiler thread has code for takeReady()
  std::vector<void*> stubFns;  // what can be called: the code or a stub, null if nobody asked for it
  std::vector<void*> codeFns;  // what the stub calls
  std::vector<void*> hotFns;   // what code of the quick compiler calls when callsLeft is at zero: the optimized code
  std::vector<int32_t> callsLeft;
  std::vector<bool> hasCode, isOptimized;
  std::vector<uint32_t> funcTypeIds;
  std::vector<uint32_t> fnCanonTypes;
  uint32_t maxParams = 0;
  uint32_t maxResults = 0;

  CompiledModule();
  ~CompiledModule();
  bool begin(const Module& mod, const CodeOptions& options, std::string& err);  // mod stays until the end
  // With `helpers` quick code goes on, and these threads compile the optimized code that replaces it
  void* code(uint32_t func, VmAsyncJit* helpers, std::string& err);
  std::vector<uint32_t> takeReady();  // puts the code of the helpers in place: the functions that have new code
  // Whether code() compiles
  bool isWanted(uint32_t func) const { return !hasCode[func] || (!isOptimized[func] && callsLeft[func] <= 0); }
  // Optimized code that goes on in a loop of the function with the values of its locals, 8 bytes each: fn(ctx, locals).
  // Null while there is none
  void* loopCode(uint32_t func, uint32_t loop, VmAsyncJit* helpers, std::string& err);
  void* callable(uint32_t func);
  EntryFn entry(uint32_t typeIdx, std::string& err);
  bool isNoTrap(uint32_t func) const;

private:
  std::unique_ptr<WasmCode> _code;
};

using HostFunc = std::function<bool(const std::vector<Val>&, std::vector<Val>&)>;

struct HostImports {
  // What the names in these maps are: "module.name" of an import, or its number where two may have the same name
  bool isByNumber = false;
  std::string key(const Module& mod, size_t i) const {
    return isByNumber ? std::to_string(i) : mod.imports[i].module + "." + mod.imports[i].name;
  }
  std::unordered_map<std::string, uint64_t> funcRefs;  // functions of other instances, which have to live as long as this one
  std::unordered_map<std::string, HostFunc> funcs;
  std::unordered_map<std::string, FastHost> fastFuncs;
  std::unordered_map<std::string, FuncType> funcTypes;
  std::unordered_map<std::string, std::shared_ptr<Memory>> memories;
  std::unordered_map<std::string, std::shared_ptr<Table>> tables;
  std::unordered_map<std::string, std::shared_ptr<Global>> globals;
  std::unordered_map<std::string, std::shared_ptr<Tag>> tags;
  // Called from time to time while loops run, true: the code has to end. It must not run code of WebAssembly, change
  // memories, tables or globals, or collect, as compiled code takes it for a function without effects
  std::function<bool()> poll;
  VmAsyncJit* helpers = nullptr;  // compiler threads for optimized code, which stay longer than the instance
  std::shared_ptr<GcHeap> heap;  // for the objects of the instance; by default that of the thread
  Tier tier = Tier::Both;
};

class Instance : public std::enable_shared_from_this<Instance> {
public:
  // Why instantiate() failed: an import, a limit of this implementation, its code, or a trap
  enum class Failure : uint8_t { Link,
                                 Memory,
                                 Compile,
                                 Trap };
  Failure failure() const { return _failure; }

  Instance() = default;
  ~Instance();

  bool instantiate(std::shared_ptr<Module> mod, const HostImports& imports = {},
                   std::string* outError = nullptr, bool verifyIR = false);
  bool instantiate(std::shared_ptr<Module> mod, const std::unordered_map<std::string, HostFunc>& hostFuncs,
                   std::shared_ptr<Memory> externalMem = nullptr, std::string* outError = nullptr,
                   bool verifyIR = false);

  bool call(const std::string& exportName, const std::vector<Val>& args, std::vector<Val>& results,
            std::string* outError = nullptr);
  bool callFuncIndex(uint32_t funcIdx, const std::vector<Val>& args, std::vector<Val>& results,
                     std::string* outError = nullptr);

  // The code of a function, compiled if there is none yet, or null with the reason in err
  void* codeOf(uint32_t funcIdx, std::string& err);
  void* loopCode(uint32_t funcIdx, uint32_t loop);
  void* firstCall() {  // of ctx->lazyIdx, by its stub
    std::string err;
    return codeOf(_ctx.lazyIdx, err);
  }
  std::function<void(double)> compiled;  // told how many milliseconds the compiler took
  bool fnNoTrap(uint32_t funcIdx) const {
    return _compiled && funcIdx < _compiled->funcTypeIds.size() && _compiled->isNoTrap(funcIdx);
  }
  // Where the code of a function that has some is, also when a better tier takes its place
  void* const* codeSlot(uint32_t funcIdx) const { return &_compiled->codeFns[funcIdx]; }
  const FuncType* funcTypeOf(uint32_t funcIdx) const {
    if (!_compiled || funcIdx >= _compiled->funcTypeIds.size())
      return nullptr;
    return &_mod->types[_compiled->funcTypeIds[funcIdx]];
  }
  // With two words for each argument and result. False with the reason in `err` if there is no code, or it ended in a trap
  bool callRaw(uint32_t funcIdx, uint64_t* args, uint64_t* res, std::string& err);
  // The same in steps, for a host that leaves the frames of a trap itself: `leave` gets its `host` and does not return
  void enter(EntryFn entry, void* fn, uint64_t* args, uint64_t* res, TrapExit leave, void* host);
  EntryFn entryOf(uint32_t funcIdx, std::string& err) { return _compiled->entry(_compiled->funcTypeIds[funcIdx], err); }
  bool isOptimized(uint32_t funcIdx) const { return _compiled->isOptimized[funcIdx]; }
  const std::atomic<bool>* hasReady() const { return _compiled->hasReady; }
  void* readyCode(uint32_t funcIdx) const { return _compiled->isWanted(funcIdx) ? nullptr : _compiled->codeFns[funcIdx]; }

  // Runtime helpers invoked by JIT-compiled code
  int64_t growMemory(uint32_t memIdx, uint64_t delta);
  void memInit(uint32_t dataIdx, uint32_t memIdx, uint64_t dst, uint32_t src, uint32_t len);
  void dataDrop(uint32_t dataIdx);
  void tableInit(uint32_t tblIdx, uint32_t elemIdx, uint32_t dst, uint32_t src, uint32_t len);
  void elemDrop(uint32_t elemIdx);
  void tableCopy(uint32_t dstTbl, uint32_t srcTbl, uint32_t dst, uint32_t src, uint32_t len);
  int32_t tableGrow(uint32_t tblIdx, uint64_t initRef, uint32_t delta);
  void tableFill(uint32_t tblIdx, uint32_t dst, uint64_t valRef, uint32_t len);
  void invokeHost(uint32_t importIdx, uint32_t nArgs);
  bool callHost(uint32_t importIdx, uint32_t nArgs);
  void throwTag(uint32_t tagIdx);
  [[noreturn]] void raise(WasmException* ex);
  WasmException* holdException(std::shared_ptr<WasmException> ex);
  void throwRef(uint64_t exnRef);
  uint64_t matchException(ExnFrame* frame, int32_t tagIdx, uint32_t withRef);
  // Objects of WebAssembly GC. An array is given by its reference, which may be null
  void arrayCopy(uint64_t dst, uint32_t dstAt, uint64_t src, uint32_t srcAt, uint32_t n);
  void arrayFill(uint64_t dst, uint32_t at, const void* value, uint32_t n);
  void arrayInitData(uint64_t dst, uint32_t at, uint32_t dataIdx, uint32_t from, uint32_t n);
  void arrayInitElem(uint64_t dst, uint32_t at, uint32_t elemIdx, uint32_t from, uint32_t n);
  uint64_t arrayNew(uint32_t typeIdx, uint32_t n) { return arrayOf(_mod->rtts[typeIdx], n); }
  uint64_t arrayNewSeg(uint32_t typeIdx, uint32_t segIdx, uint32_t from, uint32_t n);
  int32_t pollHost();
  bool checkStop() const { return _poll && _poll(); }
  void markRoots(GcHeap& heap) const;  // what globals, tables, segments, exceptions and the buffers refer to
  void syncCtx();
  void placeMemory(const Memory& mem, size_t bytes);  // called with the lock of the memory, from any thread
  void placeTable(Table& table);

  const Rtt* funcRtt(uint32_t funcIdx) const { return _mod->rtts[_compiled->funcTypeIds[funcIdx]]; }
  std::shared_ptr<Module> module() const { return _mod; }
  std::shared_ptr<Memory> memory(uint32_t idx = 0) const { return idx < _mems.size() ? _mems[idx] : nullptr; }
  std::shared_ptr<Table> table(uint32_t idx = 0) const { return idx < _tables.size() ? _tables[idx] : nullptr; }
  std::shared_ptr<Global> global(uint32_t idx) const { return idx < _globals.size() ? _globals[idx] : nullptr; }
  std::shared_ptr<Tag> tag(uint32_t idx) const { return idx < _tags.size() ? _tags[idx] : nullptr; }
  std::shared_ptr<WasmException> lastException() const { return _lastExn; }
  std::shared_ptr<WasmException> takeException() { return std::move(_lastExn); }
  const std::vector<std::shared_ptr<WasmException>>& heldExceptions() const { return _exnArena; }
  // What a host function that fails throws into the code that called it, instead of ending that
  void setHostException(std::shared_ptr<WasmException> ex) { _hostExn = std::move(ex); }
  void raiseHostError();
  WasmCtx* ctx() { return &_ctx; }
  bool isA(const FuncCell& func, uint32_t typeIdx) const;  // whether it can be used where the module wants this type
  uint64_t funcRef(uint32_t funcIdx);  // a reference to it, which stays valid as long as the instance
  bool evalGcConst(struct ConstReader& r, std::vector<Val>& st);
  bool evalConstExpr(const ConstExpr& expr, ValType expected, Val& out, std::string* err = nullptr);

private:
  [[gnu::noinline]] int invokeEntryWithTrap(EntryFn entry, uint64_t* rawArgs, uint64_t* rawRes, void* fn);
  void replaceStubs();
  void linkFunctions();
  uint64_t arrayOf(const Rtt* rtt, uint32_t length);
  void leaveCode();
  void leaveViews();
  void takeCode();
  void placeCode(uint32_t funcIdx);

  std::shared_ptr<GcHeap> _heap;
  std::function<bool()> _poll;
  VmAsyncJit* _helpers = nullptr;
  double _polledAt = 0;
  int32_t _pollRounds = 0;
  std::shared_ptr<Module> _mod;
  std::shared_ptr<CompiledModule> _compiled;
  Failure _failure = Failure::Link;
  size_t _stubWork = 0;  // bytes compiled since the tables were searched for stubs
  std::vector<std::shared_ptr<Memory>> _mems;
  std::vector<std::shared_ptr<Table>> _tables;
  std::vector<std::shared_ptr<Global>> _globals;
  std::vector<std::shared_ptr<Tag>> _tags;
  std::vector<uint64_t*> _globalPtrs;
  std::vector<MemView> _memViews;
  std::vector<TableView> _tableViews;
  std::vector<HostFunc> _hostFuncs;
  std::vector<FastHost> _fastHosts;
  std::vector<FuncCell> _funcCells;
  std::vector<uint64_t> _argBuf;
  std::vector<uint64_t> _retBuf;
  std::vector<bool> _dataDropped;
  std::vector<bool> _elemDropped;
  std::vector<std::vector<TableEntry>> _elemValues;
  std::vector<std::shared_ptr<WasmException>> _exnArena;
  size_t _exnLimit = 64;  // size at which those without use are dropped
  std::shared_ptr<WasmException> _lastExn;
  std::shared_ptr<WasmException> _hostExn;
  WasmCtx _ctx{};
};

bool hasHandler();  // whether code that runs would get an exception

bool isRefOf(uint64_t ref, ValType type);  // of the hierarchy of any
uintptr_t outermostCall();  // where the stack of the WebAssembly that runs begins, or 0

// Host helper symbols exposed to JIT-compiled Wasm code.
extern "C" {
[[noreturn]] void rivr_wasm_trap(WasmCtx* ctx, int32_t code);
int64_t rivr_wasm_mem_grow(WasmCtx* ctx, uint32_t memIdx, uint64_t delta);
void rivr_wasm_mem_copy(WasmCtx* ctx, uint32_t dstMem, uint32_t srcMem, uint64_t dst, uint64_t src, uint64_t len);
void rivr_wasm_mem_fill(WasmCtx* ctx, uint32_t memIdx, uint64_t dst, uint32_t val, uint64_t len);
void rivr_wasm_mem_init(WasmCtx* ctx, uint32_t dataIdx, uint32_t memIdx, uint64_t dst, uint32_t src, uint32_t len);
void rivr_wasm_data_drop(WasmCtx* ctx, uint32_t dataIdx);
void rivr_wasm_table_init(WasmCtx* ctx, uint32_t tblIdx, uint32_t elemIdx, uint32_t dst, uint32_t src, uint32_t len);
void rivr_wasm_elem_drop(WasmCtx* ctx, uint32_t elemIdx);
void rivr_wasm_table_copy(WasmCtx* ctx, uint32_t dstTbl, uint32_t srcTbl, uint32_t dst, uint32_t src, uint32_t len);
int32_t rivr_wasm_table_grow(WasmCtx* ctx, uint32_t tblIdx, uint64_t initRef, uint32_t delta);
void rivr_wasm_table_fill(WasmCtx* ctx, uint32_t tblIdx, uint32_t dst, uint64_t valRef, uint32_t len);
void rivr_wasm_host_call(WasmCtx* ctx, uint32_t importIdx, uint32_t nArgs);
void* rivr_wasm_first_call(WasmCtx* ctx);
int32_t rivr_wasm_poll(WasmCtx* ctx, int32_t rounds);  // the number of rounds until the next call
void* rivr_wasm_loop_code(WasmCtx* ctx, uint32_t func, uint32_t loop);
uintptr_t rivr_wasm_is_subtype(uint32_t sub, uint32_t super);  // the ids of two types
void* rivr_wasm_struct_new(WasmCtx* ctx, const Rtt* rtt);      // its fields have no values
uint64_t rivr_wasm_array_new(WasmCtx* ctx, uint32_t typeIdx, uint32_t n);
uint64_t rivr_wasm_array_new_seg(WasmCtx* ctx, uint32_t typeIdx, uint32_t segIdx, uint32_t from, uint32_t n);
void rivr_wasm_array_copy(WasmCtx* ctx, uint64_t dst, uint32_t dstAt, uint64_t src, uint32_t srcAt, uint32_t n);
void rivr_wasm_array_fill(WasmCtx* ctx, uint64_t dst, uint32_t at, const void* value, uint32_t n);
void rivr_wasm_array_init_data(WasmCtx* ctx, uint64_t dst, uint32_t at, uint32_t dataIdx, uint32_t from, uint32_t n);
void rivr_wasm_array_init_elem(WasmCtx* ctx, uint64_t dst, uint32_t at, uint32_t elemIdx, uint32_t from, uint32_t n);
double rivr_wasm_f64_nearest(double x);
float rivr_wasm_f32_nearest(float x);
// Exception handling helpers (Wasm 3.0 try_table / throw / throw_ref)
void rivr_wasm_exn_push(ExnFrame* frame);
void rivr_wasm_exn_pop(ExnFrame* frame);
void rivr_wasm_throw(WasmCtx* ctx, uint32_t tagIdx);
void rivr_wasm_throw_ref(WasmCtx* ctx, uint64_t exnRef);
// tagIdx >= 0: match specific tag; tagIdx < 0: catch_all. Returns 1 if matched (and unpacks payload to retBuf), else 0.
uint64_t rivr_wasm_exn_match(WasmCtx* ctx, ExnFrame* frame, int32_t tagIdx, uint32_t withRef);
void rivr_wasm_exn_rethrow(WasmCtx* ctx, ExnFrame* frame);
// Threads / Atomics helpers
uint32_t rivr_wasm_atomic_notify(WasmCtx* ctx, uint32_t memIdx, uint64_t addr, uint32_t count);
int32_t rivr_wasm_atomic_wait32(WasmCtx* ctx, uint32_t memIdx, uint64_t addr, int32_t expected, int64_t timeoutNs);
int32_t rivr_wasm_atomic_wait64(WasmCtx* ctx, uint32_t memIdx, uint64_t addr, int64_t expected, int64_t timeoutNs);
void rivr_wasm_atomic_fence();
uint64_t rivr_wasm_atomic_load(WasmCtx* ctx, uint32_t memIdx, uint64_t addr, uint32_t sz);
void rivr_wasm_atomic_store(WasmCtx* ctx, uint32_t memIdx, uint64_t addr, uint64_t val, uint32_t sz);
uint64_t rivr_wasm_atomic_rmw(WasmCtx* ctx, uint32_t memIdx, uint64_t addr, uint64_t val, uint32_t opSz);
uint64_t rivr_wasm_atomic_cmpxchg(WasmCtx* ctx, uint32_t memIdx, uint64_t addr, uint64_t expected, uint64_t rep, uint32_t sz);
// SIMD 128-bit + Relaxed SIMD helpers
void rivr_wasm_simd_unop(uint32_t subop, V128* dst, const V128* a);
void rivr_wasm_simd_binop(uint32_t subop, V128* dst, const V128* a, const V128* b);
void rivr_wasm_simd_ternop(uint32_t subop, V128* dst, const V128* a, const V128* b, const V128* c);
void rivr_wasm_simd_shift(uint32_t subop, V128* dst, const V128* a, uint32_t s);
void rivr_wasm_simd_shuffle(V128* dst, const V128* a, const V128* b, uint64_t lanesLo, uint64_t lanesHi);
uint64_t rivr_wasm_simd_to_scalar(uint32_t subop, const V128* a);
void rivr_wasm_simd_load_ext(WasmCtx* ctx, uint32_t memIdx, uint32_t subop, uint64_t addr, V128* dst);
void rivr_wasm_simd_load_lane(WasmCtx* ctx, uint32_t memIdx, uint32_t subop, uint64_t addr, const V128* src, uint32_t lane, V128* dst);
void rivr_wasm_simd_store_lane(WasmCtx* ctx, uint32_t memIdx, uint32_t subop, uint64_t addr, const V128* src, uint32_t lane);
}

struct AsyncAtomicWait {
  std::atomic<bool> notified{false};
  std::atomic<bool> cancelled{false};
  std::function<void()> wakeup;
};

// Process-wide cross-thread Atomics wait/notify table shared by Wasm memory.atomic.wait/notify and JS Atomics.wait/waitAsync/notify.
// Returns 0 (ok), 1 (not-equal), 2 (timed-out), or -2 (aborted by shouldStop).
int32_t globalAtomicWait32(const void* addr, int32_t expected, int64_t timeoutNs,
                           bool (*shouldStop)(void*) = nullptr, void* stopData = nullptr);
int32_t globalAtomicWait64(const void* addr, int64_t expected, int64_t timeoutNs,
                           bool (*shouldStop)(void*) = nullptr, void* stopData = nullptr);
std::shared_ptr<AsyncAtomicWait> globalAtomicWaitAsync32(const void* addr, int32_t expected,
                                                         std::function<void()> wakeup = {});
std::shared_ptr<AsyncAtomicWait> globalAtomicWaitAsync64(const void* addr, int64_t expected,
                                                         std::function<void()> wakeup = {});
void globalAtomicCancelAsync(const void* addr, const std::shared_ptr<AsyncAtomicWait>& token);
uint32_t globalAtomicNotify(const void* addr, uint32_t count);
void setAtomicWaitObserver(void (*fn)(bool waiting, void* data), void* data);

}  // namespace rivr_wasm
