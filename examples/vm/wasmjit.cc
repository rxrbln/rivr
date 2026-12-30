// rivr - WebAssembly 1.0 SSA JIT compiler & runtime (standalone & RIVR_WASM_EMBED)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Compiles WebAssembly 1.0 (+ sign-ext, sat-trunc, bulk-memory) binary modules
// directly to rivr SSA IR and native machine code via librivr-host.a.
// Zero modifications to rivr core; embeddable in brwsr via #define RIVR_WASM_EMBED.

#include "comp/abi.h"
#include "vm_jit.h"
#include <cassert>
#include <cinttypes>
#include <cmath>
#include <csetjmp>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace rivr_wasm {

enum class ValType : uint8_t {
  I32 = 0x7F,
  I64 = 0x7E,
  F32 = 0x7D,
  F64 = 0x7C,
};

struct Val {
  ValType type = ValType::I32;
  union {
    int32_t i32;
    int64_t i64;
    float f32;
    double f64;
    uint64_t raw;
  } u{0};

  static Val makeI32(int32_t v) {
    Val r;
    r.type = ValType::I32;
    r.u.raw = (uint32_t)v;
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
  static Val makeF64(double v) {
    Val r;
    r.type = ValType::F64;
    std::memcpy(&r.u.f64, &v, 8);
    return r;
  }
};

struct FuncType {
  std::vector<ValType> params;
  std::vector<ValType> results;
  bool operator==(const FuncType& o) const { return params == o.params && results == o.results; }
};

struct Import {
  std::string module;
  std::string name;
  uint8_t kind = 0;  // 0=func, 1=table, 2=mem, 3=global
  uint32_t typeIdx = 0;
};

struct Export {
  std::string name;
  uint8_t kind = 0;  // 0=func, 1=table, 2=mem, 3=global
  uint32_t index = 0;
};

struct GlobalDef {
  ValType type = ValType::I32;
  bool mut = false;
  Val init;
  int32_t initGlobal = -1;  // >= 0 if initialized from imported global
};

struct FuncBody {
  uint32_t typeIdx = 0;
  std::vector<ValType> locals;
  std::vector<uint8_t> code;
};

struct DataSeg {
  uint32_t offset = 0;
  std::vector<uint8_t> bytes;
};

struct ElemSeg {
  uint32_t offset = 0;
  std::vector<uint32_t> funcIndices;
};

struct Module {
  std::vector<FuncType> types;
  std::vector<uint32_t> canonType;  // typeIdx -> canonical type index (structural equality)
  std::vector<Import> imports;
  std::vector<uint32_t> funcTypeIndices;
  std::vector<FuncBody> funcs;
  std::vector<GlobalDef> globals;
  std::vector<Export> exports;
  std::vector<DataSeg> dataSegs;
  std::vector<ElemSeg> elemSegs;
  uint32_t memInitialPages = 0;
  uint32_t memMaxPages = 65536;
  bool hasMemory = false;
  uint32_t tableInitial = 0;
  int32_t startFunc = -1;
};

struct Memory {
  static constexpr size_t kPageSize = 65536;
  static constexpr uint32_t kSpecMaxPages = 65536;
  std::vector<uint8_t> data;
  uint32_t maxPages = kSpecMaxPages;

  explicit Memory(uint32_t initialPages = 0, uint32_t maxP = kSpecMaxPages)
      : data((size_t)initialPages * kPageSize, 0), maxPages(maxP) {}

  uint32_t pages() const { return (uint32_t)(data.size() / kPageSize); }
  int32_t grow(uint32_t delta) {
    uint32_t cur = pages();
    if (delta > kSpecMaxPages || cur + delta > maxPages || cur + delta > kSpecMaxPages)
      return -1;
    size_t nextBytes = (size_t)(cur + delta) * kPageSize;
    data.resize(nextBytes, 0);
    return (int32_t)cur;
  }
};

using HostFunc = std::function<bool(const std::vector<Val>& args, std::vector<Val>& results)>;

// ============================================================================
// Binary Parser (WebAssembly 1.0)
// ============================================================================

struct Reader {
  const uint8_t* p;
  size_t n;
  size_t pos = 0;

  bool eof() const { return pos >= n; }
  bool readByte(uint8_t& out) {
    if (pos >= n)
      return false;
    out = p[pos++];
    return true;
  }
  bool readBytes(void* dst, size_t len) {
    if (len > n - pos)
      return false;
    std::memcpy(dst, p + pos, len);
    pos += len;
    return true;
  }
  bool readU32(uint32_t& out) {
    uint32_t r = 0;
    unsigned shift = 0;
    for (int i = 0; i < 5; i++) {
      uint8_t b = 0;
      if (!readByte(b))
        return false;
      r |= (uint32_t)(b & 0x7F) << shift;
      if ((b & 0x80) == 0) {
        out = r;
        return true;
      }
      shift += 7;
    }
    return false;
  }
  bool readI32(int32_t& out) {
    uint32_t r = 0;
    unsigned shift = 0;
    uint8_t b = 0;
    for (int i = 0; i < 5; i++) {
      if (!readByte(b))
        return false;
      r |= (uint32_t)(b & 0x7F) << shift;
      shift += 7;
      if ((b & 0x80) == 0) {
        if (shift < 32 && (b & 0x40))
          r |= (~0u << shift);
        out = (int32_t)r;
        return true;
      }
    }
    return false;
  }
  bool readI64(int64_t& out) {
    uint64_t r = 0;
    unsigned shift = 0;
    uint8_t b = 0;
    for (int i = 0; i < 10; i++) {
      if (!readByte(b))
        return false;
      r |= (uint64_t)(b & 0x7F) << shift;
      shift += 7;
      if ((b & 0x80) == 0) {
        if (shift < 64 && (b & 0x40))
          r |= (~0ull << shift);
        out = (int64_t)r;
        return true;
      }
    }
    return false;
  }
  bool readF32(float& out) {
    uint32_t u = 0;
    if (!readBytes(&u, 4))
      return false;
    std::memcpy(&out, &u, 4);
    return true;
  }
  bool readF64(double& out) {
    uint64_t u = 0;
    if (!readBytes(&u, 8))
      return false;
    std::memcpy(&out, &u, 8);
    return true;
  }
  bool readValType(ValType& out) {
    uint8_t b = 0;
    if (!readByte(b))
      return false;
    if (b != 0x7F && b != 0x7E && b != 0x7D && b != 0x7C)
      return false;
    out = (ValType)b;
    return true;
  }
  bool readStr(std::string& out) {
    uint32_t len = 0;
    if (!readU32(len) || len > n - pos)
      return false;
    out.assign((const char*)(p + pos), len);
    pos += len;
    return true;
  }
  bool readLimits(uint32_t& minV, uint32_t& maxV, uint32_t defaultMax) {
    uint8_t flags = 0;
    if (!readByte(flags) || !readU32(minV))
      return false;
    if (flags & 1) {
      if (!readU32(maxV))
        return false;
    } else {
      maxV = defaultMax;
    }
    return true;
  }
  bool readConstExpr(Val& out, int32_t* initGlobal = nullptr) {
    uint8_t op = 0;
    if (!readByte(op))
      return false;
    if (initGlobal)
      *initGlobal = -1;
    switch (op) {
    case 0x41: {
      int32_t v = 0;
      if (!readI32(v))
        return false;
      out = Val::makeI32(v);
      break;
    }
    case 0x42: {
      int64_t v = 0;
      if (!readI64(v))
        return false;
      out = Val::makeI64(v);
      break;
    }
    case 0x43: {
      float v = 0;
      if (!readF32(v))
        return false;
      out = Val::makeF32(v);
      break;
    }
    case 0x44: {
      double v = 0;
      if (!readF64(v))
        return false;
      out = Val::makeF64(v);
      break;
    }
    case 0x23: {
      uint32_t idx = 0;
      if (!readU32(idx))
        return false;
      if (initGlobal)
        *initGlobal = (int32_t)idx;
      break;
    }
    default: return false;
    }
    uint8_t endOp = 0;
    return readByte(endOp) && endOp == 0x0B;
  }
};

inline bool parseModule(const uint8_t* data, size_t len, Module& out, std::string* err = nullptr) {
  auto fail = [&](const char* msg) {
    if (err)
      *err = msg;
    return false;
  };
  if (!data || len < 8 || data[0] != 0x00 || data[1] != 'a' || data[2] != 's' || data[3] != 'm')
    return fail("invalid wasm magic");
  if (data[4] != 1 || data[5] != 0 || data[6] != 0 || data[7] != 0)
    return fail("unsupported wasm version");
  out = Module{};
  Reader r{data, len, 8};
  while (!r.eof()) {
    uint8_t secId = 0;
    uint32_t secSize = 0;
    if (!r.readByte(secId) || !r.readU32(secSize) || secSize > r.n - r.pos)
      return fail("truncated section");
    size_t secEnd = r.pos + secSize;
    Reader s{r.p + r.pos, secSize, 0};
    r.pos = secEnd;
    switch (secId) {
    case 0: break;  // custom
    case 1: {       // Type
      uint32_t cnt = 0;
      if (!s.readU32(cnt))
        return fail("bad type section");
      out.types.resize(cnt);
      for (uint32_t i = 0; i < cnt; i++) {
        uint8_t tag = 0;
        if (!s.readByte(tag) || tag != 0x60)
          return fail("bad func type tag");
        uint32_t np = 0, nr = 0;
        if (!s.readU32(np))
          return fail("bad param count");
        out.types[i].params.resize(np);
        for (uint32_t j = 0; j < np; j++)
          if (!s.readValType(out.types[i].params[j]))
            return fail("bad param type");
        if (!s.readU32(nr))
          return fail("bad result count");
        out.types[i].results.resize(nr);
        for (uint32_t j = 0; j < nr; j++)
          if (!s.readValType(out.types[i].results[j]))
            return fail("bad result type");
      }
      break;
    }
    case 2: {  // Import
      uint32_t cnt = 0;
      if (!s.readU32(cnt))
        return fail("bad import section");
      for (uint32_t i = 0; i < cnt; i++) {
        Import imp;
        if (!s.readStr(imp.module) || !s.readStr(imp.name) || !s.readByte(imp.kind))
          return fail("bad import entry");
        if (imp.kind == 0) {
          if (!s.readU32(imp.typeIdx))
            return fail("bad func import");
        } else if (imp.kind == 1) {
          uint8_t elemType = 0;
          uint32_t mn = 0, mx = 0;
          if (!s.readByte(elemType) || !s.readLimits(mn, mx, 65536))
            return fail("bad table import");
          out.tableInitial = std::max(out.tableInitial, mn);
        } else if (imp.kind == 2) {
          uint32_t mn = 0, mx = 0;
          if (!s.readLimits(mn, mx, Memory::kSpecMaxPages))
            return fail("bad memory import");
          out.hasMemory = true;
          out.memInitialPages = mn;
          out.memMaxPages = mx;
        } else if (imp.kind == 3) {
          ValType vt;
          uint8_t mut = 0;
          if (!s.readValType(vt) || !s.readByte(mut))
            return fail("bad global import");
        } else {
          return fail("unknown import kind");
        }
        out.imports.push_back(std::move(imp));
      }
      break;
    }
    case 3: {  // Function
      uint32_t cnt = 0;
      if (!s.readU32(cnt))
        return fail("bad function section");
      out.funcTypeIndices.resize(cnt);
      for (uint32_t i = 0; i < cnt; i++)
        if (!s.readU32(out.funcTypeIndices[i]) || out.funcTypeIndices[i] >= out.types.size())
          return fail("bad func type index");
      break;
    }
    case 4: {  // Table
      uint32_t cnt = 0;
      if (!s.readU32(cnt))
        return fail("bad table section");
      for (uint32_t i = 0; i < cnt; i++) {
        uint8_t elemType = 0;
        uint32_t mn = 0, mx = 0;
        if (!s.readByte(elemType) || !s.readLimits(mn, mx, 65536))
          return fail("bad table entry");
        out.tableInitial = mn;
      }
      break;
    }
    case 5: {  // Memory
      uint32_t cnt = 0;
      if (!s.readU32(cnt))
        return fail("bad memory section");
      for (uint32_t i = 0; i < cnt; i++) {
        uint32_t mn = 0, mx = 0;
        if (!s.readLimits(mn, mx, Memory::kSpecMaxPages))
          return fail("bad memory entry");
        out.hasMemory = true;
        out.memInitialPages = mn;
        out.memMaxPages = mx;
      }
      break;
    }
    case 6: {  // Global
      uint32_t cnt = 0;
      if (!s.readU32(cnt))
        return fail("bad global section");
      for (uint32_t i = 0; i < cnt; i++) {
        GlobalDef g;
        uint8_t mut = 0;
        if (!s.readValType(g.type) || !s.readByte(mut) || !s.readConstExpr(g.init, &g.initGlobal))
          return fail("bad global entry");
        g.mut = mut != 0;
        out.globals.push_back(g);
      }
      break;
    }
    case 7: {  // Export
      uint32_t cnt = 0;
      if (!s.readU32(cnt))
        return fail("bad export section");
      for (uint32_t i = 0; i < cnt; i++) {
        Export ex;
        if (!s.readStr(ex.name) || !s.readByte(ex.kind) || !s.readU32(ex.index))
          return fail("bad export entry");
        out.exports.push_back(std::move(ex));
      }
      break;
    }
    case 8: {  // Start
      uint32_t idx = 0;
      if (!s.readU32(idx))
        return fail("bad start section");
      out.startFunc = (int32_t)idx;
      break;
    }
    case 9: {  // Element
      uint32_t cnt = 0;
      if (!s.readU32(cnt))
        return fail("bad element section");
      for (uint32_t i = 0; i < cnt; i++) {
        uint32_t tableIdx = 0;
        Val offVal;
        uint32_t nfn = 0;
        if (!s.readU32(tableIdx) || !s.readConstExpr(offVal) || !s.readU32(nfn))
          return fail("bad element entry");
        ElemSeg seg;
        seg.offset = (uint32_t)offVal.u.i32;
        seg.funcIndices.resize(nfn);
        for (uint32_t j = 0; j < nfn; j++)
          if (!s.readU32(seg.funcIndices[j]))
            return fail("bad element func index");
        out.elemSegs.push_back(std::move(seg));
      }
      break;
    }
    case 10: {  // Code
      uint32_t cnt = 0;
      if (!s.readU32(cnt) || cnt != out.funcTypeIndices.size())
        return fail("bad code section count");
      out.funcs.resize(cnt);
      for (uint32_t i = 0; i < cnt; i++) {
        uint32_t bodySize = 0;
        if (!s.readU32(bodySize) || bodySize > s.n - s.pos)
          return fail("truncated code body");
        Reader b{s.p + s.pos, bodySize, 0};
        s.pos += bodySize;
        FuncBody& fb = out.funcs[i];
        fb.typeIdx = out.funcTypeIndices[i];
        uint32_t declCnt = 0;
        if (!b.readU32(declCnt))
          return fail("bad local decl count");
        for (uint32_t j = 0; j < declCnt; j++) {
          uint32_t nloc = 0;
          ValType vt;
          if (!b.readU32(nloc) || !b.readValType(vt) || fb.locals.size() + nloc > 65536)
            return fail("bad local decl");
          for (uint32_t k = 0; k < nloc; k++)
            fb.locals.push_back(vt);
        }
        fb.code.assign(b.p + b.pos, b.p + b.n);
      }
      break;
    }
    case 11: {  // Data
      uint32_t cnt = 0;
      if (!s.readU32(cnt))
        return fail("bad data section");
      for (uint32_t i = 0; i < cnt; i++) {
        uint32_t memIdx = 0;
        Val offVal;
        uint32_t dlen = 0;
        if (!s.readU32(memIdx) || !s.readConstExpr(offVal) || !s.readU32(dlen) || dlen > s.n - s.pos)
          return fail("bad data segment");
        DataSeg seg;
        seg.offset = (uint32_t)offVal.u.i32;
        seg.bytes.assign(s.p + s.pos, s.p + s.pos + dlen);
        s.pos += dlen;
        out.dataSegs.push_back(std::move(seg));
      }
      break;
    }
    default: return fail("unknown section id");
    }
  }
  // Compute canonical type indices for call_indirect structural type matching.
  out.canonType.resize(out.types.size());
  for (uint32_t i = 0; i < out.types.size(); i++) {
    out.canonType[i] = i;
    for (uint32_t j = 0; j < i; j++) {
      if (out.types[i] == out.types[j]) {
        out.canonType[i] = j;
        break;
      }
    }
  }
  return true;
}

inline bool validate(const uint8_t* data, size_t len) {
  Module m;
  return parseModule(data, len, m);
}

// ============================================================================
// Runtime Context & Host Helpers
// ============================================================================

enum TrapCode : int32_t {
  TRAP_NONE = 0,
  TRAP_UNREACHABLE = 1,
  TRAP_DIV_ZERO = 2,
  TRAP_INT_OVERFLOW = 3,
  TRAP_OOB_MEM = 4,
  TRAP_UNDEF_ELEM = 5,
  TRAP_INDIRECT_TYPE = 6,
  TRAP_INVALID_CONV = 7,
  TRAP_HOST_ERROR = 8,
};

inline const char* trapMessage(int32_t code) {
  switch (code) {
  case TRAP_UNREACHABLE: return "wasm trap: unreachable";
  case TRAP_DIV_ZERO: return "wasm trap: integer divide by zero";
  case TRAP_INT_OVERFLOW: return "wasm trap: integer overflow";
  case TRAP_OOB_MEM: return "wasm trap: out of bounds memory access";
  case TRAP_UNDEF_ELEM: return "wasm trap: undefined element";
  case TRAP_INDIRECT_TYPE: return "wasm trap: indirect call type mismatch";
  case TRAP_INVALID_CONV: return "wasm trap: invalid conversion to integer";
  case TRAP_HOST_ERROR: return "wasm trap: host function error";
  default: return "wasm trap";
  }
}

struct WasmCtx {
  uint8_t* memBase = nullptr;      // offset 0
  uint64_t memSize = 0;            // offset 8
  uint64_t* globals = nullptr;     // offset 16
  uint32_t* tableFuncs = nullptr;  // offset 24
  uint32_t* tableTypes = nullptr;  // offset 32
  uint32_t tableLen = 0;           // offset 40
  int32_t trap = 0;                // offset 44
  void* inst = nullptr;            // offset 48
  void** jitFns = nullptr;         // offset 56
  uint64_t* argBuf = nullptr;      // offset 64
};

static_assert(offsetof(WasmCtx, memBase) == 0, "WasmCtx layout");
static_assert(offsetof(WasmCtx, memSize) == 8, "WasmCtx layout");
static_assert(offsetof(WasmCtx, globals) == 16, "WasmCtx layout");
static_assert(offsetof(WasmCtx, tableFuncs) == 24, "WasmCtx layout");
static_assert(offsetof(WasmCtx, tableTypes) == 32, "WasmCtx layout");
static_assert(offsetof(WasmCtx, tableLen) == 40, "WasmCtx layout");
static_assert(offsetof(WasmCtx, trap) == 44, "WasmCtx layout");
static_assert(offsetof(WasmCtx, inst) == 48, "WasmCtx layout");
static_assert(offsetof(WasmCtx, jitFns) == 56, "WasmCtx layout");
static_assert(offsetof(WasmCtx, argBuf) == 64, "WasmCtx layout");

struct TrapFrame {
  jmp_buf env;
  TrapFrame* prev = nullptr;
};
static thread_local TrapFrame* gTrapFrame = nullptr;

class Instance;

extern "C" {

static void wasmTrap(WasmCtx* ctx, int32_t code) {
  if (ctx)
    ctx->trap = code;
  if (gTrapFrame)
    longjmp(gTrapFrame->env, code ? code : 1);
  std::abort();
}

static int32_t wasmMemGrow(WasmCtx* ctx, uint32_t delta);
static void wasmMemCopy(WasmCtx* ctx, uint32_t dst, uint32_t src, uint32_t len);
static void wasmMemFill(WasmCtx* ctx, uint32_t dst, uint32_t val, uint32_t len);
static uint64_t wasmHostCall(WasmCtx* ctx, uint32_t importIdx, uint32_t nargs);

// Trapping float-to-int conversions (WebAssembly 1.0 exact bounds)
static int32_t wasmTruncI32F32S(WasmCtx* ctx, float v) {
  if (std::isnan(v) || v >= 2147483648.0f || v < -2147483648.0f)
    wasmTrap(ctx, std::isnan(v) ? TRAP_INVALID_CONV : TRAP_INT_OVERFLOW);
  return (int32_t)v;
}
static uint32_t wasmTruncI32F32U(WasmCtx* ctx, float v) {
  if (std::isnan(v) || v >= 4294967296.0f || v <= -1.0f)
    wasmTrap(ctx, std::isnan(v) ? TRAP_INVALID_CONV : TRAP_INT_OVERFLOW);
  return (uint32_t)v;
}
static int32_t wasmTruncI32F64S(WasmCtx* ctx, double v) {
  if (std::isnan(v) || v >= 2147483648.0 || v <= -2147483649.0)
    wasmTrap(ctx, std::isnan(v) ? TRAP_INVALID_CONV : TRAP_INT_OVERFLOW);
  return (int32_t)v;
}
static uint32_t wasmTruncI32F64U(WasmCtx* ctx, double v) {
  if (std::isnan(v) || v >= 4294967296.0 || v <= -1.0)
    wasmTrap(ctx, std::isnan(v) ? TRAP_INVALID_CONV : TRAP_INT_OVERFLOW);
  return (uint32_t)v;
}
static int64_t wasmTruncI64F32S(WasmCtx* ctx, float v) {
  if (std::isnan(v) || v >= 9223372036854775808.0f || v < -9223372036854775808.0f)
    wasmTrap(ctx, std::isnan(v) ? TRAP_INVALID_CONV : TRAP_INT_OVERFLOW);
  return (int64_t)v;
}
static uint64_t wasmTruncI64F32U(WasmCtx* ctx, float v) {
  if (std::isnan(v) || v >= 18446744073709551616.0f || v <= -1.0f)
    wasmTrap(ctx, std::isnan(v) ? TRAP_INVALID_CONV : TRAP_INT_OVERFLOW);
  return (uint64_t)v;
}
static int64_t wasmTruncI64F64S(WasmCtx* ctx, double v) {
  if (std::isnan(v) || v >= 9223372036854775808.0 || v < -9223372036854775808.0)
    wasmTrap(ctx, std::isnan(v) ? TRAP_INVALID_CONV : TRAP_INT_OVERFLOW);
  return (int64_t)v;
}
static uint64_t wasmTruncI64F64U(WasmCtx* ctx, double v) {
  if (std::isnan(v) || v >= 18446744073709551616.0 || v <= -1.0)
    wasmTrap(ctx, std::isnan(v) ? TRAP_INVALID_CONV : TRAP_INT_OVERFLOW);
  return (uint64_t)v;
}

// Saturating float-to-int conversions (0xFC 0..7)
static int32_t wasmTruncSatI32F32S(float v) {
  if (std::isnan(v))
    return 0;
  if (v >= 2147483648.0f)
    return INT32_MAX;
  if (v <= -2147483648.0f)
    return INT32_MIN;
  return (int32_t)v;
}
static uint32_t wasmTruncSatI32F32U(float v) {
  if (std::isnan(v) || v <= 0.0f)
    return 0;
  if (v >= 4294967296.0f)
    return UINT32_MAX;
  return (uint32_t)v;
}
static int32_t wasmTruncSatI32F64S(double v) {
  if (std::isnan(v))
    return 0;
  if (v >= 2147483647.0)
    return INT32_MAX;
  if (v <= -2147483648.0)
    return INT32_MIN;
  return (int32_t)v;
}
static uint32_t wasmTruncSatI32F64U(double v) {
  if (std::isnan(v) || v <= 0.0)
    return 0;
  if (v >= 4294967295.0)
    return UINT32_MAX;
  return (uint32_t)v;
}
static int64_t wasmTruncSatI64F32S(float v) {
  if (std::isnan(v))
    return 0;
  if (v >= 9223372036854775808.0f)
    return INT64_MAX;
  if (v <= -9223372036854775808.0f)
    return INT64_MIN;
  return (int64_t)v;
}
static uint64_t wasmTruncSatI64F32U(float v) {
  if (std::isnan(v) || v <= 0.0f)
    return 0;
  if (v >= 18446744073709551616.0f)
    return UINT64_MAX;
  return (uint64_t)v;
}
static int64_t wasmTruncSatI64F64S(double v) {
  if (std::isnan(v))
    return 0;
  if (v >= 9223372036854775808.0)
    return INT64_MAX;
  if (v <= -9223372036854775808.0)
    return INT64_MIN;
  return (int64_t)v;
}
static uint64_t wasmTruncSatI64F64U(double v) {
  if (std::isnan(v) || v <= 0.0)
    return 0;
  if (v >= 18446744073709551616.0)
    return UINT64_MAX;
  return (uint64_t)v;
}

}  // extern "C"

enum HostId : u32 {
  H_TRAP = 0,
  H_MEM_GROW,
  H_MEM_COPY,
  H_MEM_FILL,
  H_HOST_CALL,
  H_TRUNC_I32_F32_S,
  H_TRUNC_I32_F32_U,
  H_TRUNC_I32_F64_S,
  H_TRUNC_I32_F64_U,
  H_TRUNC_I64_F32_S,
  H_TRUNC_I64_F32_U,
  H_TRUNC_I64_F64_S,
  H_TRUNC_I64_F64_U,
  H_TRUNC_SAT_I32_F32_S,
  H_TRUNC_SAT_I32_F32_U,
  H_TRUNC_SAT_I32_F64_S,
  H_TRUNC_SAT_I32_F64_U,
  H_TRUNC_SAT_I64_F32_S,
  H_TRUNC_SAT_I64_F32_U,
  H_TRUNC_SAT_I64_F64_S,
  H_TRUNC_SAT_I64_F64_U,
  H_COUNT
};

static const VmHostDesc kHostDescs[H_COUNT] = {
    {"__wasm_trap", (void*)wasmTrap, IT_VOID, 2, {IT_W, IT_W}},
    {"__wasm_mem_grow", (void*)wasmMemGrow, IT_W, 2, {IT_W, IT_W}},
    {"__wasm_mem_copy", (void*)wasmMemCopy, IT_VOID, 4, {IT_W, IT_W, IT_W, IT_W}},
    {"__wasm_mem_fill", (void*)wasmMemFill, IT_VOID, 4, {IT_W, IT_W, IT_W, IT_W}},
    {"__wasm_host_call", (void*)wasmHostCall, IT_W, 3, {IT_W, IT_W, IT_W}},
    {"__wasm_trunc_i32_f32_s", (void*)wasmTruncI32F32S, IT_W, 2, {IT_W, IT_F32}},
    {"__wasm_trunc_i32_f32_u", (void*)wasmTruncI32F32U, IT_W, 2, {IT_W, IT_F32}},
    {"__wasm_trunc_i32_f64_s", (void*)wasmTruncI32F64S, IT_W, 2, {IT_W, IT_F64}},
    {"__wasm_trunc_i32_f64_u", (void*)wasmTruncI32F64U, IT_W, 2, {IT_W, IT_F64}},
    {"__wasm_trunc_i64_f32_s", (void*)wasmTruncI64F32S, IT_W, 2, {IT_W, IT_F32}},
    {"__wasm_trunc_i64_f32_u", (void*)wasmTruncI64F32U, IT_W, 2, {IT_W, IT_F32}},
    {"__wasm_trunc_i64_f64_s", (void*)wasmTruncI64F64S, IT_W, 2, {IT_W, IT_F64}},
    {"__wasm_trunc_i64_f64_u", (void*)wasmTruncI64F64U, IT_W, 2, {IT_W, IT_F64}},
    {"__wasm_trunc_sat_i32_f32_s", (void*)wasmTruncSatI32F32S, IT_W, 1, {IT_F32}, true},
    {"__wasm_trunc_sat_i32_f32_u", (void*)wasmTruncSatI32F32U, IT_W, 1, {IT_F32}, true},
    {"__wasm_trunc_sat_i32_f64_s", (void*)wasmTruncSatI32F64S, IT_W, 1, {IT_F64}, true},
    {"__wasm_trunc_sat_i32_f64_u", (void*)wasmTruncSatI32F64U, IT_W, 1, {IT_F64}, true},
    {"__wasm_trunc_sat_i64_f32_s", (void*)wasmTruncSatI64F32S, IT_W, 1, {IT_F32}, true},
    {"__wasm_trunc_sat_i64_f32_u", (void*)wasmTruncSatI64F32U, IT_W, 1, {IT_F32}, true},
    {"__wasm_trunc_sat_i64_f64_s", (void*)wasmTruncSatI64F64S, IT_W, 1, {IT_F64}, true},
    {"__wasm_trunc_sat_i64_f64_u", (void*)wasmTruncSatI64F64U, IT_W, 1, {IT_F64}, true},
};

// ============================================================================
// WebAssembly 1.0 -> rivr SSA IR Compiler
// ============================================================================

struct CompiledModule {
  JitImage img;
  Obj obj;
  uint32_t numImportedFuncs = 0;
  std::vector<uint32_t> funcTypeIds;  // all functions (imported + defined) -> typeIdx
  std::vector<void*> jitFns;          // native function pointers (Wasm ABI)
  std::vector<void*> entryFns;        // trampoline pointers: void(WasmCtx*, uint64_t* args, uint64_t* res)
};

using EntryFn = void (*)(WasmCtx*, uint64_t*, uint64_t*);

static u8 wasmToIrTy(ValType t) {
  switch (t) {
  case ValType::I32: return IT_W;
  case ValType::I64: return IT_W;
  case ValType::F32: return IT_F32;
  case ValType::F64: return IT_F64;
  }
  return IT_W;
}

static u32 wasmSlotSize(ValType t) { return (t == ValType::I32 || t == ValType::F32) ? 4 : 8; }

struct WasmCompiler {
  const Module& mod;
  IRModule M;
  Vec<JitSym> syms;
  u32 hostCache[H_COUNT];
  std::vector<uint32_t> irFuncIdx;    // wasm func_idx -> IRFunc index
  std::vector<uint32_t> funcTypeIds;  // wasm func_idx -> mod.types index
  std::vector<uint32_t> typeSigIdx;   // mod.types index -> M.sigs index
  uint32_t numImportedFuncs = 0;

  explicit WasmCompiler(const Module& m) : mod(m) {
    for (u32 i = 0; i < H_COUNT; i++)
      hostCache[i] = UINT32_MAX;
  }

  u32 hostFn(HostId id) { return vmGetHost(M, syms, kHostDescs, hostCache, id); }

  static Inst* emit(IRFunc* f, Block* b, Op op, u8 ty) { return f->emitEnd(b, op, ty, IRFunc::zeroLoc); }
  static Inst* emit(IRFunc* f, Block* b, Op op, u8 ty, Inst* a) { return f->emitEnd(b, op, ty, IRFunc::zeroLoc, a); }
  static Inst* emit(IRFunc* f, Block* b, Op op, u8 ty, Inst* a, Inst* y) {
    return f->emitEnd(b, op, ty, IRFunc::zeroLoc, a, y);
  }
  static Inst* emit(IRFunc* f, Block* b, Op op, u8 ty, Inst* a, Inst* y, Inst* z) {
    return f->emitEnd(b, op, ty, IRFunc::zeroLoc, a, y, z);
  }
  static Inst* emit(IRFunc* f, Block* b, Op op, u8 ty, Inst* a, Inst* y, Inst* z, Inst* w) {
    Inst* i = f->emitEnd(b, op, ty, IRFunc::zeroLoc, a, y, z);
    addArg(i, w);
    return i;
  }
  static Block* newBlk(IRFunc* f) { return f->newBlock(nullptr); }
  static void link(Block* from, Block* to) { irAddEdge(from, to); }
  static void br(IRFunc* f, Block* from, Block* to) { irEmitBr(f, from, to, IRFunc::zeroLoc); }
  static void condBr(IRFunc* f, Block* from, Inst* cond, Block* t, Block* e) {
    irEmitCondBr(f, from, cond, t, e, IRFunc::zeroLoc);
  }

  static Inst* cnst(IRFunc* f, Block* b, i64 v, u8 ty = IT_W) { return f->emitConstEnd(b, v, ty); }

  static Inst* zext32(IRFunc* f, Block* b, Inst* x) {
    Inst* z = emit(f, b, Op::ZExt, IT_W, x);
    z->imm = 32;
    return z;
  }
  static Inst* sext32(IRFunc* f, Block* b, Inst* x) {
    Inst* s = emit(f, b, Op::SExt, IT_W, x);
    s->imm = 32;
    return s;
  }

  static Inst* loadField(IRFunc* f, Block* b, Inst* base, i64 off, u32 sz, u8 ty = IT_W, bool sgn = false) {
    Inst* ptr = off ? emit(f, b, Op::Add, IT_W, base, cnst(f, b, off)) : base;
    Inst* ld = emit(f, b, Op::Load, ty, ptr);
    ld->size = sz;
    ld->sign = sgn;
    return ld;
  }

  static void storeField(IRFunc* f, Block* b, Inst* base, i64 off, Inst* val, u32 sz) {
    Inst* ptr = off ? emit(f, b, Op::Add, IT_W, base, cnst(f, b, off)) : base;
    Inst* st = emit(f, b, Op::Store, IT_VOID, ptr, val);
    st->size = sz;
  }

  static Inst* slotAddr(IRFunc* f, Block* b, u32 slot) {
    Inst* s = emit(f, b, Op::Slot, IT_W);
    s->imm = slot;
    return s;
  }

  static u32 addSlot(IRFunc* f, u32 sz) {
    u32 idx = f->slots.n;
    f->slots.push(Slot{sz, sz});
    return idx;
  }

  void emitTrap(IRFunc* f, Block* b, Inst* ctx, TrapCode code) {
    Inst* call = emit(f, b, Op::Call, IT_VOID, ctx, cnst(f, b, code));
    call->imm = hostFn(H_TRAP);
    if (f->retVal)
      emit(f, b, Op::Ret, IT_VOID, cnst(f, b, 0, f->retTy));
    else
      emit(f, b, Op::Ret, IT_VOID);
  }

  void emitCondTrap(IRFunc* f, Block*& cur, Inst* ctx, Inst* cond, TrapCode code) {
    Block* trapB = newBlk(f);
    Block* okB = newBlk(f);
    condBr(f, cur, cond, trapB, okB);
    emitTrap(f, trapB, ctx, code);
    cur = okB;
  }

  // Build IRFunc wrapper for an imported host function
  void compileImportWrapper(uint32_t importIdx, uint32_t typeIdx, IRFunc* f) {
    const FuncType& ft = mod.types[typeIdx];
    Block* b = newBlk(f);
    Inst* ctx = emit(f, b, Op::Arg, IT_W);
    ctx->imm = 0;
    Inst* buf = loadField(f, b, ctx, offsetof(WasmCtx, argBuf), 8);
    for (uint32_t k = 0; k < ft.params.size(); k++) {
      u8 ty = wasmToIrTy(ft.params[k]);
      Inst* a = emit(f, b, Op::Arg, ty);
      a->imm = k + 1;
      Inst* raw = a;
      if (ft.params[k] == ValType::F32) {
        raw = emit(f, b, Op::Bitcast, IT_W, a);
        raw = zext32(f, b, raw);
      } else if (ft.params[k] == ValType::F64) {
        raw = emit(f, b, Op::Bitcast, IT_W, a);
      } else if (ft.params[k] == ValType::I32) {
        raw = zext32(f, b, a);
      }
      storeField(f, b, buf, (i64)k * 8, raw, 8);
    }
    Inst* call = emit(f, b, Op::Call, IT_W, ctx, cnst(f, b, importIdx), cnst(f, b, (i64)ft.params.size()));
    call->imm = hostFn(H_HOST_CALL);
    if (ft.results.empty()) {
      emit(f, b, Op::Ret, IT_VOID);
    } else {
      ValType rt = ft.results[0];
      Inst* rv = call;
      if (rt == ValType::F32)
        rv = emit(f, b, Op::Bitcast, IT_F32, zext32(f, b, call));
      else if (rt == ValType::F64)
        rv = emit(f, b, Op::Bitcast, IT_F64, call);
      else if (rt == ValType::I32)
        rv = zext32(f, b, call);
      emit(f, b, Op::Ret, IT_VOID, rv);
    }
  }

  // Build C-callable entry trampoline: void entry(WasmCtx* ctx, uint64_t* args, uint64_t* res)
  void compileEntryTrampoline(uint32_t wasmFnIdx, IRFunc* ef) {
    const FuncType& ft = mod.types[funcTypeIds[wasmFnIdx]];
    Block* b = newBlk(ef);
    Inst* ctx = emit(ef, b, Op::Arg, IT_W);
    ctx->imm = 0;
    Inst* argsPtr = emit(ef, b, Op::Arg, IT_W);
    argsPtr->imm = 1;
    Inst* resPtr = emit(ef, b, Op::Arg, IT_W);
    resPtr->imm = 2;

    std::vector<Inst*> callArgs;
    callArgs.reserve(1 + ft.params.size());
    callArgs.push_back(ctx);
    for (uint32_t k = 0; k < ft.params.size(); k++) {
      Inst* raw = loadField(ef, b, argsPtr, (i64)k * 8, 8);
      Inst* v = raw;
      if (ft.params[k] == ValType::F32)
        v = emit(ef, b, Op::Bitcast, IT_F32, zext32(ef, b, raw));
      else if (ft.params[k] == ValType::F64)
        v = emit(ef, b, Op::Bitcast, IT_F64, raw);
      else if (ft.params[k] == ValType::I32)
        v = zext32(ef, b, raw);
      callArgs.push_back(v);
    }
    u8 retIr = ft.results.empty() ? (u8)IT_VOID : wasmToIrTy(ft.results[0]);
    Inst* call = emit(ef, b, Op::Call, retIr);
    call->imm = irFuncIdx[wasmFnIdx];
    for (Inst* a : callArgs)
      addArg(call, a);
    if (!ft.results.empty()) {
      Inst* out = call;
      ValType rt = ft.results[0];
      if (rt == ValType::F32)
        out = zext32(ef, b, emit(ef, b, Op::Bitcast, IT_W, call));
      else if (rt == ValType::F64)
        out = emit(ef, b, Op::Bitcast, IT_W, call);
      else if (rt == ValType::I32)
        out = zext32(ef, b, call);
      storeField(ef, b, resPtr, 0, out, 8);
    }
    emit(ef, b, Op::Ret, IT_VOID);
  }

  struct CtrlFrame {
    uint8_t kind = 0;  // 0=func, 1=block, 2=loop, 3=if
    bool hasResult = false;
    ValType resTy = ValType::I32;
    u32 resSlot = UINT32_MAX;
    Block* breakBlk = nullptr;
    Block* endBlk = nullptr;
    Block* elseBlk = nullptr;
    size_t stackHeight = 0;
    bool unreachable = false;
  };

  bool compileFunc(uint32_t defIdx, IRFunc* f, std::string& err) {
    const FuncBody& fb = mod.funcs[defIdx];
    const FuncType& ft = mod.types[fb.typeIdx];
    Block* cur = newBlk(f);
    Inst* ctx = emit(f, cur, Op::Arg, IT_W);
    ctx->imm = 0;

    // Create stack slots for params + declared locals (rivr SROA promotes them to SSA registers)
    std::vector<ValType> localTypes;
    std::vector<u32> localSlots;
    for (uint32_t i = 0; i < ft.params.size(); i++) {
      ValType lt = ft.params[i];
      localTypes.push_back(lt);
      u32 sl = addSlot(f, wasmSlotSize(lt));
      localSlots.push_back(sl);
      Inst* a = emit(f, cur, Op::Arg, wasmToIrTy(lt));
      a->imm = i + 1;
      if (lt == ValType::I32)
        a = zext32(f, cur, a);
      storeField(f, cur, slotAddr(f, cur, sl), 0, a, wasmSlotSize(lt));
    }
    for (uint32_t i = 0; i < fb.locals.size(); i++) {
      ValType lt = fb.locals[i];
      localTypes.push_back(lt);
      u32 sl = addSlot(f, wasmSlotSize(lt));
      localSlots.push_back(sl);
      Inst* z = cnst(f, cur, 0, wasmToIrTy(lt));
      storeField(f, cur, slotAddr(f, cur, sl), 0, z, wasmSlotSize(lt));
    }

    // Value stack holds (Inst*, ValType)
    std::vector<std::pair<Inst*, ValType>> vstack;
    std::vector<CtrlFrame> cstack;

    // Function top-level frame
    CtrlFrame root;
    root.kind = 0;
    root.hasResult = !ft.results.empty();
    if (root.hasResult) {
      root.resTy = ft.results[0];
      root.resSlot = addSlot(f, wasmSlotSize(root.resTy));
    }
    root.endBlk = newBlk(f);
    root.breakBlk = root.endBlk;
    root.stackHeight = 0;
    cstack.push_back(root);

    auto isDead = [&]() -> bool { return cstack.back().unreachable; };
    auto pop = [&]() -> std::pair<Inst*, ValType> {
      if (vstack.size() <= cstack.back().stackHeight)
        return {cnst(f, cur, 0), ValType::I32};
      auto v = vstack.back();
      vstack.pop_back();
      return v;
    };
    auto push = [&](Inst* v, ValType t) { vstack.push_back({v, t}); };

    auto branchTo = [&](uint32_t depth) {
      CtrlFrame& target = cstack[cstack.size() - 1 - depth];
      if (target.kind != 2 && target.hasResult) {
        auto v = pop();
        storeField(f, cur, slotAddr(f, cur, target.resSlot), 0, v.first, wasmSlotSize(target.resTy));
      }
      br(f, cur, target.breakBlk);
    };

    auto readBlockType = [&](Reader& r, bool& hasRes, ValType& resTy) -> bool {
      uint8_t bt = 0;
      if (!r.readByte(bt))
        return false;
      if (bt == 0x40) {
        hasRes = false;
        return true;
      }
      if (bt == 0x7F || bt == 0x7E || bt == 0x7D || bt == 0x7C) {
        hasRes = true;
        resTy = (ValType)bt;
        return true;
      }
      return false;
    };

    auto emitMemAddr = [&](uint32_t offset, uint32_t accessSize) -> Inst* {
      auto base = pop();
      Inst* base64 = zext32(f, cur, base.first);
      Inst* eff = offset ? emit(f, cur, Op::Add, IT_W, base64, cnst(f, cur, offset)) : base64;
      Inst* end = emit(f, cur, Op::Add, IT_W, eff, cnst(f, cur, accessSize));
      Inst* memSz = loadField(f, cur, ctx, offsetof(WasmCtx, memSize), 8);
      // Since eff <= 0xffffffff + 0xffffffff < 2^33 and accessSize <= 8, end never overflows u64.
      Inst* oob = emit(f, cur, Op::LtU, IT_W, memSz, end);
      emitCondTrap(f, cur, ctx, oob, TRAP_OOB_MEM);
      Inst* memBase = loadField(f, cur, ctx, offsetof(WasmCtx, memBase), 8);
      return emit(f, cur, Op::Add, IT_W, memBase, eff);
    };

    Reader r{fb.code.data(), fb.code.size(), 0};
    while (!r.eof() && !cstack.empty()) {
      uint8_t op = 0;
      if (!r.readByte(op))
        break;

      // Handle control flow structure even when unreachable (for proper nesting!)
      if (op == 0x02 || op == 0x03 || op == 0x04) {  // block, loop, if
        bool hasRes = false;
        ValType resTy = ValType::I32;
        if (!readBlockType(r, hasRes, resTy)) {
          err = "invalid block type";
          return false;
        }
        CtrlFrame cf;
        cf.kind = (op == 0x02) ? 1 : (op == 0x03) ? 2
                                                  : 3;
        cf.hasResult = hasRes;
        cf.resTy = resTy;
        if (hasRes)
          cf.resSlot = addSlot(f, wasmSlotSize(resTy));
        cf.endBlk = newBlk(f);

        if (isDead()) {
          cf.unreachable = true;
          cf.breakBlk = (cf.kind == 2) ? newBlk(f) : cf.endBlk;
          cf.stackHeight = vstack.size();
          cstack.push_back(cf);
          continue;
        }

        if (cf.kind == 1) {  // block
          cf.breakBlk = cf.endBlk;
          cf.stackHeight = vstack.size();
          cstack.push_back(cf);
        } else if (cf.kind == 2) {  // loop
          Block* hdr = newBlk(f);
          br(f, cur, hdr);
          cur = hdr;
          cf.breakBlk = hdr;
          cf.stackHeight = vstack.size();
          cstack.push_back(cf);
        } else {  // if
          auto cond = pop();
          Inst* c32 = zext32(f, cur, cond.first);
          Inst* nz = emit(f, cur, Op::Ne, IT_W, c32, cnst(f, cur, 0));
          Block* thenB = newBlk(f);
          Block* elseB = newBlk(f);
          condBr(f, cur, nz, thenB, elseB);
          cur = thenB;
          cf.breakBlk = cf.endBlk;
          cf.elseBlk = elseB;
          cf.stackHeight = vstack.size();
          cstack.push_back(cf);
        }
        continue;
      }

      if (op == 0x05) {  // else
        CtrlFrame& cf = cstack.back();
        if (cf.kind != 3) {
          err = "else without if";
          return false;
        }
        if (!cf.unreachable) {
          if (cf.hasResult) {
            auto v = pop();
            storeField(f, cur, slotAddr(f, cur, cf.resSlot), 0, v.first, wasmSlotSize(cf.resTy));
          }
          br(f, cur, cf.endBlk);
        }
        vstack.resize(cf.stackHeight);
        bool parentDead = cstack.size() >= 2 && cstack[cstack.size() - 2].unreachable;
        if (!parentDead) {
          cur = cf.elseBlk;
          cf.elseBlk = nullptr;
          cf.unreachable = false;
        }
        continue;
      }

      if (op == 0x0B) {  // end
        CtrlFrame cf = cstack.back();
        if (!cf.unreachable) {
          if (cf.hasResult) {
            auto v = pop();
            storeField(f, cur, slotAddr(f, cur, cf.resSlot), 0, v.first, wasmSlotSize(cf.resTy));
          }
          br(f, cur, cf.endBlk);
        }
        cstack.pop_back();
        if (cf.kind == 3 && cf.elseBlk) {
          // if without else: else falls straight to endBlk
          br(f, cf.elseBlk, cf.endBlk);
        }
        vstack.resize(cf.stackHeight);
        if (cstack.empty()) {
          // End of function
          cur = cf.endBlk;
          if (cf.hasResult) {
            Inst* rv = loadField(f, cur, slotAddr(f, cur, cf.resSlot), 0, wasmSlotSize(cf.resTy), wasmToIrTy(cf.resTy));
            emit(f, cur, Op::Ret, IT_VOID, rv);
          } else {
            emit(f, cur, Op::Ret, IT_VOID);
          }
          break;
        }
        if (!cstack.back().unreachable && cf.endBlk->preds.n > 0) {
          cur = cf.endBlk;
          if (cf.hasResult) {
            Inst* rv = loadField(f, cur, slotAddr(f, cur, cf.resSlot), 0, wasmSlotSize(cf.resTy), wasmToIrTy(cf.resTy));
            push(rv, cf.resTy);
          }
        } else {
          // Unreachable after end if no predecessor reached endBlk
          cstack.back().unreachable = true;
          cur = nullptr;
        }
        continue;
      }

      // Skip operands cleanly if currently in unreachable code
      if (isDead()) {
        uint32_t u = 0;
        int32_t i32 = 0;
        int64_t i64 = 0;
        float fv = 0;
        double dv = 0;
        if (op == 0x0C || op == 0x0D || op == 0x10 || op == 0x20 || op == 0x21 || op == 0x22 || op == 0x23 || op == 0x24) {
          if (!r.readU32(u))
            return false;
        } else if (op == 0x0E) {
          uint32_t cnt = 0;
          if (!r.readU32(cnt))
            return false;
          for (uint32_t k = 0; k <= cnt; k++)
            if (!r.readU32(u))
              return false;
        } else if (op == 0x11) {
          uint32_t t = 0;
          uint8_t z = 0;
          if (!r.readU32(t) || !r.readByte(z))
            return false;
        } else if (op >= 0x28 && op <= 0x3E) {
          uint32_t a = 0, o = 0;
          if (!r.readU32(a) || !r.readU32(o))
            return false;
        } else if (op == 0x3F || op == 0x40) {
          uint8_t z = 0;
          if (!r.readByte(z))
            return false;
        } else if (op == 0x41) {
          if (!r.readI32(i32))
            return false;
        } else if (op == 0x42) {
          if (!r.readI64(i64))
            return false;
        } else if (op == 0x43) {
          if (!r.readF32(fv))
            return false;
        } else if (op == 0x44) {
          if (!r.readF64(dv))
            return false;
        } else if (op == 0xFC) {
          uint32_t sub = 0;
          if (!r.readU32(sub))
            return false;
          if (sub == 10) {
            uint8_t z1 = 0, z2 = 0;
            if (!r.readByte(z1) || !r.readByte(z2))
              return false;
          } else if (sub == 11) {
            uint8_t z1 = 0;
            if (!r.readByte(z1))
              return false;
          }
        }
        continue;
      }

      switch (op) {
      case 0x00:  // unreachable
        emitTrap(f, cur, ctx, TRAP_UNREACHABLE);
        cstack.back().unreachable = true;
        cur = nullptr;
        break;
      case 0x01: break;  // nop

      case 0x0C: {  // br
        uint32_t depth = 0;
        if (!r.readU32(depth) || depth >= cstack.size()) {
          err = "bad br depth";
          return false;
        }
        branchTo(depth);
        cstack.back().unreachable = true;
        cur = nullptr;
        break;
      }
      case 0x0D: {  // br_if
        uint32_t depth = 0;
        if (!r.readU32(depth) || depth >= cstack.size()) {
          err = "bad br_if depth";
          return false;
        }
        auto cond = pop();
        Inst* nz = emit(f, cur, Op::Ne, IT_W, zext32(f, cur, cond.first), cnst(f, cur, 0));
        Block* takenB = newBlk(f);
        Block* fallB = newBlk(f);
        condBr(f, cur, nz, takenB, fallB);
        CtrlFrame& target = cstack[cstack.size() - 1 - depth];
        if (target.kind != 2 && target.hasResult && vstack.size() > cstack.back().stackHeight)
          storeField(f, takenB, slotAddr(f, takenB, target.resSlot), 0, vstack.back().first, wasmSlotSize(target.resTy));
        br(f, takenB, target.breakBlk);
        cur = fallB;
        break;
      }
      case 0x0E: {  // br_table
        uint32_t cnt = 0;
        if (!r.readU32(cnt))
          return false;
        std::vector<uint32_t> targets(cnt);
        for (uint32_t k = 0; k < cnt; k++)
          if (!r.readU32(targets[k]) || targets[k] >= cstack.size())
            return false;
        uint32_t defDepth = 0;
        if (!r.readU32(defDepth) || defDepth >= cstack.size())
          return false;

        auto idx = pop();
        Inst* idx32 = zext32(f, cur, idx.first);
        // Save value if any target takes a result
        CtrlFrame& defTgt = cstack[cstack.size() - 1 - defDepth];
        Inst* val = nullptr;
        if (defTgt.kind != 2 && defTgt.hasResult)
          val = pop().first;

        auto makeCaseBlk = [&](uint32_t d) -> Block* {
          CtrlFrame& t = cstack[cstack.size() - 1 - d];
          if (t.kind != 2 && t.hasResult && val) {
            Block* b = newBlk(f);
            storeField(f, b, slotAddr(f, b, t.resSlot), 0, val, wasmSlotSize(t.resTy));
            br(f, b, t.breakBlk);
            return b;
          }
          return t.breakBlk;
        };

        Block* defBlk = makeCaseBlk(defDepth);
        if (cnt == 0) {
          br(f, cur, defBlk);
        } else {
          std::vector<Inst*> ks(cnt);
          for (uint32_t k = 0; k < cnt; k++)
            ks[k] = cnst(f, cur, (i64)k);
          Inst* sw = emit(f, cur, Op::Switch, IT_VOID, idx32);
          link(cur, defBlk);
          for (uint32_t k = 0; k < cnt; k++) {
            addArg(sw, ks[k]);
            link(cur, makeCaseBlk(targets[k]));
          }
        }
        cstack.back().unreachable = true;
        cur = nullptr;
        break;
      }
      case 0x0F: {  // return
        if (cstack[0].hasResult) {
          auto v = pop();
          emit(f, cur, Op::Ret, IT_VOID, v.first);
        } else {
          emit(f, cur, Op::Ret, IT_VOID);
        }
        cstack.back().unreachable = true;
        cur = nullptr;
        break;
      }
      case 0x10: {  // call
        uint32_t fidx = 0;
        if (!r.readU32(fidx) || fidx >= irFuncIdx.size()) {
          err = "bad call func index";
          return false;
        }
        const FuncType& cft = mod.types[funcTypeIds[fidx]];
        std::vector<Inst*> args(cft.params.size());
        for (size_t k = cft.params.size(); k-- > 0;)
          args[k] = pop().first;
        u8 retIr = cft.results.empty() ? (u8)IT_VOID : wasmToIrTy(cft.results[0]);
        Inst* call = emit(f, cur, Op::Call, retIr);
        call->imm = irFuncIdx[fidx];
        addArg(call, ctx);
        for (Inst* a : args)
          addArg(call, a);
        if (!cft.results.empty())
          push(call, cft.results[0]);
        break;
      }
      case 0x11: {  // call_indirect
        uint32_t typeIdx = 0;
        uint8_t tbl = 0;
        if (!r.readU32(typeIdx) || !r.readByte(tbl) || typeIdx >= mod.types.size()) {
          err = "bad call_indirect";
          return false;
        }
        const FuncType& cft = mod.types[typeIdx];
        auto elemIdx = pop();
        std::vector<Inst*> args(cft.params.size());
        for (size_t k = cft.params.size(); k-- > 0;)
          args[k] = pop().first;

        Inst* idx64 = zext32(f, cur, elemIdx.first);
        Inst* tlen = loadField(f, cur, ctx, offsetof(WasmCtx, tableLen), 4);
        Inst* oob = emit(f, cur, Op::LeU, IT_W, tlen, idx64);
        emitCondTrap(f, cur, ctx, oob, TRAP_UNDEF_ELEM);

        Inst* off4 = emit(f, cur, Op::Shl, IT_W, idx64, cnst(f, cur, 2));
        Inst* tfuncs = loadField(f, cur, ctx, offsetof(WasmCtx, tableFuncs), 8);
        Inst* fnIdx = loadField(f, cur, emit(f, cur, Op::Add, IT_W, tfuncs, off4), 0, 4);
        Inst* isNull = emit(f, cur, Op::Eq, IT_W, fnIdx, cnst(f, cur, 0xffffffffu));
        emitCondTrap(f, cur, ctx, isNull, TRAP_UNDEF_ELEM);

        Inst* ttypes = loadField(f, cur, ctx, offsetof(WasmCtx, tableTypes), 8);
        Inst* actualTy = loadField(f, cur, emit(f, cur, Op::Add, IT_W, ttypes, off4), 0, 4);
        Inst* badTy = emit(f, cur, Op::Ne, IT_W, actualTy, cnst(f, cur, mod.canonType[typeIdx]));
        emitCondTrap(f, cur, ctx, badTy, TRAP_INDIRECT_TYPE);

        Inst* jitFns = loadField(f, cur, ctx, offsetof(WasmCtx, jitFns), 8);
        Inst* fnOff = emit(f, cur, Op::Shl, IT_W, fnIdx, cnst(f, cur, 3));
        Inst* fnPtr = loadField(f, cur, emit(f, cur, Op::Add, IT_W, jitFns, fnOff), 0, 8);

        u8 retIr = cft.results.empty() ? (u8)IT_VOID : wasmToIrTy(cft.results[0]);
        Inst* call = emit(f, cur, Op::CallInd, retIr, fnPtr, ctx);
        call->imm = typeSigIdx[typeIdx];
        for (Inst* a : args)
          addArg(call, a);
        if (!cft.results.empty())
          push(call, cft.results[0]);
        break;
      }

      case 0x1A: pop(); break;  // drop
      case 0x1B: {              // select
        auto c = pop();
        auto b = pop();
        auto a = pop();
        Inst* nz = emit(f, cur, Op::Ne, IT_W, zext32(f, cur, c.first), cnst(f, cur, 0));
        if (a.second == ValType::F32 || a.second == ValType::F64) {
          // Select on floats via conditional branch (portable across all targets)
          u32 sl = addSlot(f, wasmSlotSize(a.second));
          Block* tb = newBlk(f);
          Block* fb = newBlk(f);
          Block* mb = newBlk(f);
          condBr(f, cur, nz, tb, fb);
          storeField(f, tb, slotAddr(f, tb, sl), 0, a.first, wasmSlotSize(a.second));
          br(f, tb, mb);
          storeField(f, fb, slotAddr(f, fb, sl), 0, b.first, wasmSlotSize(b.second));
          br(f, fb, mb);
          cur = mb;
          push(loadField(f, cur, slotAddr(f, cur, sl), 0, wasmSlotSize(a.second), wasmToIrTy(a.second)), a.second);
        } else {
          Inst* s = emit(f, cur, Op::Select, IT_W, nz, a.first, b.first);
          push(s, a.second);
        }
        break;
      }

      case 0x20: {  // local.get
        uint32_t idx = 0;
        if (!r.readU32(idx) || idx >= localSlots.size())
          return false;
        ValType lt = localTypes[idx];
        Inst* v = loadField(f, cur, slotAddr(f, cur, localSlots[idx]), 0, wasmSlotSize(lt), wasmToIrTy(lt));
        push(v, lt);
        break;
      }
      case 0x21: {  // local.set
        uint32_t idx = 0;
        if (!r.readU32(idx) || idx >= localSlots.size())
          return false;
        auto v = pop();
        storeField(f, cur, slotAddr(f, cur, localSlots[idx]), 0, v.first, wasmSlotSize(localTypes[idx]));
        break;
      }
      case 0x22: {  // local.tee
        uint32_t idx = 0;
        if (!r.readU32(idx) || idx >= localSlots.size())
          return false;
        auto v = pop();
        storeField(f, cur, slotAddr(f, cur, localSlots[idx]), 0, v.first, wasmSlotSize(localTypes[idx]));
        push(v.first, localTypes[idx]);
        break;
      }
      case 0x23: {  // global.get
        uint32_t idx = 0;
        if (!r.readU32(idx) || idx >= mod.globals.size())
          return false;
        ValType gt = mod.globals[idx].type;
        Inst* gbase = loadField(f, cur, ctx, offsetof(WasmCtx, globals), 8);
        Inst* raw = loadField(f, cur, gbase, (i64)idx * 8, 8);
        Inst* v = raw;
        if (gt == ValType::F32)
          v = emit(f, cur, Op::Bitcast, IT_F32, zext32(f, cur, raw));
        else if (gt == ValType::F64)
          v = emit(f, cur, Op::Bitcast, IT_F64, raw);
        else if (gt == ValType::I32)
          v = zext32(f, cur, raw);
        push(v, gt);
        break;
      }
      case 0x24: {  // global.set
        uint32_t idx = 0;
        if (!r.readU32(idx) || idx >= mod.globals.size())
          return false;
        ValType gt = mod.globals[idx].type;
        auto v = pop();
        Inst* raw = v.first;
        if (gt == ValType::F32)
          raw = zext32(f, cur, emit(f, cur, Op::Bitcast, IT_W, v.first));
        else if (gt == ValType::F64)
          raw = emit(f, cur, Op::Bitcast, IT_W, v.first);
        else if (gt == ValType::I32)
          raw = zext32(f, cur, v.first);
        Inst* gbase = loadField(f, cur, ctx, offsetof(WasmCtx, globals), 8);
        storeField(f, cur, gbase, (i64)idx * 8, raw, 8);
        break;
      }

      // Linear memory loads (0x28..0x35)
      case 0x28:
      case 0x29:
      case 0x2A:
      case 0x2B:
      case 0x2C:
      case 0x2D:
      case 0x2E:
      case 0x2F:
      case 0x30:
      case 0x31:
      case 0x32:
      case 0x33:
      case 0x34:
      case 0x35: {
        uint32_t align = 0, offset = 0;
        if (!r.readU32(align) || !r.readU32(offset))
          return false;
        u32 sz = 4;
        bool sgn = false;
        ValType resTy = ValType::I32;
        switch (op) {
        case 0x28:
          sz = 4;
          resTy = ValType::I32;
          break;
        case 0x29:
          sz = 8;
          resTy = ValType::I64;
          break;
        case 0x2A:
          sz = 4;
          resTy = ValType::F32;
          break;
        case 0x2B:
          sz = 8;
          resTy = ValType::F64;
          break;
        case 0x2C:
          sz = 1;
          sgn = true;
          resTy = ValType::I32;
          break;
        case 0x2D:
          sz = 1;
          sgn = false;
          resTy = ValType::I32;
          break;
        case 0x2E:
          sz = 2;
          sgn = true;
          resTy = ValType::I32;
          break;
        case 0x2F:
          sz = 2;
          sgn = false;
          resTy = ValType::I32;
          break;
        case 0x30:
          sz = 1;
          sgn = true;
          resTy = ValType::I64;
          break;
        case 0x31:
          sz = 1;
          sgn = false;
          resTy = ValType::I64;
          break;
        case 0x32:
          sz = 2;
          sgn = true;
          resTy = ValType::I64;
          break;
        case 0x33:
          sz = 2;
          sgn = false;
          resTy = ValType::I64;
          break;
        case 0x34:
          sz = 4;
          sgn = true;
          resTy = ValType::I64;
          break;
        case 0x35:
          sz = 4;
          sgn = false;
          resTy = ValType::I64;
          break;
        }
        Inst* ptr = emitMemAddr(offset, sz);
        Inst* ld = emit(f, cur, Op::Load, wasmToIrTy(resTy), ptr);
        ld->size = sz;
        ld->sign = sgn;
        if (resTy == ValType::I32)
          ld = zext32(f, cur, ld);
        push(ld, resTy);
        break;
      }

      // Linear memory stores (0x36..0x3E)
      case 0x36:
      case 0x37:
      case 0x38:
      case 0x39:
      case 0x3A:
      case 0x3B:
      case 0x3C:
      case 0x3D:
      case 0x3E: {
        uint32_t align = 0, offset = 0;
        if (!r.readU32(align) || !r.readU32(offset))
          return false;
        u32 sz = (op == 0x36 || op == 0x38 || op == 0x3E) ? 4
                 : (op == 0x37 || op == 0x39)             ? 8
                 : (op == 0x3A || op == 0x3C)             ? 1
                                                          : 2;
        auto val = pop();
        Inst* ptr = emitMemAddr(offset, sz);
        Inst* st = emit(f, cur, Op::Store, IT_VOID, ptr, val.first);
        st->size = sz;
        break;
      }

      case 0x3F: {  // memory.size
        uint8_t z = 0;
        if (!r.readByte(z))
          return false;
        Inst* memSz = loadField(f, cur, ctx, offsetof(WasmCtx, memSize), 8);
        push(emit(f, cur, Op::ShrL, IT_W, memSz, cnst(f, cur, 16)), ValType::I32);
        break;
      }
      case 0x40: {  // memory.grow
        uint8_t z = 0;
        if (!r.readByte(z))
          return false;
        auto delta = pop();
        Inst* call = emit(f, cur, Op::Call, IT_W, ctx, zext32(f, cur, delta.first));
        call->imm = hostFn(H_MEM_GROW);
        push(zext32(f, cur, call), ValType::I32);
        break;
      }

      // Constants
      case 0x41: {
        int32_t v = 0;
        if (!r.readI32(v))
          return false;
        push(cnst(f, cur, (uint32_t)v), ValType::I32);
        break;
      }
      case 0x42: {
        int64_t v = 0;
        if (!r.readI64(v))
          return false;
        push(cnst(f, cur, v), ValType::I64);
        break;
      }
      case 0x43: {
        float v = 0;
        if (!r.readF32(v))
          return false;
        uint32_t u = 0;
        std::memcpy(&u, &v, 4);
        push(cnst(f, cur, (i64)u, IT_F32), ValType::F32);
        break;
      }
      case 0x44: {
        double v = 0;
        if (!r.readF64(v))
          return false;
        uint64_t u = 0;
        std::memcpy(&u, &v, 8);
        push(cnst(f, cur, (i64)u, IT_F64), ValType::F64);
        break;
      }

      // i32 comparisons (0x45..0x4F)
      case 0x45: {
        auto a = pop();
        push(emit(f, cur, Op::Eq, IT_W, zext32(f, cur, a.first), cnst(f, cur, 0)), ValType::I32);
        break;
      }
      case 0x46:
      case 0x47:
      case 0x48:
      case 0x49:
      case 0x4A:
      case 0x4B:
      case 0x4C:
      case 0x4D:
      case 0x4E:
      case 0x4F: {
        auto b = pop(), a = pop();
        bool sgn = (op == 0x48 || op == 0x4A || op == 0x4C || op == 0x4E);
        Inst* lhs = sgn ? sext32(f, cur, a.first) : zext32(f, cur, a.first);
        Inst* rhs = sgn ? sext32(f, cur, b.first) : zext32(f, cur, b.first);
        Inst* res = nullptr;
        switch (op) {
        case 0x46: res = emit(f, cur, Op::Eq, IT_W, lhs, rhs); break;
        case 0x47: res = emit(f, cur, Op::Ne, IT_W, lhs, rhs); break;
        case 0x48: res = emit(f, cur, Op::LtS, IT_W, lhs, rhs); break;
        case 0x49: res = emit(f, cur, Op::LtU, IT_W, lhs, rhs); break;
        case 0x4A: res = emit(f, cur, Op::LtS, IT_W, rhs, lhs); break;
        case 0x4B: res = emit(f, cur, Op::LtU, IT_W, rhs, lhs); break;
        case 0x4C: res = emit(f, cur, Op::LeS, IT_W, lhs, rhs); break;
        case 0x4D: res = emit(f, cur, Op::LeU, IT_W, lhs, rhs); break;
        case 0x4E: res = emit(f, cur, Op::LeS, IT_W, rhs, lhs); break;
        case 0x4F: res = emit(f, cur, Op::LeU, IT_W, rhs, lhs); break;
        }
        push(res, ValType::I32);
        break;
      }

      // i64 comparisons (0x50..0x5A)
      case 0x50: {
        auto a = pop();
        push(emit(f, cur, Op::Eq, IT_W, a.first, cnst(f, cur, 0)), ValType::I32);
        break;
      }
      case 0x51:
      case 0x52:
      case 0x53:
      case 0x54:
      case 0x55:
      case 0x56:
      case 0x57:
      case 0x58:
      case 0x59:
      case 0x5A: {
        auto b = pop(), a = pop();
        Inst* res = nullptr;
        switch (op) {
        case 0x51: res = emit(f, cur, Op::Eq, IT_W, a.first, b.first); break;
        case 0x52: res = emit(f, cur, Op::Ne, IT_W, a.first, b.first); break;
        case 0x53: res = emit(f, cur, Op::LtS, IT_W, a.first, b.first); break;
        case 0x54: res = emit(f, cur, Op::LtU, IT_W, a.first, b.first); break;
        case 0x55: res = emit(f, cur, Op::LtS, IT_W, b.first, a.first); break;
        case 0x56: res = emit(f, cur, Op::LtU, IT_W, b.first, a.first); break;
        case 0x57: res = emit(f, cur, Op::LeS, IT_W, a.first, b.first); break;
        case 0x58: res = emit(f, cur, Op::LeU, IT_W, a.first, b.first); break;
        case 0x59: res = emit(f, cur, Op::LeS, IT_W, b.first, a.first); break;
        case 0x5A: res = emit(f, cur, Op::LeU, IT_W, b.first, a.first); break;
        }
        push(res, ValType::I32);
        break;
      }

      // f32 & f64 comparisons (0x5B..0x66)
      case 0x5B:
      case 0x5C:
      case 0x5D:
      case 0x5E:
      case 0x5F:
      case 0x60:
      case 0x61:
      case 0x62:
      case 0x63:
      case 0x64:
      case 0x65:
      case 0x66: {
        auto b = pop(), a = pop();
        int k = (op <= 0x60) ? (op - 0x5B) : (op - 0x61);
        Inst* res = nullptr;
        switch (k) {
        case 0: res = emit(f, cur, Op::FEq, IT_W, a.first, b.first); break;
        case 1: res = emit(f, cur, Op::FNe, IT_W, a.first, b.first); break;
        case 2: res = emit(f, cur, Op::FLt, IT_W, a.first, b.first); break;
        case 3: res = emit(f, cur, Op::FLt, IT_W, b.first, a.first); break;
        case 4: res = emit(f, cur, Op::FLe, IT_W, a.first, b.first); break;
        case 0x5: res = emit(f, cur, Op::FLe, IT_W, b.first, a.first); break;
        }
        push(res, ValType::I32);
        break;
      }

      // i32 unary (clz, ctz, popcnt)
      case 0x67:
      case 0x68:
      case 0x69: {
        auto a = pop();
        Op iop = (op == 0x67) ? Op::Clz : (op == 0x68) ? Op::Ctz
                                                       : Op::Popcnt;
        Inst* r0 = emit(f, cur, iop, IT_W, zext32(f, cur, a.first));
        r0->imm = 32;
        push(r0, ValType::I32);
        break;
      }

      // i32 binary (0x6A..0x78)
      case 0x6A:
      case 0x6B:
      case 0x6C:
      case 0x71:
      case 0x72:
      case 0x73: {
        auto b = pop(), a = pop();
        Op iop = (op == 0x6A) ? Op::Add : (op == 0x6B) ? Op::Sub
                                      : (op == 0x6C)   ? Op::Mul
                                      : (op == 0x71)   ? Op::And
                                      : (op == 0x72)   ? Op::Or
                                                       : Op::Xor;
        push(zext32(f, cur, emit(f, cur, iop, IT_W, a.first, b.first)), ValType::I32);
        break;
      }
      case 0x6D:
      case 0x6E:
      case 0x6F:
      case 0x70: {  // i32 div_s/u, rem_s/u
        auto b = pop(), a = pop();
        bool sgn = (op == 0x6D || op == 0x6F);
        Inst* lhs = sgn ? sext32(f, cur, a.first) : zext32(f, cur, a.first);
        Inst* rhs = sgn ? sext32(f, cur, b.first) : zext32(f, cur, b.first);
        emitCondTrap(f, cur, ctx, emit(f, cur, Op::Eq, IT_W, rhs, cnst(f, cur, 0)), TRAP_DIV_ZERO);
        if (op == 0x6D) {  // div_s: trap on INT32_MIN / -1
          Inst* isMin = emit(f, cur, Op::Eq, IT_W, lhs, cnst(f, cur, (i64)INT32_MIN));
          Inst* isNeg1 = emit(f, cur, Op::Eq, IT_W, rhs, cnst(f, cur, -1));
          emitCondTrap(f, cur, ctx, emit(f, cur, Op::And, IT_W, isMin, isNeg1), TRAP_INT_OVERFLOW);
        }
        Op iop = (op == 0x6D) ? Op::DivS : (op == 0x6E) ? Op::DivU
                                       : (op == 0x6F)   ? Op::RemS
                                                        : Op::RemU;
        push(zext32(f, cur, emit(f, cur, iop, IT_W, lhs, rhs)), ValType::I32);
        break;
      }
      case 0x74:
      case 0x75:
      case 0x76:
      case 0x77:
      case 0x78: {  // i32 shifts & rotates
        auto b = pop(), a = pop();
        Inst* sh = emit(f, cur, Op::And, IT_W, b.first, cnst(f, cur, 31));
        if (op == 0x74)
          push(zext32(f, cur, emit(f, cur, Op::Shl, IT_W, a.first, sh)), ValType::I32);
        else if (op == 0x75)
          push(zext32(f, cur, emit(f, cur, Op::ShrA, IT_W, sext32(f, cur, a.first), sh)), ValType::I32);
        else if (op == 0x76)
          push(zext32(f, cur, emit(f, cur, Op::ShrL, IT_W, zext32(f, cur, a.first), sh)), ValType::I32);
        else {
          Inst* rot = emit(f, cur, op == 0x77 ? Op::RotL : Op::RotR, IT_W, zext32(f, cur, a.first), sh);
          rot->imm = 32;
          push(rot, ValType::I32);
        }
        break;
      }

      // i64 unary (clz, ctz, popcnt)
      case 0x79:
      case 0x7A:
      case 0x7B: {
        auto a = pop();
        Op iop = (op == 0x79) ? Op::Clz : (op == 0x7A) ? Op::Ctz
                                                       : Op::Popcnt;
        Inst* r0 = emit(f, cur, iop, IT_W, a.first);
        r0->imm = 64;
        push(r0, ValType::I64);
        break;
      }

      // i64 binary (0x7C..0x8A)
      case 0x7C:
      case 0x7D:
      case 0x7E:
      case 0x83:
      case 0x84:
      case 0x85: {
        auto b = pop(), a = pop();
        Op iop = (op == 0x7C) ? Op::Add : (op == 0x7D) ? Op::Sub
                                      : (op == 0x7E)   ? Op::Mul
                                      : (op == 0x83)   ? Op::And
                                      : (op == 0x84)   ? Op::Or
                                                       : Op::Xor;
        push(emit(f, cur, iop, IT_W, a.first, b.first), ValType::I64);
        break;
      }
      case 0x7F:
      case 0x80:
      case 0x81:
      case 0x82: {  // i64 div_s/u, rem_s/u
        auto b = pop(), a = pop();
        emitCondTrap(f, cur, ctx, emit(f, cur, Op::Eq, IT_W, b.first, cnst(f, cur, 0)), TRAP_DIV_ZERO);
        if (op == 0x7F) {
          Inst* isMin = emit(f, cur, Op::Eq, IT_W, a.first, cnst(f, cur, INT64_MIN));
          Inst* isNeg1 = emit(f, cur, Op::Eq, IT_W, b.first, cnst(f, cur, -1));
          emitCondTrap(f, cur, ctx, emit(f, cur, Op::And, IT_W, isMin, isNeg1), TRAP_INT_OVERFLOW);
          push(emit(f, cur, Op::DivS, IT_W, a.first, b.first), ValType::I64);
        } else if (op == 0x81) {
          // INT64_MIN % -1 == 0 without hardware SIGFPE!
          Inst* isMin = emit(f, cur, Op::Eq, IT_W, a.first, cnst(f, cur, INT64_MIN));
          Inst* isNeg1 = emit(f, cur, Op::Eq, IT_W, b.first, cnst(f, cur, -1));
          Inst* ovf = emit(f, cur, Op::And, IT_W, isMin, isNeg1);
          Inst* safeB = emit(f, cur, Op::Select, IT_W, ovf, cnst(f, cur, 1), b.first);
          push(emit(f, cur, Op::RemS, IT_W, a.first, safeB), ValType::I64);
        } else {
          push(emit(f, cur, op == 0x80 ? Op::DivU : Op::RemU, IT_W, a.first, b.first), ValType::I64);
        }
        break;
      }
      case 0x86:
      case 0x87:
      case 0x88:
      case 0x89:
      case 0x8A: {  // i64 shifts & rotates
        auto b = pop(), a = pop();
        Inst* sh = emit(f, cur, Op::And, IT_W, b.first, cnst(f, cur, 63));
        if (op == 0x86 || op == 0x87 || op == 0x88) {
          Op iop = (op == 0x86) ? Op::Shl : (op == 0x87) ? Op::ShrA
                                                         : Op::ShrL;
          push(emit(f, cur, iop, IT_W, a.first, sh), ValType::I64);
        } else {
          Inst* rot = emit(f, cur, op == 0x89 ? Op::RotL : Op::RotR, IT_W, a.first, sh);
          rot->imm = 64;
          push(rot, ValType::I64);
        }
        break;
      }

      // f32 & f64 unary (abs, neg, ceil, floor, trunc, nearest, sqrt)
      case 0x8B:
      case 0x8C:
      case 0x8D:
      case 0x8E:
      case 0x8F:
      case 0x90:
      case 0x91:
      case 0x99:
      case 0x9A:
      case 0x9B:
      case 0x9C:
      case 0x9D:
      case 0x9E:
      case 0x9F: {
        auto a = pop();
        bool isF32 = (op <= 0x91);
        int k = isF32 ? (op - 0x8B) : (op - 0x99);
        u8 ty = isF32 ? IT_F32 : IT_F64;
        Inst* res = nullptr;
        switch (k) {
        case 0: res = emit(f, cur, Op::FAbs, ty, a.first); break;
        case 1: res = emit(f, cur, Op::FNeg, ty, a.first); break;
        case 2:
          res = emit(f, cur, Op::FRound, ty, a.first);
          res->imm = FR_CEIL;
          break;
        case 3:
          res = emit(f, cur, Op::FRound, ty, a.first);
          res->imm = FR_FLOOR;
          break;
        case 4:
          res = emit(f, cur, Op::FRound, ty, a.first);
          res->imm = FR_TRUNC;
          break;
        case 5:
          res = emit(f, cur, Op::FRound, ty, a.first);
          res->imm = FR_EVEN;
          break;
        case 6: res = emit(f, cur, Op::FSqrt, ty, a.first); break;
        }
        push(res, isF32 ? ValType::F32 : ValType::F64);
        break;
      }

      // f32 & f64 binary (add, sub, mul, div, min, max, copysign)
      case 0x92:
      case 0x93:
      case 0x94:
      case 0x95:
      case 0x96:
      case 0x97:
      case 0x98:
      case 0xA0:
      case 0xA1:
      case 0xA2:
      case 0xA3:
      case 0xA4:
      case 0xA5:
      case 0xA6: {
        auto b = pop(), a = pop();
        bool isF32 = (op <= 0x98);
        int k = isF32 ? (op - 0x92) : (op - 0xA0);
        u8 ty = isF32 ? IT_F32 : IT_F64;
        Inst* res = nullptr;
        switch (k) {
        case 0: res = emit(f, cur, Op::FAdd, ty, a.first, b.first); break;
        case 1: res = emit(f, cur, Op::FSub, ty, a.first, b.first); break;
        case 2: res = emit(f, cur, Op::FMul, ty, a.first, b.first); break;
        case 3: res = emit(f, cur, Op::FDiv, ty, a.first, b.first); break;
        case 4:
          res = emit(f, cur, Op::FMin, ty, a.first, b.first);
          res->imm = FMM_IEEE;
          break;
        case 5:
          res = emit(f, cur, Op::FMax, ty, a.first, b.first);
          res->imm = FMM_IEEE;
          break;
        case 6: {  // copysign
          Inst* ab = emit(f, cur, Op::Bitcast, IT_W, a.first);
          Inst* bb = emit(f, cur, Op::Bitcast, IT_W, b.first);
          i64 smask = isF32 ? (i64)0x80000000u : (i64)0x8000000000000000ull;
          i64 mmask = isF32 ? (i64)0x7fffffffu : (i64)0x7fffffffffffffffll;
          Inst* mag = emit(f, cur, Op::And, IT_W, ab, cnst(f, cur, mmask));
          Inst* sgn = emit(f, cur, Op::And, IT_W, bb, cnst(f, cur, smask));
          res = emit(f, cur, Op::Bitcast, ty, emit(f, cur, Op::Or, IT_W, mag, sgn));
          break;
        }
        }
        push(res, isF32 ? ValType::F32 : ValType::F64);
        break;
      }

      // Conversions (0xA7..0xBF)
      case 0xA7: push(zext32(f, cur, pop().first), ValType::I32); break;  // i32.wrap_i64
      case 0xA8:
      case 0xA9:
      case 0xAA:
      case 0xAB:
      case 0xAE:
      case 0xAF:
      case 0xB0:
      case 0xB1: {
        auto a = pop();
        HostId hid = (op == 0xA8) ? H_TRUNC_I32_F32_S : (op == 0xA9) ? H_TRUNC_I32_F32_U
                                                    : (op == 0xAA)   ? H_TRUNC_I32_F64_S
                                                    : (op == 0xAB)   ? H_TRUNC_I32_F64_U
                                                    : (op == 0xAE)   ? H_TRUNC_I64_F32_S
                                                    : (op == 0xAF)   ? H_TRUNC_I64_F32_U
                                                    : (op == 0xB0)   ? H_TRUNC_I64_F64_S
                                                                     : H_TRUNC_I64_F64_U;
        Inst* call = emit(f, cur, Op::Call, IT_W, ctx, a.first);
        call->imm = hostFn(hid);
        bool is32 = (op <= 0xAB);
        push(is32 ? zext32(f, cur, call) : call, is32 ? ValType::I32 : ValType::I64);
        break;
      }
      case 0xAC: push(sext32(f, cur, pop().first), ValType::I64); break;  // i64.extend_i32_s
      case 0xAD: push(zext32(f, cur, pop().first), ValType::I64); break;  // i64.extend_i32_u
      case 0xB2:
      case 0xB3:
      case 0xB4:
      case 0xB5:
      case 0xB7:
      case 0xB8:
      case 0xB9:
      case 0xBA: {
        auto a = pop();
        bool toF32 = (op <= 0xB5);
        bool from32 = (op == 0xB2 || op == 0xB3 || op == 0xB7 || op == 0xB8);
        bool sgn = (op == 0xB2 || op == 0xB4 || op == 0xB7 || op == 0xB9);
        Inst* src = from32 ? (sgn ? sext32(f, cur, a.first) : zext32(f, cur, a.first)) : a.first;
        Inst* cv = emit(f, cur, Op::IToF, toF32 ? IT_F32 : IT_F64, src);
        cv->sign = sgn;
        push(cv, toF32 ? ValType::F32 : ValType::F64);
        break;
      }
      case 0xB6: push(emit(f, cur, Op::FConv, IT_F32, pop().first), ValType::F32); break;  // f32.demote_f64
      case 0xBB: push(emit(f, cur, Op::FConv, IT_F64, pop().first), ValType::F64); break;  // f64.promote_f32
      case 0xBC: push(zext32(f, cur, emit(f, cur, Op::Bitcast, IT_W, pop().first)), ValType::I32); break;
      case 0xBD: push(emit(f, cur, Op::Bitcast, IT_W, pop().first), ValType::I64); break;
      case 0xBE: push(emit(f, cur, Op::Bitcast, IT_F32, zext32(f, cur, pop().first)), ValType::F32); break;
      case 0xBF: push(emit(f, cur, Op::Bitcast, IT_F64, pop().first), ValType::F64); break;

      // Sign-extension ops (0xC0..0xC4)
      case 0xC0:
      case 0xC1:
      case 0xC2:
      case 0xC3:
      case 0xC4: {
        auto a = pop();
        u32 bits = (op == 0xC0 || op == 0xC2) ? 8 : (op == 0xC1 || op == 0xC3) ? 16
                                                                               : 32;
        Inst* s = emit(f, cur, Op::SExt, IT_W, a.first);
        s->imm = bits;
        bool is32 = (op <= 0xC1);
        push(is32 ? zext32(f, cur, s) : s, is32 ? ValType::I32 : ValType::I64);
        break;
      }

      // 0xFC prefix: saturating trunc (0..7), memory.copy (10), memory.fill (11)
      case 0xFC: {
        uint32_t sub = 0;
        if (!r.readU32(sub))
          return false;
        if (sub <= 7) {
          auto a = pop();
          Inst* call = emit(f, cur, Op::Call, IT_W, a.first);
          call->imm = hostFn((HostId)(H_TRUNC_SAT_I32_F32_S + sub));
          bool is32 = (sub <= 3);
          push(is32 ? zext32(f, cur, call) : call, is32 ? ValType::I32 : ValType::I64);
        } else if (sub == 10) {  // memory.copy
          uint8_t z1 = 0, z2 = 0;
          if (!r.readByte(z1) || !r.readByte(z2))
            return false;
          auto len = pop(), src = pop(), dst = pop();
          Inst* call = emit(f, cur, Op::Call, IT_VOID, ctx, zext32(f, cur, dst.first), zext32(f, cur, src.first),
                            zext32(f, cur, len.first));
          call->imm = hostFn(H_MEM_COPY);
        } else if (sub == 11) {  // memory.fill
          uint8_t z1 = 0;
          if (!r.readByte(z1))
            return false;
          auto len = pop(), val = pop(), dst = pop();
          Inst* call = emit(f, cur, Op::Call, IT_VOID, ctx, zext32(f, cur, dst.first), zext32(f, cur, val.first),
                            zext32(f, cur, len.first));
          call->imm = hostFn(H_MEM_FILL);
        } else {
          err = "unsupported 0xFC opcode";
          return false;
        }
        break;
      }

      default:
        err = "unsupported wasm opcode";
        return false;
      }
    }
    return true;
  }

  bool compile(CompiledModule& out, bool verifyIR, std::string& err) {
    auto T = vmMakeHostTarget(true);
    if (!T) {
      err = "no host JIT target";
      return false;
    }
    vmInitModule(M, *T);

    // 1. Register CallSigs for call_indirect
    typeSigIdx.resize(mod.types.size());
    for (uint32_t i = 0; i < mod.types.size(); i++) {
      const FuncType& ft = mod.types[i];
      CallSig& sig = M.sigs.add();
      Vec<AbiArg> ps;
      ps.resize(1 + (u32)ft.params.size());
      ps[0].ty = IT_W;
      ps[0].size = 8;
      for (u32 k = 0; k < (u32)ft.params.size(); k++) {
        ps[1 + k].ty = wasmToIrTy(ft.params[k]);
        ps[1 + k].size = (ft.params[k] == ValType::F32) ? 4 : 8;
      }
      AbiArg retA;
      if (!ft.results.empty()) {
        retA.ty = wasmToIrTy(ft.results[0]);
        retA.size = (ft.results[0] == ValType::F32) ? 4 : 8;
      }
      AbiSig asig;
      abiSignature(M, ps, retA, asig);
      sig.locs = std::move(asig.locs);
      sig.rets = std::move(asig.rets);
      sig.argStack = asig.argStack;
      sig.pop = asig.pop;
      typeSigIdx[i] = M.sigs.n - 1;
    }

    // 2. Declare IRFuncs for imported + defined functions
    numImportedFuncs = 0;
    std::vector<uint32_t> importTypeIdx;
    for (const Import& imp : mod.imports) {
      if (imp.kind == 0) {
        importTypeIdx.push_back(imp.typeIdx);
        funcTypeIds.push_back(imp.typeIdx);
        numImportedFuncs++;
      }
    }
    for (uint32_t i = 0; i < mod.funcs.size(); i++)
      funcTypeIds.push_back(mod.funcs[i].typeIdx);

    uint32_t totalFns = (uint32_t)funcTypeIds.size();
    irFuncIdx.resize(totalFns);
    std::vector<std::string> fnNames(totalFns), entryNames(totalFns);

    for (uint32_t i = 0; i < totalFns; i++) {
      const FuncType& ft = mod.types[funcTypeIds[i]];
      char nb[64];
      std::snprintf(nb, sizeof(nb), "wasm_fn_%u", i);
      fnNames[i] = nb;
      u8 retIr = ft.results.empty() ? (u8)IT_VOID : wasmToIrTy(ft.results[0]);
      IRFunc* fn = vmAddIRFunc(M, nb, retIr, {IT_W}, true);
      for (ValType vt : ft.params)
        fn->paramTy.push(wasmToIrTy(vt));
      fn->nparams = fn->paramTy.n;
      irFuncIdx[i] = fn->index;
    }

    // 3. Emit bodies for imported wrappers & defined functions
    for (uint32_t i = 0; i < numImportedFuncs; i++)
      compileImportWrapper(i, importTypeIdx[i], M.funcs[irFuncIdx[i]]);
    for (uint32_t i = 0; i < mod.funcs.size(); i++)
      if (!compileFunc(i, M.funcs[irFuncIdx[numImportedFuncs + i]], err))
        return false;

    // 4. Emit uniform entry trampolines for all functions
    std::vector<uint32_t> entryIrIdx(totalFns);
    for (uint32_t i = 0; i < totalFns; i++) {
      char nb[64];
      std::snprintf(nb, sizeof(nb), "wasm_entry_%u", i);
      entryNames[i] = nb;
      IRFunc* ef = vmAddIRFunc(M, nb, IT_VOID, {IT_W, IT_W, IT_W}, true);
      entryIrIdx[i] = ef->index;
      compileEntryTrampoline(i, ef);
    }

    // 5. Compile to native machine code via librivr-host.a
    CompileOptions opt;
    opt.optLevel = 2;
    opt.verifyIr = verifyIR;
    StrBuf compErr;
    if (!jitCompileIR(M, *T, opt, out.img, out.obj, &compErr, &syms)) {
      err = compErr.size() ? std::string(compErr.buf.p, compErr.size()) : "rivr JIT compile failed";
      return false;
    }
    out.obj.ir = nullptr;
    out.numImportedFuncs = numImportedFuncs;
    out.funcTypeIds = funcTypeIds;
    out.jitFns.resize(totalFns);
    out.entryFns.resize(totalFns);
    for (uint32_t i = 0; i < totalFns; i++) {
      out.jitFns[i] = out.img.lookup(out.obj, fnNames[i].c_str());
      out.entryFns[i] = out.img.lookup(out.obj, entryNames[i].c_str());
    }
    return true;
  }
};

// ============================================================================
// Instance Runtime
// ============================================================================

class Instance {
public:
  bool instantiate(std::shared_ptr<Module> mod, const std::unordered_map<std::string, HostFunc>& hostImports = {},
                   std::shared_ptr<Memory> externalMem = nullptr, std::string* outError = nullptr,
                   bool verifyIR = false) {
    _mod = std::move(mod);
    _compiled = std::make_shared<CompiledModule>();
    std::string err;
    WasmCompiler comp(*_mod);
    if (!comp.compile(*_compiled, verifyIR, err)) {
      if (outError)
        *outError = err;
      return false;
    }

    // Bind host function imports
    _importedFuncs.clear();
    _importedFuncTypes.clear();
    for (const Import& imp : _mod->imports) {
      if (imp.kind == 0) {
        std::string key = imp.module + "." + imp.name;
        auto it = hostImports.find(key);
        _importedFuncs.push_back(it != hostImports.end() ? it->second : HostFunc{});
        _importedFuncTypes.push_back(imp.typeIdx);
      }
    }

    // Initialize memory
    if (externalMem)
      _mem = std::move(externalMem);
    else if (_mod->hasMemory)
      _mem = std::make_shared<Memory>(_mod->memInitialPages, _mod->memMaxPages);
    else
      _mem = std::make_shared<Memory>(0, 0);

    for (const DataSeg& seg : _mod->dataSegs) {
      if ((uint64_t)seg.offset + seg.bytes.size() > _mem->data.size()) {
        if (outError)
          *outError = "data segment out of bounds";
        return false;
      }
      if (!seg.bytes.empty())
        std::memcpy(_mem->data.data() + seg.offset, seg.bytes.data(), seg.bytes.size());
    }

    // Initialize globals
    _globals.resize(_mod->globals.size());
    for (size_t i = 0; i < _mod->globals.size(); i++)
      _globals[i] = _mod->globals[i].init.u.raw;

    // Initialize table
    uint32_t tsz = _mod->tableInitial;
    for (const ElemSeg& seg : _mod->elemSegs)
      tsz = std::max<uint32_t>(tsz, seg.offset + (uint32_t)seg.funcIndices.size());
    _tableFuncs.assign(tsz, UINT32_MAX);
    _tableTypes.assign(tsz, UINT32_MAX);
    for (const ElemSeg& seg : _mod->elemSegs) {
      for (size_t k = 0; k < seg.funcIndices.size(); k++) {
        uint32_t fidx = seg.funcIndices[k];
        _tableFuncs[seg.offset + k] = fidx;
        _tableTypes[seg.offset + k] =
            fidx < _compiled->funcTypeIds.size() ? _mod->canonType[_compiled->funcTypeIds[fidx]] : UINT32_MAX;
      }
    }

    _argBuf.resize(64, 0);
    syncCtx();

    // Run start function if present
    if (_mod->startFunc >= 0) {
      std::vector<Val> noArgs, noRes;
      if (!callFuncIndex((uint32_t)_mod->startFunc, noArgs, noRes, outError))
        return false;
    }
    return true;
  }

  void syncCtx() {
    _ctx.memBase = _mem && !_mem->data.empty() ? _mem->data.data() : nullptr;
    _ctx.memSize = _mem ? _mem->data.size() : 0;
    _ctx.globals = _globals.empty() ? nullptr : _globals.data();
    _ctx.tableFuncs = _tableFuncs.empty() ? nullptr : _tableFuncs.data();
    _ctx.tableTypes = _tableTypes.empty() ? nullptr : _tableTypes.data();
    _ctx.tableLen = (uint32_t)_tableFuncs.size();
    _ctx.trap = 0;
    _ctx.inst = this;
    _ctx.jitFns = _compiled->jitFns.empty() ? nullptr : _compiled->jitFns.data();
    _ctx.argBuf = _argBuf.data();
  }

  bool call(const std::string& exportName, const std::vector<Val>& args, std::vector<Val>& results,
            std::string* outError = nullptr) {
    for (const Export& ex : _mod->exports)
      if (ex.kind == 0 && ex.name == exportName)
        return callFuncIndex(ex.index, args, results, outError);
    if (outError)
      *outError = "unknown wasm export: " + exportName;
    return false;
  }

  [[gnu::noinline]] int invokeEntryWithTrap(EntryFn entry, uint64_t* rawArgs, uint64_t* rawRes) {
    TrapFrame frame;
    frame.prev = gTrapFrame;
    gTrapFrame = &frame;
    int code = setjmp(frame.env);
    if (code != 0) {
      gTrapFrame = frame.prev;
      return _ctx.trap ? _ctx.trap : code;
    }
    entry(&_ctx, rawArgs, rawRes);
    gTrapFrame = frame.prev;
    return 0;
  }

  bool callFuncIndex(uint32_t funcIdx, const std::vector<Val>& args, std::vector<Val>& results,
                     std::string* outError = nullptr) {
    if (!_compiled || funcIdx >= _compiled->entryFns.size()) {
      if (outError)
        *outError = "invalid wasm function index";
      return false;
    }
    const FuncType& ft = _mod->types[_compiled->funcTypeIds[funcIdx]];
    std::vector<uint64_t> rawArgs(ft.params.size(), 0);
    for (size_t i = 0; i < ft.params.size() && i < args.size(); i++)
      rawArgs[i] = args[i].u.raw;
    uint64_t rawRes = 0;

    syncCtx();
    auto entry = reinterpret_cast<EntryFn>(_compiled->entryFns[funcIdx]);
    int trap = invokeEntryWithTrap(entry, rawArgs.empty() ? nullptr : rawArgs.data(), &rawRes);
    if (trap != 0) {
      if (outError)
        *outError = trapMessage(trap);
      return false;
    }

    results.clear();
    if (!ft.results.empty()) {
      Val r;
      r.type = ft.results[0];
      r.u.raw = rawRes;
      if (r.type == ValType::I32)
        r.u.i32 = (int32_t)(uint32_t)rawRes;
      results.push_back(r);
    }
    return true;
  }

  int32_t growMemory(uint32_t delta) {
    if (!_mem)
      return -1;
    int32_t prev = _mem->grow(delta);
    syncCtx();
    return prev;
  }

  uint64_t invokeHost(uint32_t importIdx, uint32_t nargs) {
    if (importIdx >= _importedFuncs.size() || !_importedFuncs[importIdx])
      wasmTrap(&_ctx, TRAP_HOST_ERROR);
    const FuncType& ft = _mod->types[_importedFuncTypes[importIdx]];
    std::vector<Val> args(nargs);
    for (uint32_t i = 0; i < nargs && i < ft.params.size(); i++) {
      args[i].type = ft.params[i];
      args[i].u.raw = _argBuf[i];
    }
    std::vector<Val> res;
    if (!_importedFuncs[importIdx](args, res))
      wasmTrap(&_ctx, TRAP_HOST_ERROR);
    syncCtx();
    return res.empty() ? 0 : res[0].u.raw;
  }

  const Module* module() const { return _mod.get(); }
  std::shared_ptr<Memory> memory() const { return _mem; }

private:
  std::shared_ptr<Module> _mod;
  std::shared_ptr<CompiledModule> _compiled;
  std::shared_ptr<Memory> _mem;
  std::vector<uint64_t> _globals;
  std::vector<uint32_t> _tableFuncs;
  std::vector<uint32_t> _tableTypes;
  std::vector<HostFunc> _importedFuncs;
  std::vector<uint32_t> _importedFuncTypes;
  std::vector<uint64_t> _argBuf;
  WasmCtx _ctx{};
};

extern "C" {

static int32_t wasmMemGrow(WasmCtx* ctx, uint32_t delta) {
  return static_cast<Instance*>(ctx->inst)->growMemory(delta);
}

static void wasmMemCopy(WasmCtx* ctx, uint32_t dst, uint32_t src, uint32_t len) {
  if ((uint64_t)dst + len > ctx->memSize || (uint64_t)src + len > ctx->memSize)
    wasmTrap(ctx, TRAP_OOB_MEM);
  if (len)
    std::memmove(ctx->memBase + dst, ctx->memBase + src, len);
}

static void wasmMemFill(WasmCtx* ctx, uint32_t dst, uint32_t val, uint32_t len) {
  if ((uint64_t)dst + len > ctx->memSize)
    wasmTrap(ctx, TRAP_OOB_MEM);
  if (len)
    std::memset(ctx->memBase + dst, (int)(val & 0xFF), len);
}

static uint64_t wasmHostCall(WasmCtx* ctx, uint32_t importIdx, uint32_t nargs) {
  return static_cast<Instance*>(ctx->inst)->invokeHost(importIdx, nargs);
}

}  // extern "C"

}  // namespace rivr_wasm

// ============================================================================
// Standalone CLI & Self-Test Suite (omitted when RIVR_WASM_EMBED is defined)
// ============================================================================
#ifndef RIVR_WASM_EMBED

namespace {

using namespace rivr_wasm;

struct WasmEnc {
  std::vector<uint8_t> b;
  void u8(uint8_t v) { b.push_back(v); }
  void u32(uint32_t v) {
    do {
      uint8_t byte = v & 0x7F;
      v >>= 7;
      if (v)
        byte |= 0x80;
      b.push_back(byte);
    } while (v);
  }
  void i32(int32_t v) {
    bool more = true;
    while (more) {
      uint8_t byte = v & 0x7F;
      v >>= 7;
      if ((v == 0 && (byte & 0x40) == 0) || (v == -1 && (byte & 0x40) != 0))
        more = false;
      else
        byte |= 0x80;
      b.push_back(byte);
    }
  }
  void i64(int64_t v) {
    bool more = true;
    while (more) {
      uint8_t byte = v & 0x7F;
      v >>= 7;
      if ((v == 0 && (byte & 0x40) == 0) || (v == -1 && (byte & 0x40) != 0))
        more = false;
      else
        byte |= 0x80;
      b.push_back(byte);
    }
  }
  void f64(double v) {
    uint8_t raw[8];
    std::memcpy(raw, &v, 8);
    b.insert(b.end(), raw, raw + 8);
  }
  void str(const char* s) {
    size_t n = std::strlen(s);
    u32((uint32_t)n);
    b.insert(b.end(), (const uint8_t*)s, (const uint8_t*)s + n);
  }
  void section(uint8_t id, const WasmEnc& content) {
    u8(id);
    u32((uint32_t)content.b.size());
    b.insert(b.end(), content.b.begin(), content.b.end());
  }
  void header() {
    b.insert(b.end(), {0x00, 'a', 's', 'm', 0x01, 0x00, 0x00, 0x00});
  }
};

static int runTests(bool verifyIR) {
  int pass = 0, fail = 0;
  auto check = [&](const char* name, bool cond) -> bool {
    if (cond) {
      pass++;
    } else {
      std::fprintf(stderr, "FAIL: %s\n", name);
      fail++;
    }
    return cond;
  };

  // --- Test 1: i32 arithmetic, loops, recursion (fib), bitops, div/rem & traps ---
  {
    WasmEnc mod;
    mod.header();
    WasmEnc types;
    types.u32(2);
    // type 0: (i32) -> (i32)
    types.u8(0x60);
    types.u32(1);
    types.u8(0x7F);
    types.u32(1);
    types.u8(0x7F);
    // type 1: (i32, i32) -> (i32)
    types.u8(0x60);
    types.u32(2);
    types.u8(0x7F);
    types.u8(0x7F);
    types.u32(1);
    types.u8(0x7F);
    mod.section(1, types);

    WasmEnc funcs;
    funcs.u32(4);
    funcs.u32(0);  // fn 0: fib
    funcs.u32(1);  // fn 1: div_s
    funcs.u32(1);  // fn 2: rotl
    funcs.u32(0);  // fn 3: sum_loop(n)
    mod.section(3, funcs);

    WasmEnc exps;
    exps.u32(4);
    exps.str("fib");
    exps.u8(0);
    exps.u32(0);
    exps.str("div_s");
    exps.u8(0);
    exps.u32(1);
    exps.str("rotl");
    exps.u8(0);
    exps.u32(2);
    exps.str("sum");
    exps.u8(0);
    exps.u32(3);
    mod.section(7, exps);

    WasmEnc code;
    code.u32(4);
    // fn 0: fib(n): if (n < 2) return n; return fib(n-1) + fib(n-2);
    {
      WasmEnc b;
      b.u32(0);  // 0 locals
      b.u8(0x20);
      b.u32(0);  // local.get 0
      b.u8(0x41);
      b.i32(2);    // i32.const 2
      b.u8(0x48);  // i32.lt_s
      b.u8(0x04);
      b.u8(0x40);  // if void
      b.u8(0x20);
      b.u32(0);
      b.u8(0x0F);  // return n
      b.u8(0x0B);  // end
      b.u8(0x20);
      b.u32(0);
      b.u8(0x41);
      b.i32(1);
      b.u8(0x6B);
      b.u8(0x10);
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x41);
      b.i32(2);
      b.u8(0x6B);
      b.u8(0x10);
      b.u32(0);
      b.u8(0x6A);  // i32.add
      b.u8(0x0B);  // end
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 1: div_s(a, b)
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x20);
      b.u32(1);
      b.u8(0x6D);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 2: rotl(a, b)
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x20);
      b.u32(1);
      b.u8(0x77);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 3: sum(n) = 1 + 2 + ... + n via loop
    {
      WasmEnc b;
      b.u32(1);
      b.u32(2);
      b.u8(0x7F);  // locals 1 (acc), 2 (i)
      b.u8(0x02);
      b.u8(0x40);  // block
      b.u8(0x03);
      b.u8(0x40);  // loop
      b.u8(0x20);
      b.u32(2);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x4A);
      b.u8(0x0D);
      b.u32(1);  // if i > n br 1
      b.u8(0x20);
      b.u32(1);
      b.u8(0x20);
      b.u32(2);
      b.u8(0x6A);
      b.u8(0x21);
      b.u32(1);  // acc += i
      b.u8(0x20);
      b.u32(2);
      b.u8(0x41);
      b.i32(1);
      b.u8(0x6A);
      b.u8(0x21);
      b.u32(2);  // i += 1
      b.u8(0x0C);
      b.u32(0);  // br 0
      b.u8(0x0B);
      b.u8(0x0B);  // end loop, end block
      b.u8(0x20);
      b.u32(1);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    mod.section(10, code);

    auto m = std::make_shared<rivr_wasm::Module>();
    std::string err;
    check("parse_arith", parseModule(mod.b.data(), mod.b.size(), *m, &err));
    Instance inst;
    if (!check("inst_arith", inst.instantiate(m, {}, nullptr, &err, verifyIR)))
      std::fprintf(stderr, "  err: %s\n", err.c_str());
    std::vector<Val> res;
    check("fib(20)", inst.call("fib", {Val::makeI32(20)}, res, &err) && res.size() == 1 && res[0].u.i32 == 6765);
    check("sum(1000)", inst.call("sum", {Val::makeI32(1000)}, res, &err) && res[0].u.i32 == 500500);
    check("div_s(42,-7)", inst.call("div_s", {Val::makeI32(42), Val::makeI32(-7)}, res, &err) && res[0].u.i32 == -6);
    check("div_zero_trap", !inst.call("div_s", {Val::makeI32(1), Val::makeI32(0)}, res, &err));
    check("div_ovf_trap", !inst.call("div_s", {Val::makeI32(INT32_MIN), Val::makeI32(-1)}, res, &err));
    check("rotl", inst.call("rotl", {Val::makeI32(0x12345678), Val::makeI32(8)}, res, &err) &&
                      (uint32_t)res[0].u.i32 == 0x34567812u);
  }

  // --- Test 2: Linear memory, data segment, memory.grow, bulk copy/fill, OOB trap ---
  {
    WasmEnc mod;
    mod.header();
    WasmEnc types;
    types.u32(2);
    types.u8(0x60);
    types.u32(1);
    types.u8(0x7F);
    types.u32(1);
    types.u8(0x7F);
    types.u8(0x60);
    types.u32(2);
    types.u8(0x7F);
    types.u8(0x7F);
    types.u32(1);
    types.u8(0x7F);
    mod.section(1, types);

    WasmEnc funcs;
    funcs.u32(3);
    funcs.u32(0);  // load32(addr)
    funcs.u32(1);  // store_and_load(addr, val)
    funcs.u32(0);  // grow(delta)
    mod.section(3, funcs);

    WasmEnc mems;
    mems.u32(1);
    mems.u8(1);
    mems.u32(1);
    mems.u32(4);
    mod.section(5, mems);

    WasmEnc exps;
    exps.u32(3);
    exps.str("load32");
    exps.u8(0);
    exps.u32(0);
    exps.str("stld");
    exps.u8(0);
    exps.u32(1);
    exps.str("grow");
    exps.u8(0);
    exps.u32(2);
    mod.section(7, exps);

    WasmEnc code;
    code.u32(3);
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x28);
      b.u32(2);
      b.u32(0);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x20);
      b.u32(1);
      b.u8(0x36);
      b.u32(2);
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x28);
      b.u32(2);
      b.u32(0);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x40);
      b.u8(0);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    mod.section(10, code);

    WasmEnc data;
    data.u32(1);
    data.u32(0);
    data.u8(0x41);
    data.i32(16);
    data.u8(0x0B);
    data.u32(4);
    data.u8(0x78);
    data.u8(0x56);
    data.u8(0x34);
    data.u8(0x12);
    mod.section(11, data);

    auto m = std::make_shared<rivr_wasm::Module>();
    std::string err;
    check("parse_mem", parseModule(mod.b.data(), mod.b.size(), *m, &err));
    Instance inst;
    check("inst_mem", inst.instantiate(m, {}, nullptr, &err, verifyIR));
    std::vector<Val> res;
    check("data_seg", inst.call("load32", {Val::makeI32(16)}, res, &err) && (uint32_t)res[0].u.i32 == 0x12345678u);
    check("mem_oob", !inst.call("load32", {Val::makeI32(65534)}, res, &err));
    check("mem_grow", inst.call("grow", {Val::makeI32(1)}, res, &err) && res[0].u.i32 == 1);
    check("mem_after_grow", inst.call("stld", {Val::makeI32(70000), Val::makeI32(999)}, res, &err) && res[0].u.i32 == 999);
  }

  // --- Test 3: f64 ops, br_table, globals, call_indirect, host imports ---
  {
    WasmEnc mod;
    mod.header();
    WasmEnc types;
    types.u32(2);
    // type 0: (i32) -> (i32)
    types.u8(0x60);
    types.u32(1);
    types.u8(0x7F);
    types.u32(1);
    types.u8(0x7F);
    // type 1: (f64, f64) -> (f64)
    types.u8(0x60);
    types.u32(2);
    types.u8(0x7C);
    types.u8(0x7C);
    types.u32(1);
    types.u8(0x7C);
    mod.section(1, types);

    WasmEnc imps;
    imps.u32(1);
    imps.str("env");
    imps.str("triple");
    imps.u8(0);
    imps.u32(0);  // fn 0 (imported)
    mod.section(2, imps);

    WasmEnc funcs;
    funcs.u32(4);
    funcs.u32(0);  // fn 1: add10
    funcs.u32(0);  // fn 2: dispatch(idx, x) -> uses call_indirect(idx, 5)
    funcs.u32(1);  // fn 3: f64_min
    funcs.u32(0);  // fn 4: switch_test(x)
    mod.section(3, funcs);

    WasmEnc tables;
    tables.u32(1);
    tables.u8(0x70);
    tables.u8(0);
    tables.u32(2);
    mod.section(4, tables);

    WasmEnc globals;
    globals.u32(1);
    globals.u8(0x7F);
    globals.u8(1);
    globals.u8(0x41);
    globals.i32(10);
    globals.u8(0x0B);
    mod.section(6, globals);

    WasmEnc exps;
    exps.u32(3);
    exps.str("dispatch");
    exps.u8(0);
    exps.u32(2);
    exps.str("fmin");
    exps.u8(0);
    exps.u32(3);
    exps.str("sw");
    exps.u8(0);
    exps.u32(4);
    mod.section(7, exps);

    WasmEnc elems;
    elems.u32(1);
    elems.u32(0);
    elems.u8(0x41);
    elems.i32(0);
    elems.u8(0x0B);
    elems.u32(2);
    elems.u32(0);
    elems.u32(1);  // table[0]=env.triple, table[1]=add10
    mod.section(9, elems);

    WasmEnc code;
    code.u32(4);
    // fn 1: x + global[0]
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x23);
      b.u32(0);
      b.u8(0x6A);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 2: call_indirect(type 0, arg=7, idx=param0)
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x41);
      b.i32(7);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x11);
      b.u32(0);
      b.u8(0);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 3: f64.min(a, b)
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x20);
      b.u32(1);
      b.u8(0xA4);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 4: br_table
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x02);
      b.u8(0x40);  // block 2
      b.u8(0x02);
      b.u8(0x40);  // block 1
      b.u8(0x02);
      b.u8(0x40);  // block 0
      b.u8(0x20);
      b.u32(0);
      b.u8(0x0E);
      b.u32(2);
      b.u32(0);
      b.u32(1);
      b.u32(2);
      b.u8(0x0B);
      b.u8(0x41);
      b.i32(100);
      b.u8(0x0F);
      b.u8(0x0B);
      b.u8(0x41);
      b.i32(200);
      b.u8(0x0F);
      b.u8(0x0B);
      b.u8(0x41);
      b.i32(300);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    mod.section(10, code);

    auto m = std::make_shared<rivr_wasm::Module>();
    std::string err;
    check("parse_host", parseModule(mod.b.data(), mod.b.size(), *m, &err));
    std::unordered_map<std::string, HostFunc> hosts;
    hosts["env.triple"] = [](const std::vector<Val>& a, std::vector<Val>& r) {
      r.push_back(Val::makeI32(a[0].u.i32 * 3));
      return true;
    };
    Instance inst;
    check("inst_host", inst.instantiate(m, hosts, nullptr, &err, verifyIR));
    std::vector<Val> res;
    check("indirect_host", inst.call("dispatch", {Val::makeI32(0)}, res, &err) && res[0].u.i32 == 21);
    check("indirect_wasm", inst.call("dispatch", {Val::makeI32(1)}, res, &err) && res[0].u.i32 == 17);
    check("indirect_oob", !inst.call("dispatch", {Val::makeI32(5)}, res, &err));
    check("f64_min", inst.call("fmin", {Val::makeF64(3.5), Val::makeF64(-2.0)}, res, &err) && res[0].u.f64 == -2.0);
    check("f64_min_nan", inst.call("fmin", {Val::makeF64(1.0), Val::makeF64(NAN)}, res, &err) && std::isnan(res[0].u.f64));
    check("br_table_0", inst.call("sw", {Val::makeI32(0)}, res, &err) && res[0].u.i32 == 100);
    check("br_table_1", inst.call("sw", {Val::makeI32(1)}, res, &err) && res[0].u.i32 == 200);
    check("br_table_def", inst.call("sw", {Val::makeI32(9)}, res, &err) && res[0].u.i32 == 300);
  }

  // --- Test 4: i64 rem_s edge, sign-ext, sat-trunc, select f64, bulk memory, start/global.set, unreachable ---
  {
    WasmEnc mod;
    mod.header();
    WasmEnc types;
    types.u32(7);
    types.u8(0x60);
    types.u32(0);
    types.u32(0);  // 0: () -> ()
    types.u8(0x60);
    types.u32(2);
    types.u8(0x7E);
    types.u8(0x7E);
    types.u32(1);
    types.u8(0x7E);  // 1: (i64,i64)->i64
    types.u8(0x60);
    types.u32(1);
    types.u8(0x7F);
    types.u32(1);
    types.u8(0x7F);  // 2: (i32)->i32
    types.u8(0x60);
    types.u32(1);
    types.u8(0x7C);
    types.u32(1);
    types.u8(0x7F);  // 3: (f64)->i32
    types.u8(0x60);
    types.u32(3);
    types.u8(0x7C);
    types.u8(0x7C);
    types.u8(0x7F);
    types.u32(1);
    types.u8(0x7C);  // 4: (f64,f64,i32)->f64
    types.u8(0x60);
    types.u32(0);
    types.u32(1);
    types.u8(0x7F);  // 5: ()->i32
    types.u8(0x60);
    types.u32(2);
    types.u8(0x7D);
    types.u8(0x7D);
    types.u32(1);
    types.u8(0x7D);  // 6: (f32,f32)->f32
    mod.section(1, types);

    WasmEnc funcs;
    funcs.u32(8);
    funcs.u32(0);  // fn 0: start (sets global[0] = 77)
    funcs.u32(1);  // fn 1: i64.rem_s
    funcs.u32(2);  // fn 2: i32.extend8_s
    funcs.u32(3);  // fn 3: i32.trunc_sat_f64_s
    funcs.u32(4);  // fn 4: select f64
    funcs.u32(5);  // fn 5: bulk_mem (fill + copy + read + global[0])
    funcs.u32(6);  // fn 6: f32.copysign(ceil(a), b)
    funcs.u32(0);  // fn 7: trap_unreach
    mod.section(3, funcs);

    WasmEnc mems;
    mems.u32(1);
    mems.u8(0);
    mems.u32(1);
    mod.section(5, mems);

    WasmEnc globals;
    globals.u32(1);
    globals.u8(0x7F);
    globals.u8(1);
    globals.u8(0x41);
    globals.i32(0);
    globals.u8(0x0B);
    mod.section(6, globals);

    WasmEnc exps;
    exps.u32(7);
    exps.str("rem64");
    exps.u8(0);
    exps.u32(1);
    exps.str("ext8");
    exps.u8(0);
    exps.u32(2);
    exps.str("tsat");
    exps.u8(0);
    exps.u32(3);
    exps.str("self64");
    exps.u8(0);
    exps.u32(4);
    exps.str("bulk");
    exps.u8(0);
    exps.u32(5);
    exps.str("f32op");
    exps.u8(0);
    exps.u32(6);
    exps.str("boom");
    exps.u8(0);
    exps.u32(7);
    mod.section(7, exps);

    WasmEnc startSec;
    startSec.u32(0);
    mod.section(8, startSec);

    WasmEnc code;
    code.u32(8);
    // fn 0: global[0] = 77
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x41);
      b.i32(77);
      b.u8(0x24);
      b.u32(0);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 1: i64.rem_s
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x20);
      b.u32(1);
      b.u8(0x81);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 2: i32.extend8_s
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0xC0);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 3: i32.trunc_sat_f64_s (0xFC 0x02)
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0xFC);
      b.u32(2);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 4: select f64
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x20);
      b.u32(1);
      b.u8(0x20);
      b.u32(2);
      b.u8(0x1B);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 5: memory.fill(0, 5, 16); memory.copy(32, 0, 16); return mem[40] + global[0]
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x41);
      b.i32(0);
      b.u8(0x41);
      b.i32(5);
      b.u8(0x41);
      b.i32(16);
      b.u8(0xFC);
      b.u32(11);
      b.u8(0);
      b.u8(0x41);
      b.i32(32);
      b.u8(0x41);
      b.i32(0);
      b.u8(0x41);
      b.i32(16);
      b.u8(0xFC);
      b.u32(10);
      b.u8(0);
      b.u8(0);
      b.u8(0x41);
      b.i32(40);
      b.u8(0x2D);
      b.u32(0);
      b.u32(0);  // i32.load8_u
      b.u8(0x23);
      b.u32(0);
      b.u8(0x6A);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 6: f32.copysign(f32.ceil(a), b)
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x8D);
      b.u8(0x20);
      b.u32(1);
      b.u8(0x98);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 7: unreachable
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x00);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    mod.section(10, code);

    auto m = std::make_shared<rivr_wasm::Module>();
    std::string err;
    check("parse_ext", parseModule(mod.b.data(), mod.b.size(), *m, &err));
    Instance inst;
    check("inst_ext", inst.instantiate(m, {}, nullptr, &err, verifyIR));
    std::vector<Val> res;
    check("rem64_min", inst.call("rem64", {Val::makeI64(INT64_MIN), Val::makeI64(-1)}, res, &err) && res[0].u.i64 == 0);
    check("ext8_neg", inst.call("ext8", {Val::makeI32(0x80)}, res, &err) && res[0].u.i32 == -128);
    check("tsat_nan", inst.call("tsat", {Val::makeF64(NAN)}, res, &err) && res[0].u.i32 == 0);
    check("tsat_inf", inst.call("tsat", {Val::makeF64(1e30)}, res, &err) && res[0].u.i32 == INT32_MAX);
    check("tsat_ninf", inst.call("tsat", {Val::makeF64(-1e30)}, res, &err) && res[0].u.i32 == INT32_MIN);
    check("self64_t", inst.call("self64", {Val::makeF64(1.25), Val::makeF64(2.5), Val::makeI32(1)}, res, &err) &&
                          res[0].u.f64 == 1.25);
    check("self64_f", inst.call("self64", {Val::makeF64(1.25), Val::makeF64(2.5), Val::makeI32(0)}, res, &err) &&
                          res[0].u.f64 == 2.5);
    check("bulk_start", inst.call("bulk", {}, res, &err) && res[0].u.i32 == 82);
    check("f32_ceil_copysign", inst.call("f32op", {Val::makeF32(2.3f), Val::makeF32(-1.0f)}, res, &err) &&
                                   res[0].u.f32 == -3.0f);
    check("unreach_trap", !inst.call("boom", {}, res, &err));
  }

  std::printf("wasmjit: %d passed, %d failed\n", pass, fail);
  return fail ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
  bool test = false, verifyIR = false;
  const char* file = nullptr;
  const char* exportName = nullptr;
  std::vector<rivr_wasm::Val> args;
  for (int i = 1; i < argc; i++) {
    std::string_view a = argv[i];
    if (a == "--test")
      test = true;
    else if (a == "--verify-ir")
      verifyIR = true;
    else if (!file)
      file = argv[i];
    else if (!exportName)
      exportName = argv[i];
    else
      args.push_back(rivr_wasm::Val::makeI32((int32_t)std::strtol(argv[i], nullptr, 0)));
  }
  if (test)
    return runTests(verifyIR);
  if (!file) {
    std::fprintf(stderr, "usage: wasmjit [--test] [--verify-ir] [file.wasm [export [i32-args...]]]\n");
    return 1;
  }
  std::string raw;
  if (!vmReadFile(file, raw)) {
    std::fprintf(stderr, "wasmjit: cannot read '%s'\n", file);
    return 1;
  }
  auto mod = std::make_shared<rivr_wasm::Module>();
  std::string err;
  if (!rivr_wasm::parseModule((const uint8_t*)raw.data(), raw.size(), *mod, &err)) {
    std::fprintf(stderr, "wasmjit: parse error: %s\n", err.c_str());
    return 1;
  }
  rivr_wasm::Instance inst;
  if (!inst.instantiate(mod, {}, nullptr, &err, verifyIR)) {
    std::fprintf(stderr, "wasmjit: instantiate error: %s\n", err.c_str());
    return 1;
  }
  if (exportName) {
    std::vector<rivr_wasm::Val> res;
    if (!inst.call(exportName, args, res, &err)) {
      std::fprintf(stderr, "wasmjit: runtime error: %s\n", err.c_str());
      return 1;
    }
    for (const auto& r : res)
      if (r.type == rivr_wasm::ValType::I32)
        std::printf("%d\n", r.u.i32);
      else if (r.type == rivr_wasm::ValType::I64)
        std::printf("%" PRId64 "\n", r.u.i64);
      else if (r.type == rivr_wasm::ValType::F32)
        std::printf("%g\n", (double)r.u.f32);
      else
        std::printf("%g\n", r.u.f64);
  }
  return 0;
}
#endif
