// rivr - WebAssembly 2.0/3.0 + SIMD + Threads + EH + Memory64 SSA JIT compiler
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#include "comp/abi.h"
#include "vm_jit.h"
#include "wasm_gc.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <setjmp.h>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rivr_wasm {

namespace {

constexpr bool kIs64 = (sizeof(void*) == 8);
constexpr u8 kPtrSz = sizeof(void*);
constexpr u8 kPtrShift = kIs64 ? 3 : 2;
constexpr IType kI64Ty = kIs64 ? IT_W : IT_I64;

// Trapping float-to-int conversions (WebAssembly exact bounds)
extern "C" {

static int32_t wasmTruncI32F32S(WasmCtx* ctx, float v) {
  if (std::isnan(v) || v >= 2147483648.0f || v < -2147483648.0f)
    rivr_wasm_trap(ctx, std::isnan(v) ? TRAP_INVALID_CONV : TRAP_INT_OVERFLOW);
  return (int32_t)v;
}
static uint32_t wasmTruncI32F32U(WasmCtx* ctx, float v) {
  if (std::isnan(v) || v >= 4294967296.0f || v <= -1.0f)
    rivr_wasm_trap(ctx, std::isnan(v) ? TRAP_INVALID_CONV : TRAP_INT_OVERFLOW);
  return (uint32_t)v;
}
static int32_t wasmTruncI32F64S(WasmCtx* ctx, double v) {
  if (std::isnan(v) || v >= 2147483648.0 || v <= -2147483649.0)
    rivr_wasm_trap(ctx, std::isnan(v) ? TRAP_INVALID_CONV : TRAP_INT_OVERFLOW);
  return (int32_t)v;
}
static uint32_t wasmTruncI32F64U(WasmCtx* ctx, double v) {
  if (std::isnan(v) || v >= 4294967296.0 || v <= -1.0)
    rivr_wasm_trap(ctx, std::isnan(v) ? TRAP_INVALID_CONV : TRAP_INT_OVERFLOW);
  return (uint32_t)v;
}
static int64_t wasmTruncI64F32S(WasmCtx* ctx, float v) {
  if (std::isnan(v) || v >= 9223372036854775808.0f || v < -9223372036854775808.0f)
    rivr_wasm_trap(ctx, std::isnan(v) ? TRAP_INVALID_CONV : TRAP_INT_OVERFLOW);
  return (int64_t)v;
}
static uint64_t wasmTruncI64F32U(WasmCtx* ctx, float v) {
  if (std::isnan(v) || v >= 18446744073709551616.0f || v <= -1.0f)
    rivr_wasm_trap(ctx, std::isnan(v) ? TRAP_INVALID_CONV : TRAP_INT_OVERFLOW);
  return (uint64_t)v;
}
static int64_t wasmTruncI64F64S(WasmCtx* ctx, double v) {
  if (std::isnan(v) || v >= 9223372036854775808.0 || v < -9223372036854775808.0)
    rivr_wasm_trap(ctx, std::isnan(v) ? TRAP_INVALID_CONV : TRAP_INT_OVERFLOW);
  return (int64_t)v;
}
static uint64_t wasmTruncI64F64U(WasmCtx* ctx, double v) {
  if (std::isnan(v) || v >= 18446744073709551616.0 || v <= -1.0)
    rivr_wasm_trap(ctx, std::isnan(v) ? TRAP_INVALID_CONV : TRAP_INT_OVERFLOW);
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
  H_MEM_INIT,
  H_DATA_DROP,
  H_TABLE_INIT,
  H_ELEM_DROP,
  H_TABLE_COPY,
  H_TABLE_GROW,
  H_TABLE_FILL,
  H_HOST_CALL,
  H_FIRST_CALL,
  H_IS_SUBTYPE,
  H_POLL,
  H_LOOP_CODE,
  H_STRUCT_NEW,
  H_ARRAY_NEW,
  H_ARRAY_NEW_SEG,
  H_ARRAY_COPY,
  H_ARRAY_FILL,
  H_ARRAY_INIT_DATA,
  H_ARRAY_INIT_ELEM,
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
  H_ATOMIC_NOTIFY,
  H_ATOMIC_WAIT32,
  H_ATOMIC_WAIT64,
  H_ATOMIC_LOAD,
  H_ATOMIC_STORE,
  H_ATOMIC_RMW,
  H_ATOMIC_CMPXCHG,
  H_EXN_PUSH,
  H_EXN_POP,
  H_THROW,
  H_THROW_REF,
  H_EXN_MATCH,
  H_EXN_RETHROW,
  H_SETJMP,
  H_SIMD_UNOP,
  H_SIMD_BINOP,
  H_SIMD_TERNOP,
  H_SIMD_SHIFT,
  H_SIMD_SHUFFLE,
  H_SIMD_TO_SCALAR,
  H_SIMD_LOAD_EXT,
  H_SIMD_STORE_LANE,
  H_COUNT
};

static const VmHostDesc kHostDescs[H_COUNT] = {
    {"rivr_wasm_trap", (void*)rivr_wasm_trap, IT_VOID, 2, {IT_W, IT_W}},
    {"rivr_wasm_mem_grow", (void*)rivr_wasm_mem_grow, kI64Ty, 3, {IT_W, IT_W, kI64Ty}},
    {"rivr_wasm_mem_copy", (void*)rivr_wasm_mem_copy, IT_VOID, 6, {IT_W, IT_W, IT_W, kI64Ty, kI64Ty, kI64Ty}},
    {"rivr_wasm_mem_fill", (void*)rivr_wasm_mem_fill, IT_VOID, 5, {IT_W, IT_W, kI64Ty, IT_W, kI64Ty}},
    {"rivr_wasm_mem_init", (void*)rivr_wasm_mem_init, IT_VOID, 6, {IT_W, IT_W, IT_W, kI64Ty, IT_W, IT_W}},
    {"rivr_wasm_data_drop", (void*)rivr_wasm_data_drop, IT_VOID, 2, {IT_W, IT_W}},
    {"rivr_wasm_table_init", (void*)rivr_wasm_table_init, IT_VOID, 6, {IT_W, IT_W, IT_W, IT_W, IT_W, IT_W}},
    {"rivr_wasm_elem_drop", (void*)rivr_wasm_elem_drop, IT_VOID, 2, {IT_W, IT_W}},
    {"rivr_wasm_table_copy", (void*)rivr_wasm_table_copy, IT_VOID, 6, {IT_W, IT_W, IT_W, IT_W, IT_W, IT_W}},
    {"rivr_wasm_table_grow", (void*)rivr_wasm_table_grow, IT_W, 4, {IT_W, IT_W, kI64Ty, IT_W}},
    {"rivr_wasm_table_fill", (void*)rivr_wasm_table_fill, IT_VOID, 5, {IT_W, IT_W, IT_W, kI64Ty, IT_W}},
    {"rivr_wasm_host_call", (void*)rivr_wasm_host_call, IT_VOID, 3, {IT_W, IT_W, IT_W}},
    {"rivr_wasm_first_call", (void*)rivr_wasm_first_call, IT_W, 1, {IT_W}},
    {"rivr_wasm_is_subtype", (void*)rivr_wasm_is_subtype, IT_W, 2, {IT_W, IT_W}},
    {"rivr_wasm_poll", (void*)rivr_wasm_poll, IT_W, 2, {IT_W, IT_W}},
    {"rivr_wasm_loop_code", (void*)rivr_wasm_loop_code, IT_W, 3, {IT_W, IT_W, IT_W}},
    {"rivr_wasm_struct_new", (void*)rivr_wasm_struct_new, IT_W, 2, {IT_W, IT_W}},
    {"rivr_wasm_array_new", (void*)rivr_wasm_array_new, kI64Ty, 3, {IT_W, IT_W, IT_W}},
    {"rivr_wasm_array_new_seg", (void*)rivr_wasm_array_new_seg, kI64Ty, 5, {IT_W, IT_W, IT_W, IT_W, IT_W}},
    {"rivr_wasm_array_copy", (void*)rivr_wasm_array_copy, IT_VOID, 6, {IT_W, kI64Ty, IT_W, kI64Ty, IT_W, IT_W}},
    {"rivr_wasm_array_fill", (void*)rivr_wasm_array_fill, IT_VOID, 5, {IT_W, kI64Ty, IT_W, IT_W, IT_W}},
    {"rivr_wasm_array_init_data", (void*)rivr_wasm_array_init_data, IT_VOID, 6, {IT_W, kI64Ty, IT_W, IT_W, IT_W, IT_W}},
    {"rivr_wasm_array_init_elem", (void*)rivr_wasm_array_init_elem, IT_VOID, 6, {IT_W, kI64Ty, IT_W, IT_W, IT_W, IT_W}},
    {"__wasm_trunc_i32_f32_s", (void*)wasmTruncI32F32S, IT_W, 2, {IT_W, IT_F32}},
    {"__wasm_trunc_i32_f32_u", (void*)wasmTruncI32F32U, IT_W, 2, {IT_W, IT_F32}},
    {"__wasm_trunc_i32_f64_s", (void*)wasmTruncI32F64S, IT_W, 2, {IT_W, IT_F64}},
    {"__wasm_trunc_i32_f64_u", (void*)wasmTruncI32F64U, IT_W, 2, {IT_W, IT_F64}},
    {"__wasm_trunc_i64_f32_s", (void*)wasmTruncI64F32S, kI64Ty, 2, {IT_W, IT_F32}},
    {"__wasm_trunc_i64_f32_u", (void*)wasmTruncI64F32U, kI64Ty, 2, {IT_W, IT_F32}},
    {"__wasm_trunc_i64_f64_s", (void*)wasmTruncI64F64S, kI64Ty, 2, {IT_W, IT_F64}},
    {"__wasm_trunc_i64_f64_u", (void*)wasmTruncI64F64U, kI64Ty, 2, {IT_W, IT_F64}},
    {"__wasm_trunc_sat_i32_f32_s", (void*)wasmTruncSatI32F32S, IT_W, 1, {IT_F32}, true},
    {"__wasm_trunc_sat_i32_f32_u", (void*)wasmTruncSatI32F32U, IT_W, 1, {IT_F32}, true},
    {"__wasm_trunc_sat_i32_f64_s", (void*)wasmTruncSatI32F64S, IT_W, 1, {IT_F64}, true},
    {"__wasm_trunc_sat_i32_f64_u", (void*)wasmTruncSatI32F64U, IT_W, 1, {IT_F64}, true},
    {"__wasm_trunc_sat_i64_f32_s", (void*)wasmTruncSatI64F32S, kI64Ty, 1, {IT_F32}, true},
    {"__wasm_trunc_sat_i64_f32_u", (void*)wasmTruncSatI64F32U, kI64Ty, 1, {IT_F32}, true},
    {"__wasm_trunc_sat_i64_f64_s", (void*)wasmTruncSatI64F64S, kI64Ty, 1, {IT_F64}, true},
    {"__wasm_trunc_sat_i64_f64_u", (void*)wasmTruncSatI64F64U, kI64Ty, 1, {IT_F64}, true},
    {"rivr_wasm_atomic_notify", (void*)rivr_wasm_atomic_notify, IT_W, 4, {IT_W, IT_W, kI64Ty, IT_W}},
    {"rivr_wasm_atomic_wait32", (void*)rivr_wasm_atomic_wait32, IT_W, 5, {IT_W, IT_W, kI64Ty, IT_W, kI64Ty}},
    {"rivr_wasm_atomic_wait64", (void*)rivr_wasm_atomic_wait64, IT_W, 5, {IT_W, IT_W, kI64Ty, kI64Ty, kI64Ty}},
    {"rivr_wasm_atomic_load", (void*)rivr_wasm_atomic_load, kI64Ty, 4, {IT_W, IT_W, kI64Ty, IT_W}},
    {"rivr_wasm_atomic_store", (void*)rivr_wasm_atomic_store, IT_VOID, 5, {IT_W, IT_W, kI64Ty, kI64Ty, IT_W}},
    {"rivr_wasm_atomic_rmw", (void*)rivr_wasm_atomic_rmw, kI64Ty, 5, {IT_W, IT_W, kI64Ty, kI64Ty, IT_W}},
    {"rivr_wasm_atomic_cmpxchg", (void*)rivr_wasm_atomic_cmpxchg, kI64Ty, 6, {IT_W, IT_W, kI64Ty, kI64Ty, kI64Ty, IT_W}},
    {"rivr_wasm_exn_push", (void*)rivr_wasm_exn_push, IT_VOID, 1, {IT_W}},
    {"rivr_wasm_exn_pop", (void*)rivr_wasm_exn_pop, IT_VOID, 1, {IT_W}},
    {"rivr_wasm_throw", (void*)rivr_wasm_throw, IT_VOID, 2, {IT_W, IT_W}},
    {"rivr_wasm_throw_ref", (void*)rivr_wasm_throw_ref, IT_VOID, 2, {IT_W, kI64Ty}},
    {"rivr_wasm_exn_match", (void*)rivr_wasm_exn_match, kI64Ty, 4, {IT_W, IT_W, IT_W, IT_W}},
    {"rivr_wasm_exn_rethrow", (void*)rivr_wasm_exn_rethrow, IT_VOID, 2, {IT_W, IT_W}},
    {"_setjmp", (void*)&_setjmp, IT_W, 1, {IT_W}},
    {"rivr_wasm_simd_unop", (void*)rivr_wasm_simd_unop, IT_VOID, 3, {IT_W, IT_W, IT_W}},
    {"rivr_wasm_simd_binop", (void*)rivr_wasm_simd_binop, IT_VOID, 4, {IT_W, IT_W, IT_W, IT_W}},
    {"rivr_wasm_simd_ternop", (void*)rivr_wasm_simd_ternop, IT_VOID, 5, {IT_W, IT_W, IT_W, IT_W, IT_W}},
    {"rivr_wasm_simd_shift", (void*)rivr_wasm_simd_shift, IT_VOID, 4, {IT_W, IT_W, IT_W, IT_W}},
    {"rivr_wasm_simd_shuffle", (void*)rivr_wasm_simd_shuffle, IT_VOID, 5, {IT_W, IT_W, IT_W, kI64Ty, kI64Ty}},
    {"rivr_wasm_simd_to_scalar", (void*)rivr_wasm_simd_to_scalar, kI64Ty, 2, {IT_W, IT_W}},
    {"rivr_wasm_simd_load_ext", (void*)rivr_wasm_simd_load_ext, IT_VOID, 5, {IT_W, IT_W, IT_W, kI64Ty, IT_W}},
    {"rivr_wasm_simd_store_lane", (void*)rivr_wasm_simd_store_lane, IT_VOID, 6, {IT_W, IT_W, IT_W, kI64Ty, IT_W, IT_W}},
};

struct CodeReader {
  const uint8_t* p;
  size_t n;
  size_t pos = 0;
  bool sawExn = false;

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
  bool skip(size_t len) {
    if (len > n - pos)
      return false;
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
  bool readU64(uint64_t& out) {
    uint64_t r = 0;
    unsigned shift = 0;
    for (int i = 0; i < 10; i++) {
      uint8_t b = 0;
      if (!readByte(b))
        return false;
      r |= (uint64_t)(b & 0x7F) << shift;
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
  bool readS33(int64_t& out) { return readI64(out); }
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
    uint8_t b[4];
    if (!readBytes(b, 4))
      return false;
    out = readLeF32(b);
    return true;
  }
  bool readF64(double& out) {
    uint8_t b[8];
    if (!readBytes(b, 8))
      return false;
    out = readLeF64(b);
    return true;
  }
};

static u8 wasmToIrTy(ValType t) {
  switch (t) {
  case ValType::F32: return IT_F32;
  case ValType::F64: return IT_F64;
  case ValType::I32:
  case ValType::V128: return IT_W;
  default: return kI64Ty;  // i64 and references
  }
}

static u32 abiTypeSize(u8 ty) {
  if (ty == IT_F32)
    return 4;
  if (ty == IT_F64 || ty == IT_I64)
    return 8;
  return kPtrSz;
}

static u32 wasmSlotSize(ValType t) {
  if (t == ValType::I32 || t == ValType::F32)
    return 4;
  if (t == ValType::V128)
    return 16;
  return 8;
}

static u8 funcRetIrTy(const FuncType& ft) {
  if (ft.results.empty() || ft.results[0] == ValType::V128)
    return IT_VOID;
  return wasmToIrTy(ft.results[0]);
}

static bool isSimdUnarySubop(uint32_t sub) {
  switch (sub) {
  case 94:
  case 95:
  case 96:
  case 97:
  case 98:
  case 103:
  case 104:
  case 105:
  case 106:
  case 116:
  case 117:
  case 122:
  case 124:
  case 125:
  case 126:
  case 127:
  case 128:
  case 129:
  case 135:
  case 136:
  case 137:
  case 138:
  case 148:
  case 160:
  case 161:
  case 167:
  case 168:
  case 169:
  case 170:
  case 192:
  case 193:
  case 199:
  case 200:
  case 201:
  case 202:
  case 224:
  case 225:
  case 227:
  case 236:
  case 237:
  case 239:
  case 248:
  case 249:
  case 250:
  case 251:
  case 252:
  case 253:
  case 254:
  case 255:
  case 257:
  case 258:
  case 259:
  case 260: return true;
  default: return false;
  }
}

static bool isSimdTernarySubop(uint32_t sub) {
  return (sub >= 261 && sub <= 268) || sub == 275;
}

static bool isSimdShiftSubop(uint32_t sub) {
  return (sub >= 107 && sub <= 109) || (sub >= 139 && sub <= 141) || (sub >= 171 && sub <= 173) ||
         (sub >= 203 && sub <= 205);
}

static bool isSimdToScalarSubop(uint32_t sub) {
  return sub == 83 || sub == 99 || sub == 100 || sub == 131 || sub == 132 || sub == 163 || sub == 164 || sub == 195 ||
         sub == 196;
}

// One instruction: its opcode, the one behind a prefix, and the first two immediate operands that are indices, or the
// value of i32.const
struct Instr {
  uint8_t op = 0;
  uint32_t sub = 0, a = 0, b = 0;
};

static bool skipValType(const Module& mod, CodeReader& r) {
  ValType t = ValType::I32;
  return readValType(r, mod.rtts, t);
}
static bool skipBlockType(const Module& mod, CodeReader& r) {
  if (r.eof())
    return false;
  int64_t v = 0;
  if (r.p[r.pos] == 0x40)
    return r.skip(1);
  return isValTypeByte(r.p[r.pos]) ? skipValType(mod, r) : r.readS33(v);
}

static bool skipMemArg(const Module& mod, CodeReader& r) {
  uint32_t align = 0, mem = 0, off32 = 0;
  uint64_t off64 = 0;
  if (!r.readU32(align) || ((align & 0x40) && !r.readU32(mem)))
    return false;
  return mod.memIs64(mem) ? r.readU64(off64) : r.readU32(off32);
}

static bool nextInstr(const Module& mod, CodeReader& r, Instr& in) {
  in = Instr{};
  if (!r.readByte(in.op))
    return false;
  int32_t i32 = 0;
  int64_t i64 = 0;
  uint32_t n = 0, u = 0;
  uint8_t byte = 0;
  switch (in.op) {
  case 0x02:    // block
  case 0x03:    // loop
  case 0x04:                           // if
  case 0x06: return skipBlockType(mod, r);  // try
  case 0x1F:    // try_table
    if (!skipBlockType(mod, r) || !r.readU32(n))
      return false;
    for (; n; n--)
      if (!r.readByte(byte) || (byte < 2 && !r.readU32(u)) || !r.readU32(u))
        return false;
    return true;
  case 0xFB: {  // objects
    ValType t = ValType::AnyRef;
    if (!r.readU32(in.sub))
      return false;
    if (in.sub >= 26 || in.sub == 15)
      return true;
    if (in.sub >= 24)
      return r.readByte(byte) && r.readU32(in.a) && readHeapType(r, mod.rtts, true, t) && readHeapType(r, mod.rtts, true, t);
    if (in.sub >= 20)
      return readHeapType(r, mod.rtts, true, t);
    const bool hasTwo = (in.sub >= 2 && in.sub <= 5) || (in.sub >= 8 && in.sub <= 10) || in.sub >= 17;
    return r.readU32(in.a) && (!hasTwo || r.readU32(in.b));
  }
  case 0x0E:  // br_table
    if (!r.readU32(n))
      return false;
    for (uint64_t k = 0; k <= n; k++)
      if (!r.readU32(u))
        return false;
    return true;
  case 0x1C:  // select with types
    if (!r.readU32(n))
      return false;
    for (; n; n--)
      if (!skipValType(mod, r))
        return false;
    return true;
  case 0x11:  // call_indirect
  case 0x13: return r.readU32(in.a) && r.readU32(in.b);  // return_call_indirect
  case 0x07:    // catch
  case 0x08:    // throw
  case 0x09:    // rethrow
  case 0x18:    // delegate
  case 0x0C:    // br
  case 0x0D:    // br_if
  case 0x10:    // call
  case 0x12:    // return_call
  case 0x14:    // call_ref
  case 0x15:    // return_call_ref
  case 0x20:    // local.get
  case 0x21:    // local.set
  case 0x22:    // local.tee
  case 0x23:    // global.get
  case 0x24:    // global.set
  case 0x25:    // table.get
  case 0x26:    // table.set
  case 0x3F:    // memory.size
  case 0x40:    // memory.grow
  case 0xD2:    // ref.func
  case 0xD5:    // br_on_null
  case 0xD6: return r.readU32(in.a);  // br_on_non_null
  case 0x41:
    if (!r.readI32(i32))
      return false;
    in.a = (uint32_t)i32;
    return true;
  case 0x42:  // i64.const: the low and the high half
    if (!r.readI64(i64))
      return false;
    in.a = (uint32_t)i64, in.b = (uint32_t)((uint64_t)i64 >> 32);
    return true;
  case 0xD0: return r.readI64(i64);  // ref.null
  case 0x43: return r.skip(4);
  case 0x44: return r.skip(8);
  case 0xFC:
    if (!r.readU32(in.sub))
      return false;
    if (in.sub == 8 || in.sub == 10 || in.sub == 12 || in.sub == 14)
      return r.readU32(in.a) && r.readU32(in.b);
    return in.sub < 9 || in.sub > 17 || r.readU32(in.a);
  case 0xFD:
    if (!r.readU32(in.sub))
      return false;
    if (in.sub <= 11 || in.sub == 92 || in.sub == 93)
      return skipMemArg(mod, r);
    if (in.sub >= 84 && in.sub <= 91)
      return skipMemArg(mod, r) && r.skip(1);
    if (in.sub == 12 || in.sub == 13)
      return r.skip(16);
    return in.sub < 21 || in.sub > 34 || r.skip(1);
  case 0xFE:
    if (!r.readU32(in.sub))
      return false;
    return in.sub == 3 ? r.skip(1) : skipMemArg(mod, r);
  default: return (in.op < 0x28 || in.op > 0x3E) || skipMemArg(mod, r);
  }
}

// What the code of a function needs around its body
struct BodyInfo {
  bool tryTable = false, call = false, callInLoop = false, loop = false, tail = false, complex = false, noTrap = true;
  uint32_t selfCalls = 0;
};

static BodyInfo scanBody(const Module& mod, const FuncBody& fb, uint32_t self) {
  BodyInfo bi;
  CodeReader r{fb.code.data(), fb.code.size(), 0};
  std::vector<bool> blocks;  // whether each is a loop
  uint32_t loops = 0;
  auto calls = [&] {
    bi.call = true;
    bi.callInLoop |= loops > 0;
    bi.noTrap = false;
  };
  for (Instr in; nextInstr(mod, r, in);)
    switch (in.op) {
    case 0x06:
    case 0x1F:
      bi.tryTable = true;
      bi.noTrap = false;
      blocks.push_back(false);
      break;
    case 0x02:
    case 0x04: blocks.push_back(false); break;
    case 0x03:
      bi.loop = true;
      blocks.push_back(true);
      loops++;
      break;
    case 0x0B:
    case 0x18:
      if (!blocks.empty()) {
        loops -= blocks.back();
        blocks.pop_back();
      }
      break;
    case 0x10:
      bi.selfCalls += in.a == self;
      calls();
      break;
    case 0x14: calls(); break;
    case 0x11:
    case 0x13:
      bi.tail |= in.op == 0x13;
      calls();
      bi.complex = true;
      break;
    case 0x08:
    case 0x09:
    case 0x12:
    case 0x15:
      bi.tail |= in.op == 0x12 || in.op == 0x15;
      bi.complex = true;
      bi.noTrap = false;
      break;
    case 0xFC: bi.noTrap &= in.sub < 8; break;
    case 0xFD: bi.noTrap &= !(in.sub <= 11 || (in.sub >= 84 && in.sub <= 93)); break;
    default:
      if (in.op == 0x00 || in.op == 0x0A || in.op == 0xD4 || in.op == 0xFE || in.op == 0xFB || in.op == 0x25 || in.op == 0x26 ||
          (in.op >= 0x28 && in.op <= 0x40) || (in.op >= 0x6D && in.op <= 0x70) || (in.op >= 0x7F && in.op <= 0x82) ||
          (in.op >= 0xA8 && in.op <= 0xB1))
        bi.noTrap = false;
    }
  return bi;
}

// A loop that calls nothing and goes on while `value rel bound`, where the value is a local that changes by `step` once in
// each round and the bound stays as it is. So the number of rounds can be told before the first one
struct CountedLoop {
  enum Rel : uint8_t { Ne, Lt, Le, Gt, Ge };
  struct Value {
    bool isConst = false;
    uint32_t v = 0;  // a local otherwise
  };
  bool isCounted = false, isOnce = false;  // isOnce: nothing goes back to its start
  Rel rel = Ne;
  bool isSigned = false, isAfter = false;  // the value is compared after the change
  uint32_t local = 0;
  int32_t step = 0;
  Value bound;
};

// The loop whose body begins at the reader
static CountedLoop scanLoop(const Module& mod, CodeReader r) {
  using Rel = CountedLoop::Rel;
  static constexpr size_t kMaxBytes = 512;  // there are two copies of it in the code
  struct Sym {
    enum Kind : uint8_t { Other, Const, Local, Sum, Test } kind = Other;
    uint32_t v = 0;     // constant or local
    int32_t step = 0;   // of Sum
    bool isAfter = false;
    size_t test = 0;
  };
  struct Update {
    uint32_t local = 0;
    int32_t step = 0;
    size_t at = 0;
  };
  struct Test {
    Rel rel = Rel::Ne;
    bool isEq = false, isSigned = false, goesBack = false, isUsed = false;
    Sym a, b;
    size_t at = 0;
  };
  std::vector<Sym> st;
  std::vector<Update> updates;
  std::vector<Test> tests;
  std::unordered_map<uint32_t, uint32_t> sets;
  size_t at = 0, firstBack = SIZE_MAX, backs = 0;
  uint32_t depth = 0;
  const size_t from = r.pos;
  auto pop = [&] {
    Sym v;
    if (!st.empty()) {
      v = st.back();
      st.pop_back();
    }
    return v;
  };
  auto updateOf = [&](uint32_t local) -> const Update* {
    for (const Update& u : updates)
      if (u.local == local)
        return &u;
    return nullptr;
  };
  for (Instr in;; at++) {
    if (r.pos - from > kMaxBytes || !nextInstr(mod, r, in))
      return {};
    switch (in.op) {
    case 0x03: case 0x06: case 0x1F:                                                // an inner loop, try
    case 0x08: case 0x09: case 0x0E:                                                // throw, br_table
    case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15:               // calls
    case 0x25: case 0x26: case 0x40: case 0xD5: case 0xD6: case 0xFB: case 0xFE: return {};
    case 0xFC:
      if (in.sub >= 8)
        return {};
      st.clear();
      break;
    case 0x02: case 0x04:
      depth++;
      st.clear();
      break;
    case 0x0B:
      st.clear();
      if (depth-- == 0)
        goto done;
      break;
    case 0x0C: case 0x0D: {
      const Sym cond = in.op == 0x0D ? pop() : Sym{};
      const bool goesBack = in.a == depth;
      if (goesBack) {
        backs++;
        firstBack = std::min(firstBack, at);
      }
      if (depth == 0 && in.op == 0x0D) {
        if (cond.kind == Sym::Test) {
          tests[cond.test].goesBack = goesBack, tests[cond.test].at = at, tests[cond.test].isUsed = true;
        } else if (cond.kind == Sym::Local) {
          Test t;
          t.a = cond, t.b.kind = Sym::Const, t.goesBack = goesBack, t.at = at, t.isUsed = true;
          tests.push_back(t);
        }
      }
      if (in.op == 0x0C)
        st.clear();
      break;
    }
    case 0x20:
    case 0x22: {
      Sym v;
      if (in.op == 0x22) {
        const Sym from = pop();
        sets[in.a]++;
        if (depth == 0 && from.kind == Sym::Sum && from.v == in.a)
          updates.push_back({in.a, from.step, at});
      }
      v.kind = Sym::Local, v.v = in.a, v.isAfter = updateOf(in.a) != nullptr;
      st.push_back(v);
      break;
    }
    case 0x21: {
      const Sym from = pop();
      sets[in.a]++;
      if (depth == 0 && from.kind == Sym::Sum && from.v == in.a)
        updates.push_back({in.a, from.step, at});
      break;
    }
    case 0x41: {
      Sym v;
      v.kind = Sym::Const, v.v = in.a;
      st.push_back(v);
      break;
    }
    case 0x6A: case 0x6B: {  // i32.add, i32.sub
      Sym b = pop(), a = pop(), v;
      if (in.op == 0x6A && a.kind == Sym::Const)
        std::swap(a, b);
      if (a.kind == Sym::Local && !a.isAfter && b.kind == Sym::Const)
        v.kind = Sym::Sum, v.v = a.v, v.step = (int32_t)(in.op == 0x6A ? b.v : 0u - b.v);
      st.push_back(v);
      break;
    }
    case 0x45: {  // i32.eqz
      Sym v = pop();
      if (v.kind == Sym::Test) {
        static constexpr Rel kNot[] = {Rel::Ne, Rel::Ge, Rel::Gt, Rel::Le, Rel::Lt};
        Test t = tests[v.test];
        t.rel == Rel::Ne ? void(t.isEq = !t.isEq) : void(t.rel = kNot[t.rel]);
        v.test = tests.size();
        tests.push_back(t);
      } else if (v.kind == Sym::Local) {
        Test t;
        t.a = v, t.b.kind = Sym::Const, t.isEq = true;
        v = Sym{};
        v.kind = Sym::Test, v.test = tests.size();
        tests.push_back(t);
      } else {
        v = Sym{};
      }
      st.push_back(v);
      break;
    }
    default:
      if (in.op < 0x46 || in.op > 0x4F) {
        st.clear();
        break;
      }
      Test t;
      t.b = pop(), t.a = pop();
      if (in.op <= 0x47) {
        t.isEq = in.op == 0x46;
      } else {
        static constexpr Rel kRel[] = {Rel::Lt, Rel::Gt, Rel::Le, Rel::Ge};
        t.rel = kRel[(in.op - 0x48) / 2];
        t.isSigned = !(in.op & 1);
      }
      Sym v;
      v.kind = Sym::Test, v.test = tests.size();
      tests.push_back(t);
      st.push_back(v);
    }
  }
done:
  CountedLoop l;
  l.isOnce = !backs;
  for (Test t : tests) {
    if (!t.isUsed || (t.goesBack ? backs != 1 : firstBack < t.at))
      continue;
    if (!t.goesBack) {  // goes on when it does not leave
      static constexpr Rel kNot[] = {Rel::Ne, Rel::Ge, Rel::Gt, Rel::Le, Rel::Lt};
      t.rel == Rel::Ne ? void(t.isEq = !t.isEq) : void(t.rel = kNot[t.rel]);
    }
    for (const bool isSwapped : {false, true}) {
      if (isSwapped) {
        static constexpr Rel kSwap[] = {Rel::Ne, Rel::Gt, Rel::Ge, Rel::Lt, Rel::Le};
        std::swap(t.a, t.b);
        t.rel = kSwap[t.rel];
      }
      const Update* u = t.a.kind == Sym::Local ? updateOf(t.a.v) : nullptr;
      const bool isBound = t.b.kind == Sym::Const || (t.b.kind == Sym::Local && !sets.count(t.b.v));
      if (!u || !isBound || t.isEq || sets[u->local] != 1 || u->at > firstBack || u->step == 0 || u->step == INT32_MIN)
        continue;
      if (t.rel != Rel::Ne && (u->step > 0) != (t.rel == Rel::Lt || t.rel == Rel::Le))
        continue;
      l.isCounted = true;
      l.rel = t.rel, l.isSigned = t.isSigned, l.isAfter = t.a.isAfter, l.local = u->local, l.step = u->step;
      l.bound = {t.b.kind == Sym::Const, t.b.v};
      return l;
    }
  }
  return l;
}

struct WasmCompiler;

}  // namespace

// The code of a module. Each function is compiled at its first call, together with copies of the small functions that it
// calls, so that these can be inlined. Calls to others go to a stub until there is code, and are patched then.
struct WasmCode {
  // What is left to do for functions after their lowering. Everything is its own, so that any thread can compile it
  struct Unit {
    static constexpr uint32_t NO_LOOP = UINT32_MAX;
    struct Callee {
      uint32_t func;
      void* fn;  // that the unit calls
    };
    uint32_t func = 0, loop = NO_LOOP;
    bool isQuick = false, verifyIR = false;
    std::shared_ptr<JitCodeCache> cache;  // the code can stay here only as long as this
    std::unique_ptr<IRModule> M;
    Vec<JitSym> syms;
    u32 root = 0;
    std::unordered_map<Sym, Callee> callees;
    std::shared_ptr<std::atomic<bool>> stop = std::make_shared<std::atomic<bool>>(false);

    std::unique_ptr<JitImage> img;
    void* fn = nullptr;
    std::string err;
    std::atomic<bool> isDone{false};

    bool compile(Target& T);
  };

  const Module& mod;
  CompiledModule& out;
  const bool guardMem0, verifyIR, isPolled;
  const Tier tier;
  std::unique_ptr<Target> target;
  std::shared_ptr<JitCodeCache> cache = std::make_shared<JitCodeCache>();
  std::vector<std::unique_ptr<JitImage>> images;
  std::shared_ptr<std::atomic<bool>> hasReady = std::make_shared<std::atomic<bool>>(false);
  std::vector<std::shared_ptr<Unit>> running;  // what compiler threads work on

  uint32_t numImportedFuncs = 0;
  std::vector<ValType> globalTypes, tableElemTypes;
  std::vector<uint8_t> fixedTable, constTable;  // never grown; never changed after the instantiation
  std::vector<uint32_t> fixedTableLen;
  std::vector<std::vector<uint32_t>> constTableFuncs;
  std::vector<uint32_t> callSites;  // of each function in the module
  std::vector<uint8_t> isRef;       // a table, a reference or an export can lead to the function

  // Indices in the unit that is being compiled, UINT32_MAX: none. Its stubs are a second unit, made meanwhile.
  struct Indices {
    std::vector<uint32_t> func, sig, fastHostSig;
  } indices[2];
  uint32_t units = 0;

  struct Site {
    JitImage* img;
    uint32_t at;  // in extRel32 or extGot
    bool isBranch;
  };
  static void patch(const Site& at, void* fn) {
    if (at.isBranch)
      at.img->patchExtCall(at.img->extRel32[at.at], fn);
    else
      at.img->patchGotSlot(at.at, fn);
  }
  std::vector<std::vector<Site>> sites;  // calls of functions without optimized code
  std::unordered_map<uint64_t, void*> loopFns;  // of function and loop
  std::vector<void*> compileFns;         // per type: compiles ctx->lazyIdx and calls it
  std::vector<EntryFn> entries;          // per type

  WasmCode(const Module& m, CompiledModule& o, const CodeOptions& options);
  bool begin(std::string& err);
  bool compile(IRModule& M, Vec<JitSym>& syms, int optLevel, Obj& obj, std::string& err);
  bool makeStubs(const std::vector<uint32_t>& funcs, std::string& err);
  ~WasmCode();
  bool makeFunc(uint32_t func, VmAsyncJit* helpers, std::string& err);
  std::shared_ptr<Unit> lower(WasmCompiler& c, u32 root, std::string& err);
  std::shared_ptr<Unit> lowerLoop(uint32_t func, uint32_t loop, std::string& err);
  std::shared_ptr<Unit> lowerFunc(uint32_t func, std::string& err);
  void* place(Unit& u);
  void setCode(uint32_t func, void* fn, bool isQuick);
  bool compileLater(uint32_t func, uint32_t loop, VmAsyncJit& helpers, std::string& err);
  std::vector<uint32_t> takeReady();
  size_t copyLimit(uint32_t func) const;
  bool startsQuick(uint32_t func) const;
  void* makeLoopCode(uint32_t func, uint32_t loop, VmAsyncJit* helpers, std::string& err);
  // How often a function runs in the code of the quick compiler, a round of a loop counts as well. Its optimization takes
  // as long as about so many runs, and the time of both grows with its size
  static constexpr int32_t kQuickRuns = 1 << 15;
  // After how many more it asks again for the code of a compiler thread
  static constexpr int32_t kAskRuns = 1 << 10;
  // Called at least in each 16th run of a function that is optimized now
  bool isWarm(uint32_t func) const {
    return out.isOptimized[func] || (out.hasCode[func] && out.callsLeft[func] <= kQuickRuns - kQuickRuns / 16);
  }
  EntryFn entry(uint32_t typeIdx, std::string& err);
};

namespace {

struct WasmCompiler {
  static constexpr u8 TC_WASM_OBJ = 28;   // fields and elements
  static constexpr u8 TC_WASM_TYPE = 29;  // type and length of an object
  static constexpr u8 TC_WASM_CTX = 30;
  static constexpr u8 TC_WASM_MEM = 31;
  // Bodies up to this size, in bytes, are copied for the inliner, which takes about 40 to 80 instructions in loops
  static constexpr size_t kCopyBytes = 128;

  WasmCode& code;
  WasmCode::Indices& at;
  const Module& mod;
  const Target* target;
  const bool guardMem0;
  std::unique_ptr<IRModule> owned = std::make_unique<IRModule>();
  IRModule& M = *owned;
  Vec<JitSym> syms;
  u32 hostCache[H_COUNT];
  u32 simdLoadLaneCache = UINT32_MAX;
  const std::vector<uint32_t>& funcTypeIds;
  const std::vector<uint8_t>&fixedTable, &constTable;
  const std::vector<uint32_t>& fixedTableLen;
  const std::vector<std::vector<uint32_t>>& constTableFuncs;
  const std::vector<ValType>&globalTypes, &tableElemTypes;
  const uint32_t numImportedFuncs;
  std::vector<uint32_t> bodies, externs, types, fastTypes;  // what this unit has an index for
  size_t copied = 0, copyLimit = 0;
  u32 loopSig = UINT32_MAX;  // quick code is a unit of one function
  bool hasProfile = false;  // quick code ran before, so what it calls often is known
  bool isQuick = false;  // counts its calls and rounds of loops
  bool hasStateAtLoop = false;  // values on the stack or a handler, so that optimized code can not go on there
  struct VecConst16 {
    uint8_t bytes[16];
    u32 gIdx;
  };
  std::vector<VecConst16> vecConsts;

  explicit WasmCompiler(WasmCode& c)
      : code(c), at(c.indices[c.units++]), mod(c.mod), target(c.target.get()), guardMem0(c.guardMem0), funcTypeIds(c.out.funcTypeIds),
        fixedTable(c.fixedTable), constTable(c.constTable), fixedTableLen(c.fixedTableLen),
        constTableFuncs(c.constTableFuncs), globalTypes(c.globalTypes), tableElemTypes(c.tableElemTypes),
        numImportedFuncs(c.numImportedFuncs) {
    for (u32& i : hostCache)
      i = UINT32_MAX;
    vmInitModule(M, *target);
    vmRegLegalizeHelpers(M, syms, *target);
  }
  ~WasmCompiler() {
    for (const auto* funcs : {&bodies, &externs})
      for (uint32_t f : *funcs)
        at.func[f] = UINT32_MAX;
    for (uint32_t t : types)
      at.sig[t] = UINT32_MAX;
    for (uint32_t t : fastTypes)
      at.fastHostSig[t] = UINT32_MAX;
    code.units--;
  }

  static bool isFastHostType(const FuncType& ft) {
    if (ft.results.size() != 1 || ft.params.empty() || ft.params.size() > 2)
      return false;
    ValType r = ft.results[0];
    if (r != ValType::I32 && r != ValType::F64)
      return false;
    for (ValType p : ft.params)
      if (p != r)
        return false;
    return true;
  }

  // The signature of a call with `hidden` pointers before the parameters
  u32 addSig(const FuncType& ft, u32 hidden) {
    CallSig& sig = M.sigs.add();
    Vec<AbiArg> ps;
    ps.resize(hidden + (u32)ft.params.size());
    for (u32 k = 0; k < ps.n; k++) {
      ps[k].ty = k < hidden ? (u8)IT_W : wasmToIrTy(ft.params[k - hidden]);
      ps[k].size = k < hidden ? kPtrSz : abiTypeSize(ps[k].ty);
    }
    AbiArg ret;
    if (const u8 ty = funcRetIrTy(ft); ty != IT_VOID) {
      ret.ty = ty;
      ret.size = abiTypeSize(ty);
      sig.retTy.push(ty);
    }
    AbiSig abi;
    abiSignature(M, ps, ret, abi);
    sig.locs = std::move(abi.locs);
    sig.rets = std::move(abi.rets);
    sig.locFirst = std::move(abi.locFirst);
    sig.argStack = abi.argStack;
    sig.pop = abi.pop;
    return M.sigs.n - 1;
  }
  u32 sigOf(uint32_t typeIdx) {
    u32& sig = at.sig[typeIdx];
    if (sig == UINT32_MAX) {
      sig = addSig(mod.types[typeIdx], 1);
      types.push_back(typeIdx);
    }
    return sig;
  }
  u32 fastHostSigOf(uint32_t typeIdx) {
    u32& sig = at.fastHostSig[typeIdx];
    if (sig == UINT32_MAX) {
      sig = addSig(mod.types[typeIdx], 2);
      fastTypes.push_back(typeIdx);
    }
    return sig;
  }

  IRFunc* addFunc(const char* kind, uint32_t id, const FuncType& ft, bool exported) {
    char name[64];
    std::snprintf(name, sizeof name, "wasm_%s_%u", kind, id);
    IRFunc* f = vmAddIRFunc(M, name, funcRetIrTy(ft), {IT_W}, exported);
    for (ValType vt : ft.params)
      f->paramTy.push(wasmToIrTy(vt));
    f->nparams = f->paramTy.n;
    return f;
  }

  bool isCopied(uint32_t func) {
    if (func < numImportedFuncs)
      return mod.isDirect(func) || isFastHostType(mod.types[funcTypeIds[func]]);
    if (hasProfile && !code.isWarm(func))
      return false;
    const size_t n = mod.funcs[func - numImportedFuncs].code.size();
    const bool once = code.callSites[func] == 1 && !code.isRef[func];
    if (n > (once ? 4 * kCopyBytes : kCopyBytes) || copied + n > copyLimit)
      return false;
    copied += n;
    return true;
  }
  // fn(ctx, locals) with the result of the function's type
  u32 loopSigOf(uint32_t typeIdx) {
    if (loopSig == UINT32_MAX) {
      FuncType ft;
      ft.results = mod.types[typeIdx].results;
      loopSig = addSig(ft, 2);
    }
    return loopSig;
  }
  // The index of a function of the module in this unit
  u32 funcOf(uint32_t func, bool root = false) {
    u32& idx = at.func[func];
    if (idx == UINT32_MAX) {
      idx = addFunc("fn", func, mod.types[funcTypeIds[func]], root)->index;
      (root || isCopied(func) ? bodies : externs).push_back(func);
    }
    return idx;
  }

  u32 hostFn(HostId id) { return vmGetHost(M, syms, kHostDescs, hostCache, id); }

  u32 simdLoadLaneFn() {
    if (simdLoadLaneCache == UINT32_MAX)
      simdLoadLaneCache = vmRegHost(M, syms, "rivr_wasm_simd_load_lane", (void*)rivr_wasm_simd_load_lane, IT_VOID,
                                    {IT_W, IT_W, IT_W, kI64Ty, IT_W, IT_W, IT_W}, true);
    return simdLoadLaneCache;
  }

  bool canVecOp(u8 vecTy, u32 cap) const {
    return target && (target->features & FT_VEC) && !target->vec.words && target->vec.bytes >= 16 &&
           target->vec.width(vecTy) >= 16 && (target->vec.caps[vecTy - IT_V8] & cap) == cap;
  }

  bool hasNativeVec() const {
    return kIs64 && target && canVecOp(IT_V32, VC_LOGIC) && (!target->bigEndian || target->vec.perm >= 16);
  }
  bool isRevVec() const { return target && target->bigEndian && hasNativeVec(); }
  bool hasX86VInsert() const {
    return target && target->name && std::string_view(target->name) == "x86-64";
  }

  u32 addVecConst16(const uint8_t bytes[16]) {
    for (const VecConst16& vc : vecConsts)
      if (std::memcmp(vc.bytes, bytes, 16) == 0)
        return vc.gIdx;
    u32 gIdx = M.globals.n;
    char nb[32];
    std::snprintf(nb, sizeof(nb), "__wasm_v128_%u", gIdx);
    ::Global g;
    g.name = strtab.intern(nb);
    g.sect = ::Global::RODATA;
    g.align = 16;
    g.size = 16;
    g.data.resize(16);
    std::memcpy(g.data.p, bytes, 16);
    M.globals.push(std::move(g));
    VecConst16 entry;
    std::memcpy(entry.bytes, bytes, 16);
    entry.gIdx = gIdx;
    vecConsts.push_back(entry);
    return gIdx;
  }

  Inst* loadVecConst16(IRFunc* f, Block* b, const uint8_t bytes[16], u8 vecTy = IT_V32) {
    u32 gIdx = addVecConst16(bytes);
    Inst* g = emit(f, b, Op::Global, IT_W);
    g->imm = gIdx;
    return emitVLoad16(f, b, g, vecTy, TC_RO);
  }

  // On big-endian hosts with 16-byte VPerm, Wasm v128 registers hold all 16 bytes
  // reversed so every lane width (i8x16..f64x2) is in native big-endian order at
  // mirrored index (nLanes - 1 - lane) with zero bitcast conversions.
  Inst* emitRevBytes16(IRFunc* f, Block* b, Inst* v) {
    static constexpr uint8_t kRev16[16] = {15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0};
    Inst* mask = loadVecConst16(f, b, kRev16, IT_V8);
    return emit(f, b, Op::VPerm, IT_V8, asVec(f, b, v, IT_V8), mask);
  }

  static Inst* asVec(IRFunc* f, Block* b, Inst* v, u8 dstVTy) {
    if (v->ty == dstVTy)
      return v;
    return emit(f, b, Op::Bitcast, dstVTy, v);
  }

  // pmuludq and pmuldq: the products of the 32 low bits of each 64-bit lane
  static Inst* mulLow32(IRFunc* f, Block* b, Inst* x, Inst* y, bool sgn) {
    Inst* i = emit(f, b, Op::VMach, IT_V64, x, y);
    i->imm = sgn ? 0x928 : 0x5f4;
    return i;
  }
  Inst* mul64x2(IRFunc* f, Block* b, Inst* x, Inst* y) const {
    if (!hasX86VInsert() || canVecOp(IT_V64, VC_MUL))
      return emit(f, b, Op::Mul, IT_V64, x, y);
    const auto high = [&](Inst* v) { return emit(f, b, Op::ShrL, IT_V64, v, cnst(f, b, 32)); };
    Inst* mid = emit(f, b, Op::Add, IT_V64, mulLow32(f, b, high(x), y, false), mulLow32(f, b, x, high(y), false));
    return emit(f, b, Op::Add, IT_V64, mulLow32(f, b, x, y, false), emit(f, b, Op::Shl, IT_V64, mid, cnst(f, b, 32)));
  }
  // The products, twice as wide, of the low or high half of the lanes of `srcTy`
  Inst* extMul(IRFunc* f, Block* b, Inst* x, Inst* y, u8 srcTy, bool high, bool sgn) const {
    const u8 dstTy = (u8)(srcTy + 1);
    const bool x86 = hasX86VInsert();
    const auto half = [&](u8 ty, Inst* p, Inst* q) {
      Inst* z = emit(f, b, Op::VZip, ty, p, q);
      z->imm = high;
      return z;
    };
    if (srcTy == IT_V32 && x86 && (!sgn || canVecOp(IT_V32, VC_SMIN)))  // (pmuldq and pminsd are SSE4.1)
      return mulLow32(f, b, asVec(f, b, half(srcTy, x, x), IT_V64), asVec(f, b, half(srcTy, y, y), IT_V64), sgn);
    if (srcTy == IT_V32 || (srcTy == IT_V16 && x86))
      return asVec(f, b, half(srcTy, emit(f, b, Op::Mul, srcTy, x, y), emit(f, b, sgn ? Op::MulHS : Op::MulHU, srcTy, x, y)), dstTy);
    const auto wide = [&](Inst* v) {
      Inst* u = emit(f, b, Op::VUnpack, dstTy, v);
      u->size = (u8)laneBytes(srcTy);
      u->sign = sgn;
      u->imm = high;
      return u;
    };
    return emit(f, b, Op::Mul, dstTy, wide(x), wide(y));
  }

  // Vector operations that only x86 has an instruction for, or a short sequence of them (SSE4.1)
  bool hasX86Sse41() const { return hasX86VInsert() && canVecOp(IT_V32, VC_SMIN); }
  enum X86Vec : u32 { X_UNARY = 1u << 15,
                      X_IMM8 = 1u << 14 };  // (XMach of codegen/x86/x86.h)
  static Inst* x86(IRFunc* f, Block* b, u32 insn, u8 ty, Inst* x, Inst* y = nullptr) {
    Inst* i = y ? emit(f, b, Op::VMach, ty, x, y) : emit(f, b, Op::VMach, ty, x);
    i->imm = y ? insn : insn | X_UNARY;
    return i;
  }
  static u32 withImm(u32 insn, u32 imm8) { return insn | X_IMM8 | imm8 << 16; }
  Inst* splat(IRFunc* f, Block* b, u8 ty, i64 bits) const {
    const u8 ints = ty == IT_VF32 ? (u8)IT_V32 : ty == IT_VF64 ? (u8)IT_V64
                                                               : ty;
    return asVec(f, b, emit(f, b, Op::VSplat, ints, cnst(f, b, bits)), ty);
  }
  // null if there is none
  Inst* x86VecBinary(IRFunc* f, Block* b, u32 sub, Inst* x, Inst* y) const {
    if (!hasX86Sse41())
      return nullptr;
    const auto ints = [&](u32 insn, u8 from, u8 to) { return x86(f, b, insn, to, asVec(f, b, x, from), asVec(f, b, y, from)); };
    switch (sub) {
    case 101: return ints(0x563, IT_V16, IT_V8);  // i8x16.narrow_i16x8_s, _u
    case 102: return ints(0x567, IT_V16, IT_V8);
    case 111: return ints(0x5ec, IT_V8, IT_V8);  // i8x16.add_sat_s, sub_sat_s, sub_sat_u
    case 114: return ints(0x5e8, IT_V8, IT_V8);
    case 115: return ints(0x5d8, IT_V8, IT_V8);
    case 130: {  // i16x8.q15mulr_sat_s: the instruction makes 0x8000 of -1 * -1
      Inst* p = ints(0x90b, IT_V16, IT_V16);
      return emit(f, b, Op::Xor, IT_V16, p, x86(f, b, 0x575, IT_V16, p, splat(f, b, IT_V16, 0x8000)));
    }
    case 133: return ints(0x56b, IT_V32, IT_V16);  // i16x8.narrow_i32x4_s, _u
    case 134: return ints(0x92b, IT_V32, IT_V16);
    case 143: return ints(0x5ed, IT_V16, IT_V16);  // i16x8.add_sat_s, sub_sat_s, sub_sat_u
    case 146: return ints(0x5e9, IT_V16, IT_V16);
    case 147: return ints(0x5d9, IT_V16, IT_V16);
    case 232:  // f32x4.min, max
    case 233:
    case 244:  // f64x2.min, max
    case 245: {
      // minps gives its second operand for zeros and NaNs, so both orders are asked. cmpordps, then, tells NaNs
      const bool isMin = sub == 232 || sub == 244, f64 = sub >= 244;
      const u8 ty = f64 ? IT_VF64 : IT_VF32, logic = f64 ? IT_V64 : IT_V32;
      const u32 pre = f64 ? 0x500 : 0x400, insn = pre | (isMin ? 0x5d : 0x5f);
      x = asVec(f, b, x, ty), y = asVec(f, b, y, ty);
      const auto bits = [&](Inst* v) { return asVec(f, b, v, logic); };
      Inst* m = emit(f, b, isMin ? Op::Or : Op::And, logic, bits(x86(f, b, insn, ty, x, y)), bits(x86(f, b, insn, ty, y, x)));
      Inst* ordered = bits(x86(f, b, withImm(pre | 0xc2, 7), ty, x, y));
      Inst* nan = splat(f, b, logic, f64 ? 0x7ff8000000000000ll : 0x7fc00000);
      Inst* isNan = x86(f, b, 0x5df, logic, ordered, nan);  // pandn
      return asVec(f, b, emit(f, b, Op::Or, logic, emit(f, b, Op::And, logic, m, ordered), isNan), ty);
    }
    default: return nullptr;
    }
  }
  Inst* x86VecUnary(IRFunc* f, Block* b, u32 sub, Inst* x) {
    if (!hasX86Sse41())
      return nullptr;
    const auto op = [&](Op o, u8 ty, Inst* p, Inst* q) { return emit(f, b, o, ty, asVec(f, b, p, ty), asVec(f, b, q, ty)); };
    const auto shr = [&](u8 ty, Inst* v, u32 n) { return emit(f, b, Op::ShrL, ty, asVec(f, b, v, ty), cnst(f, b, n)); };
    const auto toF32 = [&](Inst* v) {
      Inst* c = emit(f, b, Op::IToF, IT_VF32, asVec(f, b, v, IT_V32));
      c->sign = true;
      return c;
    };
    switch (sub) {
    case 94: return x86(f, b, 0x55a, IT_VF32, asVec(f, b, x, IT_VF64));  // f32x4.demote_f64x2_zero
    case 98: {                                                         // i8x16.popcnt: by halves of bytes
      static constexpr uint8_t kBits[16] = {0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4};
      Inst *table = loadVecConst16(f, b, kBits, IT_V8), *low = splat(f, b, IT_V8, 15);
      const auto count = [&](Inst* v) { return emit(f, b, Op::VPerm, IT_V8, table, op(Op::And, IT_V8, v, low)); };
      return emit(f, b, Op::Add, IT_V8, count(x), count(shr(IT_V16, x, 4)));
    }
    case 124: return x86(f, b, 0x904, IT_V16, splat(f, b, IT_V8, 1), asVec(f, b, x, IT_V8));  // extadd_pairwise
    case 125: return x86(f, b, 0x904, IT_V16, asVec(f, b, x, IT_V8), splat(f, b, IT_V8, 1));
    case 126: return x86(f, b, 0x5f5, IT_V32, asVec(f, b, x, IT_V16), splat(f, b, IT_V16, 1));
    case 127: return op(Op::Add, IT_V32, op(Op::And, IT_V32, x, splat(f, b, IT_V32, 0xffff)), shr(IT_V32, x, 16));
    case 192: {  // i64x2.abs
      if (!canVecOp(IT_V64, VC_LT))
        return nullptr;
      x = asVec(f, b, x, IT_V64);
      Inst* neg = x86(f, b, 0x937, IT_V64, splat(f, b, IT_V64, 0), x);
      return op(Op::Sub, IT_V64, op(Op::Xor, IT_V64, x, neg), neg);
    }
    case 248:    // i32x4.trunc_sat_f32x4_s, relaxed_trunc
    case 257: {  // cvttps2dq makes 0x80000000 of all that does not fit
      x = asVec(f, b, x, IT_VF32);
      Inst* big = x86(f, b, withImm(0x4c2, 2), IT_VF32, splat(f, b, IT_VF32, 0x4f000000), x);  // cmpleps
      Inst* num = op(Op::And, IT_V32, x, x86(f, b, withImm(0x4c2, 7), IT_VF32, x, x));
      return op(Op::Xor, IT_V32, x86(f, b, 0x65b, IT_V32, asVec(f, b, num, IT_VF32)), big);
    }
    case 249:    // i32x4.trunc_sat_f32x4_u, relaxed_trunc
    case 258: {  // the part up to 2^31, and what is above it. maxps with 0 as second operand makes 0 of NaN
      Inst *zero = splat(f, b, IT_VF32, 0), *half = splat(f, b, IT_VF32, 0x4f000000);
      x = x86(f, b, 0x45f, IT_VF32, asVec(f, b, x, IT_VF32), zero);
      Inst* above = emit(f, b, Op::FSub, IT_VF32, x, half);
      Inst* big = x86(f, b, withImm(0x4c2, 2), IT_VF32, half, above);
      Inst* high = op(Op::Xor, IT_V32, x86(f, b, 0x65b, IT_V32, x86(f, b, 0x45f, IT_VF32, above, zero)), big);
      return op(Op::Add, IT_V32, x86(f, b, 0x65b, IT_V32, x), high);
    }
    case 251:  // f32x4.convert_i32x4_u: both halves and the product are exact
      return emit(f, b, Op::FAdd, IT_VF32,
                  emit(f, b, Op::FMul, IT_VF32, toF32(shr(IT_V32, x, 16)), splat(f, b, IT_VF32, 0x47800000)),
                  toF32(op(Op::And, IT_V32, x, splat(f, b, IT_V32, 0xffff))));
    case 252:    // i32x4.trunc_sat_f64x2_s_zero, relaxed_trunc
    case 259: {
      x = asVec(f, b, x, IT_VF64);
      Inst* num = op(Op::And, IT_V64, x, x86(f, b, withImm(0x5c2, 7), IT_VF64, x, x));
      return x86(f, b, 0x5e6, IT_V32, x86(f, b, 0x55d, IT_VF64, asVec(f, b, num, IT_VF64), splat(f, b, IT_VF64, 0x41dfffffffc00000ll)));
    }
    case 253:    // i32x4.trunc_sat_f64x2_u_zero, relaxed_trunc
    case 260: {  // added to 2^52 the integer is the low word
      Inst* zero = splat(f, b, IT_VF64, 0);
      x = x86(f, b, 0x55d, IT_VF64, x86(f, b, 0x55f, IT_VF64, asVec(f, b, x, IT_VF64), zero), splat(f, b, IT_VF64, 0x41efffffffe00000ll));
      x = emit(f, b, Op::FAdd, IT_VF64, x86(f, b, withImm(0xd09, 11), IT_VF64, x), splat(f, b, IT_VF64, 0x4330000000000000ll));
      return x86(f, b, withImm(0x4c6, 0x88), IT_V32, asVec(f, b, x, IT_V32), asVec(f, b, zero, IT_V32));
    }
    case 254: return x86(f, b, 0x6e6, IT_VF64, asVec(f, b, x, IT_V32));  // f64x2.convert_low_i32x4_s, _u
    case 255: {
      Inst* exp = splat(f, b, IT_V64, 0x4330000000000000ll);
      Inst* wide = emit(f, b, Op::VZip, IT_V32, asVec(f, b, x, IT_V32), splat(f, b, IT_V32, 0));
      return emit(f, b, Op::FSub, IT_VF64, asVec(f, b, op(Op::Or, IT_V64, wide, exp), IT_VF64), asVec(f, b, exp, IT_VF64));
    }
    default: return nullptr;
    }
  }
  // any_true, all_true and bitmask, from the signs of lanes
  Inst* x86VecToWord(IRFunc* f, Block* b, u32 sub, Inst* x) const {
    if (!hasX86Sse41())
      return nullptr;
    const auto signs = [&](u32 insn, u8 ty, Inst* v) { return x86(f, b, insn, IT_W, asVec(f, b, v, ty)); };
    const auto zeros = [&](u32 insn, u8 ty) { return signs(0x5d7, IT_V8, x86(f, b, insn, ty, asVec(f, b, x, ty), splat(f, b, ty, 0))); };
    switch (sub) {
    case 83: return emit(f, b, Op::Ne, IT_W, zeros(0x574, IT_V8), cnst(f, b, 0xffff));
    case 99: return emit(f, b, Op::Eq, IT_W, zeros(0x574, IT_V8), cnst(f, b, 0));
    case 131: return emit(f, b, Op::Eq, IT_W, zeros(0x575, IT_V16), cnst(f, b, 0));
    case 163: return emit(f, b, Op::Eq, IT_W, zeros(0x576, IT_V32), cnst(f, b, 0));
    case 195: return emit(f, b, Op::Eq, IT_W, zeros(0x929, IT_V64), cnst(f, b, 0));
    case 100: return signs(0x5d7, IT_V8, x);  // pmovmskb, packsswb before it, movmskps, movmskpd
    case 132: return emit(f, b, Op::And, IT_W, signs(0x5d7, IT_V8, x86(f, b, 0x563, IT_V8, asVec(f, b, x, IT_V16), asVec(f, b, x, IT_V16))), cnst(f, b, 0xff));
    case 164: return signs(0x450, IT_VF32, x);
    case 196: return signs(0x550, IT_VF64, x);
    default: return nullptr;
    }
  }
  static Inst* x86Insert(IRFunc* f, Block* b, Inst* vec, Inst* word, u32 size, u32 lane) {
    if (size == 1)
      return x86(f, b, withImm(0xd20, lane), IT_V8, asVec(f, b, vec, IT_V8), word);
    const u8 ty = size == 2 ? IT_V16 : size == 4 ? IT_V32
                                                 : IT_V64;
    Inst* i = emit(f, b, Op::VInsertLane, ty, asVec(f, b, vec, ty), word);
    i->size = (u8)size;
    i->imm = lane;
    return i;
  }
  // Shifts of bytes, and of 64 bits with the sign, by 16-bit and unsigned ones
  Inst* x86VecShift(IRFunc* f, Block* b, u32 sub, Inst* x, Inst* count) const {
    if (!hasX86Sse41() || !target->vec.shiftBy || (sub > 109 && sub != 204))
      return nullptr;
    const bool bytes = sub <= 109, left = sub == 107;
    const u8 ty = bytes ? IT_V8 : IT_V64, by = bytes ? IT_V16 : IT_V64;
    const u32 bits = bytes ? 8 : 64;
    const bool isConst = count->op == Op::Const;
    Inst* n = isConst ? cnst(f, b, count->imm & (bits - 1)) : emit(f, b, Op::And, IT_W, count, cnst(f, b, bits - 1));
    if (isConst && !n->imm)
      return x;
    const auto lanes = [&](u8 t, i64 v, Op o) {  // v << n or v >> n
      if (isConst)
        return splat(f, b, t, o == Op::Shl ? v << n->imm : (i64)((u64)v >> n->imm));
      return emit(f, b, Op::VSplat, t, emit(f, b, o, IT_W, cnst(f, b, v), n));
    };
    Inst* r = emit(f, b, left ? Op::Shl : Op::ShrL, by, asVec(f, b, x, by), isConst ? n : emit(f, b, Op::VSplat, by, n));
    r = asVec(f, b, r, ty);
    if (bytes)
      r = emit(f, b, Op::And, ty, r, lanes(ty, 0xff, left ? Op::Shl : Op::ShrL));
    if (sub == 108 || sub == 204) {
      Inst* sign = lanes(ty, bytes ? 0x80 : INT64_MIN, Op::ShrL);
      r = emit(f, b, Op::Sub, ty, emit(f, b, Op::Xor, ty, r, sign), sign);
    }
    return r;
  }

  static Inst* emitVLoad16(IRFunc* f, Block* b, Inst* ptr, u8 vecTy, u8 tc = TC_ANY, bool vol = false) {
    u32 esz = laneBytes(vecTy);
    u32 lanes = 16 / esz;
    Inst* vl = emit(f, b, Op::VLoad, vecTy, ptr, cnst(f, b, lanes));
    vl->size = (u8)esz;
    vl->tc = tc;
    vl->vol = vol;
    return vl;
  }

  static void emitVStore16(IRFunc* f, Block* b, Inst* ptr, Inst* val, u8 vecTy, u8 tc = TC_ANY, bool vol = false) {
    u32 esz = laneBytes(vecTy);
    u32 lanes = 16 / esz;
    Inst* vs = emit(f, b, Op::VStore, IT_VOID, ptr, val, cnst(f, b, lanes));
    vs->size = (u8)esz;
    vs->tc = tc;
    vs->vol = vol;
  }

  Inst* emitVLoad16Unaligned(IRFunc* f, Block* b, Inst* ptr, u8 vecTy, u8 tc = TC_ANY, bool vol = false) const {
    if (target && target->vec.align > 1) {
      Inst* tmp = allocV128Slot(f, b);
      copyV128(f, b, tmp, ptr, vol, TC_ANY, tc);
      return emitVLoad16(f, b, tmp, vecTy, TC_ANY, vol);
    }
    return emitVLoad16(f, b, ptr, vecTy, tc, vol);
  }

  void emitVStore16Unaligned(IRFunc* f, Block* b, Inst* ptr, Inst* val, u8 vecTy, u8 tc = TC_ANY,
                             bool vol = false) const {
    if (target && target->vec.align > 1) {
      Inst* tmp = allocV128Slot(f, b);
      emitVStore16(f, b, tmp, val, vecTy, TC_ANY, vol);
      copyV128(f, b, ptr, tmp, vol, tc, TC_ANY);
      return;
    }
    emitVStore16(f, b, ptr, val, vecTy, tc, vol);
  }

  Inst* loadCanonV128(IRFunc* f, Block* b, Inst* ptr, u8 vecTy = IT_V32, u8 tc = TC_ANY, bool vol = false,
                      bool aligned = false) {
    u8 rawTy = isRevVec() ? (u8)IT_V8 : vecTy;
    Inst* v = aligned ? emitVLoad16(f, b, ptr, rawTy, tc, vol) : emitVLoad16Unaligned(f, b, ptr, rawTy, tc, vol);
    if (isRevVec())
      v = asVec(f, b, emitRevBytes16(f, b, v), vecTy);
    return v;
  }

  void storeCanonV128(IRFunc* f, Block* b, Inst* ptr, Inst* val, u8 tc = TC_ANY, bool vol = false,
                      bool aligned = false) {
    Inst* v = isRevVec() ? emitRevBytes16(f, b, val) : asVec(f, b, val, IT_V32);
    u8 rawTy = isRevVec() ? IT_V8 : IT_V32;
    if (aligned)
      emitVStore16(f, b, ptr, v, rawTy, tc, vol);
    else
      emitVStore16Unaligned(f, b, ptr, v, rawTy, tc, vol);
  }

  Inst* vecToSlot(IRFunc* f, Block* b, Inst* v) {
    Inst* ptr = allocV128Slot(f, b);
    storeCanonV128(f, b, ptr, v, TC_ANY, false, true);
    return ptr;
  }

  Inst* slotToVec(IRFunc* f, Block* b, Inst* ptr, u8 vecTy = IT_V32, u8 tc = TC_ANY) {
    return loadCanonV128(f, b, ptr, vecTy, tc, false, true);
  }

  static void emitFence(IRFunc* f, Block* b, Fence kind) {
    Inst* fn = emit(f, b, Op::AtomicRmw, IT_VOID);
    fn->imm = fenceImm(kind);
  }

  static Inst* emit(IRFunc* f, Block* b, Op op, u8 ty) { return f->emitEnd(b, op, ty, IRFunc::zeroLoc); }
  static Inst* emit(IRFunc* f, Block* b, Op op, u8 ty, Inst* a) { return f->emitEnd(b, op, ty, IRFunc::zeroLoc, a); }
  static Inst* emit(IRFunc* f, Block* b, Op op, u8 ty, Inst* a, Inst* y) {
    return f->emitEnd(b, op, ty, IRFunc::zeroLoc, a, y);
  }
  static Inst* emit(IRFunc* f, Block* b, Op op, u8 ty, Inst* a, Inst* y, Inst* z) {
    return f->emitEnd(b, op, ty, IRFunc::zeroLoc, a, y, z);
  }
  static Inst* emitCall(IRFunc* f, Block* b, u32 fnIdx, u8 retTy, std::initializer_list<Inst*> args) {
    Inst* c = emit(f, b, Op::Call, retTy);
    c->imm = fnIdx;
    for (Inst* a : args)
      addArg(c, a);
    return c;
  }
  static Block* newBlk(IRFunc* f) { return f->newBlock(nullptr); }
  static void link(Block* from, Block* to) { irAddEdge(from, to); }
  static void br(IRFunc* f, Block* from, Block* to) { irEmitBr(f, from, to, IRFunc::zeroLoc); }
  static void condBr(IRFunc* f, Block* from, Inst* cond, Block* t, Block* e) {
    irEmitCondBr(f, from, cond, t, e, IRFunc::zeroLoc);
  }

  static Inst* cnst(IRFunc* f, Block* b, i64 v, u8 ty = IT_W) { return f->emitConstEnd(b, v, ty); }
  static Inst* emitBswap(IRFunc* f, Block* b, Inst* x, u32 bits, u8 ty = IT_W) {
    Inst* bs = emit(f, b, Op::Bswap, ty, x);
    bs->imm = bits;
    return bs;
  }

  static Inst* zext32(IRFunc* f, Block* b, Inst* x) {
    if constexpr (!kIs64)
      return x;
    Inst* z = emit(f, b, Op::ZExt, IT_W, x);
    z->imm = 32;
    return z;
  }
  // An index, a size or a count of a table as a word, which is over any size if it does not fit
  static Inst* tableWord(IRFunc* f, Block* b, Inst* x, bool is64) {
    if (!is64)
      return zext32(f, b, x);
    Inst* fits = emit(f, b, Op::LeU, IT_W, x, cnst(f, b, 0xFFFFFFFFll, kI64Ty));
    Inst* low = kIs64 ? x : emit(f, b, Op::Trunc64, IT_W, x);
    return emit(f, b, Op::Select, IT_W, fits, low, cnst(f, b, (i64)(size_t)0xFFFFFFFFu));
  }
  // The same for code that compares the whole word with the size itself
  static Inst* tableIndex(IRFunc* f, Block* b, Inst* x, bool is64) { return kIs64 && is64 ? x : tableWord(f, b, x, is64); }
  static Inst* sext32(IRFunc* f, Block* b, Inst* x) {
    if constexpr (!kIs64)
      return x;
    Inst* s = emit(f, b, Op::SExt, IT_W, x);
    s->imm = 32;
    return s;
  }
  static Inst* zextToI64(IRFunc* f, Block* b, Inst* x) {
    if constexpr (kIs64)
      return zext32(f, b, x);
    Inst* e = emit(f, b, Op::Ext64, IT_I64, x);
    e->sign = false;
    return e;
  }
  static Inst* sextToI64(IRFunc* f, Block* b, Inst* x) {
    if constexpr (kIs64)
      return sext32(f, b, x);
    Inst* e = emit(f, b, Op::Ext64, IT_I64, x);
    e->sign = true;
    return e;
  }
  // A reference as the address that it is, and back
  static Inst* refToPtr(IRFunc* f, Block* b, Inst* x) { return kIs64 ? x : emit(f, b, Op::Trunc64, IT_W, x); }
  static Inst* ptrToRef(IRFunc* f, Block* b, Inst* x) { return kIs64 ? x : zextToI64(f, b, x); }

  static Inst* truncI64ToW(IRFunc* f, Block* b, Inst* x) {
    if constexpr (kIs64)
      return zext32(f, b, x);
    return emit(f, b, Op::Trunc64, IT_W, x);
  }

  static Inst* loadField(IRFunc* f, Block* b, Inst* base, i64 off, u32 sz, u8 ty = IT_W, bool sgn = false,
                         bool vol = false, u8 tc = TC_ANY) {
    Inst* ptr = off ? emit(f, b, Op::Add, IT_W, base, cnst(f, b, off)) : base;
    Inst* ld = emit(f, b, Op::Load, ty, ptr);
    ld->size = sz;
    ld->sign = sgn;
    ld->vol = vol;
    ld->tc = tc;
    return ld;
  }

  static void storeField(IRFunc* f, Block* b, Inst* base, i64 off, Inst* val, u32 sz, bool vol = false,
                         u8 tc = TC_ANY) {
    Inst* ptr = off ? emit(f, b, Op::Add, IT_W, base, cnst(f, b, off)) : base;
    Inst* st = emit(f, b, Op::Store, IT_VOID, ptr, val);
    st->size = sz;
    st->vol = vol;
    st->tc = tc;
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

  static Inst* allocV128Slot(IRFunc* f, Block* b) { return slotAddr(f, b, addSlot(f, 16)); }

  static void copyV128(IRFunc* f, Block* b, Inst* dst, Inst* src, bool vol = false, u8 dstTc = TC_ANY,
                       u8 srcTc = TC_ANY) {
    if constexpr (kIs64) {
      Inst* lo = loadField(f, b, src, 0, 8, IT_W, false, vol, srcTc);
      Inst* hi = loadField(f, b, src, 8, 8, IT_W, false, vol, srcTc);
      storeField(f, b, dst, 0, lo, 8, vol, dstTc);
      storeField(f, b, dst, 8, hi, 8, vol, dstTc);
    } else {
      for (i64 off = 0; off < 16; off += 4) {
        Inst* w = loadField(f, b, src, off, 4, IT_W, false, vol, srcTc);
        storeField(f, b, dst, off, w, 4, vol, dstTc);
      }
    }
  }

  static Inst* scalarToRaw64(IRFunc* f, Block* b, Inst* v, ValType vt) {
    if (vt == ValType::F32)
      return zextToI64(f, b, emit(f, b, Op::Bitcast, IT_W, v));
    if (vt == ValType::F64)
      return emit(f, b, Op::Bitcast, kI64Ty, v);
    if (vt == ValType::I32)
      return zextToI64(f, b, v);
    return v;
  }

  static Inst* raw64ToScalar(IRFunc* f, Block* b, Inst* raw, ValType vt) {
    if (vt == ValType::F32)
      return emit(f, b, Op::Bitcast, IT_F32, truncI64ToW(f, b, raw));
    if (vt == ValType::F64)
      return emit(f, b, Op::Bitcast, IT_F64, raw);
    if (vt == ValType::I32)
      return truncI64ToW(f, b, raw);
    return raw;
  }

  void storeValToBuf(IRFunc* f, Block* b, Inst* bufBase, i64 byteOff, Inst* val, ValType vt) {
    if (vt == ValType::V128) {
      Inst* dst = byteOff ? emit(f, b, Op::Add, IT_W, bufBase, cnst(f, b, byteOff)) : bufBase;
      if (isVecTy(val->ty))
        storeCanonV128(f, b, dst, val, TC_ANY, false, false);
      else if (hasNativeVec() && target->vec.align <= 1)
        emitVStore16(f, b, dst, emitVLoad16(f, b, val, IT_V32), IT_V32);
      else
        copyV128(f, b, dst, val);
    } else {
      storeField(f, b, bufBase, byteOff, scalarToRaw64(f, b, val, vt), 8);
    }
  }

  Inst* loadValFromBuf(IRFunc* f, Block* b, Inst* bufBase, i64 byteOff, ValType vt) {
    if (vt == ValType::V128) {
      Inst* src = byteOff ? emit(f, b, Op::Add, IT_W, bufBase, cnst(f, b, byteOff)) : bufBase;
      if (hasNativeVec())
        return loadCanonV128(f, b, src, IT_V32, TC_ANY, false, false);
      Inst* dst = allocV128Slot(f, b);
      copyV128(f, b, dst, src);
      return dst;
    }
    Inst* raw = loadField(f, b, bufBase, byteOff, 8, kI64Ty);
    return raw64ToScalar(f, b, raw, vt);
  }

  void storeToSlot(IRFunc* f, Block* b, u32 slot, Inst* val, ValType vt, bool vol = false) {
    Inst* dst = slotAddr(f, b, slot);
    if (vt == ValType::V128) {
      if (isVecTy(val->ty))
        emitVStore16(f, b, dst, asVec(f, b, val, IT_V32), IT_V32, TC_ANY, vol);
      else if (hasNativeVec())
        emitVStore16(f, b, dst, loadCanonV128(f, b, val, IT_V32, TC_ANY, vol, false), IT_V32, TC_ANY, vol);
      else
        copyV128(f, b, dst, val, vol);
    } else {
      storeField(f, b, dst, 0, val, wasmSlotSize(vt), vol);
    }
  }

  Inst* loadFromSlot(IRFunc* f, Block* b, u32 slot, ValType vt, bool vol = false) const {
    Inst* src = slotAddr(f, b, slot);
    if (vt == ValType::V128) {
      if (hasNativeVec())
        return emitVLoad16(f, b, src, IT_V32, TC_ANY, vol);
      Inst* dst = allocV128Slot(f, b);
      copyV128(f, b, dst, src, vol);
      return dst;
    }
    return loadField(f, b, src, 0, wasmSlotSize(vt), wasmToIrTy(vt), false, vol);
  }

  void emitTrap(IRFunc* f, Block* b, Inst* ctx, TrapCode code) {
    emitCall(f, b, hostFn(H_TRAP), IT_VOID, {ctx, cnst(f, b, code)});
    if (f->retVal)
      emit(f, b, Op::Ret, IT_VOID, cnst(f, b, 0, f->retTy));
    else
      emit(f, b, Op::Ret, IT_VOID);
  }

  void emitCondTrap(IRFunc* f, Block*& cur, Inst* ctx, Inst* cond, TrapCode code) {
    Block* trapB = newBlk(f);
    Block* okB = newBlk(f);
    vmEmitCondBrProb(f, cur, cond, trapB, okB, VM_PROB_UNLIKELY);
    emitTrap(f, trapB, ctx, code);
    cur = okB;
  }

  void emitFuncReturn(IRFunc* f, Block* b, Inst* ctx, const FuncType& ft, const std::vector<Inst*>& vals) {
    if (ft.results.empty()) {
      emit(f, b, Op::Ret, IT_VOID);
      return;
    }
    bool firstIsV128 = ft.results[0] == ValType::V128;
    if (ft.results.size() > 1 || firstIsV128) {
      Inst* retBuf = loadField(f, b, ctx, offsetof(WasmCtx, retBuf), kPtrSz);
      size_t start = firstIsV128 ? 0 : 1;
      for (size_t k = start; k < ft.results.size(); k++)
        storeValToBuf(f, b, retBuf, (i64)k * 16, vals[k], ft.results[k]);
    }
    if (firstIsV128)
      emit(f, b, Op::Ret, IT_VOID);
    else
      emit(f, b, Op::Ret, IT_VOID, vals[0]);
  }

  // Build IRFunc wrapper for an imported host function
  void compileImportWrapper(uint32_t importIdx, uint32_t typeIdx, IRFunc* f) {
    const FuncType& ft = mod.types[typeIdx];
    Block* b = newBlk(f);
    Inst* ctx = emit(f, b, Op::Arg, IT_W);
    ctx->imm = 0;
    std::vector<Inst*> pArgs(ft.params.size());
    for (uint32_t k = 0; k < ft.params.size(); k++) {
      Inst* a = emit(f, b, Op::Arg, wasmToIrTy(ft.params[k]));
      a->imm = k + 1;
      pArgs[k] = a;
    }
    auto callDirect = [&](Block* b, Inst* ent, Inst* fnPtr) {
      Inst* ud = loadField(f, b, ent, offsetof(FastHost, ud), kPtrSz, IT_W, false, false, TC_RO);
      Inst* call = emit(f, b, Op::CallInd, funcRetIrTy(ft), fnPtr, ctx, ud);
      call->imm = fastHostSigOf(typeIdx);
      for (Inst* a : pArgs)
        addArg(call, a);
      if (ft.results.empty())
        emit(f, b, Op::Ret, IT_VOID);
      else
        emit(f, b, Op::Ret, IT_VOID, ft.results[0] == ValType::I32 ? zext32(f, b, call) : call);
    };
    if (mod.isDirect(importIdx)) {
      f->inlineHint = true;
      Inst* fhs = loadField(f, b, ctx, offsetof(WasmCtx, fastHosts), kPtrSz, IT_W, false, false, TC_RO);
      Inst* ent = emit(f, b, Op::Add, IT_W, fhs, cnst(f, b, (i64)importIdx * (i64)sizeof(FastHost)));
      callDirect(b, ent, loadField(f, b, ent, offsetof(FastHost, fn), kPtrSz, IT_W, false, false, TC_RO));
      return;
    }
    if (isFastHostType(ft)) {
      f->inlineHint = true;
      Inst* fhs = loadField(f, b, ctx, offsetof(WasmCtx, fastHosts), kPtrSz, IT_W, false, false, TC_RO);
      Block *bChk = newBlk(f), *bFast = newBlk(f), *bSlow = newBlk(f);
      vmEmitCondBrProb(f, b, emit(f, b, Op::Ne, IT_W, fhs, cnst(f, b, 0)), bChk, bSlow, VM_PROB_LIKELY);
      Inst* ent = importIdx ? emit(f, bChk, Op::Add, IT_W, fhs, cnst(f, bChk, (i64)importIdx * (i64)sizeof(FastHost)))
                            : fhs;
      Inst* fnPtr = loadField(f, bChk, ent, offsetof(FastHost, fn), kPtrSz, IT_W, false, false, TC_RO);
      vmEmitCondBrProb(f, bChk, emit(f, bChk, Op::Ne, IT_W, fnPtr, cnst(f, bChk, 0)), bFast, bSlow, VM_PROB_LIKELY);
      callDirect(bFast, ent, fnPtr);
      b = bSlow;
    }
    // A function of another instance, by what its references name: that has its newest code
    Inst* cells = loadField(f, b, ctx, offsetof(WasmCtx, funcCells), kPtrSz, IT_W, false, false, TC_RO);
    Inst* cell = importIdx ? emit(f, b, Op::Add, IT_W, cells, cnst(f, b, (i64)importIdx * (i64)sizeof(FuncCell))) : cells;
    Inst* owner = loadField(f, b, cell, offsetof(FuncCell, ownerCtx), kPtrSz, IT_W, false, false, TC_RO);
    Block *bLinked = newBlk(f), *bHost = newBlk(f);
    condBr(f, b, emit(f, b, Op::Ne, IT_W, owner, ctx), bLinked, bHost);
    Inst* ref = loadField(f, bLinked, cell, offsetof(FuncCell, rawRef), 8, kI64Ty, false, false, TC_RO);
    Inst* fn = loadField(f, bLinked, refToPtr(f, bLinked, ref), offsetof(FuncCell, jitFn), kPtrSz);
    Inst* call = emit(f, bLinked, Op::CallInd, funcRetIrTy(ft), fn, owner);
    call->imm = sigOf(typeIdx);
    for (Inst* a : pArgs)
      addArg(call, a);
    const bool isV128 = !ft.results.empty() && ft.results[0] == ValType::V128;
    if (ft.results.size() <= 1 && !isV128) {
      call->aux = CALL_TAIL;
    } else {  // its other results are in the buffer of its instance
      Inst* from = loadField(f, bLinked, owner, offsetof(WasmCtx, retBuf), kPtrSz);
      Inst* to = loadField(f, bLinked, ctx, offsetof(WasmCtx, retBuf), kPtrSz);
      for (size_t k = isV128 ? 0 : 1; k < ft.results.size(); k++) {
        Inst *at = cnst(f, bLinked, (i64)k * 16), *to16 = emit(f, bLinked, Op::Add, IT_W, to, at);
        copyV128(f, bLinked, to16, emit(f, bLinked, Op::Add, IT_W, from, at));
      }
    }
    if (ft.results.empty() || isV128)
      emit(f, bLinked, Op::Ret, IT_VOID);
    else
      emit(f, bLinked, Op::Ret, IT_VOID, call);
    b = bHost;
    if (!ft.params.empty()) {
      Inst* buf = loadField(f, b, ctx, offsetof(WasmCtx, argBuf), kPtrSz, IT_W, false, false, TC_RO);
      for (uint32_t k = 0; k < ft.params.size(); k++)
        storeValToBuf(f, b, buf, (i64)k * 16, pArgs[k], ft.params[k]);
    }
    emitCall(f, b, hostFn(H_HOST_CALL), IT_VOID, {ctx, cnst(f, b, importIdx), cnst(f, b, (i64)ft.params.size())});
    if (ft.results.empty() || ft.results[0] == ValType::V128) {
      // rivr_wasm_host_call already wrote all results into ctx->retBuf[2*k..2*k+1]
      emit(f, b, Op::Ret, IT_VOID);
    } else {
      Inst* retBuf = loadField(f, b, ctx, offsetof(WasmCtx, retBuf), kPtrSz, IT_W, false, false, TC_WASM_CTX);
      Inst* rv = loadValFromBuf(f, b, retBuf, 0, ft.results[0]);
      emit(f, b, Op::Ret, IT_VOID, rv);
    }
  }

  // Builds the EntryFn of a type
  void compileEntry(uint32_t typeIdx, IRFunc* ef) {
    const FuncType& ft = mod.types[typeIdx];
    Block* b = newBlk(ef);
    Inst* ctx = emit(ef, b, Op::Arg, IT_W);
    ctx->imm = 0;
    Inst* argsPtr = emit(ef, b, Op::Arg, IT_W);
    argsPtr->imm = 1;
    Inst* resPtr = emit(ef, b, Op::Arg, IT_W);
    resPtr->imm = 2;
    Inst* fn = emit(ef, b, Op::Arg, IT_W);
    fn->imm = 3;

    std::vector<Inst*> callArgs;
    callArgs.reserve(1 + ft.params.size());
    callArgs.push_back(ctx);
    for (uint32_t k = 0; k < ft.params.size(); k++) {
      i64 off = (i64)k * 16;
      if (ft.params[k] == ValType::V128) {
        Inst* ptr = off ? emit(ef, b, Op::Add, IT_W, argsPtr, cnst(ef, b, off)) : argsPtr;
        callArgs.push_back(ptr);
      } else {
        Inst* raw = loadField(ef, b, argsPtr, off, 8, kI64Ty);
        callArgs.push_back(raw64ToScalar(ef, b, raw, ft.params[k]));
      }
    }

    u8 retIr = funcRetIrTy(ft);
    Inst* call = emit(ef, b, Op::CallInd, retIr, fn);
    call->imm = sigOf(typeIdx);
    for (Inst* a : callArgs)
      addArg(call, a);

    if (!ft.results.empty()) {
      bool firstIsV128 = ft.results[0] == ValType::V128;
      if (!firstIsV128)
        storeField(ef, b, resPtr, 0, scalarToRaw64(ef, b, call, ft.results[0]), 8);
      if (ft.results.size() > 1 || firstIsV128) {
        Inst* retBuf = loadField(ef, b, ctx, offsetof(WasmCtx, retBuf), kPtrSz);
        size_t start = firstIsV128 ? 0 : 1;
        for (size_t k = start; k < ft.results.size(); k++) {
          i64 off = (i64)k * 16;
          if (ft.results[k] == ValType::V128) {
            Inst* src = off ? emit(ef, b, Op::Add, IT_W, retBuf, cnst(ef, b, off)) : retBuf;
            Inst* dst = off ? emit(ef, b, Op::Add, IT_W, resPtr, cnst(ef, b, off)) : resPtr;
            copyV128(ef, b, dst, src);
          } else {
            Inst* raw = loadField(ef, b, retBuf, off, 8, kI64Ty);
            storeField(ef, b, resPtr, off, raw, 8);
          }
        }
      }
    }
    emit(ef, b, Op::Ret, IT_VOID);
  }

  // Calls fn with the arguments of f and returns what it returns
  void emitForward(IRFunc* f, Block* b, uint32_t typeIdx, const std::vector<Inst*>& args, Inst* fn) {
    Inst* call = emit(f, b, Op::CallInd, f->retTy, fn);
    call->imm = sigOf(typeIdx);
    call->aux = CALL_TAIL;
    for (Inst* a : args)
      addArg(call, a);
    if (f->retVal)
      emit(f, b, Op::Ret, IT_VOID, call);
    else
      emit(f, b, Op::Ret, IT_VOID);
  }
  std::vector<Inst*> emitArgs(IRFunc* f, Block* b) {
    std::vector<Inst*> args(f->nparams);
    for (u32 k = 0; k < f->nparams; k++) {
      args[k] = emit(f, b, Op::Arg, f->paramTy[k]);
      args[k]->imm = k;
    }
    return args;
  }
  // The stub of a function notes its index and calls what ctx->codeFns has for it
  void compileStub(uint32_t func) {
    const uint32_t typeIdx = funcTypeIds[func];
    IRFunc* f = addFunc("stub", func, mod.types[typeIdx], true);
    Block* b = newBlk(f);
    const std::vector<Inst*> args = emitArgs(f, b);
    storeField(f, b, args[0], offsetof(WasmCtx, lazyIdx), cnst(f, b, func), 4);
    Inst* fns = loadField(f, b, args[0], offsetof(WasmCtx, codeFns), kPtrSz);
    emitForward(f, b, typeIdx, args, loadField(f, b, fns, (i64)func * kPtrSz, kPtrSz));
  }
  // ... which is this function of its type until there is code
  void compileFirstCall(uint32_t typeIdx) {
    IRFunc* f = addFunc("first", typeIdx, mod.types[typeIdx], true);
    Block* b = newBlk(f);
    const std::vector<Inst*> args = emitArgs(f, b);
    emitForward(f, b, typeIdx, args, emitCall(f, b, hostFn(H_FIRST_CALL), IT_W, {args[0]}));
  }

  struct CtrlFrame {
    uint8_t kind = 0;  // 0=func, 1=block, 2=loop, 3=if, 4=try_table, 5=try
    std::vector<ValType> paramTypes;
    std::vector<ValType> resultTypes;
    std::vector<u32> paramSlots;
    std::vector<u32> resultSlots;
    Block* breakBlk = nullptr;
    Block* endBlk = nullptr;
    Block* elseBlk = nullptr;
    u32 exnSlot = UINT32_MAX;
    Block* catchBlk = nullptr;  // of try: where an exception goes that no catch so far has taken
    bool inCatch = false;       // the throw took the ExnFrame off the list
    bool left = false;          // by a delegate, which has gone to the end already
    size_t stackHeight = 0;
    Block* againBlk = nullptr;  // of a counted loop: where its copy that asks the host begins
    size_t againPos = 0;
    bool unreachable = false;
    bool listed() const { return exnSlot != UINT32_MAX && !inCatch; }
  };

  struct PeelCtx {
    Block* entryBlk = nullptr;
    Block* endBlk = nullptr;
    Inst* ctx = nullptr;
    u32 guardSlot = UINT32_MAX;
    u32 resSlot = UINT32_MAX;
    std::vector<Inst*> args;
  };

  bool compileFunc(uint32_t defIdx, IRFunc* f, std::string& err, PeelCtx* peel = nullptr, uint32_t enterLoop = UINT32_MAX) {
    const FuncBody& fb = mod.funcs[defIdx];
    const FuncType& ft = mod.types[fb.typeIdx];

    const uint32_t selfWasmIdx = numImportedFuncs + defIdx;
    const BodyInfo bi = scanBody(mod, fb, selfWasmIdx);
    const bool hasTryTable = bi.tryTable, hasCall = bi.call, hasCallInLoop = bi.callInLoop;
    if (hasTryTable && !peel)
      f->returnsTwice = true;

    const bool entersLoop = enterLoop != UINT32_MAX;
    bool canSelfPeel = !peel && !isQuick && !entersLoop && !hasTryTable && !bi.loop && !bi.complex && bi.selfCalls >= 1 && bi.selfCalls <= 2 &&
                       fb.code.size() <= 48 && ft.results.size() <= 1 &&
                       (ft.results.empty() || ft.results[0] != ValType::V128);

    Block* cur = peel ? peel->entryBlk : newBlk(f);
    Inst* ctx = peel ? peel->ctx : emit(f, cur, Op::Arg, IT_W);
    if (!peel)
      ctx->imm = 0;
    Inst* enterLocals = entersLoop ? emit(f, cur, Op::Arg, IT_W) : nullptr;  // here, where its register still holds it
    if (entersLoop)
      enterLocals->imm = 1;

    // Create stack slots for params + declared locals (all Op::Arg must be in entry block B0)
    std::vector<ValType> localTypes;
    std::vector<u32> localSlots;
    std::vector<Inst*> rawArgs{ctx};
    for (uint32_t i = 0; i < ft.params.size(); i++) {
      ValType lt = ft.params[i];
      localTypes.push_back(lt);
      u32 sl = addSlot(f, wasmSlotSize(lt));
      localSlots.push_back(sl);
      if (entersLoop)
        continue;
      Inst* a = nullptr;
      if (peel) {
        a = peel->args[i];
      } else {
        a = emit(f, cur, Op::Arg, wasmToIrTy(lt));
        a->imm = i + 1;
      }
      rawArgs.push_back(a);
      if (lt == ValType::I32)
        a = zext32(f, cur, a);
      storeToSlot(f, cur, sl, a, lt, hasTryTable);
    }

    if (isQuick && !peel) {
      Inst* at = cnst(f, cur, (i64)(uintptr_t)&code.out.callsLeft[selfWasmIdx]);
      Inst* left = emit(f, cur, Op::Sub, IT_W, loadField(f, cur, at, 0, 4, IT_W, true, true, TC_WASM_CTX), cnst(f, cur, 1));
      Block* hotB = newBlk(f);
      Block* goOnB = newBlk(f);
      vmEmitCondBrProb(f, cur, emit(f, cur, Op::LtS, IT_W, left, cnst(f, cur, 0)), hotB, goOnB, VM_PROB_UNLIKELY);
      storeField(f, hotB, ctx, offsetof(WasmCtx, lazyIdx), cnst(f, hotB, selfWasmIdx), 4);
      Inst* fn = cnst(f, hotB, (i64)(uintptr_t)&code.out.hotFns[selfWasmIdx]);
      emitForward(f, hotB, fb.typeIdx, rawArgs, loadField(f, hotB, fn, 0, kPtrSz, IT_W, false, true, TC_WASM_CTX));
      cur = goOnB;
      storeField(f, cur, at, 0, left, 4, true, TC_WASM_CTX);
    }

    // Only allocate a stack-guard slot for non-leaf functions; when calls occur inside loops,
    // hoist the single guard to entry so loops never repeat it; otherwise check right before calls
    // so leaf fast paths (e.g. fib n < 2) stay frame-free via rivr's shrink-wrapping.
    u32 guardSlot = peel ? peel->guardSlot : (hasCall ? addSlot(f, kPtrSz) : UINT32_MAX);
    Block* guardedBlk = nullptr;
    bool entryGuarded = false;
    auto emitCallStackGuard = [&]() {
      if (!hasCall || guardSlot == UINT32_MAX || entryGuarded || guardedBlk == cur)
        return;
      Inst* spPtr = slotAddr(f, cur, guardSlot);
      Inst* stackLim = loadField(f, cur, ctx, offsetof(WasmCtx, stackLimit), kPtrSz, IT_W, false, false, TC_RO);
      Inst* ovf = target->stackUp ? emit(f, cur, Op::LtU, IT_W, stackLim, spPtr)
                                  : emit(f, cur, Op::LtU, IT_W, spPtr, stackLim);
      emitCondTrap(f, cur, ctx, ovf, TRAP_STACK_OVERFLOW);
      guardedBlk = cur;
    };
    if (hasCallInLoop) {
      emitCallStackGuard();
      entryGuarded = true;
    }

    // Pre-allocate declared local slots; self-tail-call (return_call self) jumps straight to selfTailHdr.
    // Cache invariant memory 0 base and fixed table entry pointers in entry block B0 so they stay in
    // SSA registers across all loops and calls.
    Inst* cachedMem0Base =
        (kIs64 && guardMem0) ? loadField(f, cur, ctx, offsetof(WasmCtx, memBase), kPtrSz, IT_W, false, false, TC_RO)
                             : nullptr;
    Inst* cachedTablesPtr = mod.totalTables() > 0
                                ? loadField(f, cur, ctx, offsetof(WasmCtx, tables), kPtrSz, IT_W, false, false, TC_RO)
                                : nullptr;
    std::vector<Inst*> cachedFixedEntries(mod.totalTables(), nullptr);
    for (uint32_t ti = 0; ti < mod.totalTables(); ti++) {
      if (ti < fixedTable.size() && fixedTable[ti]) {
        Inst* tv = ti ? emit(f, cur, Op::Add, IT_W, cachedTablesPtr, cnst(f, cur, (i64)ti * sizeof(TableView)))
                      : cachedTablesPtr;
        cachedFixedEntries[ti] = loadField(f, cur, tv, offsetof(TableView, entries), kPtrSz, IT_W, false, false, TC_RO);
      }
    }
    // With a host to ask from time to time: loops count their rounds in a variable, which takes part in the count of the
    // context, and functions that call themselves or end with a call count there
    const bool isPolled = code.isPolled && !peel;
    const bool hasRounds = isPolled && bi.loop, countsCalls = isPolled && (bi.tail || bi.selfCalls);
    u32 roundsSlot = 0, roundsAtSlot = 0;  // what is left, and what was left at the start
    auto ctxRounds = [&] {
      return loadField(f, cur, ctx, offsetof(WasmCtx, rounds), 4, IT_W, true, true, TC_WASM_CTX);
    };
    // Goes on in a new block with the number of rounds that are left after `n` more
    auto emitRound = [&](Inst* left, Inst* n, const auto& renew) {
      left = emit(f, cur, Op::Sub, IT_W, left, n);
      renew(cur, left, false);
      Block* pollB = newBlk(f);
      Block* goOnB = newBlk(f);
      vmEmitCondBrProb(f, cur, emit(f, cur, Op::LtS, IT_W, left, cnst(f, cur, 0)), pollB, goOnB, VM_PROB_UNLIKELY);
      const u32 poll = hostFn(H_POLL);
      M.funcs[poll]->isPure = true;  // so that values stay in registers across it. Its argument is another one each time
      renew(pollB, emitCall(f, pollB, poll, IT_W, {ctx, left}), true);
      br(f, pollB, goOnB);
      cur = goOnB;
    };
    auto emitLoopRound = [&] {
      emitRound(loadField(f, cur, slotAddr(f, cur, roundsSlot), 0, 4, IT_W, true, hasTryTable), cnst(f, cur, 1),
                [&](Block* b, Inst* left, bool isNew) {
                  storeField(f, b, slotAddr(f, b, roundsSlot), 0, left, 4, hasTryTable);
                  if (isNew)
                    storeField(f, b, slotAddr(f, b, roundsAtSlot), 0, left, 4, hasTryTable);
                });
    };
    auto roundsLeft = [&] {
      Inst* left = loadField(f, cur, slotAddr(f, cur, roundsSlot), 0, 4, IT_W, true, hasTryTable);
      Inst* at = loadField(f, cur, slotAddr(f, cur, roundsAtSlot), 0, 4, IT_W, true, hasTryTable);
      return emit(f, cur, Op::Add, IT_W, ctxRounds(), emit(f, cur, Op::Sub, IT_W, left, at));
    };
    // Goes to `fast` when the loop ends by itself after a limited number of rounds, which are counted here, else to `slow`
    auto emitCounted = [&](const CountedLoop& l, Block* fast, Block* slow) {
      static constexpr u32 kMaxRounds = 1u << 26;
      const u32 step = l.step < 0 ? 0u - (u32)l.step : (u32)l.step;
      auto k32 = [&](u32 v) { return cnst(f, cur, kIs64 ? (i64)v : (i64)(i32)v); };
      auto bin = [&](Op op, Inst* a, Inst* b) { return emit(f, cur, op, IT_W, a, b); };
      auto local = [&](u32 i) { return zext32(f, cur, loadFromSlot(f, cur, localSlots[i], ValType::I32)); };
      Inst* y = local(l.local);
      if (l.isAfter)
        y = zext32(f, cur, bin(Op::Add, y, k32((u32)l.step)));
      Inst* n = l.bound.isConst ? k32(l.bound.v) : local(l.bound.v);
      if (l.isSigned) {
        y = bin(Op::Xor, y, k32(0x80000000u));
        n = bin(Op::Xor, n, k32(0x80000000u));
      }
      Inst* far = zext32(f, cur, l.step > 0 ? bin(Op::Sub, n, y) : bin(Op::Sub, y, n));
      Inst* ends = nullptr;  // the values that end it are at least as many as a step is wide, so none goes over them
      Inst* goesOn = nullptr;
      switch (l.rel) {
      case CountedLoop::Ne:
        if (step & (step - 1))
          ends = bin(Op::Eq, bin(Op::RemU, far, k32(step)), k32(0));
        else if (step > 1)
          ends = bin(Op::Eq, bin(Op::And, far, k32(step - 1)), k32(0));
        break;
      case CountedLoop::Lt:
        ends = step > 1 ? bin(Op::LeU, n, k32(0u - step)) : nullptr;
        goesOn = bin(Op::LtU, y, n);
        break;
      case CountedLoop::Le:
        ends = bin(Op::LtU, n, k32(0u - step));
        goesOn = bin(Op::LeU, y, n);
        break;
      case CountedLoop::Gt:
        ends = step > 1 ? bin(Op::LeU, k32(step - 1), n) : nullptr;
        goesOn = bin(Op::LtU, n, y);
        break;
      case CountedLoop::Ge:
        ends = bin(Op::LeU, k32(step), n);
        goesOn = bin(Op::LeU, n, y);
        break;
      }
      if (goesOn)
        far = emit(f, cur, Op::Select, IT_W, goesOn, far, k32(0));
      u32 shift = 0;
      while (step >> (shift + 1))
        shift++;
      Inst* rounds = shift ? bin(Op::ShrL, far, k32(shift)) : far;
      Inst* isShort = bin(Op::LeU, rounds, k32(kMaxRounds));
      Block* countB = newBlk(f);
      vmEmitCondBrProb(f, cur, ends ? bin(Op::And, ends, isShort) : isShort, countB, slow, VM_PROB_LIKELY);
      cur = countB;
      emitRound(roundsLeft(), rounds, [&](Block* b, Inst* left, bool) {
        storeField(f, b, slotAddr(f, b, roundsSlot), 0, left, 4);
      });
      // The store also keeps this block, the only one before the loop, as the vectorizer wants it
      Inst* left = loadField(f, cur, slotAddr(f, cur, roundsSlot), 0, 4, IT_W, true);
      storeField(f, cur, slotAddr(f, cur, roundsAtSlot), 0, left, 4);
      storeField(f, cur, ctx, offsetof(WasmCtx, rounds), left, 4, true, TC_WASM_CTX);
      br(f, cur, fast);
    };
    auto emitLeave = [&] {
      if (!hasRounds)
        return;
      storeField(f, cur, ctx, offsetof(WasmCtx, rounds), roundsLeft(), 4, true, TC_WASM_CTX);
    };
    if (hasRounds) {
      roundsSlot = addSlot(f, 4), roundsAtSlot = addSlot(f, 4);
      Inst* left = ctxRounds();
      storeField(f, cur, slotAddr(f, cur, roundsSlot), 0, left, 4, hasTryTable);
      storeField(f, cur, slotAddr(f, cur, roundsAtSlot), 0, left, 4, hasTryTable);
    }
    Block* selfTailHdr = newBlk(f);
    Block* const enterB = entersLoop ? newBlk(f) : nullptr;
    if (entersLoop) {
      condBr(f, cur, cnst(f, cur, 0), selfTailHdr, enterB);  // not from the start
    } else {
      br(f, cur, selfTailHdr);
    }
    cur = selfTailHdr;
    if (countsCalls)
      emitRound(ctxRounds(), cnst(f, cur, 1), [&](Block* b, Inst* left, bool) {
        storeField(f, b, ctx, offsetof(WasmCtx, rounds), left, 4, true, TC_WASM_CTX);
      });
    for (uint32_t i = 0; i < fb.locals.size(); i++) {
      ValType lt = fb.locals[i];
      localTypes.push_back(lt);
      u32 sl = addSlot(f, wasmSlotSize(lt));
      localSlots.push_back(sl);
      if (lt == ValType::V128) {
        Inst* dst = slotAddr(f, cur, sl);
        if (hasNativeVec()) {
          emitVStore16(f, cur, dst, emit(f, cur, Op::VSplat, IT_V32, cnst(f, cur, 0)), IT_V32, TC_ANY, hasTryTable);
        } else if constexpr (kIs64) {
          storeField(f, cur, dst, 0, cnst(f, cur, 0), 8, hasTryTable);
          storeField(f, cur, dst, 8, cnst(f, cur, 0), 8, hasTryTable);
        } else {
          for (i64 off = 0; off < 16; off += 4)
            storeField(f, cur, dst, off, cnst(f, cur, 0), 4, hasTryTable);
        }
      } else if (isRefType(lt)) {
        storeField(f, cur, slotAddr(f, cur, sl), 0, cnst(f, cur, (i64)REF_NULL, kI64Ty), 8, hasTryTable);
      } else {
        Inst* z = cnst(f, cur, 0, wasmToIrTy(lt));
        storeField(f, cur, slotAddr(f, cur, sl), 0, z, wasmSlotSize(lt), hasTryTable);
      }
    }

    for (size_t i = 0; entersLoop && i < localTypes.size(); i++) {
      const ValType lt = localTypes[i];
      storeToSlot(f, enterB, localSlots[i],
                  loadField(f, enterB, enterLocals, (i64)i * 8, wasmSlotSize(lt), wasmToIrTy(lt)), lt, hasTryTable);
    }
    // At the start of a round in quick code: goes on in optimized code when enough has run. That leaves the function there
    uint32_t loops = 0, loopDepth = 0;
    u32 enterSlot = UINT32_MAX;
    auto emitEnterLoop = [&](uint32_t loop) {
      Inst* at = cnst(f, cur, (i64)(uintptr_t)&code.out.callsLeft[selfWasmIdx]);
      Inst* left = emit(f, cur, Op::Sub, IT_W, loadField(f, cur, at, 0, 4, IT_W, true, true, TC_WASM_CTX), cnst(f, cur, 1));
      storeField(f, cur, at, 0, left, 4, true, TC_WASM_CTX);
      Block *hotB = newBlk(f), *enterB = newBlk(f), *goOnB = newBlk(f);
      // An inner loop waits for the next round of the outer one, unless that takes long
      Inst* isHot = emit(f, cur, Op::LtS, IT_W, left, cnst(f, cur, loopDepth ? -4 * (i64)WasmCode::kQuickRuns : 0));
      vmEmitCondBrProb(f, cur, isHot, hotB, goOnB, VM_PROB_UNLIKELY);
      cur = hotB;
      Inst* fn = emitCall(f, cur, hostFn(H_LOOP_CODE), IT_W, {ctx, cnst(f, cur, selfWasmIdx), cnst(f, cur, loop)});
      condBr(f, cur, fn, enterB, goOnB);
      cur = enterB;
      if (enterSlot == UINT32_MAX) {
        enterSlot = f->slots.n;
        f->slots.push(Slot{(u32)std::max<size_t>(1, localTypes.size()) * 8, 8});
      }
      for (size_t i = 0; i < localTypes.size(); i++)
        storeField(f, cur, slotAddr(f, cur, enterSlot), (i64)i * 8, loadFromSlot(f, cur, localSlots[i], localTypes[i], hasTryTable),
                   wasmSlotSize(localTypes[i]));
      emitLeave();
      Inst* call = emit(f, cur, Op::CallInd, f->retTy, fn, ctx, slotAddr(f, cur, enterSlot));
      call->imm = loopSigOf(fb.typeIdx);
      if (f->retVal)
        emit(f, cur, Op::Ret, IT_VOID, call);
      else
        emit(f, cur, Op::Ret, IT_VOID);
      cur = goOnB;
    };

    std::vector<std::pair<Inst*, ValType>> vstack;
    std::vector<CtrlFrame> cstack;

    CtrlFrame root;
    root.kind = 0;
    root.resultTypes = ft.results;
    for (ValType rt : root.resultTypes)
      root.resultSlots.push_back(addSlot(f, wasmSlotSize(rt)));
    root.endBlk = newBlk(f);
    root.breakBlk = root.endBlk;
    root.stackHeight = 0;
    cstack.push_back(std::move(root));

    auto isDead = [&]() -> bool { return cstack.back().unreachable; };
    auto pop = [&]() -> std::pair<Inst*, ValType> {
      if (vstack.size() <= cstack.back().stackHeight)
        return {cnst(f, cur, 0), ValType::I32};
      auto v = vstack.back();
      vstack.pop_back();
      return v;
    };
    auto push = [&](Inst* v, ValType t) { vstack.push_back({v, t}); };

    auto branchTypes = [](const CtrlFrame& cf) -> const std::vector<ValType>& {
      return cf.kind == 2 ? cf.paramTypes : cf.resultTypes;
    };
    auto branchSlots = [](const CtrlFrame& cf) -> const std::vector<u32>& {
      return cf.kind == 2 ? cf.paramSlots : cf.resultSlots;
    };

    auto readMemArg = [&](CodeReader& rd, uint32_t& align, uint32_t& memIdx, uint64_t& offset) -> bool {
      if (!rd.readU32(align))
        return false;
      if (align & 0x40u) {
        align &= 0x3Fu;
        if (!rd.readU32(memIdx))
          return false;
      } else {
        memIdx = 0;
      }
      if (mod.memIs64(memIdx))
        return rd.readU64(offset);
      uint32_t off32 = 0;
      if (!rd.readU32(off32))
        return false;
      offset = off32;
      return true;
    };

    // The code and the context of a function that a reference names
    auto emitDeref = [&](Inst* ref) -> std::pair<Inst*, Inst*> {
      emitCondTrap(f, cur, ctx, emit(f, cur, Op::Eq, IT_W, ref, cnst(f, cur, (i64)REF_NULL, kI64Ty)), TRAP_NULL_REF);
      Inst* cell = refToPtr(f, cur, ref);
      return {loadField(f, cur, cell, offsetof(FuncCell, jitFn), kPtrSz),
              loadField(f, cur, cell, offsetof(FuncCell, ownerCtx), kPtrSz, IT_W, false, false, TC_RO)};
    };

    // Ends with a trap unless the entry of a table has a function of this type or of one below it
    auto emitTypeCheck = [&](Inst* entryPtr, uint32_t typeIdx) {
      Inst* actualTy = loadField(f, cur, entryPtr, offsetof(TableEntry, canonType), 4);
      Block* otherB = newBlk(f);
      Block* okB = newBlk(f);
      vmEmitCondBrProb(f, cur, emit(f, cur, Op::Ne, IT_W, actualTy, cnst(f, cur, mod.canonType[typeIdx])), otherB, okB,
                       VM_PROB_UNLIKELY);
      Inst* fn = loadField(f, otherB, entryPtr, offsetof(TableEntry, jitFn), kPtrSz);
      Block* nullB = newBlk(f);
      Block* misB = newBlk(f);
      Block* fnB = mod.rtts[typeIdx]->isFinal ? misB : newBlk(f);
      condBr(f, otherB, emit(f, otherB, Op::Eq, IT_W, fn, cnst(f, otherB, 0)), nullB, fnB);
      if (fnB != misB) {
        Inst* isA = emitCall(f, fnB, hostFn(H_IS_SUBTYPE), IT_W, {actualTy, cnst(f, fnB, mod.canonType[typeIdx])});
        condBr(f, fnB, emit(f, fnB, Op::Ne, IT_W, isA, cnst(f, fnB, 0)), okB, misB);
      }
      emitTrap(f, nullB, ctx, TRAP_UNDEF_ELEM);
      emitTrap(f, misB, ctx, TRAP_INDIRECT_TYPE);
      cur = okB;
    };

    auto loadMemBaseSize = [&](uint32_t memIdx, Inst*& memBase, Inst*& memSz) {
      const bool vol = mod.memIsShared(memIdx);  // another thread can make it longer at any time
      if (memIdx == 0) {
        memBase = loadField(f, cur, ctx, offsetof(WasmCtx, memBase), kPtrSz, IT_W, false, false,
                            (kIs64 && guardMem0) ? (u8)TC_RO : TC_WASM_CTX);
        memSz = loadField(f, cur, ctx, offsetof(WasmCtx, memSize), 8, kI64Ty, false, vol, TC_WASM_CTX);
      } else {
        Inst* mems = loadField(f, cur, ctx, offsetof(WasmCtx, mems), kPtrSz, IT_W, false, false, TC_RO);
        Inst* mvPtr = emit(f, cur, Op::Add, IT_W, mems, cnst(f, cur, (i64)memIdx * (i64)sizeof(MemView)));
        memBase = loadField(f, cur, mvPtr, offsetof(MemView, base), kPtrSz, IT_W, false, false, TC_WASM_CTX);
        memSz = loadField(f, cur, mvPtr, offsetof(MemView, size), 8, kI64Ty, false, vol, TC_WASM_CTX);
      }
    };

    auto emitEffAddr = [&](uint32_t memIdx, uint64_t offset) -> Inst* {
      auto base = pop();
      if (!mod.memIs64(memIdx)) {
        Inst* base64 = zextToI64(f, cur, base.first);
        return offset ? emit(f, cur, Op::Add, kI64Ty, base64, cnst(f, cur, (i64)offset, kI64Ty)) : base64;
      }
      Inst* base64 = base.first;
      if (!offset)
        return base64;
      Inst* eff = emit(f, cur, Op::Add, kI64Ty, base64, cnst(f, cur, (i64)offset, kI64Ty));
      emitCondTrap(f, cur, ctx, emit(f, cur, Op::LtU, IT_W, eff, base64), TRAP_OOB_MEM);
      return eff;
    };

    auto emitMemAddr = [&](uint32_t memIdx, uint64_t offset, uint32_t accessSize) -> Inst* {
      Inst* eff = emitEffAddr(memIdx, offset);
      if (kIs64 && guardMem0 && memIdx == 0 && !mod.memIs64(0) && accessSize <= 16 && offset <= (1ull << 31) - 16) {
        Inst* memBase =
            cachedMem0Base ? cachedMem0Base
                           : loadField(f, cur, ctx, offsetof(WasmCtx, memBase), kPtrSz, IT_W, false, false, TC_RO);
        return emit(f, cur, Op::Add, IT_W, memBase, eff);
      }
      Inst* end = emit(f, cur, Op::Add, kI64Ty, eff, cnst(f, cur, accessSize, kI64Ty));
      Inst *memBase = nullptr, *memSz = nullptr;
      loadMemBaseSize(memIdx, memBase, memSz);
      Inst* oob = emit(f, cur, Op::LtU, IT_W, memSz, end);
      if (mod.memIs64(memIdx)) {
        Inst* ovf = emit(f, cur, Op::LtU, IT_W, end, eff);
        oob = emit(f, cur, Op::Or, IT_W, ovf, oob);
      }
      emitCondTrap(f, cur, ctx, oob, TRAP_OOB_MEM);
      Inst* effPtr = kIs64 ? eff : emit(f, cur, Op::Trunc64, IT_W, eff);
      return emit(f, cur, Op::Add, IT_W, memBase, effPtr);
    };

    auto emitAtomicAddr = [&](uint32_t memIdx, uint64_t offset, uint32_t sz) -> Inst* {
      Inst* eff = emitEffAddr(memIdx, offset);
      Inst* effLo = kIs64 ? eff : emit(f, cur, Op::Trunc64, IT_W, eff);
      if (sz > 1) {
        Inst* mis = emit(f, cur, Op::Ne, IT_W, emit(f, cur, Op::And, IT_W, effLo, cnst(f, cur, (i64)(sz - 1))),
                         cnst(f, cur, 0));
        emitCondTrap(f, cur, ctx, mis, TRAP_UNALIGNED_ATOMIC);
      }
      Inst* end = emit(f, cur, Op::Add, kI64Ty, eff, cnst(f, cur, sz, kI64Ty));
      Inst *memBase = nullptr, *memSz = nullptr;
      loadMemBaseSize(memIdx, memBase, memSz);
      Inst* oob = emit(f, cur, Op::LtU, IT_W, memSz, end);
      if (mod.memIs64(memIdx)) {
        Inst* ovf = emit(f, cur, Op::LtU, IT_W, end, eff);
        oob = emit(f, cur, Op::Or, IT_W, ovf, oob);
      }
      emitCondTrap(f, cur, ctx, oob, TRAP_OOB_MEM);
      return emit(f, cur, Op::Add, IT_W, memBase, effLo);
    };

    auto hasExnFramesFrom = [&](size_t targetIdx) -> bool {
      for (size_t i = cstack.size(); i-- > targetIdx;)
        if (cstack[i].listed())
          return true;
      return false;
    };

    auto emitPopExnFrames = [&](Block* b, size_t targetIdx) {
      for (size_t i = cstack.size(); i-- > targetIdx;)
        if (cstack[i].listed())
          emitCall(f, b, hostFn(H_EXN_POP), IT_VOID, {slotAddr(f, b, cstack[i].exnSlot)});
    };

    auto emitPopAllExnFrames = [&](Block* b) { emitPopExnFrames(b, 0); };

    // Lists the ExnFrame of a try block; returns the block of its body
    auto emitTry = [&](CtrlFrame& cf, Block*& catchB) -> Block* {
      cf.exnSlot = f->slots.n;
      f->slots.push(Slot{(u32)sizeof(ExnFrame), 16});
      Inst* exnPtr = slotAddr(f, cur, cf.exnSlot);
      emitCall(f, cur, hostFn(H_EXN_PUSH), IT_VOID, {exnPtr});
      Inst* rc = emitCall(f, cur, hostFn(H_SETJMP), IT_W, {exnPtr});
      Inst* isNormal = emit(f, cur, Op::Eq, IT_W, zext32(f, cur, rc), cnst(f, cur, 0));
      Block* bodyB = newBlk(f);
      catchB = newBlk(f);
      vmEmitCondBrProb(f, cur, isNormal, bodyB, catchB, VM_PROB_LIKELY);
      return bodyB;
    };

    // Goes to the end of a block with its results
    auto leaveBlock = [&](CtrlFrame& cf) {
      for (size_t k = cf.resultTypes.size(); k-- > 0;)
        storeToSlot(f, cur, cf.resultSlots[k], pop().first, cf.resultTypes[k], hasTryTable);
      if (cf.listed())
        emitCall(f, cur, hostFn(H_EXN_POP), IT_VOID, {slotAddr(f, cur, cf.exnSlot)});
      br(f, cur, cf.endBlk);
    };

    auto emitRethrow = [&](Block* b, u32 exnSlot) {
      emitCall(f, b, hostFn(H_EXN_RETHROW), IT_VOID, {ctx, slotAddr(f, b, exnSlot)});
      if (f->retVal)
        emit(f, b, Op::Ret, IT_VOID, cnst(f, b, 0, f->retTy));
      else
        emit(f, b, Op::Ret, IT_VOID);
    };

    auto passCallArg = [&](Inst* v, ValType vt) -> Inst* {
      if (vt == ValType::V128 && hasNativeVec())
        return vecToSlot(f, cur, v);
      return v;
    };

    auto pushCallResults = [&](Inst* callCtx, Inst* callInst, const FuncType& cft) {
      if (cft.results.empty())
        return;
      bool firstIsV128 = cft.results[0] == ValType::V128;
      Inst* retBuf = (cft.results.size() > 1 || firstIsV128)
                         ? loadField(f, cur, callCtx, offsetof(WasmCtx, retBuf), kPtrSz)
                         : nullptr;
      for (size_t k = 0; k < cft.results.size(); k++)
        if (k == 0 && !firstIsV128)
          push(callInst, cft.results[0]);
        else
          push(loadValFromBuf(f, cur, retBuf, (i64)k * 16, cft.results[k]), cft.results[k]);
    };

    CodeReader r{fb.code.data(), fb.code.size(), 0};

    // Leaves block b for a label with the values on the stack, and with `last` behind them unless it is null
    auto emitBranchFrom = [&](Block* b, uint32_t depth, Inst* last) {
      const size_t targetIdx = cstack.size() - 1 - depth;
      CtrlFrame& target = cstack[targetIdx];
      const auto& bTypes = branchTypes(target);
      const auto& bSlots = branchSlots(target);
      const size_t onStack = bTypes.size() - (last && !bTypes.empty());
      if (vstack.size() >= cstack.back().stackHeight + onStack)
        for (size_t k = 0; k < onStack; k++)
          storeToSlot(f, b, bSlots[k], vstack[vstack.size() - onStack + k].first, bTypes[k], hasTryTable);
      if (last && !bTypes.empty())
        storeToSlot(f, b, bSlots[onStack], last, bTypes[onStack], hasTryTable);
      emitPopExnFrames(b, targetIdx);
      br(f, b, target.breakBlk);
    };

    auto emitNullCheck = [&](const std::pair<Inst*, ValType>& ref) -> Inst* {
      if (isNullable(ref.second))
        emitCondTrap(f, cur, ctx, emit(f, cur, Op::Eq, IT_W, ref.first, cnst(f, cur, (i64)REF_NULL, kI64Ty)),
                     TRAP_NULL_REF);
      return refToPtr(f, cur, ref.first);
    };
    // The address of a copy of a value with the size of a field
    auto emitSpill = [&](Inst* v, ValType t) -> Inst* {
      Inst* at = slotAddr(f, cur, addSlot(f, 16));
      if (t != ValType::V128)
        storeField(f, cur, at, 0, v, sizeOfField(t));
      else if (isVecTy(v->ty))
        storeCanonV128(f, cur, at, v, TC_ANY, false, false);
      else
        copyV128(f, cur, at, v);
      return at;
    };
    // A field or an element at an address
    auto emitLoadAt = [&](Inst* at, ValType t, bool isSigned) -> Inst* {
      if (t == ValType::V128) {
        if (hasNativeVec())
          return loadCanonV128(f, cur, at, IT_V32, TC_WASM_OBJ, false, false);
        Inst* dst = allocV128Slot(f, cur);
        copyV128(f, cur, dst, at, false, TC_ANY, TC_WASM_OBJ);
        return dst;
      }
      Inst* v = loadField(f, cur, at, 0, sizeOfField(t), wasmToIrTy(unpacked(t)), isSigned, false, TC_WASM_OBJ);
      return isSigned ? zext32(f, cur, v) : v;
    };
    auto emitStoreAt = [&](Inst* at, Inst* v, ValType t) {
      if (t != ValType::V128)
        storeField(f, cur, at, 0, v, sizeOfField(t), false, TC_WASM_OBJ);
      else if (isVecTy(v->ty))
        storeCanonV128(f, cur, at, v, TC_WASM_OBJ, false, false);
      else
        copyV128(f, cur, at, v, false, TC_WASM_OBJ, TC_ANY);
    };
    auto emitFieldPtr = [&](Inst* object, uint32_t offset) {
      return emit(f, cur, Op::Add, IT_W, object, cnst(f, cur, offset));
    };
    // The address of an element, after a look at the length
    auto emitElemPtr = [&](Inst* array, Inst* idx, uint32_t size) -> Inst* {
      Inst* at = zext32(f, cur, idx);
      Inst* len = loadField(f, cur, array, offsetof(GcObject, length), 4, IT_W, false, false, TC_WASM_TYPE);
      emitCondTrap(f, cur, ctx, emit(f, cur, Op::LeU, IT_W, len, at), TRAP_OOB_ARRAY);
      if (size > 1)
        at = emit(f, cur, Op::Shl, IT_W, at, cnst(f, cur, __builtin_ctz(size)));
      return emit(f, cur, Op::Add, IT_W, emitFieldPtr(array, sizeof(GcObject)), at);
    };
    // A new structure without values: the first free cell of its size, if there is one
    auto emitNewStruct = [&](const Rtt* rtt) -> Inst* {
      Inst* type = cnst(f, cur, (i64)(uintptr_t)rtt);
      if (rtt->size > GcHeap::kMaxSmall)
        return emitCall(f, cur, hostFn(H_STRUCT_NEW), IT_W, {ctx, type});
      const u32 slot = addSlot(f, kPtrSz);
      Inst* lists = loadField(f, cur, ctx, offsetof(WasmCtx, gcFree), kPtrSz, IT_W, false, false, TC_RO);
      Inst* head = emitFieldPtr(lists, (uint32_t)GcHeap::classOf(rtt->size) * kPtrSz);
      Inst* cell = loadField(f, cur, head, 0, kPtrSz);
      Block* fastB = newBlk(f);
      Block* slowB = newBlk(f);
      Block* doneB = newBlk(f);
      vmEmitCondBrProb(f, cur, emit(f, cur, Op::Ne, IT_W, cell, cnst(f, cur, 0)), fastB, slowB, VM_PROB_LIKELY);
      storeField(f, fastB, head, 0, loadField(f, fastB, cell, offsetof(GcObject, length), kPtrSz), kPtrSz);
      storeField(f, fastB, cell, offsetof(GcObject, length), cnst(f, fastB, 0, kI64Ty), 8);
      storeField(f, fastB, cell, 0, type, kPtrSz);
      storeField(f, fastB, slotAddr(f, fastB, slot), 0, cell, kPtrSz);
      br(f, fastB, doneB);
      Inst* made = emitCall(f, slowB, hostFn(H_STRUCT_NEW), IT_W, {ctx, type});
      storeField(f, slowB, slotAddr(f, slowB, slot), 0, made, kPtrSz);
      br(f, slowB, doneB);
      cur = doneB;
      return loadField(f, cur, slotAddr(f, cur, slot), 0, kPtrSz);
    };
    // Goes to `yes` if a reference of type `from` is one of type `to`, else to `no`. Ends the current block
    auto emitCast = [&](Inst* ref, ValType from, ValType to, Block* yes, Block* no) {
      auto next = [&](Inst* cond, Block* other) {  // goes on if cond holds
        Block* b = newBlk(f);
        condBr(f, cur, cond, b, other);
        cur = b;
      };
      if (isNullable(from))
        next(emit(f, cur, Op::Ne, IT_W, ref, cnst(f, cur, (i64)REF_NULL, kI64Ty)), isNullable(to) ? yes : no);
      if (isSubtype(asNonNull(from), to)) {
        br(f, cur, yes);
        return;
      }
      const RefKind kind = refKind(to);
      if (kind == RefKind::Bottom) {
        br(f, cur, no);
        return;
      }
      if (isFuncRef(to)) {
        const Rtt* rtt = rttOf(refId(to));
        Inst* type = loadField(f, cur, refToPtr(f, cur, ref), offsetof(FuncCell, canonType), 4, IT_W, false, false, TC_RO);
        Inst* isSame = emit(f, cur, Op::Eq, IT_W, type, cnst(f, cur, rtt->id));
        if (!rtt->isFinal) {
          Block* otherB = newBlk(f);
          condBr(f, cur, isSame, yes, otherB);
          cur = otherB;
          isSame = emit(f, cur, Op::Ne, IT_W, emitCall(f, cur, hostFn(H_IS_SUBTYPE), IT_W, {type, cnst(f, cur, rtt->id)}),
                        cnst(f, cur, 0));
        }
        condBr(f, cur, isSame, yes, no);
        return;
      }
      auto lowBits = [&](i64 mask) {
        return emit(f, cur, Op::And, IT_W, truncI64ToW(f, cur, ref), cnst(f, cur, mask));
      };
      if (kind == RefKind::I31) {
        condBr(f, cur, lowBits(1), yes, no);
        return;
      }
      if (kind == RefKind::Eq) {  // all but values of the host
        condBr(f, cur, emit(f, cur, Op::Ne, IT_W, lowBits(7), cnst(f, cur, 2)), yes, no);
        return;
      }
      const RefKind known = refKind(from);
      if (known == RefKind::Top || known == RefKind::Eq)  // no object, perhaps
        next(emit(f, cur, Op::Eq, IT_W, lowBits(7), cnst(f, cur, 0)), no);
      if (known == RefKind::I31) {
        br(f, cur, no);
        return;
      }
      Inst* type = loadField(f, cur, refToPtr(f, cur, ref), offsetof(GcObject, rtt), kPtrSz, IT_W, false, false, TC_WASM_TYPE);
      if (kind != RefKind::Type) {
        Inst* is = loadField(f, cur, type, offsetof(Rtt, kind), 1, IT_W, false, false, TC_RO);
        const Rtt::Kind want = kind == RefKind::Struct ? Rtt::Struct : Rtt::Array;
        condBr(f, cur, emit(f, cur, Op::Eq, IT_W, is, cnst(f, cur, want)), yes, no);
        return;
      }
      const Rtt* rtt = rttOf(refId(to));
      if (!rtt->isFinal) {
        Block* otherB = newBlk(f);
        condBr(f, cur, emit(f, cur, Op::Eq, IT_W, type, cnst(f, cur, (i64)(uintptr_t)rtt)), yes, otherB);
        cur = otherB;
        if (rtt->depth > Rtt::kMinChain)
          next(emit(f, cur, Op::LeU, IT_W, cnst(f, cur, rtt->depth),
                    loadField(f, cur, type, offsetof(Rtt, depth), 4, IT_W, false, false, TC_RO)),
               no);
        Inst* chain = loadField(f, cur, type, offsetof(Rtt, chain), kPtrSz, IT_W, false, false, TC_RO);
        type = loadField(f, cur, chain, (i64)(rtt->depth - 1) * kPtrSz, kPtrSz, IT_W, false, false, TC_RO);
      }
      condBr(f, cur, emit(f, cur, Op::Eq, IT_W, type, cnst(f, cur, (i64)(uintptr_t)rtt)), yes, no);
    };

    auto emitGcOp = [&]() -> bool {
      uint32_t op = 0, idx = 0, n = 0;
      if (!r.readU32(op))
        return false;
      auto popW = [&] { return zext32(f, cur, pop().first); };
      const Rtt* rtt = nullptr;
      if (op <= 19 && op != 15) {
        if (!r.readU32(idx) || idx >= mod.rtts.size())
          return false;
        rtt = mod.rtts[idx];
      }
      switch (op) {
      case 0:    // struct.new
      case 1: {  // struct.new_default
        std::vector<Inst*> vals(rtt->fields.size());
        for (size_t i = op == 0 ? vals.size() : 0; i-- > 0;)
          vals[i] = pop().first;
        Inst* o = emitNewStruct(rtt);
        for (size_t i = 0; i < vals.size(); i++) {
          const Rtt::Field& field = rtt->fields[i];
          Inst* at = emitFieldPtr(o, field.offset);
          if (op == 0) {
            emitStoreAt(at, vals[i], field.type);
          } else if (field.type == ValType::V128) {
            for (i64 off = 0; off < 16; off += kPtrSz)
              storeField(f, cur, at, off, cnst(f, cur, 0), kPtrSz, false, TC_WASM_OBJ);
          } else {
            emitStoreAt(at, cnst(f, cur, 0, wasmToIrTy(unpacked(field.type))), field.type);
          }
        }
        push(ptrToRef(f, cur, o), refTo(rtt, false));
        return true;
      }
      case 2:    // struct.get
      case 3:    // struct.get_s
      case 4: {  // struct.get_u
        if (!r.readU32(n) || n >= rtt->fields.size())
          return false;
        const Rtt::Field& field = rtt->fields[n];
        Inst* at = emitFieldPtr(emitNullCheck(pop()), field.offset);
        push(emitLoadAt(at, field.type, op == 3), unpacked(field.type));
        return true;
      }
      case 5: {  // struct.set
        if (!r.readU32(n) || n >= rtt->fields.size())
          return false;
        auto v = pop();
        emitStoreAt(emitFieldPtr(emitNullCheck(pop()), rtt->fields[n].offset), v.first, rtt->fields[n].type);
        return true;
      }
      case 6:    // array.new
      case 7: {  // array.new_default
        Inst* len = popW();
        auto v = op == 6 ? pop() : std::pair<Inst*, ValType>{nullptr, ValType::I32};
        Inst* ref = emitCall(f, cur, hostFn(H_ARRAY_NEW), kI64Ty, {ctx, cnst(f, cur, idx), len});
        const ValType t = rtt->fields[0].type;
        if (v.first && !(v.first->op == Op::Const && v.first->imm == 0 && !isVecTy(v.first->ty)))
          emitCall(f, cur, hostFn(H_ARRAY_FILL), IT_VOID, {ctx, ref, cnst(f, cur, 0), emitSpill(v.first, t), len});
        push(ref, refTo(rtt, false));
        return true;
      }
      case 8: {  // array.new_fixed
        if (!r.readU32(n))
          return false;
        std::vector<Inst*> vals(n);
        for (size_t i = n; i-- > 0;)
          vals[i] = pop().first;
        Inst* ref = emitCall(f, cur, hostFn(H_ARRAY_NEW), kI64Ty, {ctx, cnst(f, cur, idx), cnst(f, cur, n)});
        Inst* o = refToPtr(f, cur, ref);
        for (uint32_t i = 0; i < n; i++)
          emitStoreAt(emitFieldPtr(o, (uint32_t)sizeof(GcObject) + i * rtt->size), vals[i], rtt->fields[0].type);
        push(ref, refTo(rtt, false));
        return true;
      }
      case 9:     // array.new_data
      case 10: {  // array.new_elem
        if (!r.readU32(n))
          return false;
        Inst* len = popW();
        Inst* from = popW();
        push(emitCall(f, cur, hostFn(H_ARRAY_NEW_SEG), kI64Ty, {ctx, cnst(f, cur, idx), cnst(f, cur, n), from, len}),
             refTo(rtt, false));
        return true;
      }
      case 11:    // array.get
      case 12:    // array.get_s
      case 13: {  // array.get_u
        const ValType t = rtt->fields[0].type;
        Inst* at = pop().first;
        Inst* array = emitNullCheck(pop());
        push(emitLoadAt(emitElemPtr(array, at, rtt->size), t, op == 12), unpacked(t));
        return true;
      }
      case 14: {  // array.set
        auto v = pop();
        Inst* at = pop().first;
        Inst* array = emitNullCheck(pop());
        emitStoreAt(emitElemPtr(array, at, rtt->size), v.first, rtt->fields[0].type);
        return true;
      }
      case 15:  // array.len
        push(loadField(f, cur, emitNullCheck(pop()), offsetof(GcObject, length), 4, IT_W, false, false, TC_WASM_TYPE),
             ValType::I32);
        return true;
      case 16: {  // array.fill
        Inst* len = popW();
        auto v = pop();
        Inst* at = popW();
        Inst* array = pop().first;
        emitCall(f, cur, hostFn(H_ARRAY_FILL), IT_VOID, {ctx, array, at, emitSpill(v.first, rtt->fields[0].type), len});
        return true;
      }
      case 17: {  // array.copy
        if (!r.readU32(n))
          return false;
        Inst* len = popW();
        Inst* srcAt = popW();
        Inst* src = pop().first;
        Inst* dstAt = popW();
        Inst* dst = pop().first;
        emitCall(f, cur, hostFn(H_ARRAY_COPY), IT_VOID, {ctx, dst, dstAt, src, srcAt, len});
        return true;
      }
      case 18:    // array.init_data
      case 19: {  // array.init_elem
        if (!r.readU32(n))
          return false;
        Inst* len = popW();
        Inst* from = popW();
        Inst* at = popW();
        Inst* array = pop().first;
        emitCall(f, cur, hostFn(op == 18 ? H_ARRAY_INIT_DATA : H_ARRAY_INIT_ELEM), IT_VOID,
                 {ctx, array, at, cnst(f, cur, n), from, len});
        return true;
      }
      case 20:    // ref.test
      case 21:    // ref.test null
      case 22:    // ref.cast
      case 23: {  // ref.cast null
        ValType to = ValType::AnyRef;
        if (!readHeapType(r, mod.rtts, op & 1, to))
          return false;
        auto ref = pop();
        Block* yesB = newBlk(f);
        Block* noB = newBlk(f);
        emitCast(ref.first, ref.second, to, yesB, noB);
        if (op >= 22) {
          emitTrap(f, noB, ctx, TRAP_CAST);
          cur = yesB;
          push(ref.first, to);
          return true;
        }
        Block* doneB = newBlk(f);
        const u32 slot = addSlot(f, 4);
        for (Block* b : {yesB, noB}) {
          storeField(f, b, slotAddr(f, b, slot), 0, cnst(f, b, b == yesB), 4);
          br(f, b, doneB);
        }
        cur = doneB;
        push(loadField(f, cur, slotAddr(f, cur, slot), 0, 4), ValType::I32);
        return true;
      }
      case 24:    // br_on_cast
      case 25: {  // br_on_cast_fail
        uint8_t flags = 0;
        ValType from = ValType::AnyRef, to = ValType::AnyRef;
        if (!r.readByte(flags) || !r.readU32(n) || n >= cstack.size() || !readHeapType(r, mod.rtts, flags & 1, from) ||
            !readHeapType(r, mod.rtts, flags & 2, to))
          return false;
        auto ref = pop();
        Block* yesB = newBlk(f);
        Block* noB = newBlk(f);
        emitCast(ref.first, ref.second, to, yesB, noB);
        emitBranchFrom(op == 24 ? yesB : noB, n, ref.first);
        cur = op == 24 ? noB : yesB;
        push(ref.first, op == 25 ? to : isNullable(to) ? asNonNull(from) : from);
        return true;
      }
      case 26:    // any.convert_extern
      case 27: {  // extern.convert_any
        auto ref = pop();
        push(ref.first, makeRef(op == 26 ? ValType::AnyRef : ValType::ExternRef, RefKind::Top, isNullable(ref.second)));
        return true;
      }
      case 28: {  // ref.i31
        Inst* v = emit(f, cur, Op::Shl, IT_W, pop().first, cnst(f, cur, 1));
        push(zextToI64(f, cur, zext32(f, cur, emit(f, cur, Op::Or, IT_W, v, cnst(f, cur, 1)))),
             makeRef(ValType::AnyRef, RefKind::I31, false));
        return true;
      }
      case 29:    // i31.get_s
      case 30: {  // i31.get_u
        auto ref = pop();
        emitNullCheck(ref);
        Inst* v = truncI64ToW(f, cur, ref.first);
        push(op == 30 ? emit(f, cur, Op::ShrL, IT_W, v, cnst(f, cur, 1))
                      : zext32(f, cur, emit(f, cur, Op::ShrA, IT_W, sext32(f, cur, v), cnst(f, cur, 1))),
             ValType::I32);
        return true;
      }
      default: return false;
      }
    };

    while (!r.eof() && !cstack.empty()) {
      uint8_t op = 0;
      if (!r.readByte(op))
        break;

      // Control flow structure (handled even when unreachable for proper nesting)
      if (op == 0x02 || op == 0x03 || op == 0x04) {  // block, loop, if
        CtrlFrame cf;
        cf.kind = (op == 0x02) ? 1 : (op == 0x03) ? 2
                                                  : 3;
        if (!readBlockType(r, mod, cf.paramTypes, cf.resultTypes)) {
          err = "invalid block type";
          return false;
        }
        for (ValType pt : cf.paramTypes)
          cf.paramSlots.push_back(addSlot(f, wasmSlotSize(pt)));
        for (ValType rt : cf.resultTypes)
          cf.resultSlots.push_back(addSlot(f, wasmSlotSize(rt)));
        cf.endBlk = newBlk(f);
        const uint32_t loop = op == 0x03 ? loops++ : UINT32_MAX;

        if (isDead()) {
          cf.unreachable = true;
          cf.breakBlk = (cf.kind == 2) ? newBlk(f) : cf.endBlk;
          cf.stackHeight = vstack.size();
          cstack.push_back(std::move(cf));
          continue;
        }

        if (cf.kind == 1) {  // block
          size_t nParams = cf.paramTypes.size();
          cf.breakBlk = cf.endBlk;
          cf.stackHeight = vstack.size() >= nParams ? vstack.size() - nParams : vstack.size();
          cstack.push_back(std::move(cf));
        } else if (cf.kind == 2) {  // loop
          size_t nParams = cf.paramTypes.size();
          for (size_t k = nParams; k-- > 0;) {
            auto v = pop();
            storeToSlot(f, cur, cf.paramSlots[k], v.first, cf.paramTypes[k]);
          }
          cf.stackHeight = vstack.size();
          const bool isInTry = std::any_of(cstack.begin(), cstack.end(), [](const CtrlFrame& c) { return c.kind >= 4; });
          if (isQuick && !peel && (nParams || !vstack.empty() || isInTry)) {
            hasStateAtLoop = true;
            return false;
          }
          if (loop == enterLoop) {
            Block* goOnB = newBlk(f);
            br(f, cur, goOnB);
            br(f, enterB, goOnB);
            cur = goOnB;
          }
          Block* hdr = newBlk(f);
          const CountedLoop counted = hasRounds && !hasTryTable && !isQuick ? scanLoop(mod, r) : CountedLoop{};
          if (counted.isCounted) {
            cf.againBlk = newBlk(f);
            cf.againPos = r.pos;
            emitCounted(counted, hdr, cf.againBlk);
          } else {
            br(f, cur, hdr);
          }
          cur = hdr;
          cf.breakBlk = hdr;
          if (hasRounds && !counted.isCounted && !counted.isOnce)
            emitLoopRound();
          if (isQuick && !peel) {
            loopDepth = (uint32_t)std::count_if(cstack.begin(), cstack.end(), [](const CtrlFrame& c) { return c.kind == 2; });
            emitEnterLoop(loop);
          }
          for (size_t k = 0; k < nParams; k++)
            push(loadFromSlot(f, cur, cf.paramSlots[k], cf.paramTypes[k]), cf.paramTypes[k]);
          cstack.push_back(std::move(cf));
        } else {  // if
          auto cond = pop();
          size_t nParams = cf.paramTypes.size();
          for (size_t k = nParams; k-- > 0;) {
            auto v = pop();
            storeToSlot(f, cur, cf.paramSlots[k], v.first, cf.paramTypes[k]);
          }
          cf.stackHeight = vstack.size();
          Inst* c32 = zext32(f, cur, cond.first);
          Inst* nz = emit(f, cur, Op::Ne, IT_W, c32, cnst(f, cur, 0));
          Block* thenB = newBlk(f);
          Block* elseB = newBlk(f);
          condBr(f, cur, nz, thenB, elseB);
          cur = thenB;
          for (size_t k = 0; k < nParams; k++)
            push(loadFromSlot(f, cur, cf.paramSlots[k], cf.paramTypes[k]), cf.paramTypes[k]);
          cf.breakBlk = cf.endBlk;
          cf.elseBlk = elseB;
          cstack.push_back(std::move(cf));
        }
        continue;
      }

      if (op == 0x1F) {  // try_table blockType vec(catch)
        CtrlFrame cf;
        cf.kind = 4;
        if (!readBlockType(r, mod, cf.paramTypes, cf.resultTypes)) {
          err = "invalid try_table block type";
          return false;
        }
        uint32_t numCatches = 0;
        if (!r.readU32(numCatches) || numCatches > r.n - r.pos) {
          err = "invalid try_table catch count";
          return false;
        }
        struct CatchClause {
          uint8_t kind = 0;
          uint32_t tagIdx = 0;
          uint32_t label = 0;
        };
        std::vector<CatchClause> catches(numCatches);
        for (uint32_t k = 0; k < numCatches; k++) {
          if (!r.readByte(catches[k].kind) || catches[k].kind > 3) {
            err = "invalid try_table catch kind";
            return false;
          }
          if (catches[k].kind <= 1 && !r.readU32(catches[k].tagIdx)) {
            err = "invalid try_table catch tag";
            return false;
          }
          if (!r.readU32(catches[k].label)) {
            err = "invalid try_table catch label";
            return false;
          }
        }
        for (ValType pt : cf.paramTypes)
          cf.paramSlots.push_back(addSlot(f, wasmSlotSize(pt)));
        for (ValType rt : cf.resultTypes)
          cf.resultSlots.push_back(addSlot(f, wasmSlotSize(rt)));
        cf.endBlk = newBlk(f);

        if (isDead()) {
          cf.unreachable = true;
          cf.breakBlk = cf.endBlk;
          cf.stackHeight = vstack.size();
          cstack.push_back(std::move(cf));
          continue;
        }

        Block* catchB = nullptr;
        Block* bodyB = emitTry(cf, catchB);
        const u32 exnSlot = cf.exnSlot;

        // Build catch dispatch chain (labels refer to surrounding cstack before cf is pushed)
        Block* ccur = catchB;
        for (const CatchClause& cl : catches) {
          if (cl.label >= cstack.size()) {
            err = "bad try_table catch label";
            return false;
          }
          i64 matchTag = (cl.kind <= 1) ? (i64)cl.tagIdx : -1;
          u32 withRef = (cl.kind == 1 || cl.kind == 3) ? 1u : 0u;
          Inst* matched = emitCall(f, ccur, hostFn(H_EXN_MATCH), kI64Ty,
                                   {ctx, slotAddr(f, ccur, exnSlot), cnst(f, ccur, matchTag), cnst(f, ccur, withRef)});
          Inst* isMatch = emit(f, ccur, Op::Ne, IT_W, matched, cnst(f, ccur, 0, kI64Ty));
          Block* matchB = newBlk(f);
          Block* nextB = newBlk(f);
          condBr(f, ccur, isMatch, matchB, nextB);

          size_t targetIdx = cstack.size() - 1 - cl.label;
          CtrlFrame& target = cstack[targetIdx];
          const auto& bTypes = branchTypes(target);
          const auto& bSlots = branchSlots(target);
          if (!bTypes.empty()) {
            Inst* retBuf = loadField(f, matchB, ctx, offsetof(WasmCtx, retBuf), kPtrSz);
            for (size_t k = 0; k < bTypes.size(); k++) {
              Inst* v = loadValFromBuf(f, matchB, retBuf, (i64)k * 16, bTypes[k]);
              storeToSlot(f, matchB, bSlots[k], v, bTypes[k], hasTryTable);
            }
          }
          emitPopExnFrames(matchB, targetIdx);
          br(f, matchB, target.breakBlk);
          ccur = nextB;
        }
        emitRethrow(ccur, exnSlot);

        cur = bodyB;
        size_t nParams = cf.paramTypes.size();
        cf.breakBlk = cf.endBlk;
        cf.stackHeight = vstack.size() >= nParams ? vstack.size() - nParams : vstack.size();
        cstack.push_back(std::move(cf));
        continue;
      }

      if (op == 0x06) {  // try blockType
        CtrlFrame cf;
        cf.kind = 5;
        if (!readBlockType(r, mod, cf.paramTypes, cf.resultTypes)) {
          err = "invalid try block type";
          return false;
        }
        for (ValType rt : cf.resultTypes)
          cf.resultSlots.push_back(addSlot(f, wasmSlotSize(rt)));
        cf.endBlk = cf.breakBlk = newBlk(f);
        if (isDead()) {
          cf.unreachable = true;
          cf.stackHeight = vstack.size();
        } else {
          cur = emitTry(cf, cf.catchBlk);
          cf.stackHeight = vstack.size() - cf.paramTypes.size();
        }
        cstack.push_back(std::move(cf));
        continue;
      }

      if (op == 0x07 || op == 0x19) {  // catch tag, catch_all
        CtrlFrame& cf = cstack.back();
        uint32_t tagIdx = 0;
        if (cf.kind != 5 || (op == 0x07 && (!r.readU32(tagIdx) || tagIdx >= mod.totalTags()))) {
          err = "bad catch";
          return false;
        }
        if (!cf.unreachable)
          leaveBlock(cf);
        cf.inCatch = true;
        cf.unreachable = !cf.catchBlk;
        vstack.resize(cf.stackHeight);
        cur = nullptr;
        if (Block* from = cf.catchBlk) {
          Inst* matched = emitCall(f, from, hostFn(H_EXN_MATCH), kI64Ty,
                                   {ctx, slotAddr(f, from, cf.exnSlot), cnst(f, from, op == 0x07 ? (i64)tagIdx : -1),
                                    cnst(f, from, 0)});
          cur = newBlk(f);
          cf.catchBlk = newBlk(f);
          condBr(f, from, emit(f, from, Op::Ne, IT_W, matched, cnst(f, from, 0, kI64Ty)), cur, cf.catchBlk);
          if (op == 0x07) {
            const std::vector<ValType>& payload = mod.types[mod.tagTypeIdx(tagIdx)].params;
            Inst* retBuf = payload.empty() ? nullptr : loadField(f, cur, ctx, offsetof(WasmCtx, retBuf), kPtrSz);
            for (size_t k = 0; k < payload.size(); k++)
              push(loadValFromBuf(f, cur, retBuf, (i64)k * 16, payload[k]), payload[k]);
          }
        }
        continue;
      }

      if (op == 0x18) {  // delegate label: an end whose exceptions go to the handler around that label
        CtrlFrame& cf = cstack.back();
        uint32_t label = 0;
        if (cf.kind != 5 || cf.inCatch || !r.readU32(label) || (size_t)label + 2 > cstack.size()) {
          err = "bad delegate";
          return false;
        }
        if (!cf.unreachable)
          leaveBlock(cf);
        cf.left = cf.inCatch = true;
        if (cf.catchBlk)
          emitPopExnFrames(cf.catchBlk, cstack.size() - 1 - label);
        op = 0x0B;
      }

      if (op == 0x05) {  // else
        CtrlFrame& cf = cstack.back();
        if (cf.kind != 3) {
          err = "else without if";
          return false;
        }
        if (!cf.unreachable) {
          for (size_t k = cf.resultTypes.size(); k-- > 0;) {
            auto v = pop();
            storeToSlot(f, cur, cf.resultSlots[k], v.first, cf.resultTypes[k]);
          }
          br(f, cur, cf.endBlk);
        }
        vstack.resize(cf.stackHeight);
        bool parentDead = cstack.size() >= 2 && cstack[cstack.size() - 2].unreachable;
        if (!parentDead) {
          cur = cf.elseBlk;
          cf.elseBlk = nullptr;
          cf.unreachable = false;
          for (size_t k = 0; k < cf.paramTypes.size(); k++)
            push(loadFromSlot(f, cur, cf.paramSlots[k], cf.paramTypes[k]), cf.paramTypes[k]);
        }
        continue;
      }

      if (op == 0x0B) {  // end
        // Pop results BEFORE cstack.pop_back()
        if (!cstack.back().unreachable && !cstack.back().left)
          leaveBlock(cstack.back());
        if (cstack.back().catchBlk)
          emitRethrow(cstack.back().catchBlk, cstack.back().exnSlot);
        if (Block* again = cstack.back().againBlk) {  // once more, for any number of rounds
          CtrlFrame& loop = cstack.back();
          loop.againBlk = nullptr;
          loop.breakBlk = cur = again;
          loop.unreachable = false;
          r.pos = loop.againPos;
          vstack.resize(loop.stackHeight);
          emitLoopRound();
          for (size_t k = 0; k < loop.paramTypes.size(); k++)
            push(loadFromSlot(f, cur, loop.paramSlots[k], loop.paramTypes[k]), loop.paramTypes[k]);
          continue;
        }
        CtrlFrame cf = std::move(cstack.back());
        cstack.pop_back();
        if (cf.kind == 3 && cf.elseBlk) {
          // if without else: pass params straight through to results
          for (size_t k = 0; k < cf.resultTypes.size() && k < cf.paramTypes.size(); k++) {
            Inst* pv = loadFromSlot(f, cf.elseBlk, cf.paramSlots[k], cf.paramTypes[k]);
            storeToSlot(f, cf.elseBlk, cf.resultSlots[k], pv, cf.resultTypes[k]);
          }
          br(f, cf.elseBlk, cf.endBlk);
        }
        vstack.resize(cf.stackHeight);
        if (cstack.empty()) {
          cur = cf.endBlk;
          if (peel) {
            if (cur->preds.n > 0) {
              if (!cf.resultTypes.empty()) {
                Inst* rv = loadFromSlot(f, cur, cf.resultSlots[0], cf.resultTypes[0]);
                storeToSlot(f, cur, peel->resSlot, rv, cf.resultTypes[0]);
              }
              br(f, cur, peel->endBlk);
            }
            break;
          }
          if (cur->preds.n == 0) {
            if (f->retVal)
              emit(f, cur, Op::Ret, IT_VOID, cnst(f, cur, 0, f->retTy));
            else
              emit(f, cur, Op::Ret, IT_VOID);
          } else {
            std::vector<Inst*> vals(cf.resultTypes.size());
            for (size_t k = 0; k < cf.resultTypes.size(); k++)
              vals[k] = loadFromSlot(f, cur, cf.resultSlots[k], cf.resultTypes[k]);
            emitLeave();
            emitFuncReturn(f, cur, ctx, ft, vals);
          }
          break;
        }
        if (!cstack.back().unreachable && cf.endBlk->preds.n > 0) {
          cur = cf.endBlk;
          for (size_t k = 0; k < cf.resultTypes.size(); k++)
            push(loadFromSlot(f, cur, cf.resultSlots[k], cf.resultTypes[k]), cf.resultTypes[k]);
        } else {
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
        uint8_t b = 0;
        if (op == 0x08 || op == 0x09 || op == 0x0C || op == 0x0D || op == 0x10 || op == 0x12 || op == 0x14 || op == 0x15 ||
            (op >= 0x20 && op <= 0x26) || op == 0x3F || op == 0x40 || op == 0xD2 || op == 0xD5 || op == 0xD6) {
          if (!r.readU32(u))
            return false;
        } else if (op == 0x0E) {
          uint32_t cnt = 0;
          if (!r.readU32(cnt) || cnt > r.n - r.pos)
            return false;
          for (uint32_t k = 0; k < cnt; k++)
            if (!r.readU32(u))
              return false;
          if (!r.readU32(u))
            return false;
        } else if (op == 0x11 || op == 0x13) {
          uint32_t t = 0, tbl = 0;
          if (!r.readU32(t) || !r.readU32(tbl))
            return false;
        } else if (op == 0x1C) {
          uint32_t cnt = 0;
          if (!r.readU32(cnt) || cnt > r.n - r.pos)
            return false;
          for (uint32_t k = 0; k < cnt; k++)
            if (!skipValType(mod, r))
              return false;
        } else if (op >= 0x28 && op <= 0x3E) {
          uint32_t a = 0, mi = 0;
          uint64_t o = 0;
          if (!readMemArg(r, a, mi, o))
            return false;
        } else if (op == 0xD0) {
          if (!r.readI64(i64))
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
          if (sub == 8 || sub == 10 || sub == 12 || sub == 14) {
            uint32_t u1 = 0, u2 = 0;
            if (!r.readU32(u1) || !r.readU32(u2))
              return false;
          } else if (sub == 9 || sub == 11 || sub == 13 || sub == 15 || sub == 16 || sub == 17) {
            if (!r.readU32(u))
              return false;
          }
        } else if (op == 0xFD) {
          uint32_t sub = 0;
          if (!r.readU32(sub))
            return false;
          if (sub <= 11 || sub == 92 || sub == 93) {
            uint32_t a = 0, mi = 0;
            uint64_t o = 0;
            if (!readMemArg(r, a, mi, o))
              return false;
          } else if (sub == 12 || sub == 13) {
            if (!r.skip(16))
              return false;
          } else if (sub >= 21 && sub <= 34) {
            if (!r.readByte(b))
              return false;
          } else if (sub >= 84 && sub <= 91) {
            uint32_t a = 0, mi = 0;
            uint64_t o = 0;
            if (!readMemArg(r, a, mi, o) || !r.readByte(b))
              return false;
          }
        } else if (op == 0xFE) {
          uint32_t sub = 0;
          if (!r.readU32(sub))
            return false;
          if (sub == 0x03) {
            if (!r.readByte(b))
              return false;
          } else {
            uint32_t a = 0, mi = 0;
            uint64_t o = 0;
            if (!readMemArg(r, a, mi, o))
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

      case 0x08: {  // throw tagIdx
        uint32_t tagIdx = 0;
        if (!r.readU32(tagIdx) || tagIdx >= mod.totalTags()) {
          err = "bad throw tag index";
          return false;
        }
        uint32_t tIdx = mod.tagTypeIdx(tagIdx);
        const FuncType& tft = mod.types[tIdx];
        std::vector<Inst*> args(tft.params.size());
        for (size_t k = tft.params.size(); k-- > 0;)
          args[k] = pop().first;
        if (!tft.params.empty()) {
          Inst* argBuf = loadField(f, cur, ctx, offsetof(WasmCtx, argBuf), kPtrSz);
          for (size_t k = 0; k < tft.params.size(); k++)
            storeValToBuf(f, cur, argBuf, (i64)k * 16, args[k], tft.params[k]);
        }
        emitCall(f, cur, hostFn(H_THROW), IT_VOID, {ctx, cnst(f, cur, tagIdx)});
        if (f->retVal)
          emit(f, cur, Op::Ret, IT_VOID, cnst(f, cur, 0, f->retTy));
        else
          emit(f, cur, Op::Ret, IT_VOID);
        cstack.back().unreachable = true;
        cur = nullptr;
        break;
      }
      case 0x09: {  // rethrow label
        uint32_t label = 0;
        if (!r.readU32(label) || label >= cstack.size() || cstack[cstack.size() - 1 - label].kind != 5) {
          err = "bad rethrow";
          return false;
        }
        emitRethrow(cur, cstack[cstack.size() - 1 - label].exnSlot);
        cstack.back().unreachable = true;
        cur = nullptr;
        break;
      }
      case 0x0A: {  // throw_ref
        auto exnRef = pop();
        emitCall(f, cur, hostFn(H_THROW_REF), IT_VOID, {ctx, exnRef.first});
        if (f->retVal)
          emit(f, cur, Op::Ret, IT_VOID, cnst(f, cur, 0, f->retTy));
        else
          emit(f, cur, Op::Ret, IT_VOID);
        cstack.back().unreachable = true;
        cur = nullptr;
        break;
      }

      case 0x0C: {  // br
        uint32_t depth = 0;
        if (!r.readU32(depth) || depth >= cstack.size()) {
          err = "bad br depth";
          return false;
        }
        size_t targetIdx = cstack.size() - 1 - depth;
        CtrlFrame& target = cstack[targetIdx];
        const auto& bTypes = branchTypes(target);
        const auto& bSlots = branchSlots(target);
        for (size_t k = bTypes.size(); k-- > 0;) {
          auto v = pop();
          storeToSlot(f, cur, bSlots[k], v.first, bTypes[k], hasTryTable);
        }
        emitPopExnFrames(cur, targetIdx);
        br(f, cur, target.breakBlk);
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
        size_t targetIdx = cstack.size() - 1 - depth;
        CtrlFrame& target = cstack[targetIdx];
        const auto& bTypes = branchTypes(target);
        const auto& bSlots = branchSlots(target);
        size_t nVals = bTypes.size();
        if (nVals > 0 && vstack.size() >= cstack.back().stackHeight + nVals) {
          size_t baseIdx = vstack.size() - nVals;
          for (size_t k = 0; k < nVals; k++)
            storeToSlot(f, takenB, bSlots[k], vstack[baseIdx + k].first, bTypes[k], hasTryTable);
        }
        emitPopExnFrames(takenB, targetIdx);
        br(f, takenB, target.breakBlk);
        cur = fallB;
        break;
      }
      case 0x0E: {  // br_table
        uint32_t cnt = 0;
        if (!r.readU32(cnt) || cnt > r.n - r.pos)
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
        CtrlFrame& defTgt = cstack[cstack.size() - 1 - defDepth];
        size_t nVals = branchTypes(defTgt).size();
        std::vector<Inst*> vals(nVals);
        for (size_t k = nVals; k-- > 0;)
          vals[k] = pop().first;

        auto makeCaseBlk = [&](uint32_t d) -> Block* {
          size_t targetIdx = cstack.size() - 1 - d;
          CtrlFrame& t = cstack[targetIdx];
          const auto& bTypes = branchTypes(t);
          const auto& bSlots = branchSlots(t);
          bool needPop = hasExnFramesFrom(targetIdx);
          if (!bTypes.empty() || needPop) {
            Block* b = newBlk(f);
            for (size_t k = 0; k < bTypes.size() && k < vals.size(); k++)
              storeToSlot(f, b, bSlots[k], vals[k], bTypes[k], hasTryTable);
            if (needPop)
              emitPopExnFrames(b, targetIdx);
            br(f, b, t.breakBlk);
            return b;
          }
          return t.breakBlk;
        };

        Block* defBlk = makeCaseBlk(defDepth);
        if (cnt == 0) {
          br(f, cur, defBlk);
        } else {
          // Emit all Switch case constants BEFORE Op::Switch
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
        std::vector<Inst*> vals(ft.results.size());
        for (size_t k = ft.results.size(); k-- > 0;)
          vals[k] = pop().first;
        emitPopAllExnFrames(cur);
        if (peel) {
          if (!ft.results.empty())
            storeToSlot(f, cur, peel->resSlot, vals[0], ft.results[0]);
          br(f, cur, peel->endBlk);
        } else {
          emitLeave();
          emitFuncReturn(f, cur, ctx, ft, vals);
        }
        cstack.back().unreachable = true;
        cur = nullptr;
        break;
      }
      case 0x10: {  // call
        uint32_t fidx = 0;
        if (!r.readU32(fidx) || fidx >= funcTypeIds.size()) {
          err = "bad call func index";
          return false;
        }
        const FuncType& cft = mod.types[funcTypeIds[fidx]];
        if (canSelfPeel && fidx == selfWasmIdx) {
          // 1-level inline self-recursion peel directly into f (halves call/ret & stack checks)
          std::vector<Inst*> rawArgs(cft.params.size());
          for (size_t k = cft.params.size(); k-- > 0;)
            rawArgs[k] = pop().first;
          PeelCtx sub;
          sub.entryBlk = cur;
          sub.endBlk = newBlk(f);
          sub.ctx = ctx;
          sub.guardSlot = guardSlot;
          if (!cft.results.empty())
            sub.resSlot = addSlot(f, wasmSlotSize(cft.results[0]));
          sub.args = std::move(rawArgs);
          if (!compileFunc(defIdx, f, err, &sub))
            return false;
          cur = sub.endBlk;
          guardedBlk = nullptr;
          if (cur->preds.n == 0) {
            cstack.back().unreachable = true;
            cur = nullptr;
          } else if (!cft.results.empty()) {
            push(loadFromSlot(f, cur, sub.resSlot, cft.results[0]), cft.results[0]);
          }
          break;
        }
        std::vector<Inst*> args(cft.params.size());
        for (size_t k = cft.params.size(); k-- > 0;)
          args[k] = passCallArg(pop().first, cft.params[k]);
        emitCallStackGuard();
        u8 retIr = funcRetIrTy(cft);
        Inst* call = emit(f, cur, Op::Call, retIr);
        call->imm = funcOf(fidx);
        addArg(call, ctx);
        for (Inst* a : args)
          addArg(call, a);
        call->vol = true;  // no jump instead of the call: an endless recursion has to reach the end of the stack
        pushCallResults(ctx, call, cft);
        break;
      }
      case 0x11: {  // call_indirect typeIdx tblIdx
        uint32_t typeIdx = 0, tblIdx = 0;
        if (!r.readU32(typeIdx) || !r.readU32(tblIdx) || typeIdx >= mod.types.size()) {
          err = "bad call_indirect";
          return false;
        }
        const FuncType& cft = mod.types[typeIdx];
        auto elemIdx = pop();
        std::vector<Inst*> args(cft.params.size());
        for (size_t k = cft.params.size(); k-- > 0;)
          args[k] = passCallArg(pop().first, cft.params[k]);

        Inst* idx64 = tableIndex(f, cur, elemIdx.first, mod.tableIs64(tblIdx));
        if (tblIdx < constTable.size() && constTable[tblIdx] && fixedTableLen[tblIdx] > 0 &&
            fixedTableLen[tblIdx] <= 8) {
          // Closed-table devirtualization: private immutable function table lowers to Switch of direct Calls.
          emitCallStackGuard();
          uint32_t tlen = fixedTableLen[tblIdx];
          Block* undefB = newBlk(f);
          emitTrap(f, undefB, ctx, TRAP_UNDEF_ELEM);
          Block* misB = nullptr;
          Block* doneB = newBlk(f);
          std::vector<u32> resSlots;
          for (ValType rt : cft.results)
            resSlots.push_back(addSlot(f, wasmSlotSize(rt)));
          std::vector<Inst*> ks(tlen);
          for (uint32_t k = 0; k < tlen; k++)
            ks[k] = cnst(f, cur, (i64)k);
          Inst* sw = emit(f, cur, Op::Switch, IT_VOID, idx64);
          link(cur, undefB);
          u8 retIr = funcRetIrTy(cft);
          bool firstIsV128 = !cft.results.empty() && cft.results[0] == ValType::V128;
          for (uint32_t k = 0; k < tlen; k++) {
            addArg(sw, ks[k]);
            uint32_t fidx = constTableFuncs[tblIdx][k];
            if (fidx == UINT32_MAX || fidx >= funcTypeIds.size()) {
              link(cur, undefB);
            } else if (!mod.rtts[funcTypeIds[fidx]]->isA(mod.rtts[typeIdx])) {
              if (!misB) {
                misB = newBlk(f);
                emitTrap(f, misB, ctx, TRAP_INDIRECT_TYPE);
              }
              link(cur, misB);
            } else {
              Block* cb = newBlk(f);
              link(cur, cb);
              Inst* call = emit(f, cb, Op::Call, retIr);
              call->imm = funcOf(fidx);
              addArg(call, ctx);
              for (Inst* a : args)
                addArg(call, a);
              call->vol = true;
              if (!cft.results.empty()) {
                Inst* retBuf = (cft.results.size() > 1 || firstIsV128)
                                   ? loadField(f, cb, ctx, offsetof(WasmCtx, retBuf), kPtrSz)
                                   : nullptr;
                for (size_t j = 0; j < cft.results.size(); j++) {
                  Inst* rv = (j == 0 && !firstIsV128) ? call : loadValFromBuf(f, cb, retBuf, (i64)j * 16, cft.results[j]);
                  storeToSlot(f, cb, resSlots[j], rv, cft.results[j], hasTryTable);
                }
              }
              br(f, cb, doneB);
            }
          }
          cur = doneB;
          for (size_t j = 0; j < cft.results.size(); j++)
            push(loadFromSlot(f, cur, resSlots[j], cft.results[j], hasTryTable), cft.results[j]);
          break;
        }
        bool isFix = tblIdx < fixedTable.size() && fixedTable[tblIdx] != 0;
        Inst* tables = cachedTablesPtr ? cachedTablesPtr
                                       : loadField(f, cur, ctx, offsetof(WasmCtx, tables), kPtrSz, IT_W, false, false, TC_RO);
        Inst* tvPtr = tblIdx ? emit(f, cur, Op::Add, IT_W, tables, cnst(f, cur, (i64)tblIdx * sizeof(TableView)))
                             : tables;
        Inst* tlen = isFix ? cnst(f, cur, (i64)fixedTableLen[tblIdx])
                           : loadField(f, cur, tvPtr, offsetof(TableView, len), 4, IT_W, false, false, TC_WASM_CTX);
        emitCondTrap(f, cur, ctx, emit(f, cur, Op::LeU, IT_W, tlen, idx64), TRAP_UNDEF_ELEM);

        Inst* entries = (isFix && tblIdx < cachedFixedEntries.size() && cachedFixedEntries[tblIdx])
                            ? cachedFixedEntries[tblIdx]
                            : loadField(f, cur, tvPtr, offsetof(TableView, entries), kPtrSz, IT_W, false, false,
                                        isFix ? (u8)TC_RO : TC_WASM_CTX);
        Inst* entryOff = emit(f, cur, Op::Shl, IT_W, idx64, cnst(f, cur, 5));
        Inst* entryPtr = emit(f, cur, Op::Add, IT_W, entries, entryOff);

        emitTypeCheck(entryPtr, typeIdx);
        Inst* fnPtr = loadField(f, cur, entryPtr, offsetof(TableEntry, jitFn), kPtrSz);
        Inst* calleeCtx = loadField(f, cur, entryPtr, offsetof(TableEntry, ownerCtx), kPtrSz);

        emitCallStackGuard();
        u8 retIr = funcRetIrTy(cft);
        Inst* call = emit(f, cur, Op::CallInd, retIr, fnPtr, calleeCtx);
        call->imm = sigOf(typeIdx);
        for (Inst* a : args)
          addArg(call, a);
        call->vol = true;
        pushCallResults(calleeCtx, call, cft);
        break;
      }
      case 0x12: {  // return_call
        uint32_t fidx = 0;
        if (!r.readU32(fidx) || fidx >= funcTypeIds.size()) {
          err = "bad return_call func index";
          return false;
        }
        const FuncType& cft = mod.types[funcTypeIds[fidx]];
        if (fidx == numImportedFuncs + defIdx) {
          // Direct self-tail-call: store updated params into local slots and loop back to selfTailHdr.
          std::vector<Inst*> rawArgs(ft.params.size());
          for (size_t k = ft.params.size(); k-- > 0;)
            rawArgs[k] = pop().first;
          emitPopAllExnFrames(cur);
          for (size_t k = 0; k < ft.params.size(); k++) {
            Inst* v = ft.params[k] == ValType::I32 ? zext32(f, cur, rawArgs[k]) : rawArgs[k];
            storeToSlot(f, cur, localSlots[k], v, ft.params[k], hasTryTable);
          }
          br(f, cur, selfTailHdr);
          cstack.back().unreachable = true;
          cur = nullptr;
          break;
        }
        std::vector<Inst*> args(cft.params.size());
        for (size_t k = cft.params.size(); k-- > 0;)
          args[k] = passCallArg(pop().first, cft.params[k]);
        emitPopAllExnFrames(cur);
        u8 retIr = funcRetIrTy(cft);
        bool calleeRetVal = retIr != IT_VOID;
        bool simpleRet = cft.results.size() <= 1 && (cft.results.empty() || cft.results[0] != ValType::V128);
        Inst* call = emit(f, cur, Op::Call, retIr);
        call->imm = funcOf(fidx);
        addArg(call, ctx);
        for (Inst* a : args)
          addArg(call, a);
        if (simpleRet && retIr == f->retTy && calleeRetVal == f->retVal) {
          call->aux = CALL_TAIL;
          if (f->retVal)
            emit(f, cur, Op::Ret, IT_VOID, call);
          else
            emit(f, cur, Op::Ret, IT_VOID);
        } else {
          pushCallResults(ctx, call, cft);
          std::vector<Inst*> vals(ft.results.size());
          for (size_t k = ft.results.size(); k-- > 0;)
            vals[k] = pop().first;
          emitLeave();
          emitFuncReturn(f, cur, ctx, ft, vals);
        }
        cstack.back().unreachable = true;
        cur = nullptr;
        break;
      }
      case 0x13: {  // return_call_indirect typeIdx tblIdx
        uint32_t typeIdx = 0, tblIdx = 0;
        if (!r.readU32(typeIdx) || !r.readU32(tblIdx) || typeIdx >= mod.types.size()) {
          err = "bad return_call_indirect";
          return false;
        }
        const FuncType& cft = mod.types[typeIdx];
        auto elemIdx = pop();
        std::vector<Inst*> args(cft.params.size());
        for (size_t k = cft.params.size(); k-- > 0;)
          args[k] = passCallArg(pop().first, cft.params[k]);

        Inst* idx64 = tableIndex(f, cur, elemIdx.first, mod.tableIs64(tblIdx));
        bool isFix = tblIdx < fixedTable.size() && fixedTable[tblIdx] != 0;
        Inst* tables = cachedTablesPtr ? cachedTablesPtr
                                       : loadField(f, cur, ctx, offsetof(WasmCtx, tables), kPtrSz, IT_W, false, false, TC_RO);
        Inst* tvPtr = tblIdx ? emit(f, cur, Op::Add, IT_W, tables, cnst(f, cur, (i64)tblIdx * sizeof(TableView)))
                             : tables;
        Inst* tlen = isFix ? cnst(f, cur, (i64)fixedTableLen[tblIdx])
                           : loadField(f, cur, tvPtr, offsetof(TableView, len), 4, IT_W, false, false, TC_WASM_CTX);
        emitCondTrap(f, cur, ctx, emit(f, cur, Op::LeU, IT_W, tlen, idx64), TRAP_UNDEF_ELEM);

        Inst* entries = (isFix && tblIdx < cachedFixedEntries.size() && cachedFixedEntries[tblIdx])
                            ? cachedFixedEntries[tblIdx]
                            : loadField(f, cur, tvPtr, offsetof(TableView, entries), kPtrSz, IT_W, false, false,
                                        isFix ? (u8)TC_RO : TC_WASM_CTX);
        Inst* entryOff = emit(f, cur, Op::Shl, IT_W, idx64, cnst(f, cur, 5));
        Inst* entryPtr = emit(f, cur, Op::Add, IT_W, entries, entryOff);

        emitTypeCheck(entryPtr, typeIdx);
        Inst* fnPtr = loadField(f, cur, entryPtr, offsetof(TableEntry, jitFn), kPtrSz);
        Inst* calleeCtx = loadField(f, cur, entryPtr, offsetof(TableEntry, ownerCtx), kPtrSz);

        emitPopAllExnFrames(cur);
        u8 retIr = funcRetIrTy(cft);
        bool calleeRetVal = retIr != IT_VOID;
        bool simpleRet = cft.results.size() <= 1 && (cft.results.empty() || cft.results[0] != ValType::V128);
        Inst* call = emit(f, cur, Op::CallInd, retIr, fnPtr, calleeCtx);
        call->imm = sigOf(typeIdx);
        for (Inst* a : args)
          addArg(call, a);
        if (simpleRet && retIr == f->retTy && calleeRetVal == f->retVal) {
          call->aux = CALL_TAIL;
          if (f->retVal)
            emit(f, cur, Op::Ret, IT_VOID, call);
          else
            emit(f, cur, Op::Ret, IT_VOID);
        } else {
          pushCallResults(calleeCtx, call, cft);
          std::vector<Inst*> vals(ft.results.size());
          for (size_t k = ft.results.size(); k-- > 0;)
            vals[k] = pop().first;
          emitLeave();
          emitFuncReturn(f, cur, ctx, ft, vals);
        }
        cstack.back().unreachable = true;
        cur = nullptr;
        break;
      }
      case 0x14: {  // call_ref typeIdx
        uint32_t typeIdx = 0;
        if (!r.readU32(typeIdx) || typeIdx >= mod.types.size()) {
          err = "bad call_ref";
          return false;
        }
        const FuncType& cft = mod.types[typeIdx];
        auto ref = pop();
        std::vector<Inst*> args(cft.params.size());
        for (size_t k = cft.params.size(); k-- > 0;)
          args[k] = passCallArg(pop().first, cft.params[k]);
        auto [fnPtr, calleeCtx] = emitDeref(ref.first);
        emitCallStackGuard();
        u8 retIr = funcRetIrTy(cft);
        Inst* call = emit(f, cur, Op::CallInd, retIr, fnPtr, calleeCtx);
        call->imm = sigOf(typeIdx);
        for (Inst* a : args)
          addArg(call, a);
        call->vol = true;
        pushCallResults(calleeCtx, call, cft);
        break;
      }
      case 0x15: {  // return_call_ref typeIdx
        uint32_t typeIdx = 0;
        if (!r.readU32(typeIdx) || typeIdx >= mod.types.size()) {
          err = "bad return_call_ref";
          return false;
        }
        const FuncType& cft = mod.types[typeIdx];
        auto ref = pop();
        std::vector<Inst*> args(cft.params.size());
        for (size_t k = cft.params.size(); k-- > 0;)
          args[k] = passCallArg(pop().first, cft.params[k]);
        auto [fnPtr, calleeCtx] = emitDeref(ref.first);
        emitPopAllExnFrames(cur);
        u8 retIr = funcRetIrTy(cft);
        bool calleeRetVal = retIr != IT_VOID;
        bool simpleRet = cft.results.size() <= 1 && (cft.results.empty() || cft.results[0] != ValType::V128);
        Inst* call = emit(f, cur, Op::CallInd, retIr, fnPtr, calleeCtx);
        call->imm = sigOf(typeIdx);
        for (Inst* a : args)
          addArg(call, a);
        if (simpleRet && retIr == f->retTy && calleeRetVal == f->retVal) {
          call->aux = CALL_TAIL;
          if (f->retVal)
            emit(f, cur, Op::Ret, IT_VOID, call);
          else
            emit(f, cur, Op::Ret, IT_VOID);
        } else {
          pushCallResults(calleeCtx, call, cft);
          std::vector<Inst*> vals(ft.results.size());
          for (size_t k = ft.results.size(); k-- > 0;)
            vals[k] = pop().first;
          emitLeave();
          emitFuncReturn(f, cur, ctx, ft, vals);
        }
        cstack.back().unreachable = true;
        cur = nullptr;
        break;
      }

      case 0x1A: {  // drop
        auto v = pop();
        if (guardMem0) {
          Inst* ld = v.first;
          while (ld->args.n >= 1 && (ld->op == Op::ZExt || ld->op == Op::SExt || ld->op == Op::Bitcast ||
                                     ld->op == Op::Bswap || ld->op == Op::VPerm))
            ld = ld->args[0];
          if ((ld->op == Op::Load || ld->op == Op::VLoad) && ld->tc == TC_WASM_MEM)
            ld->vol = true;
        }
        break;
      }
      case 0x1B:    // select
      case 0x1C: {  // typed select
        if (op == 0x1C) {
          uint32_t cnt = 0;
          if (!r.readU32(cnt))
            return false;
          for (uint32_t k = 0; k < cnt; k++)
            if (!skipValType(mod, r))
              return false;
        }
        auto c = pop();
        auto b = pop();
        auto a = pop();
        Inst* nz = emit(f, cur, Op::Ne, IT_W, zext32(f, cur, c.first), cnst(f, cur, 0));
        if (a.second == ValType::V128 && hasNativeVec()) {
          Block* tb = newBlk(f);
          Block* fb = newBlk(f);
          Block* mb = newBlk(f);
          condBr(f, cur, nz, tb, fb);
          Inst* va = asVec(f, tb, a.first, IT_V32);
          br(f, tb, mb);
          Inst* vb = asVec(f, fb, b.first, IT_V32);
          br(f, fb, mb);
          cur = mb;
          push(emit(f, cur, Op::Phi, IT_V32, va, vb), ValType::V128);
        } else if (a.second == ValType::F32 || a.second == ValType::F64) {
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
          Inst* s = emit(f, cur, Op::Select, wasmToIrTy(a.second), nz, a.first, b.first);
          push(s, a.second);
        }
        break;
      }

      case 0x20: {  // local.get
        uint32_t idx = 0;
        if (!r.readU32(idx) || idx >= localSlots.size())
          return false;
        ValType lt = localTypes[idx];
        push(loadFromSlot(f, cur, localSlots[idx], lt, hasTryTable), lt);
        break;
      }
      case 0x21: {  // local.set
        uint32_t idx = 0;
        if (!r.readU32(idx) || idx >= localSlots.size())
          return false;
        auto v = pop();
        storeToSlot(f, cur, localSlots[idx], v.first, localTypes[idx], hasTryTable);
        break;
      }
      case 0x22: {  // local.tee
        uint32_t idx = 0;
        if (!r.readU32(idx) || idx >= localSlots.size())
          return false;
        auto v = pop();
        storeToSlot(f, cur, localSlots[idx], v.first, localTypes[idx], hasTryTable);
        push(v.first, localTypes[idx]);
        break;
      }
      case 0x23: {  // global.get
        uint32_t idx = 0;
        if (!r.readU32(idx) || idx >= globalTypes.size())
          return false;
        ValType gt = globalTypes[idx];
        Inst* gPtrs = loadField(f, cur, ctx, offsetof(WasmCtx, globalPtrs), kPtrSz, IT_W, false, false, TC_WASM_CTX);
        Inst* gCell = loadField(f, cur, gPtrs, (i64)idx * kPtrSz, kPtrSz);
        push(loadValFromBuf(f, cur, gCell, 0, gt), gt);
        break;
      }
      case 0x24: {  // global.set
        uint32_t idx = 0;
        if (!r.readU32(idx) || idx >= globalTypes.size())
          return false;
        ValType gt = globalTypes[idx];
        auto v = pop();
        Inst* gPtrs = loadField(f, cur, ctx, offsetof(WasmCtx, globalPtrs), kPtrSz, IT_W, false, false, TC_WASM_CTX);
        Inst* gCell = loadField(f, cur, gPtrs, (i64)idx * kPtrSz, kPtrSz);
        storeValToBuf(f, cur, gCell, 0, v.first, gt);
        break;
      }
      case 0x25: {  // table.get tblIdx
        uint32_t tblIdx = 0;
        if (!r.readU32(tblIdx) || tblIdx >= tableElemTypes.size())
          return false;
        auto idx = pop();
        Inst* idx64 = tableIndex(f, cur, idx.first, mod.tableIs64(tblIdx));
        Inst* tables = loadField(f, cur, ctx, offsetof(WasmCtx, tables), kPtrSz, IT_W, false, false, TC_WASM_CTX);
        Inst* tvPtr = tblIdx ? emit(f, cur, Op::Add, IT_W, tables, cnst(f, cur, (i64)tblIdx * sizeof(TableView)))
                             : tables;
        Inst* tlen = loadField(f, cur, tvPtr, offsetof(TableView, len), 4);
        emitCondTrap(f, cur, ctx, emit(f, cur, Op::LeU, IT_W, tlen, idx64), TRAP_OOB_TABLE);
        Inst* entries = loadField(f, cur, tvPtr, offsetof(TableView, entries), kPtrSz);
        Inst* entryPtr = emit(f, cur, Op::Add, IT_W, entries, emit(f, cur, Op::Shl, IT_W, idx64, cnst(f, cur, 5)));
        Inst* rawRef = loadField(f, cur, entryPtr, offsetof(TableEntry, rawRef), 8, kI64Ty);
        push(rawRef, tableElemTypes[tblIdx]);
        break;
      }
      case 0x26: {  // table.set tblIdx
        uint32_t tblIdx = 0;
        if (!r.readU32(tblIdx) || tblIdx >= tableElemTypes.size())
          return false;
        auto val = pop();
        auto idx = pop();
        Inst* idx64 = tableIndex(f, cur, idx.first, mod.tableIs64(tblIdx));
        Inst* tables = loadField(f, cur, ctx, offsetof(WasmCtx, tables), kPtrSz, IT_W, false, false, TC_WASM_CTX);
        Inst* tvPtr = tblIdx ? emit(f, cur, Op::Add, IT_W, tables, cnst(f, cur, (i64)tblIdx * sizeof(TableView)))
                             : tables;
        Inst* tlen = loadField(f, cur, tvPtr, offsetof(TableView, len), 4);
        emitCondTrap(f, cur, ctx, emit(f, cur, Op::LeU, IT_W, tlen, idx64), TRAP_OOB_TABLE);
        Inst* entries = loadField(f, cur, tvPtr, offsetof(TableView, entries), kPtrSz);
        Inst* entryPtr = emit(f, cur, Op::Add, IT_W, entries, emit(f, cur, Op::Shl, IT_W, idx64, cnst(f, cur, 5)));
        if (isFuncRef(tableElemTypes[tblIdx])) {
          Block* nullB = newBlk(f);
          Block* fnB = newBlk(f);
          Block* doneB = newBlk(f);
          Inst* isNull = emit(f, cur, Op::Eq, IT_W, val.first, cnst(f, cur, (i64)REF_NULL, kI64Ty));
          condBr(f, cur, isNull, nullB, fnB);
          storeField(f, nullB, entryPtr, offsetof(TableEntry, rawRef), val.first, 8);
          storeField(f, nullB, entryPtr, offsetof(TableEntry, jitFn), cnst(f, nullB, 0), kPtrSz);
          storeField(f, nullB, entryPtr, offsetof(TableEntry, canonType), cnst(f, nullB, (i64)0xFFFFFFFFu), 4);
          storeField(f, nullB, entryPtr, offsetof(TableEntry, ownerCtx), cnst(f, nullB, 0), kPtrSz);
          br(f, nullB, doneB);
          Inst* cell = refToPtr(f, fnB, val.first);
          storeField(f, fnB, entryPtr, offsetof(TableEntry, rawRef), val.first, 8);
          for (const auto& [off, size] : {std::pair<i64, u32>{offsetof(TableEntry, jitFn), kPtrSz},
                                          {offsetof(TableEntry, canonType), 4},
                                          {offsetof(TableEntry, func), 4},
                                          {offsetof(TableEntry, ownerCtx), kPtrSz}})
            storeField(f, fnB, entryPtr, off, loadField(f, fnB, cell, off, size), size);
          br(f, fnB, doneB);
          cur = doneB;
        } else {
          storeField(f, cur, entryPtr, offsetof(TableEntry, rawRef), val.first, 8);
        }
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
        uint32_t align = 0, memIdx = 0;
        uint64_t offset = 0;
        if (!readMemArg(r, align, memIdx, offset))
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
        Inst* ptr = emitMemAddr(memIdx, offset, sz);
        if (target->bigEndian && sz > 1) {
          u8 ldTy = (sz == 8) ? kI64Ty : IT_W;
          Inst* ld = emit(f, cur, Op::Load, ldTy, ptr);
          ld->size = sz;
          ld->sign = false;
          ld->tc = TC_WASM_MEM;
          Inst* sw = emitBswap(f, cur, ld, sz * 8u, ldTy);
          if (resTy == ValType::F32) {
            push(emit(f, cur, Op::Bitcast, IT_F32, sw), ValType::F32);
          } else if (resTy == ValType::F64) {
            push(emit(f, cur, Op::Bitcast, IT_F64, sw), ValType::F64);
          } else if (resTy == ValType::I32) {
            if (sz < 4 && sgn) {
              Inst* se = emit(f, cur, Op::SExt, IT_W, sw);
              se->imm = sz * 8u;
              sw = se;
            }
            push(zext32(f, cur, sw), ValType::I32);
          } else if (sz == 8) {
            push(sw, ValType::I64);
          } else if constexpr (kIs64) {
            Inst* ex = emit(f, cur, sgn ? Op::SExt : Op::ZExt, IT_W, sw);
            ex->imm = sz * 8u;
            push(ex, ValType::I64);
          } else {
            if (sz < 4 && sgn) {
              Inst* se = emit(f, cur, Op::SExt, IT_W, sw);
              se->imm = sz * 8u;
              sw = se;
            }
            Inst* ext = emit(f, cur, Op::Ext64, IT_I64, sw);
            ext->sign = sgn;
            push(ext, ValType::I64);
          }
        } else if (!kIs64 && resTy == ValType::I64 && sz < 8) {
          Inst* ld = emit(f, cur, Op::Load, IT_W, ptr);
          ld->size = sz;
          ld->sign = sgn;
          ld->tc = TC_WASM_MEM;
          Inst* ext = emit(f, cur, Op::Ext64, IT_I64, ld);
          ext->sign = sgn;
          push(ext, ValType::I64);
        } else {
          Inst* ld = emit(f, cur, Op::Load, wasmToIrTy(resTy), ptr);
          ld->size = sz;
          ld->sign = sgn;
          ld->tc = TC_WASM_MEM;
          if (resTy == ValType::I32)
            ld = zext32(f, cur, ld);
          push(ld, resTy);
        }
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
        uint32_t align = 0, memIdx = 0;
        uint64_t offset = 0;
        if (!readMemArg(r, align, memIdx, offset))
          return false;
        u32 sz = (op == 0x36 || op == 0x38 || op == 0x3E) ? 4
                 : (op == 0x37 || op == 0x39)             ? 8
                 : (op == 0x3A || op == 0x3C)             ? 1
                                                          : 2;
        auto val = pop();
        Inst* ptr = emitMemAddr(memIdx, offset, sz);
        Inst* storeVal = (!kIs64 && (op == 0x3C || op == 0x3D || op == 0x3E))
                             ? emit(f, cur, Op::Trunc64, IT_W, val.first)
                             : val.first;
        if (target->bigEndian && sz > 1) {
          if (op == 0x38)
            storeVal = emit(f, cur, Op::Bitcast, IT_W, storeVal);
          else if (op == 0x39)
            storeVal = emit(f, cur, Op::Bitcast, kI64Ty, storeVal);
          storeVal = emitBswap(f, cur, storeVal, sz * 8u, sz == 8 ? kI64Ty : IT_W);
        }
        Inst* st = emit(f, cur, Op::Store, IT_VOID, ptr, storeVal);
        st->size = sz;
        st->tc = TC_WASM_MEM;
        break;
      }

      case 0x3F: {  // memory.size memIdx
        uint32_t memIdx = 0;
        if (!r.readU32(memIdx))
          return false;
        Inst *memBase = nullptr, *memSz = nullptr;
        loadMemBaseSize(memIdx, memBase, memSz);
        (void)memBase;
        Inst* pages = emit(f, cur, Op::ShrL, kI64Ty, memSz, cnst(f, cur, 16));
        push(mod.memIs64(memIdx) ? pages : truncI64ToW(f, cur, pages), mod.memIs64(memIdx) ? ValType::I64 : ValType::I32);
        break;
      }
      case 0x40: {  // memory.grow memIdx
        uint32_t memIdx = 0;
        if (!r.readU32(memIdx))
          return false;
        auto delta = pop();
        bool is64 = mod.memIs64(memIdx);
        Inst* d64 = is64 ? delta.first : zextToI64(f, cur, delta.first);
        Inst* call = emitCall(f, cur, hostFn(H_MEM_GROW), kI64Ty, {ctx, cnst(f, cur, memIdx), d64});
        push(is64 ? call : truncI64ToW(f, cur, call), is64 ? ValType::I64 : ValType::I32);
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
        push(cnst(f, cur, v, kI64Ty), ValType::I64);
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
        push(emit(f, cur, Op::Eq, IT_W, a.first, cnst(f, cur, 0, kI64Ty)), ValType::I32);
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
        case 5: res = emit(f, cur, Op::FLe, IT_W, b.first, a.first); break;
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
        Op iop = (op == 0x6A)   ? Op::Add
                 : (op == 0x6B) ? Op::Sub
                 : (op == 0x6C) ? Op::Mul
                 : (op == 0x71) ? Op::And
                 : (op == 0x72) ? Op::Or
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
        if (op == 0x6D) {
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
        Inst* r0 = emit(f, cur, iop, kI64Ty, a.first);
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
        Op iop = (op == 0x7C)   ? Op::Add
                 : (op == 0x7D) ? Op::Sub
                 : (op == 0x7E) ? Op::Mul
                 : (op == 0x83) ? Op::And
                 : (op == 0x84) ? Op::Or
                                : Op::Xor;
        push(emit(f, cur, iop, kI64Ty, a.first, b.first), ValType::I64);
        break;
      }
      case 0x7F:
      case 0x80:
      case 0x81:
      case 0x82: {  // i64 div_s/u, rem_s/u
        auto b = pop(), a = pop();
        emitCondTrap(f, cur, ctx, emit(f, cur, Op::Eq, IT_W, b.first, cnst(f, cur, 0, kI64Ty)), TRAP_DIV_ZERO);
        if (op == 0x7F) {
          Inst* isMin = emit(f, cur, Op::Eq, IT_W, a.first, cnst(f, cur, INT64_MIN, kI64Ty));
          Inst* isNeg1 = emit(f, cur, Op::Eq, IT_W, b.first, cnst(f, cur, -1, kI64Ty));
          emitCondTrap(f, cur, ctx, emit(f, cur, Op::And, IT_W, isMin, isNeg1), TRAP_INT_OVERFLOW);
          push(emit(f, cur, Op::DivS, kI64Ty, a.first, b.first), ValType::I64);
        } else if (op == 0x81) {
          Inst* isMin = emit(f, cur, Op::Eq, IT_W, a.first, cnst(f, cur, INT64_MIN, kI64Ty));
          Inst* isNeg1 = emit(f, cur, Op::Eq, IT_W, b.first, cnst(f, cur, -1, kI64Ty));
          Inst* ovf = emit(f, cur, Op::And, IT_W, isMin, isNeg1);
          Inst* safeB = emit(f, cur, Op::Select, kI64Ty, ovf, cnst(f, cur, 1, kI64Ty), b.first);
          push(emit(f, cur, Op::RemS, kI64Ty, a.first, safeB), ValType::I64);
        } else {
          push(emit(f, cur, op == 0x80 ? Op::DivU : Op::RemU, kI64Ty, a.first, b.first), ValType::I64);
        }
        break;
      }
      case 0x86:
      case 0x87:
      case 0x88:
      case 0x89:
      case 0x8A: {  // i64 shifts & rotates
        auto b = pop(), a = pop();
        Inst* bLow = kIs64 ? b.first : emit(f, cur, Op::Trunc64, IT_W, b.first);
        Inst* sh = emit(f, cur, Op::And, IT_W, bLow, cnst(f, cur, 63));
        if (op == 0x86 || op == 0x87 || op == 0x88) {
          Op iop = (op == 0x86) ? Op::Shl : (op == 0x87) ? Op::ShrA
                                                         : Op::ShrL;
          push(emit(f, cur, iop, kI64Ty, a.first, sh), ValType::I64);
        } else {
          Inst* rot = emit(f, cur, op == 0x89 ? Op::RotL : Op::RotR, kI64Ty, a.first, sh);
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
          u8 bitTy = isF32 ? IT_W : kI64Ty;
          Inst* ab = emit(f, cur, Op::Bitcast, bitTy, a.first);
          Inst* bb = emit(f, cur, Op::Bitcast, bitTy, b.first);
          i64 smask = isF32 ? (i64)0x80000000u : (i64)0x8000000000000000ull;
          i64 mmask = isF32 ? (i64)0x7fffffffu : (i64)0x7fffffffffffffffll;
          Inst* mag = emit(f, cur, Op::And, bitTy, ab, cnst(f, cur, mmask, bitTy));
          Inst* sgn = emit(f, cur, Op::And, bitTy, bb, cnst(f, cur, smask, bitTy));
          res = emit(f, cur, Op::Bitcast, ty, emit(f, cur, Op::Or, bitTy, mag, sgn));
          break;
        }
        }
        push(res, isF32 ? ValType::F32 : ValType::F64);
        break;
      }

      // Conversions (0xA7..0xBF)
      case 0xA7: push(truncI64ToW(f, cur, pop().first), ValType::I32); break;  // i32.wrap_i64
      case 0xA8:
      case 0xA9:
      case 0xAA:
      case 0xAB:
      case 0xAE:
      case 0xAF:
      case 0xB0:
      case 0xB1: {
        auto a = pop();
        HostId hid = (op == 0xA8)   ? H_TRUNC_I32_F32_S
                     : (op == 0xA9) ? H_TRUNC_I32_F32_U
                     : (op == 0xAA) ? H_TRUNC_I32_F64_S
                     : (op == 0xAB) ? H_TRUNC_I32_F64_U
                     : (op == 0xAE) ? H_TRUNC_I64_F32_S
                     : (op == 0xAF) ? H_TRUNC_I64_F32_U
                     : (op == 0xB0) ? H_TRUNC_I64_F64_S
                                    : H_TRUNC_I64_F64_U;
        bool is32 = (op <= 0xAB);
        Inst* call = emitCall(f, cur, hostFn(hid), is32 ? IT_W : kI64Ty, {ctx, a.first});
        push(is32 ? zext32(f, cur, call) : call, is32 ? ValType::I32 : ValType::I64);
        break;
      }
      case 0xAC: push(sextToI64(f, cur, pop().first), ValType::I64); break;
      case 0xAD: push(zextToI64(f, cur, pop().first), ValType::I64); break;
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
      case 0xB6: push(emit(f, cur, Op::FConv, IT_F32, pop().first), ValType::F32); break;
      case 0xBB: push(emit(f, cur, Op::FConv, IT_F64, pop().first), ValType::F64); break;
      case 0xBC: push(zext32(f, cur, emit(f, cur, Op::Bitcast, IT_W, pop().first)), ValType::I32); break;
      case 0xBD: push(emit(f, cur, Op::Bitcast, kI64Ty, pop().first), ValType::I64); break;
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
        bool is32 = (op <= 0xC1);
        if (is32) {
          Inst* s = emit(f, cur, Op::SExt, IT_W, a.first);
          s->imm = bits;
          push(zext32(f, cur, s), ValType::I32);
        } else if constexpr (kIs64) {
          Inst* s = emit(f, cur, Op::SExt, IT_W, a.first);
          s->imm = bits;
          push(s, ValType::I64);
        } else {
          Inst* lo = emit(f, cur, Op::Trunc64, IT_W, a.first);
          if (bits < 32) {
            Inst* s = emit(f, cur, Op::SExt, IT_W, lo);
            s->imm = bits;
            lo = s;
          }
          Inst* ext = emit(f, cur, Op::Ext64, IT_I64, lo);
          ext->sign = true;
          push(ext, ValType::I64);
        }
        break;
      }

      // Reference type ops (0xD0..0xD6)
      case 0xD0: {  // ref.null ht
        ValType rt = ValType::FuncRef;
        if (!readHeapType(r, mod.rtts, true, rt)) {
          err = "invalid ref.null heaptype";
          return false;
        }
        push(cnst(f, cur, (i64)REF_NULL, kI64Ty), rt);
        break;
      }
      case 0xD1: {  // ref.is_null
        auto v = pop();
        push(emit(f, cur, Op::Eq, IT_W, v.first, cnst(f, cur, (i64)REF_NULL, kI64Ty)), ValType::I32);
        break;
      }
      case 0xD2: {  // ref.func fidx
        uint32_t fidx = 0;
        if (!r.readU32(fidx))
          return false;
        Inst* cells = loadField(f, cur, ctx, offsetof(WasmCtx, funcCells), kPtrSz, IT_W, false, false, TC_RO);
        Inst* cell = fidx ? emit(f, cur, Op::Add, IT_W, cells, cnst(f, cur, (i64)fidx * (i64)sizeof(FuncCell))) : cells;
        // That of an imported function is in its own instance
        push(fidx < numImportedFuncs ? loadField(f, cur, cell, offsetof(FuncCell, rawRef), 8, kI64Ty, false, false, TC_RO)
                                     : ptrToRef(f, cur, cell),
             asNonNull(ValType::FuncRef));
        break;
      }
      case 0xD4: {  // ref.as_non_null
        auto ref = pop();
        emitCondTrap(f, cur, ctx, emit(f, cur, Op::Eq, IT_W, ref.first, cnst(f, cur, (i64)REF_NULL, kI64Ty)),
                     TRAP_NULL_REF);
        push(ref.first, ref.second);
        break;
      }
      case 0xD5:    // br_on_null label
      case 0xD6: {  // br_on_non_null label
        uint32_t depth = 0;
        if (!r.readU32(depth) || depth >= cstack.size()) {
          err = "bad label of br_on_null";
          return false;
        }
        auto ref = pop();
        Inst* isNull = emit(f, cur, Op::Eq, IT_W, ref.first, cnst(f, cur, (i64)REF_NULL, kI64Ty));
        Block* nullB = newBlk(f);
        Block* otherB = newBlk(f);
        condBr(f, cur, isNull, nullB, otherB);
        const std::pair<Inst*, ValType> other{ref.first, asNonNull(ref.second)};
        if (op == 0xD5) {
          emitBranchFrom(nullB, depth, nullptr);
          cur = otherB;
          push(other.first, other.second);
        } else {
          emitBranchFrom(otherB, depth, other.first);
          cur = nullB;
        }
        break;
      }
      case 0xD3: {  // ref.eq
        auto b = pop(), a = pop();
        push(emit(f, cur, Op::Eq, IT_W, a.first, b.first), ValType::I32);
        break;
      }
      case 0xFB:
        if (!emitGcOp()) {
          err = "bad instruction for objects";
          return false;
        }
        break;

      // 0xFC prefix: saturating trunc, bulk memory, table ops
      case 0xFC: {
        uint32_t sub = 0;
        if (!r.readU32(sub))
          return false;
        if (sub <= 7) {
          auto a = pop();
          bool is32 = (sub <= 3);
          Inst* call = emitCall(f, cur, hostFn((HostId)(H_TRUNC_SAT_I32_F32_S + sub)), is32 ? IT_W : kI64Ty, {a.first});
          push(is32 ? zext32(f, cur, call) : call, is32 ? ValType::I32 : ValType::I64);
        } else if (sub == 8) {  // memory.init dataIdx memIdx
          uint32_t dataIdx = 0, memIdx = 0;
          if (!r.readU32(dataIdx) || !r.readU32(memIdx))
            return false;
          auto len = pop(), src = pop(), dst = pop();
          Inst* dst64 = mod.memIs64(memIdx) ? dst.first : zextToI64(f, cur, dst.first);
          emitCall(f, cur, hostFn(H_MEM_INIT), IT_VOID,
                   {ctx, cnst(f, cur, dataIdx), cnst(f, cur, memIdx), dst64, zext32(f, cur, src.first),
                    zext32(f, cur, len.first)});
        } else if (sub == 9) {  // data.drop dataIdx
          uint32_t dataIdx = 0;
          if (!r.readU32(dataIdx))
            return false;
          emitCall(f, cur, hostFn(H_DATA_DROP), IT_VOID, {ctx, cnst(f, cur, dataIdx)});
        } else if (sub == 10) {  // memory.copy dstMem srcMem
          uint32_t dstMem = 0, srcMem = 0;
          if (!r.readU32(dstMem) || !r.readU32(srcMem))
            return false;
          auto len = pop(), src = pop(), dst = pop();
          bool d64 = mod.memIs64(dstMem), s64 = mod.memIs64(srcMem);
          Inst* dstV = d64 ? dst.first : zextToI64(f, cur, dst.first);
          Inst* srcV = s64 ? src.first : zextToI64(f, cur, src.first);
          Inst* lenV = (d64 && s64) ? len.first : zextToI64(f, cur, len.first);
          emitCall(f, cur, hostFn(H_MEM_COPY), IT_VOID,
                   {ctx, cnst(f, cur, dstMem), cnst(f, cur, srcMem), dstV, srcV, lenV});
        } else if (sub == 11) {  // memory.fill memIdx
          uint32_t memIdx = 0;
          if (!r.readU32(memIdx))
            return false;
          auto len = pop(), val = pop(), dst = pop();
          bool is64 = mod.memIs64(memIdx);
          Inst* dstV = is64 ? dst.first : zextToI64(f, cur, dst.first);
          Inst* lenV = is64 ? len.first : zextToI64(f, cur, len.first);
          emitCall(f, cur, hostFn(H_MEM_FILL), IT_VOID,
                   {ctx, cnst(f, cur, memIdx), dstV, zext32(f, cur, val.first), lenV});
        } else if (sub == 12) {  // table.init elemIdx tblIdx
          uint32_t elemIdx = 0, tblIdx = 0;
          if (!r.readU32(elemIdx) || !r.readU32(tblIdx))
            return false;
          auto len = pop(), src = pop(), dst = pop();
          emitCall(f, cur, hostFn(H_TABLE_INIT), IT_VOID,
                   {ctx, cnst(f, cur, tblIdx), cnst(f, cur, elemIdx), tableWord(f, cur, dst.first, mod.tableIs64(tblIdx)),
                    zext32(f, cur, src.first), zext32(f, cur, len.first)});
        } else if (sub == 13) {  // elem.drop elemIdx
          uint32_t elemIdx = 0;
          if (!r.readU32(elemIdx))
            return false;
          emitCall(f, cur, hostFn(H_ELEM_DROP), IT_VOID, {ctx, cnst(f, cur, elemIdx)});
        } else if (sub == 14) {  // table.copy dstTbl srcTbl
          uint32_t dstTbl = 0, srcTbl = 0;
          if (!r.readU32(dstTbl) || !r.readU32(srcTbl))
            return false;
          auto len = pop(), src = pop(), dst = pop();
          const bool d64 = mod.tableIs64(dstTbl), s64 = mod.tableIs64(srcTbl);
          emitCall(f, cur, hostFn(H_TABLE_COPY), IT_VOID,
                   {ctx, cnst(f, cur, dstTbl), cnst(f, cur, srcTbl), tableWord(f, cur, dst.first, d64),
                    tableWord(f, cur, src.first, s64), tableWord(f, cur, len.first, d64 && s64)});
        } else if (sub == 15) {  // table.grow tblIdx
          uint32_t tblIdx = 0;
          if (!r.readU32(tblIdx))
            return false;
          auto delta = pop(), initRef = pop();
          const bool is64 = mod.tableIs64(tblIdx);
          Inst* res = emitCall(f, cur, hostFn(H_TABLE_GROW), IT_W,
                               {ctx, cnst(f, cur, tblIdx), initRef.first, tableWord(f, cur, delta.first, is64)});
          push(is64 ? sextToI64(f, cur, res) : zext32(f, cur, res), is64 ? ValType::I64 : ValType::I32);
        } else if (sub == 16) {  // table.size tblIdx
          uint32_t tblIdx = 0;
          if (!r.readU32(tblIdx))
            return false;
          Inst* tables = loadField(f, cur, ctx, offsetof(WasmCtx, tables), kPtrSz, IT_W, false, false, TC_WASM_CTX);
          Inst* tvPtr = tblIdx ? emit(f, cur, Op::Add, IT_W, tables, cnst(f, cur, (i64)tblIdx * sizeof(TableView)))
                               : tables;
          Inst* tlen = loadField(f, cur, tvPtr, offsetof(TableView, len), 4);
          const bool is64 = mod.tableIs64(tblIdx);
          push(is64 ? zextToI64(f, cur, tlen) : zext32(f, cur, tlen), is64 ? ValType::I64 : ValType::I32);
        } else if (sub == 17) {  // table.fill tblIdx
          uint32_t tblIdx = 0;
          if (!r.readU32(tblIdx))
            return false;
          auto len = pop(), valRef = pop(), dst = pop();
          const bool is64 = mod.tableIs64(tblIdx);
          emitCall(f, cur, hostFn(H_TABLE_FILL), IT_VOID,
                   {ctx, cnst(f, cur, tblIdx), tableWord(f, cur, dst.first, is64), valRef.first, tableWord(f, cur, len.first, is64)});
        } else {
          err = "unsupported 0xFC opcode";
          return false;
        }
        break;
      }

      // 0xFD prefix: 128-bit SIMD + Relaxed SIMD
      case 0xFD: {
        uint32_t sub = 0;
        if (!r.readU32(sub))
          return false;
        bool natVec = hasNativeVec();
        bool revVec = isRevVec();
        if (sub == 0) {  // v128.load
          uint32_t align = 0, memIdx = 0;
          uint64_t offset = 0;
          if (!readMemArg(r, align, memIdx, offset))
            return false;
          Inst* ptr = emitMemAddr(memIdx, offset, 16);
          if (natVec) {
            push(loadCanonV128(f, cur, ptr, IT_V32, TC_WASM_MEM, false, false), ValType::V128);
          } else {
            Inst* dst = allocV128Slot(f, cur);
            copyV128(f, cur, dst, ptr, false, TC_ANY, TC_WASM_MEM);
            push(dst, ValType::V128);
          }
        } else if (sub == 11) {  // v128.store
          uint32_t align = 0, memIdx = 0;
          uint64_t offset = 0;
          if (!readMemArg(r, align, memIdx, offset))
            return false;
          auto val = pop();
          Inst* ptr = emitMemAddr(memIdx, offset, 16);
          if (natVec)
            storeCanonV128(f, cur, ptr, val.first, TC_WASM_MEM, false, false);
          else
            copyV128(f, cur, ptr, val.first, false, TC_WASM_MEM, TC_ANY);
        } else if (sub == 12) {  // v128.const
          uint8_t raw[16];
          if (!r.readBytes(raw, 16))
            return false;
          if (natVec) {
            uint8_t regBytes[16];
            bool allZero = true, allOnes = true;
            for (int k = 0; k < 16; k++) {
              uint8_t b = revVec ? raw[15 - k] : raw[k];
              regBytes[k] = b;
              allZero &= (b == 0);
              allOnes &= (b == 0xFF);
            }
            if (allZero)
              push(emit(f, cur, Op::VSplat, IT_V32, cnst(f, cur, 0)), ValType::V128);
            else if (allOnes)
              push(emit(f, cur, Op::VSplat, IT_V32, cnst(f, cur, -1)), ValType::V128);
            else
              push(loadVecConst16(f, cur, regBytes, IT_V32), ValType::V128);
          } else {
            Inst* dst = allocV128Slot(f, cur);
            if constexpr (kIs64) {
              uint64_t lo = 0, hi = 0;
              std::memcpy(&lo, raw, 8);
              std::memcpy(&hi, raw + 8, 8);
              storeField(f, cur, dst, 0, cnst(f, cur, (i64)lo), 8);
              storeField(f, cur, dst, 8, cnst(f, cur, (i64)hi), 8);
            } else {
              for (int k = 0; k < 4; k++) {
                uint32_t w = 0;
                std::memcpy(&w, raw + k * 4, 4);
                storeField(f, cur, dst, (i64)k * 4, cnst(f, cur, (i64)w), 4);
              }
            }
            push(dst, ValType::V128);
          }
        } else if ((sub >= 1 && sub <= 10) || sub == 92 || sub == 93) {  // load_ext / load_splat / load_zero
          uint32_t align = 0, memIdx = 0;
          uint64_t offset = 0;
          if (!readMemArg(r, align, memIdx, offset))
            return false;
          if (natVec && sub >= 7 && sub <= 10) {
            static const u32 kSplatSz[4] = {1, 2, 4, 8};
            static const u8 kSplatVTy[4] = {IT_V8, IT_V16, IT_V32, IT_V64};
            u32 sz = kSplatSz[sub - 7];
            u8 vty = kSplatVTy[sub - 7];
            Inst* ptr = emitMemAddr(memIdx, offset, sz);
            Inst* lv = loadField(f, cur, ptr, 0, sz, IT_W, false, false, TC_WASM_MEM);
            if (target->bigEndian && sz > 1)
              lv = emitBswap(f, cur, lv, sz * 8u, IT_W);
            if (canVecOp(vty, VC_LOGIC)) {
              push(emit(f, cur, Op::VSplat, vty, lv), ValType::V128);
            } else {
              Inst* dst = allocV128Slot(f, cur);
              storeField(f, cur, dst, 0, lv, 8);
              storeField(f, cur, dst, 8, lv, 8);
              push(emitVLoad16(f, cur, dst, IT_V32), ValType::V128);
            }
          } else if (natVec && (sub == 92 || sub == 93)) {
            u32 sz = (sub == 92) ? 4 : 8;
            u8 vty = (sub == 92) ? IT_V32 : IT_V64;
            Inst* ptr = emitMemAddr(memIdx, offset, sz);
            Inst* lv = loadField(f, cur, ptr, 0, sz, IT_W, false, false, TC_WASM_MEM);
            if (target->bigEndian)
              lv = emitBswap(f, cur, lv, sz * 8u, IT_W);
            if (hasX86VInsert()) {
              Inst* z = emit(f, cur, Op::VSplat, vty, cnst(f, cur, 0));
              Inst* ins = emit(f, cur, Op::VInsertLane, vty, z, lv);
              ins->size = (u8)sz;
              ins->imm = 0;
              push(ins, ValType::V128);
            } else {
              if (sz == 4)
                lv = zext32(f, cur, lv);
              if (revVec && canVecOp(IT_V64, VC_LOGIC) && target->vec.slp) {
                push(emit(f, cur, Op::VPack, IT_V64, cnst(f, cur, 0), lv), ValType::V128);
              } else {
                Inst* dst = allocV128Slot(f, cur);
                storeField(f, cur, dst, revVec ? 0 : 8, cnst(f, cur, 0), 8);
                storeField(f, cur, dst, revVec ? 8 : 0, lv, 8);
                push(emitVLoad16(f, cur, dst, IT_V32), ValType::V128);
              }
            }
          } else if (hasX86Sse41() && sub <= 6 && target->vec.unpack) {  // v128.load{8x8,16x4,32x2}_{s,u}
            const u8 from = (u8)(IT_V8 + (sub - 1) / 2);
            Inst* v = emit(f, cur, Op::VInsertLane, IT_V64, splat(f, cur, IT_V64, 0),
                           loadField(f, cur, emitMemAddr(memIdx, offset, 8), 0, 8, IT_W, false, false, TC_WASM_MEM));
            v->size = 8;
            Inst* wide = emit(f, cur, Op::VUnpack, (u8)(from + 1), asVec(f, cur, v, from));
            wide->size = (u8)laneBytes(from);
            wide->sign = sub & 1;
            push(wide, ValType::V128);
          } else {
            Inst* eff = emitEffAddr(memIdx, offset);
            Inst* dst = allocV128Slot(f, cur);
            emitCall(f, cur, hostFn(H_SIMD_LOAD_EXT), IT_VOID,
                     {ctx, cnst(f, cur, memIdx), cnst(f, cur, sub), eff, dst});
            push(natVec ? slotToVec(f, cur, dst) : dst, ValType::V128);
          }
        } else if (sub >= 84 && sub <= 87) {  // v128.load{8,16,32,64}_lane
          uint32_t align = 0, memIdx = 0;
          uint64_t offset = 0;
          uint8_t lane = 0;
          if (!readMemArg(r, align, memIdx, offset) || !r.readByte(lane))
            return false;
          auto src = pop();
          if (hasX86Sse41()) {
            const u32 sz = 1u << (sub - 84);
            Inst* v = loadField(f, cur, emitMemAddr(memIdx, offset, sz), 0, sz, IT_W, false, false, TC_WASM_MEM);
            push(x86Insert(f, cur, src.first, v, sz, lane), ValType::V128);
            break;
          }
          Inst* eff = emitEffAddr(memIdx, offset);
          Inst* srcPtr = natVec ? vecToSlot(f, cur, src.first) : src.first;
          Inst* dst = allocV128Slot(f, cur);
          emitCall(f, cur, simdLoadLaneFn(), IT_VOID,
                   {ctx, cnst(f, cur, memIdx), cnst(f, cur, sub), eff, srcPtr, cnst(f, cur, lane), dst});
          push(natVec ? slotToVec(f, cur, dst) : dst, ValType::V128);
        } else if (sub >= 88 && sub <= 91) {  // v128.store{8,16,32,64}_lane
          uint32_t align = 0, memIdx = 0;
          uint64_t offset = 0;
          uint8_t lane = 0;
          if (!readMemArg(r, align, memIdx, offset) || !r.readByte(lane))
            return false;
          auto src = pop();
          if (hasX86Sse41() && target->vec.lanes >= 16) {
            const u32 sz = 1u << (sub - 88), word = std::max(sz, 4u);
            Inst* v = emit(f, cur, Op::VExtract, IT_W, asVec(f, cur, src.first, sz == 8 ? IT_V64 : IT_V32));
            v->size = (u8)word;
            v->imm = lane * sz / word;
            if (const u32 off = lane * sz % word)
              v = emit(f, cur, Op::ShrL, IT_W, v, cnst(f, cur, off * 8));
            storeField(f, cur, emitMemAddr(memIdx, offset, sz), 0, v, sz, false, TC_WASM_MEM);
            break;
          }
          Inst* eff = emitEffAddr(memIdx, offset);
          Inst* srcPtr = natVec ? vecToSlot(f, cur, src.first) : src.first;
          emitCall(f, cur, hostFn(H_SIMD_STORE_LANE), IT_VOID,
                   {ctx, cnst(f, cur, memIdx), cnst(f, cur, sub), eff, srcPtr, cnst(f, cur, lane)});
        } else if (sub == 13) {  // i8x16.shuffle
          uint8_t lns[16];
          if (!r.readBytes(lns, 16))
            return false;
          uint64_t lanesLo = readLe64(lns), lanesHi = readLe64(lns + 8);
          auto b = pop(), a = pop();
          if (natVec && target->vec.perm >= 16) {
            uint8_t mA[16], mB[16];
            bool usesA = false, usesB = false;
            for (int k = 0; k < 16; k++) {
              uint8_t s = revVec ? lns[15 - k] : lns[k];
              if (s < 16) {
                mA[k] = revVec ? (uint8_t)(15 - s) : s;
                mB[k] = 0x90;  // 0x80 + 16: zeroes lane on both x86 pshufb and PPC vperm
                usesA = true;
              } else {
                mA[k] = 0x90;
                mB[k] = revVec ? (uint8_t)(31 - s) : (uint8_t)(s - 16);
                usesB = true;
              }
            }
            Inst* va = asVec(f, cur, a.first, IT_V8);
            Inst* vb = asVec(f, cur, b.first, IT_V8);
            if (!usesB)
              push(emit(f, cur, Op::VPerm, IT_V8, va, loadVecConst16(f, cur, mA, IT_V8)), ValType::V128);
            else if (!usesA)
              push(emit(f, cur, Op::VPerm, IT_V8, vb, loadVecConst16(f, cur, mB, IT_V8)), ValType::V128);
            else {
              Inst* pa = emit(f, cur, Op::VPerm, IT_V8, va, loadVecConst16(f, cur, mA, IT_V8));
              push(emit(f, cur, Op::VPerm, IT_V8, vb, loadVecConst16(f, cur, mB, IT_V8), pa), ValType::V128);
            }
          } else {
            Inst* aPtr = natVec ? vecToSlot(f, cur, a.first) : a.first;
            Inst* bPtr = natVec ? vecToSlot(f, cur, b.first) : b.first;
            Inst* dst = allocV128Slot(f, cur);
            emitCall(f, cur, hostFn(H_SIMD_SHUFFLE), IT_VOID,
                     {dst, aPtr, bPtr, cnst(f, cur, (i64)lanesLo, kI64Ty), cnst(f, cur, (i64)lanesHi, kI64Ty)});
            push(natVec ? slotToVec(f, cur, dst) : dst, ValType::V128);
          }
        } else if (sub >= 15 && sub <= 20) {  // splat (inline IR)
          auto v = pop();
          static const u8 kSplatTy[6] = {IT_V8, IT_V16, IT_V32, IT_V64, IT_VF32, IT_VF64};
          u8 sty = kSplatTy[sub - 15];
          if (natVec && canVecOp(sty, VC_LOGIC)) {
            if (sub == 19 && hasX86VInsert() && v.first->op == Op::VExtract)
              push(emit(f, cur, Op::VSplat, IT_V32, emit(f, cur, Op::Bitcast, IT_W, v.first)), ValType::V128);
            else
              push(emit(f, cur, Op::VSplat, sty, v.first), ValType::V128);
          } else if (natVec && (sub == 18 || sub == 20)) {
            Inst* dst = allocV128Slot(f, cur);
            storeField(f, cur, dst, 0, v.first, 8);
            storeField(f, cur, dst, 8, v.first, 8);
            push(emitVLoad16(f, cur, dst, IT_V32), ValType::V128);
          } else {
            Inst* dst = allocV128Slot(f, cur);
            Inst* sv = v.first;
            if (sub == 15) {  // i8x16.splat
              for (i64 i = 0; i < 16; i++)
                storeField(f, cur, dst, i, sv, 1);
            } else if (sub == 16) {  // i16x8.splat
              if (target->bigEndian)
                sv = emitBswap(f, cur, sv, 16, IT_W);
              for (i64 i = 0; i < 8; i++)
                storeField(f, cur, dst, i * 2, sv, 2);
            } else if (sub == 17 || sub == 19) {  // i32x4 / f32x4 splat
              if (target->bigEndian) {
                if (sub == 19)
                  sv = emit(f, cur, Op::Bitcast, IT_W, sv);
                sv = emitBswap(f, cur, sv, 32, IT_W);
              }
              for (i64 i = 0; i < 4; i++)
                storeField(f, cur, dst, i * 4, sv, 4);
            } else {  // i64x2 / f64x2 splat
              if (target->bigEndian) {
                if (sub == 20)
                  sv = emit(f, cur, Op::Bitcast, kI64Ty, sv);
                sv = emitBswap(f, cur, sv, 64, kI64Ty);
              }
              storeField(f, cur, dst, 0, sv, 8);
              storeField(f, cur, dst, 8, sv, 8);
            }
            push(natVec ? slotToVec(f, cur, dst) : dst, ValType::V128);
          }
        } else if (sub >= 21 && sub <= 34) {  // extract_lane / replace_lane (inline IR)
          uint8_t lane = 0;
          if (!r.readByte(lane))
            return false;
          bool isReplace = (sub == 23 || sub == 26 || sub == 28 || sub == 30 || sub == 32 || sub == 34);
          u32 esz = (sub <= 23) ? 1 : (sub <= 26)                         ? 2
                                  : (sub <= 28 || sub == 31 || sub == 32) ? 4
                                                                          : 8;
          if (isReplace) {
            auto val = pop(), vec = pop();
            if (natVec && hasX86VInsert() && esz >= 2) {
              u8 vty = (sub == 26)   ? IT_V16
                       : (sub == 28) ? IT_V32
                       : (sub == 30) ? IT_V64
                       : (sub == 32) ? IT_VF32
                                     : IT_VF64;
              Inst* ins = emit(f, cur, Op::VInsertLane, vty, asVec(f, cur, vec.first, vty), val.first);
              ins->size = (u8)esz;
              ins->imm = lane;
              push(ins, ValType::V128);
            } else if (hasX86Sse41()) {
              push(x86Insert(f, cur, vec.first, val.first, esz, lane), ValType::V128);
            } else if (natVec) {
              Inst* dst = allocV128Slot(f, cur);
              emitVStore16(f, cur, dst, asVec(f, cur, vec.first, IT_V32), IT_V32);
              u32 regLane = revVec ? ((16u / esz) - 1u - lane) : lane;
              storeField(f, cur, dst, (i64)regLane * esz, val.first, esz);
              push(emitVLoad16(f, cur, dst, IT_V32), ValType::V128);
            } else {
              Inst* dst = allocV128Slot(f, cur);
              copyV128(f, cur, dst, vec.first);
              Inst* sv = val.first;
              if (target->bigEndian && esz > 1) {
                if (sub == 32)
                  sv = emit(f, cur, Op::Bitcast, IT_W, sv);
                else if (sub == 34)
                  sv = emit(f, cur, Op::Bitcast, kI64Ty, sv);
                sv = emitBswap(f, cur, sv, esz * 8u, esz == 8 ? kI64Ty : IT_W);
              }
              storeField(f, cur, dst, (i64)lane * esz, sv, esz);
              push(dst, ValType::V128);
            }
          } else {
            auto vec = pop();
            bool sgn = (sub == 21 || sub == 24);
            ValType resTy = (sub <= 27)   ? ValType::I32
                            : (sub == 29) ? ValType::I64
                            : (sub == 31) ? ValType::F32
                                          : ValType::F64;
            if (natVec && target->vec.lanes >= 16) {
              if (sub == 21 || sub == 22) {
                Inst* ex = emit(f, cur, Op::VExtract, IT_W, asVec(f, cur, vec.first, IT_V32));
                ex->size = 4;
                ex->imm = revVec ? (3u - (lane >> 2)) : (lane >> 2);
                u32 sh = (lane & 3u) * 8u;
                if (sh)
                  ex = emit(f, cur, Op::ShrL, IT_W, ex, cnst(f, cur, sh));
                Inst* ext = emit(f, cur, sgn ? Op::SExt : Op::ZExt, IT_W, ex);
                ext->imm = 8;
                push(zext32(f, cur, ext), ValType::I32);
              } else if (sub == 24 || sub == 25) {
                Inst* ex = emit(f, cur, Op::VExtract, IT_W, asVec(f, cur, vec.first, IT_V32));
                ex->size = 4;
                ex->imm = revVec ? (3u - (lane >> 1)) : (lane >> 1);
                if (lane & 1u)
                  ex = emit(f, cur, Op::ShrL, IT_W, ex, cnst(f, cur, 16));
                Inst* ext = emit(f, cur, sgn ? Op::SExt : Op::ZExt, IT_W, ex);
                ext->imm = 16;
                push(zext32(f, cur, ext), ValType::I32);
              } else if (sub == 27) {
                Inst* ex = emit(f, cur, Op::VExtract, IT_W, asVec(f, cur, vec.first, IT_V32));
                ex->size = 4;
                ex->imm = revVec ? (3u - lane) : lane;
                push(zext32(f, cur, ex), ValType::I32);
              } else if (sub == 29) {
                Inst* ex = emit(f, cur, Op::VExtract, IT_W, asVec(f, cur, vec.first, IT_V64));
                ex->size = 8;
                ex->imm = revVec ? (1u - lane) : lane;
                push(ex, ValType::I64);
              } else if (sub == 31) {
                Inst* ex = emit(f, cur, Op::VExtract, IT_F32, asVec(f, cur, vec.first, IT_VF32));
                ex->size = 4;
                ex->imm = revVec ? (3u - lane) : lane;
                push(ex, ValType::F32);
              } else {
                Inst* ex = emit(f, cur, Op::VExtract, IT_F64, asVec(f, cur, vec.first, IT_VF64));
                ex->size = 8;
                ex->imm = revVec ? (1u - lane) : lane;
                push(ex, ValType::F64);
              }
            } else if (natVec) {
              Inst* vPtr = allocV128Slot(f, cur);
              emitVStore16(f, cur, vPtr, asVec(f, cur, vec.first, IT_V32), IT_V32);
              u32 regLane = revVec ? ((16u / esz) - 1u - lane) : lane;
              Inst* lv = loadField(f, cur, vPtr, (i64)regLane * esz, esz, wasmToIrTy(resTy), sgn);
              if (resTy == ValType::I32)
                lv = zext32(f, cur, lv);
              push(lv, resTy);
            } else {
              Inst* vPtr = vec.first;
              if (target->bigEndian && esz > 1) {
                u8 ldTy = (esz == 8) ? kI64Ty : IT_W;
                Inst* lv = loadField(f, cur, vPtr, (i64)lane * esz, esz, ldTy, false);
                Inst* sw = emitBswap(f, cur, lv, esz * 8u, ldTy);
                if (resTy == ValType::F32) {
                  push(emit(f, cur, Op::Bitcast, IT_F32, sw), ValType::F32);
                } else if (resTy == ValType::F64) {
                  push(emit(f, cur, Op::Bitcast, IT_F64, sw), ValType::F64);
                } else if (resTy == ValType::I32) {
                  if (esz == 2 && sgn) {
                    Inst* se = emit(f, cur, Op::SExt, IT_W, sw);
                    se->imm = 16;
                    sw = se;
                  }
                  push(zext32(f, cur, sw), ValType::I32);
                } else {
                  push(sw, ValType::I64);
                }
              } else {
                Inst* lv = loadField(f, cur, vPtr, (i64)lane * esz, esz, wasmToIrTy(resTy), sgn);
                if (resTy == ValType::I32)
                  lv = zext32(f, cur, lv);
                push(lv, resTy);
              }
            }
          }
        } else if (sub >= 77 && sub <= 81) {  // v128.not / and / andnot / or / xor
          if (natVec) {
            if (sub == 77) {
              auto a = pop();
              push(emit(f, cur, Op::Not, IT_V32, asVec(f, cur, a.first, IT_V32)), ValType::V128);
            } else {
              auto b = pop(), a = pop();
              Inst* va = asVec(f, cur, a.first, IT_V32);
              Inst* vb = asVec(f, cur, b.first, IT_V32);
              Inst* vr = nullptr;
              if (sub == 78)
                vr = emit(f, cur, Op::And, IT_V32, va, vb);
              else if (sub == 79)
                vr = emit(f, cur, Op::And, IT_V32, va, emit(f, cur, Op::Not, IT_V32, vb));
              else if (sub == 80)
                vr = emit(f, cur, Op::Or, IT_V32, va, vb);
              else
                vr = emit(f, cur, Op::Xor, IT_V32, va, vb);
              push(vr, ValType::V128);
            }
          } else if (sub == 77) {
            auto a = pop();
            Inst* dst = allocV128Slot(f, cur);
            for (i64 off = 0; off < 16; off += kPtrSz) {
              Inst* ah = loadField(f, cur, a.first, off, kPtrSz);
              storeField(f, cur, dst, off, emit(f, cur, Op::Xor, IT_W, ah, cnst(f, cur, -1)), kPtrSz);
            }
            push(dst, ValType::V128);
          } else {
            auto b = pop(), a = pop();
            Inst* dst = allocV128Slot(f, cur);
            for (i64 off = 0; off < 16; off += kPtrSz) {
              Inst* ah = loadField(f, cur, a.first, off, kPtrSz);
              Inst* bh = loadField(f, cur, b.first, off, kPtrSz);
              Inst* rh = nullptr;
              if (sub == 78)
                rh = emit(f, cur, Op::And, IT_W, ah, bh);
              else if (sub == 79)
                rh = emit(f, cur, Op::And, IT_W, ah, emit(f, cur, Op::Xor, IT_W, bh, cnst(f, cur, -1)));
              else if (sub == 80)
                rh = emit(f, cur, Op::Or, IT_W, ah, bh);
              else
                rh = emit(f, cur, Op::Xor, IT_W, ah, bh);
              storeField(f, cur, dst, off, rh, kPtrSz);
            }
            push(dst, ValType::V128);
          }
        } else if (sub == 82) {  // v128.bitselect: b ^ ((a ^ b) & c) -> VSEL on PPC / BSL on ARM64 / 3-op on x86
          auto c = pop(), b = pop(), a = pop();
          if (natVec) {
            Inst* va = asVec(f, cur, a.first, IT_V32);
            Inst* vb = asVec(f, cur, b.first, IT_V32);
            Inst* vc = asVec(f, cur, c.first, IT_V32);
            Inst* vr = emit(f, cur, Op::Xor, IT_V32, vb,
                            emit(f, cur, Op::And, IT_V32, emit(f, cur, Op::Xor, IT_V32, va, vb), vc));
            push(vr, ValType::V128);
          } else {
            Inst* dst = allocV128Slot(f, cur);
            for (i64 off = 0; off < 16; off += kPtrSz) {
              Inst* ah = loadField(f, cur, a.first, off, kPtrSz);
              Inst* bh = loadField(f, cur, b.first, off, kPtrSz);
              Inst* ch = loadField(f, cur, c.first, off, kPtrSz);
              Inst* notC = emit(f, cur, Op::Xor, IT_W, ch, cnst(f, cur, -1));
              Inst* rh = emit(f, cur, Op::Or, IT_W, emit(f, cur, Op::And, IT_W, ah, ch),
                              emit(f, cur, Op::And, IT_W, bh, notC));
              storeField(f, cur, dst, off, rh, kPtrSz);
            }
            push(dst, ValType::V128);
          }
        } else if (isSimdToScalarSubop(sub)) {
          auto a = pop();
          bool lowered = false;
          if (Inst* v = natVec ? x86VecToWord(f, cur, sub, a.first) : nullptr) {
            push(v, ValType::I32);
            lowered = true;
          } else if (natVec) {
            if (sub == 83) {  // v128.any_true
              if (target->vec.bytes == 16 && canVecOp(IT_V32, VC_CMP)) {
                Inst* eq0 = emit(f, cur, Op::Eq, IT_V32, asVec(f, cur, a.first, IT_V32),
                                 emit(f, cur, Op::VSplat, IT_V32, cnst(f, cur, 0)));
                push(emit(f, cur, Op::Xor, IT_W, emit(f, cur, Op::VAll, IT_W, eq0), cnst(f, cur, 1)), ValType::I32);
                lowered = true;
              } else if (hasX86VInsert() && target->vec.bytes <= 32 && canVecOp(IT_V8, VC_CMP)) {
                Inst* eq0 = emit(f, cur, Op::Eq, IT_V8, asVec(f, cur, a.first, IT_V8),
                                 emit(f, cur, Op::VSplat, IT_V8, cnst(f, cur, 0)));
                Inst* m = emit(f, cur, Op::And, IT_W, emit(f, cur, Op::VMask, IT_W, eq0), cnst(f, cur, 0xFFFF));
                push(emit(f, cur, Op::Ne, IT_W, m, cnst(f, cur, 0xFFFF)), ValType::I32);
                lowered = true;
              }
            } else if (sub == 99 || sub == 131 || sub == 163 || sub == 195) {  // all_true
              u8 vty = (sub == 99) ? IT_V8 : (sub == 131) ? IT_V16
                                         : (sub == 163)   ? IT_V32
                                                          : IT_V64;
              if (target->vec.bytes == 16 && canVecOp(vty, VC_CMP | VC_LOGIC)) {
                Inst* eq0 = emit(f, cur, Op::Eq, vty, asVec(f, cur, a.first, vty),
                                 emit(f, cur, Op::VSplat, vty, cnst(f, cur, 0)));
                push(emit(f, cur, Op::VAll, IT_W, emit(f, cur, Op::Not, vty, eq0)), ValType::I32);
                lowered = true;
              } else if (hasX86VInsert() && target->vec.bytes <= 32 && canVecOp(vty, VC_CMP)) {
                Inst* eq0 = emit(f, cur, Op::Eq, vty, asVec(f, cur, a.first, vty),
                                 emit(f, cur, Op::VSplat, vty, cnst(f, cur, 0)));
                Inst* m = emit(f, cur, Op::And, IT_W, emit(f, cur, Op::VMask, IT_W, asVec(f, cur, eq0, IT_V8)),
                               cnst(f, cur, 0xFFFF));
                push(emit(f, cur, Op::Eq, IT_W, m, cnst(f, cur, 0)), ValType::I32);
                lowered = true;
              }
            } else if (!revVec && hasX86VInsert() && target->vec.bytes <= 32 &&
                       (sub == 100 || sub == 164 || sub == 196)) {  // i8x16/i32x4/i64x2.bitmask
              u8 mty = (sub == 100) ? IT_V8 : (sub == 164) ? IT_VF32
                                                           : IT_VF64;
              i64 mask = (sub == 100) ? 0xFFFF : (sub == 164) ? 0xF
                                                              : 0x3;
              Inst* m = emit(f, cur, Op::VMask, IT_W, asVec(f, cur, a.first, mty));
              push(emit(f, cur, Op::And, IT_W, m, cnst(f, cur, mask)), ValType::I32);
              lowered = true;
            }
          }
          if (!lowered) {
            Inst* aPtr = natVec ? vecToSlot(f, cur, a.first) : a.first;
            Inst* res = emitCall(f, cur, hostFn(H_SIMD_TO_SCALAR), kI64Ty, {cnst(f, cur, sub), aPtr});
            push(truncI64ToW(f, cur, res), ValType::I32);
          }
        } else if (isSimdShiftSubop(sub)) {
          auto s = pop(), a = pop();
          bool lowered = false;
          if (natVec) {
            u8 vty = (sub <= 109) ? IT_V8 : (sub <= 141) ? IT_V16
                                        : (sub <= 173)   ? IT_V32
                                                         : IT_V64;
            u32 bits = (sub <= 109) ? 8u : (sub <= 141) ? 16u
                                       : (sub <= 173)   ? 32u
                                                        : 64u;
            u32 kind = (sub - 107) % 32;  // 0=shl, 1=shr_s, 2=shr_u
            Op sop = (kind == 0) ? Op::Shl : (kind == 1) ? Op::ShrA
                                                         : Op::ShrL;
            u32 vcap = (kind == 0) ? VC_SHL : (kind == 1) ? VC_SHRA
                                                          : VC_SHRL;
            if (canVecOp(vty, vcap)) {
              if (s.first->op == Op::Const) {
                u32 cnt = (u32)s.first->imm & (bits - 1u);
                if (cnt == 0)
                  push(a.first, ValType::V128);
                else
                  push(emit(f, cur, sop, vty, asVec(f, cur, a.first, vty), cnst(f, cur, cnt)), ValType::V128);
                lowered = true;
              } else if (target->vec.shiftBy) {
                Inst* sh = emit(f, cur, Op::And, IT_W, s.first, cnst(f, cur, bits - 1u));
                Inst* shv = emit(f, cur, Op::VSplat, vty, sh);
                push(emit(f, cur, sop, vty, asVec(f, cur, a.first, vty), shv), ValType::V128);
                lowered = true;
              }
            } else if (Inst* v = x86VecShift(f, cur, sub, a.first, s.first)) {
              push(v, ValType::V128);
              lowered = true;
            }
          }
          if (!lowered) {
            Inst* aPtr = natVec ? vecToSlot(f, cur, a.first) : a.first;
            Inst* dst = allocV128Slot(f, cur);
            emitCall(f, cur, hostFn(H_SIMD_SHIFT), IT_VOID, {cnst(f, cur, sub), dst, aPtr, zext32(f, cur, s.first)});
            push(natVec ? slotToVec(f, cur, dst) : dst, ValType::V128);
          }
        } else if (isSimdTernarySubop(sub)) {
          auto c = pop(), b = pop(), a = pop();
          bool lowered = false;
          if (natVec && (sub == 261 || sub == 263 || sub == 262 || sub == 264)) {
            u8 vty = (sub == 261 || sub == 262) ? IT_VF32 : IT_VF64;
            bool neg = (sub == 262 || sub == 264);
            u32 cap = neg ? (VC_FMA | VC_FADD) : VC_FMA;
            if (canVecOp(vty, cap)) {
              Inst* va = asVec(f, cur, a.first, vty);
              Inst* vb = asVec(f, cur, b.first, vty);
              Inst* vc = asVec(f, cur, c.first, vty);
              if (neg)
                va = emit(f, cur, Op::FNeg, vty, va);
              push(emit(f, cur, Op::FMA, vty, va, vb, vc), ValType::V128);
              lowered = true;
            }
          } else if (natVec && sub >= 265 && sub <= 268) {  // relaxed_laneselect
            Inst* va = asVec(f, cur, a.first, IT_V32);
            Inst* vb = asVec(f, cur, b.first, IT_V32);
            Inst* vc = asVec(f, cur, c.first, IT_V32);
            push(emit(f, cur, Op::Xor, IT_V32, vb,
                      emit(f, cur, Op::And, IT_V32, emit(f, cur, Op::Xor, IT_V32, va, vb), vc)),
                 ValType::V128);
            lowered = true;
          }
          if (!lowered) {
            Inst* aPtr = natVec ? vecToSlot(f, cur, a.first) : a.first;
            Inst* bPtr = natVec ? vecToSlot(f, cur, b.first) : b.first;
            Inst* cPtr = natVec ? vecToSlot(f, cur, c.first) : c.first;
            Inst* dst = allocV128Slot(f, cur);
            emitCall(f, cur, hostFn(H_SIMD_TERNOP), IT_VOID, {cnst(f, cur, sub), dst, aPtr, bPtr, cPtr});
            push(natVec ? slotToVec(f, cur, dst) : dst, ValType::V128);
          }
        } else if (isSimdUnarySubop(sub)) {
          auto a = pop();
          bool lowered = false;
          if (natVec && (sub == 103 || sub == 104 || sub == 105 || sub == 106 || sub == 116 || sub == 117 ||
                         sub == 122 || sub == 148)) {
            bool isF64 = (sub >= 116);
            u8 vty = isF64 ? IT_VF64 : IT_VF32;
            u8 rmode = (sub == 103 || sub == 116)   ? FR_CEIL
                       : (sub == 104 || sub == 117) ? FR_FLOOR
                       : (sub == 105 || sub == 122) ? FR_TRUNC
                                                    : FR_EVEN;
            if ((target->vec.fround[isF64 ? 1 : 0] >> rmode) & 1) {
              Inst* vr = emit(f, cur, Op::FRound, vty, asVec(f, cur, a.first, vty));
              vr->imm = rmode;
              push(vr, ValType::V128);
              lowered = true;
            }
          } else if (natVec && target->vec.unpack && target->vec.bytes == 16 &&
                     ((sub >= 135 && sub <= 138) || (sub >= 167 && sub <= 170) || (sub >= 199 && sub <= 202))) {
            u8 dstVty = (sub <= 138) ? IT_V16 : (sub <= 170) ? IT_V32
                                                             : IT_V64;
            u8 srcVty = (sub <= 138) ? IT_V8 : (sub <= 170) ? IT_V16
                                                            : IT_V32;
            u32 srcSz = (sub <= 138) ? 1u : (sub <= 170) ? 2u
                                                         : 4u;
            u32 off = (sub <= 138) ? (sub - 135) : (sub <= 170) ? (sub - 167)
                                                                : (sub - 199);
            bool isHigh = (off & 1u) != 0;
            bool isSgn = (off < 2u);
            if (canVecOp(dstVty, VC_WIDEN)) {
              Inst* unp = emit(f, cur, Op::VUnpack, dstVty, asVec(f, cur, a.first, srcVty));
              unp->size = (u8)srcSz;
              unp->sign = isSgn;
              unp->imm = (isHigh ^ revVec) ? 1 : 0;
              push(unp, ValType::V128);
              lowered = true;
            }
          } else if (natVec && sub == 95 && target->vec.unpack && target->vec.bytes == 16 &&
                     canVecOp(IT_VF64, VC_HALF)) {  // f64x2.promote_low_f32x4
            Inst* unp = emit(f, cur, Op::VUnpack, IT_VF64, asVec(f, cur, a.first, IT_VF32));
            unp->size = 4;
            unp->imm = revVec ? 1 : 0;
            push(unp, ValType::V128);
            lowered = true;
          }
          if (!lowered) {
            Op vop = Op::COUNT;
            u8 vty = IT_VOID;
            u32 vcap = 0;
            switch (sub) {
            case 96:
              vop = Op::Abs;
              vty = IT_V8;
              vcap = VC_ABS;
              break;
            case 97:
              vop = Op::Neg;
              vty = IT_V8;
              vcap = VC_ADD;
              break;
            case 128:
              vop = Op::Abs;
              vty = IT_V16;
              vcap = VC_ABS;
              break;
            case 129:
              vop = Op::Neg;
              vty = IT_V16;
              vcap = VC_ADD;
              break;
            case 160:
              vop = Op::Abs;
              vty = IT_V32;
              vcap = VC_ABS;
              break;
            case 161:
              vop = Op::Neg;
              vty = IT_V32;
              vcap = VC_ADD;
              break;
            case 192:
              vop = Op::Abs;
              vty = IT_V64;
              vcap = VC_ABS;
              break;
            case 193:
              vop = Op::Neg;
              vty = IT_V64;
              vcap = VC_ADD;
              break;
            case 224:
              vop = Op::FAbs;
              vty = IT_VF32;
              vcap = VC_FADD;
              break;
            case 225:
              vop = Op::FNeg;
              vty = IT_VF32;
              vcap = VC_FADD;
              break;
            case 227:
              vop = Op::FSqrt;
              vty = IT_VF32;
              vcap = VC_FSQRT;
              break;
            case 236:
              vop = Op::FAbs;
              vty = IT_VF64;
              vcap = VC_FADD;
              break;
            case 237:
              vop = Op::FNeg;
              vty = IT_VF64;
              vcap = VC_FADD;
              break;
            case 239:
              vop = Op::FSqrt;
              vty = IT_VF64;
              vcap = VC_FSQRT;
              break;
            default: break;
            }
            if (sub == 250 && natVec && canVecOp(IT_VF32, VC_CVT)) {
              Inst* cv = emit(f, cur, Op::IToF, IT_VF32, asVec(f, cur, a.first, IT_V32));
              cv->sign = true;
              push(cv, ValType::V128);
            } else if (natVec && vop != Op::COUNT && canVecOp(vty, vcap)) {
              Inst* va = asVec(f, cur, a.first, vty);
              push(emit(f, cur, vop, vty, va), ValType::V128);
            } else if (natVec && vop == Op::Abs && canVecOp(vty, VC_ADD | VC_SMIN)) {
              Inst* va = asVec(f, cur, a.first, vty);
              push(emit(f, cur, Op::SMax, vty, va, emit(f, cur, Op::Neg, vty, va)), ValType::V128);
            } else if (Inst* v = natVec ? x86VecUnary(f, cur, sub, a.first) : nullptr) {
              push(v, ValType::V128);
            } else {
              Inst* aPtr = natVec ? vecToSlot(f, cur, a.first) : a.first;
              Inst* dst = allocV128Slot(f, cur);
              emitCall(f, cur, hostFn(H_SIMD_UNOP), IT_VOID, {cnst(f, cur, sub), dst, aPtr});
              push(natVec ? slotToVec(f, cur, dst) : dst, ValType::V128);
            }
          }
        } else {
          auto b = pop(), a = pop();
          if (natVec && (sub == 14 || sub == 256) && target->vec.perm >= 16) {
            Inst* va = asVec(f, cur, a.first, IT_V8);
            Inst* vb = asVec(f, cur, b.first, IT_V8);
            if (revVec && canVecOp(IT_V8, VC_LTU)) {
              Inst* inRange = emit(f, cur, Op::LtU, IT_V8, vb, emit(f, cur, Op::VSplat, IT_V8, cnst(f, cur, 16)));
              Inst* idx = emit(f, cur, Op::Xor, IT_V8, vb, emit(f, cur, Op::VSplat, IT_V8, cnst(f, cur, 15)));
              push(emit(f, cur, Op::And, IT_V8, emit(f, cur, Op::VPerm, IT_V8, va, idx), inRange), ValType::V128);
              break;
            }
            if (!revVec && hasX86VInsert() && (sub == 256 || canVecOp(IT_V8, VC_USAT))) {
              if (sub == 14) {
                // Wasm i8x16.swizzle zeroes lanes with idx >= 16; saturating +0x70 sets bit 7 iff idx >= 16.
                vb = emit(f, cur, Op::UAddSat, IT_V8, vb, emit(f, cur, Op::VSplat, IT_V8, cnst(f, cur, 0x70)));
              }
              push(emit(f, cur, Op::VPerm, IT_V8, va, vb), ValType::V128);
              break;
            }
            if (!revVec && !hasX86VInsert() && canVecOp(IT_V8, VC_LTU)) {
              Inst* inRange = emit(f, cur, Op::LtU, IT_V8, vb, emit(f, cur, Op::VSplat, IT_V8, cnst(f, cur, 16)));
              push(emit(f, cur, Op::And, IT_V8, emit(f, cur, Op::VPerm, IT_V8, va, vb), inRange), ValType::V128);
              break;
            }
          }
          if (Inst* v = natVec ? x86VecBinary(f, cur, sub, a.first, b.first) : nullptr) {
            push(v, ValType::V128);
            break;
          }
          if (natVec && !revVec && sub == 213) {  // i64x2.mul
            push(mul64x2(f, cur, asVec(f, cur, a.first, IT_V64), asVec(f, cur, b.first, IT_V64)), ValType::V128);
            break;
          }
          if (natVec && !revVec && ((sub >= 156 && sub <= 159) || (sub >= 188 && sub <= 191) || (sub >= 220 && sub <= 223)) &&
              (sub >= 220 || (target->vec.unpack && target->vec.bytes == 16 && canVecOp(sub <= 159 ? IT_V16 : IT_V32, VC_WIDEN | VC_MUL)))) {
            const u8 ty = sub <= 159 ? IT_V8 : sub <= 191 ? IT_V16
                                                          : IT_V32;
            push(extMul(f, cur, asVec(f, cur, a.first, ty), asVec(f, cur, b.first, ty), ty, sub & 1, (sub & 3) < 2), ValType::V128);
            break;
          }
          if (natVec && sub == 186 && target->vec.dotw) {  // i32x4.dot_i16x8_s
            Inst* z = emit(f, cur, Op::VSplat, IT_V32, cnst(f, cur, 0));
            push(emit(f, cur, Op::VAccW, IT_V32, z, asVec(f, cur, a.first, IT_V16), asVec(f, cur, b.first, IT_V16)),
                 ValType::V128);
            break;
          }
          if (natVec && (sub == 123 || sub == 155) && target->vec.avg) {  // i8x16/i16x8.avgr_u
            u8 vty = (sub == 123) ? IT_V8 : IT_V16;
            push(emit(f, cur, Op::UAvg, vty, asVec(f, cur, a.first, vty), asVec(f, cur, b.first, vty)), ValType::V128);
            break;
          }
          if (natVec && ((sub == 130 && target->vec.mulhrs == VecUnit::SATURATES) ||
                         (sub == 273 && target->vec.mulhrs != VecUnit::NO_ROUND))) {  // q15mulr_sat_s
            push(emit(f, cur, Op::MulHRS, IT_V16, asVec(f, cur, a.first, IT_V16), asVec(f, cur, b.first, IT_V16)),
                 ValType::V128);
            break;
          }
          if (natVec && (sub == 234 || sub == 235 || sub == 246 || sub == 247) &&
              !(target->fminmaxModes & (1u << FMM_ORD))) {
            u8 vty = (sub <= 235) ? IT_VF32 : IT_VF64;
            if (canVecOp(vty, VC_LT | VC_LOGIC)) {
              bool isMin = (sub == 234 || sub == 246);
              Inst* va = asVec(f, cur, a.first, vty);
              Inst* vb = asVec(f, cur, b.first, vty);
              Inst* m = emit(f, cur, Op::FLt, vty, isMin ? vb : va, isMin ? va : vb);
              push(emit(f, cur, Op::Xor, vty, va,
                        emit(f, cur, Op::And, vty, emit(f, cur, Op::Xor, vty, vb, va), m)),
                   ValType::V128);
              break;
            }
          }
          Op vop = Op::COUNT;
          u8 vty = IT_VOID;
          u32 vcap = 0;
          bool swap = false;
          bool invert = false;
          bool setFmmOrd = false;
          switch (sub) {
          // i8x16 comparisons (35..44)
          case 35:
            vop = Op::Eq;
            vty = IT_V8;
            vcap = VC_CMP;
            break;
          case 36:
            vop = Op::Eq;
            vty = IT_V8;
            vcap = VC_CMP | VC_LOGIC;
            invert = true;
            break;
          case 37:
            vop = Op::LtS;
            vty = IT_V8;
            vcap = VC_LT;
            break;
          case 38:
            vop = Op::LtU;
            vty = IT_V8;
            vcap = VC_LTU;
            break;
          case 39:
            vop = Op::LtS;
            vty = IT_V8;
            vcap = VC_LT;
            swap = true;
            break;
          case 40:
            vop = Op::LtU;
            vty = IT_V8;
            vcap = VC_LTU;
            swap = true;
            break;
          case 41:
            vop = Op::LtS;
            vty = IT_V8;
            vcap = VC_LT | VC_LOGIC;
            swap = true;
            invert = true;
            break;
          case 42:
            vop = Op::LtU;
            vty = IT_V8;
            vcap = VC_LTU | VC_LOGIC;
            swap = true;
            invert = true;
            break;
          case 43:
            vop = Op::LtS;
            vty = IT_V8;
            vcap = VC_LT | VC_LOGIC;
            invert = true;
            break;
          case 44:
            vop = Op::LtU;
            vty = IT_V8;
            vcap = VC_LTU | VC_LOGIC;
            invert = true;
            break;
          // i16x8 comparisons (45..54)
          case 45:
            vop = Op::Eq;
            vty = IT_V16;
            vcap = VC_CMP;
            break;
          case 46:
            vop = Op::Eq;
            vty = IT_V16;
            vcap = VC_CMP | VC_LOGIC;
            invert = true;
            break;
          case 47:
            vop = Op::LtS;
            vty = IT_V16;
            vcap = VC_LT;
            break;
          case 48:
            vop = Op::LtU;
            vty = IT_V16;
            vcap = VC_LTU;
            break;
          case 49:
            vop = Op::LtS;
            vty = IT_V16;
            vcap = VC_LT;
            swap = true;
            break;
          case 50:
            vop = Op::LtU;
            vty = IT_V16;
            vcap = VC_LTU;
            swap = true;
            break;
          case 51:
            vop = Op::LtS;
            vty = IT_V16;
            vcap = VC_LT | VC_LOGIC;
            swap = true;
            invert = true;
            break;
          case 52:
            vop = Op::LtU;
            vty = IT_V16;
            vcap = VC_LTU | VC_LOGIC;
            swap = true;
            invert = true;
            break;
          case 53:
            vop = Op::LtS;
            vty = IT_V16;
            vcap = VC_LT | VC_LOGIC;
            invert = true;
            break;
          case 54:
            vop = Op::LtU;
            vty = IT_V16;
            vcap = VC_LTU | VC_LOGIC;
            invert = true;
            break;
          // i32x4 comparisons (55..64)
          case 55:
            vop = Op::Eq;
            vty = IT_V32;
            vcap = VC_CMP;
            break;
          case 56:
            vop = Op::Eq;
            vty = IT_V32;
            vcap = VC_CMP | VC_LOGIC;
            invert = true;
            break;
          case 57:
            vop = Op::LtS;
            vty = IT_V32;
            vcap = VC_LT;
            break;
          case 58:
            vop = Op::LtU;
            vty = IT_V32;
            vcap = VC_LTU;
            break;
          case 59:
            vop = Op::LtS;
            vty = IT_V32;
            vcap = VC_LT;
            swap = true;
            break;
          case 60:
            vop = Op::LtU;
            vty = IT_V32;
            vcap = VC_LTU;
            swap = true;
            break;
          case 61:
            vop = Op::LtS;
            vty = IT_V32;
            vcap = VC_LT | VC_LOGIC;
            swap = true;
            invert = true;
            break;
          case 62:
            vop = Op::LtU;
            vty = IT_V32;
            vcap = VC_LTU | VC_LOGIC;
            swap = true;
            invert = true;
            break;
          case 63:
            vop = Op::LtS;
            vty = IT_V32;
            vcap = VC_LT | VC_LOGIC;
            invert = true;
            break;
          case 64:
            vop = Op::LtU;
            vty = IT_V32;
            vcap = VC_LTU | VC_LOGIC;
            invert = true;
            break;
          // f32x4 comparisons (65..70)
          case 65:
            vop = Op::FEq;
            vty = IT_VF32;
            vcap = VC_CMP;
            break;
          case 66:
            vop = Op::FEq;
            vty = IT_VF32;
            vcap = VC_CMP | VC_LOGIC;
            invert = true;
            break;
          case 67:
            vop = Op::FLt;
            vty = IT_VF32;
            vcap = VC_LT;
            break;
          case 68:
            vop = Op::FLt;
            vty = IT_VF32;
            vcap = VC_LT;
            swap = true;
            break;
          case 69:
            vop = Op::FLe;
            vty = IT_VF32;
            vcap = VC_LT;
            break;
          case 70:
            vop = Op::FLe;
            vty = IT_VF32;
            vcap = VC_LT;
            swap = true;
            break;
          // f64x2 comparisons (71..76)
          case 71:
            vop = Op::FEq;
            vty = IT_VF64;
            vcap = VC_CMP;
            break;
          case 72:
            vop = Op::FEq;
            vty = IT_VF64;
            vcap = VC_CMP | VC_LOGIC;
            invert = true;
            break;
          case 73:
            vop = Op::FLt;
            vty = IT_VF64;
            vcap = VC_LT;
            break;
          case 74:
            vop = Op::FLt;
            vty = IT_VF64;
            vcap = VC_LT;
            swap = true;
            break;
          case 75:
            vop = Op::FLe;
            vty = IT_VF64;
            vcap = VC_LT;
            break;
          case 76:
            vop = Op::FLe;
            vty = IT_VF64;
            vcap = VC_LT;
            swap = true;
            break;
          // i8x16 arith & min/max
          case 110:
            vop = Op::Add;
            vty = IT_V8;
            vcap = VC_ADD;
            break;
          case 112:
            vop = Op::UAddSat;
            vty = IT_V8;
            vcap = VC_USAT;
            break;
          case 113:
            vop = Op::Sub;
            vty = IT_V8;
            vcap = VC_ADD;
            break;
          case 118:
            vop = Op::SMin;
            vty = IT_V8;
            vcap = VC_SMIN;
            break;
          case 119:
            vop = Op::UMin;
            vty = IT_V8;
            vcap = VC_UMIN;
            break;
          case 120:
            vop = Op::SMax;
            vty = IT_V8;
            vcap = VC_SMIN;
            break;
          case 121:
            vop = Op::UMax;
            vty = IT_V8;
            vcap = VC_UMIN;
            break;
          // i16x8 arith & min/max
          case 142:
            vop = Op::Add;
            vty = IT_V16;
            vcap = VC_ADD;
            break;
          case 144:
            vop = Op::UAddSat;
            vty = IT_V16;
            vcap = VC_USAT;
            break;
          case 145:
            vop = Op::Sub;
            vty = IT_V16;
            vcap = VC_ADD;
            break;
          case 149:
            vop = Op::Mul;
            vty = IT_V16;
            vcap = VC_MUL;
            break;
          case 150:
            vop = Op::SMin;
            vty = IT_V16;
            vcap = VC_SMIN;
            break;
          case 151:
            vop = Op::UMin;
            vty = IT_V16;
            vcap = VC_UMIN;
            break;
          case 152:
            vop = Op::SMax;
            vty = IT_V16;
            vcap = VC_SMIN;
            break;
          case 153:
            vop = Op::UMax;
            vty = IT_V16;
            vcap = VC_UMIN;
            break;
          // i32x4 arith & min/max
          case 174:
            vop = Op::Add;
            vty = IT_V32;
            vcap = VC_ADD;
            break;
          case 177:
            vop = Op::Sub;
            vty = IT_V32;
            vcap = VC_ADD;
            break;
          case 181:
            vop = Op::Mul;
            vty = IT_V32;
            vcap = VC_MUL;
            break;
          case 182:
            vop = Op::SMin;
            vty = IT_V32;
            vcap = VC_SMIN;
            break;
          case 183:
            vop = Op::UMin;
            vty = IT_V32;
            vcap = VC_UMIN;
            break;
          case 184:
            vop = Op::SMax;
            vty = IT_V32;
            vcap = VC_SMIN;
            break;
          case 185:
            vop = Op::UMax;
            vty = IT_V32;
            vcap = VC_UMIN;
            break;
          // i64x2 arith & comparisons
          case 206:
            vop = Op::Add;
            vty = IT_V64;
            vcap = VC_ADD;
            break;
          case 209:
            vop = Op::Sub;
            vty = IT_V64;
            vcap = VC_ADD;
            break;
          case 213:
            vop = Op::Mul;
            vty = IT_V64;
            vcap = VC_MUL;
            break;
          case 214:
            vop = Op::Eq;
            vty = IT_V64;
            vcap = VC_CMP;
            break;
          case 215:
            vop = Op::Eq;
            vty = IT_V64;
            vcap = VC_CMP | VC_LOGIC;
            invert = true;
            break;
          case 216:
            vop = Op::LtS;
            vty = IT_V64;
            vcap = VC_LT;
            break;
          case 217:
            vop = Op::LtS;
            vty = IT_V64;
            vcap = VC_LT;
            swap = true;
            break;
          case 218:
            vop = Op::LtS;
            vty = IT_V64;
            vcap = VC_LT | VC_LOGIC;
            swap = true;
            invert = true;
            break;
          case 219:
            vop = Op::LtS;
            vty = IT_V64;
            vcap = VC_LT | VC_LOGIC;
            invert = true;
            break;
          // f32x4 arith & pmin/pmax/relaxed_min/max
          case 228:
            vop = Op::FAdd;
            vty = IT_VF32;
            vcap = VC_FADD;
            break;
          case 229:
            vop = Op::FSub;
            vty = IT_VF32;
            vcap = VC_FADD;
            break;
          case 230:
            vop = Op::FMul;
            vty = IT_VF32;
            vcap = VC_FMUL;
            break;
          case 231:
            vop = Op::FDiv;
            vty = IT_VF32;
            vcap = VC_FDIV;
            break;
          case 234:
            vop = Op::FMin;
            vty = IT_VF32;
            vcap = VC_FMIN;
            swap = true;
            setFmmOrd = true;
            break;
          case 235:
            vop = Op::FMax;
            vty = IT_VF32;
            vcap = VC_FMIN;
            swap = true;
            setFmmOrd = true;
            break;
          case 269:
            vop = Op::FMin;
            vty = IT_VF32;
            vcap = VC_FMIN;
            setFmmOrd = true;
            break;
          case 270:
            vop = Op::FMax;
            vty = IT_VF32;
            vcap = VC_FMIN;
            setFmmOrd = true;
            break;
          // f64x2 arith & pmin/pmax/relaxed_min/max
          case 240:
            vop = Op::FAdd;
            vty = IT_VF64;
            vcap = VC_FADD;
            break;
          case 241:
            vop = Op::FSub;
            vty = IT_VF64;
            vcap = VC_FADD;
            break;
          case 242:
            vop = Op::FMul;
            vty = IT_VF64;
            vcap = VC_FMUL;
            break;
          case 243:
            vop = Op::FDiv;
            vty = IT_VF64;
            vcap = VC_FDIV;
            break;
          case 246:
            vop = Op::FMin;
            vty = IT_VF64;
            vcap = VC_FMIN;
            swap = true;
            setFmmOrd = true;
            break;
          case 247:
            vop = Op::FMax;
            vty = IT_VF64;
            vcap = VC_FMIN;
            swap = true;
            setFmmOrd = true;
            break;
          case 271:
            vop = Op::FMin;
            vty = IT_VF64;
            vcap = VC_FMIN;
            setFmmOrd = true;
            break;
          case 272:
            vop = Op::FMax;
            vty = IT_VF64;
            vcap = VC_FMIN;
            setFmmOrd = true;
            break;
          default: break;
          }
          if (natVec && vop != Op::COUNT && canVecOp(vty, vcap) &&
              (!setFmmOrd || sub >= 269 || (target->fminmaxModes & (1u << FMM_ORD)))) {
            Inst* va = asVec(f, cur, a.first, vty);
            Inst* vb = asVec(f, cur, b.first, vty);
            Inst* vr = emit(f, cur, vop, vty, swap ? vb : va, swap ? va : vb);
            if (setFmmOrd)
              vr->imm = FMM_ORD;
            if (invert)
              vr = emit(f, cur, Op::Not, vty, vr);
            push(vr, ValType::V128);
          } else {
            Inst* aPtr = natVec ? vecToSlot(f, cur, a.first) : a.first;
            Inst* bPtr = natVec ? vecToSlot(f, cur, b.first) : b.first;
            Inst* dst = allocV128Slot(f, cur);
            emitCall(f, cur, hostFn(H_SIMD_BINOP), IT_VOID, {cnst(f, cur, sub), dst, aPtr, bPtr});
            push(natVec ? slotToVec(f, cur, dst) : dst, ValType::V128);
          }
        }
        break;
      }

      // 0xFE prefix: Threads / Atomics (native rivr AtomicRmw / AtomicCmpXchg / Fence IR)
      case 0xFE: {
        uint32_t sub = 0;
        if (!r.readU32(sub))
          return false;
        if (sub == 0x03) {  // atomic.fence
          uint8_t flags = 0;
          if (!r.readByte(flags))
            return false;
          Inst* fn = emit(f, cur, Op::AtomicRmw, IT_VOID);
          fn->imm = fenceImm(FENCE_SEQ_CST);
          break;
        }
        uint32_t align = 0, memIdx = 0;
        uint64_t offset = 0;
        if (!readMemArg(r, align, memIdx, offset))
          return false;

        if (sub == 0x00) {  // memory.atomic.notify
          auto cnt = pop();
          Inst* eff = emitEffAddr(memIdx, offset);
          Inst* res = emitCall(f, cur, hostFn(H_ATOMIC_NOTIFY), IT_W,
                               {ctx, cnst(f, cur, memIdx), eff, zext32(f, cur, cnt.first)});
          push(zext32(f, cur, res), ValType::I32);
        } else if (sub == 0x01) {  // memory.atomic.wait32
          auto timeout = pop(), expected = pop();
          Inst* eff = emitEffAddr(memIdx, offset);
          Inst* res = emitCall(f, cur, hostFn(H_ATOMIC_WAIT32), IT_W,
                               {ctx, cnst(f, cur, memIdx), eff, zext32(f, cur, expected.first), timeout.first});
          push(zext32(f, cur, res), ValType::I32);
        } else if (sub == 0x02) {  // memory.atomic.wait64
          auto timeout = pop(), expected = pop();
          Inst* eff = emitEffAddr(memIdx, offset);
          Inst* res = emitCall(f, cur, hostFn(H_ATOMIC_WAIT64), IT_W,
                               {ctx, cnst(f, cur, memIdx), eff, expected.first, timeout.first});
          push(zext32(f, cur, res), ValType::I32);
        } else if (sub >= 0x10 && sub <= 0x16) {  // atomic loads
          static const u32 kSz[7] = {4, 8, 1, 2, 1, 2, 4};
          static const bool kIs32[7] = {true, false, true, true, false, false, false};
          uint32_t k = sub - 0x10;
          u32 sz = kSz[k];
          if ((kIs64 || sz < 8) && !(target->features & FT_ATOMIC_CALLS)) {
            Inst* ptr = emitAtomicAddr(memIdx, offset, sz);
            emitFence(f, cur, FENCE_PRE_LOAD);
            Inst* ld = emit(f, cur, Op::Load, IT_W, ptr);
            ld->size = (u8)sz;
            ld->sign = false;
            ld->vol = true;
            ld->tc = TC_WASM_MEM;
            emitFence(f, cur, FENCE_POST_LOAD);
            Inst* res = (target->bigEndian && sz > 1) ? emitBswap(f, cur, ld, sz * 8u, IT_W) : ld;
            if (sz < kPtrSz) {
              Inst* z = emit(f, cur, Op::ZExt, IT_W, res);
              z->imm = sz * 8u;
              res = z;
            }
            push((!kIs64 && !kIs32[k]) ? zextToI64(f, cur, res) : res, kIs32[k] ? ValType::I32 : ValType::I64);
          } else {
            Inst* eff = emitEffAddr(memIdx, offset);
            Inst* res = emitCall(f, cur, hostFn(H_ATOMIC_LOAD), kI64Ty,
                                 {ctx, cnst(f, cur, memIdx), eff, cnst(f, cur, sz)});
            push(kIs32[k] ? truncI64ToW(f, cur, res) : res, kIs32[k] ? ValType::I32 : ValType::I64);
          }
        } else if (sub >= 0x17 && sub <= 0x1D) {  // atomic stores
          static const u32 kSz[7] = {4, 8, 1, 2, 1, 2, 4};
          uint32_t k = sub - 0x17;
          u32 sz = kSz[k];
          auto val = pop();
          if ((kIs64 || sz < 8) && !(target->features & FT_ATOMIC_CALLS)) {
            Inst* ptr = emitAtomicAddr(memIdx, offset, sz);
            Inst* vW = (!kIs64 && val.second == ValType::I64) ? emit(f, cur, Op::Trunc64, IT_W, val.first) : val.first;
            if (target->bigEndian && sz > 1)
              vW = emitBswap(f, cur, vW, sz * 8u, IT_W);
            emitFence(f, cur, FENCE_PRE_STORE_SC);
            Inst* st = emit(f, cur, Op::Store, IT_VOID, ptr, vW);
            st->size = (u8)sz;
            st->vol = true;
            st->tc = TC_WASM_MEM;
            emitFence(f, cur, FENCE_POST_STORE);
          } else {
            Inst* eff = emitEffAddr(memIdx, offset);
            Inst* v64 = (val.second == ValType::I32) ? zextToI64(f, cur, val.first) : val.first;
            emitCall(f, cur, hostFn(H_ATOMIC_STORE), IT_VOID,
                     {ctx, cnst(f, cur, memIdx), eff, v64, cnst(f, cur, sz)});
          }
        } else if (sub >= 0x1E && sub <= 0x47) {  // atomic RMW add/sub/and/or/xor/xchg
          static const u32 kSz[7] = {4, 8, 1, 2, 1, 2, 4};
          static const bool kIs32[7] = {true, false, true, true, false, false, false};
          static const AtomicOp kAop[6] = {AO_ADD, AO_ADD, AO_AND, AO_OR, AO_XOR, AO_XCHG};
          uint32_t opKind = (sub - 0x1E) / 7;
          uint32_t k = (sub - 0x1E) % 7;
          u32 sz = kSz[k];
          auto val = pop();
          bool canInline = (kIs64 || sz < 8) && (target->features & (FT_ATOMIC | FT_CAS)) != 0;
          if (!canInline) {
            Inst* eff = emitEffAddr(memIdx, offset);
            Inst* v64 = (val.second == ValType::I32) ? zextToI64(f, cur, val.first) : val.first;
            Inst* res = emitCall(f, cur, hostFn(H_ATOMIC_RMW), kI64Ty,
                                 {ctx, cnst(f, cur, memIdx), eff, v64, cnst(f, cur, (i64)((opKind << 4) | sz))});
            push(kIs32[k] ? truncI64ToW(f, cur, res) : res, kIs32[k] ? ValType::I32 : ValType::I64);
          } else if (target->bigEndian && sz > 1 && (opKind == 0 || opKind == 1)) {
            // Big-endian LE atomic add/sub: inline CAS loop avoids host call while preserving LE carry propagation.
            Inst* ptr = emitAtomicAddr(memIdx, offset, sz);
            Inst* vW = (!kIs64 && val.second == ValType::I64) ? emit(f, cur, Op::Trunc64, IT_W, val.first) : val.first;
            Inst* initLe = emit(f, cur, Op::Load, IT_W, ptr);
            initLe->size = (u8)sz;
            initLe->sign = false;
            initLe->vol = true;
            initLe->tc = TC_WASM_MEM;
            Block* loopB = newBlk(f);
            Block* doneB = newBlk(f);
            br(f, cur, loopB);
            Inst* curLe = emit(f, loopB, Op::Phi, IT_W, initLe);
            Inst* curHost = emitBswap(f, loopB, curLe, sz * 8u, IT_W);
            Inst* nxtHost = emit(f, loopB, opKind == 0 ? Op::Add : Op::Sub, IT_W, curHost, vW);
            Inst* nxtLe = emitBswap(f, loopB, nxtHost, sz * 8u, IT_W);
            Inst* gotLe = emit(f, loopB, Op::AtomicCmpXchg, IT_W, ptr, curLe, nxtLe);
            gotLe->size = (u8)sz;
            if (sz < kPtrSz) {
              Inst* z = emit(f, loopB, Op::ZExt, IT_W, gotLe);
              z->imm = sz * 8u;
              gotLe = z;
            }
            Inst* ok = emit(f, loopB, Op::Eq, IT_W, gotLe, curLe);
            vmEmitCondBrProb(f, loopB, ok, doneB, loopB, VM_PROB_LIKELY);
            addArg(curLe, gotLe);
            cur = doneB;
            Inst* res = curHost;
            if (sz < kPtrSz) {
              Inst* z = emit(f, cur, Op::ZExt, IT_W, res);
              z->imm = sz * 8u;
              res = z;
            }
            push((!kIs64 && !kIs32[k]) ? zextToI64(f, cur, res) : res, kIs32[k] ? ValType::I32 : ValType::I64);
          } else {
            Inst* ptr = emitAtomicAddr(memIdx, offset, sz);
            Inst* vW = (!kIs64 && val.second == ValType::I64) ? emit(f, cur, Op::Trunc64, IT_W, val.first) : val.first;
            bool swap = target->bigEndian && sz > 1;
            Inst* vArg = swap ? emitBswap(f, cur, vW, sz * 8u, IT_W)
                              : ((opKind == 1) ? emit(f, cur, Op::Neg, IT_W, vW) : vW);
            Inst* res = emit(f, cur, Op::AtomicRmw, IT_W, ptr, vArg);
            res->size = (u8)sz;
            res->imm = kAop[opKind];
            if (swap)
              res = emitBswap(f, cur, res, sz * 8u, IT_W);
            if (sz < kPtrSz) {
              Inst* z = emit(f, cur, Op::ZExt, IT_W, res);
              z->imm = sz * 8u;
              res = z;
            }
            push((!kIs64 && !kIs32[k]) ? zextToI64(f, cur, res) : res, kIs32[k] ? ValType::I32 : ValType::I64);
          }
        } else if (sub >= 0x48 && sub <= 0x4E) {  // atomic cmpxchg
          static const u32 kSz[7] = {4, 8, 1, 2, 1, 2, 4};
          static const bool kIs32[7] = {true, false, true, true, false, false, false};
          uint32_t k = sub - 0x48;
          u32 sz = kSz[k];
          auto rep = pop(), expected = pop();
          bool canInline = (kIs64 || sz < 8) && (target->features & (FT_ATOMIC | FT_CAS)) != 0;
          if (!canInline) {
            Inst* eff = emitEffAddr(memIdx, offset);
            Inst* exp64 = (expected.second == ValType::I32) ? zextToI64(f, cur, expected.first) : expected.first;
            Inst* rep64 = (rep.second == ValType::I32) ? zextToI64(f, cur, rep.first) : rep.first;
            Inst* res = emitCall(f, cur, hostFn(H_ATOMIC_CMPXCHG), kI64Ty,
                                 {ctx, cnst(f, cur, memIdx), eff, exp64, rep64, cnst(f, cur, sz)});
            push(kIs32[k] ? truncI64ToW(f, cur, res) : res, kIs32[k] ? ValType::I32 : ValType::I64);
          } else {
            Inst* ptr = emitAtomicAddr(memIdx, offset, sz);
            Inst* expW = (!kIs64 && expected.second == ValType::I64) ? emit(f, cur, Op::Trunc64, IT_W, expected.first)
                                                                     : expected.first;
            Inst* repW =
                (!kIs64 && rep.second == ValType::I64) ? emit(f, cur, Op::Trunc64, IT_W, rep.first) : rep.first;
            bool swap = target->bigEndian && sz > 1;
            if (swap) {
              expW = emitBswap(f, cur, expW, sz * 8u, IT_W);
              repW = emitBswap(f, cur, repW, sz * 8u, IT_W);
            }
            Inst* res = emit(f, cur, Op::AtomicCmpXchg, IT_W, ptr, expW, repW);
            res->size = (u8)sz;
            if (swap)
              res = emitBswap(f, cur, res, sz * 8u, IT_W);
            if (sz < kPtrSz) {
              Inst* z = emit(f, cur, Op::ZExt, IT_W, res);
              z->imm = sz * 8u;
              res = z;
            }
            push((!kIs64 && !kIs32[k]) ? zextToI64(f, cur, res) : res, kIs32[k] ? ValType::I32 : ValType::I64);
          }
        } else {
          err = "unsupported 0xFE atomic opcode";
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

  bool compileBody(uint32_t func, std::string& err) {
    IRFunc* f = M.funcs[at.func[func]];
    if (func >= numImportedFuncs)
      return compileFunc(func - numImportedFuncs, f, err);
    compileImportWrapper(func, funcTypeIds[func], f);
    return true;
  }
};

}  // namespace

WasmCode::WasmCode(const Module& m, CompiledModule& o, const CodeOptions& options)
    : mod(m), out(o), guardMem0(options.guardMem0), verifyIR(options.verifyIR), isPolled(options.isPolled), tier(options.tier), target(vmMakeHostTarget(true)) {
  for (const Import& imp : mod.imports)
    if (imp.kind == 0)
      out.funcTypeIds.push_back(imp.typeIdx);
    else if (imp.kind == 1)
      tableElemTypes.push_back(imp.tableElemType);
    else if (imp.kind == 3)
      globalTypes.push_back(imp.globalType);
  numImportedFuncs = (uint32_t)out.funcTypeIds.size();
  for (const FuncBody& fb : mod.funcs)
    out.funcTypeIds.push_back(fb.typeIdx);
  for (const TableDef& td : mod.tables)
    tableElemTypes.push_back(td.elemType);
  for (const GlobalDef& gd : mod.globals)
    globalTypes.push_back(gd.type);

  const size_t nFuncs = out.funcTypeIds.size(), nTypes = mod.types.size();
  for (uint32_t t : out.funcTypeIds)
    out.fnCanonTypes.push_back(mod.canonType[t]);
  out.stubFns.resize(nFuncs);
  out.codeFns.resize(nFuncs);
  out.hotFns.resize(nFuncs);
  out.callsLeft.resize(nFuncs);
  for (const FuncType& ft : mod.types) {
    out.maxParams = std::max(out.maxParams, (uint32_t)ft.params.size());
    out.maxResults = std::max(out.maxResults, (uint32_t)ft.results.size());
  }
  callSites.resize(nFuncs);
  isRef.resize(nFuncs);
  sites.resize(nFuncs);
  for (Indices& i : indices) {
    i.func.assign(nFuncs, UINT32_MAX);
    i.sig.assign(nTypes, UINT32_MAX);
    i.fastHostSig.assign(nTypes, UINT32_MAX);
  }
  compileFns.resize(nTypes);
  entries.resize(nTypes);

  const uint32_t totalTables = mod.totalTables();
  fixedTable.assign(totalTables, 0);
  fixedTableLen.assign(totalTables, 0);
  constTable.assign(totalTables, 0);
  constTableFuncs.resize(totalTables);
  for (uint32_t i = mod.numImportedTables; i < totalTables; i++) {
    const TableDef& td = mod.tables[i - mod.numImportedTables];
    fixedTable[i] = 1;
    fixedTableLen[i] = (uint32_t)td.limits.min;
    if (!td.hasInit && isFuncRef(td.elemType) && td.limits.min <= 8) {
      constTable[i] = 1;
      constTableFuncs[i].assign((size_t)td.limits.min, UINT32_MAX);
    }
  }
}

// What the whole module tells about its functions and tables, and the stubs that tables need
bool WasmCode::begin(std::string& err) {
  if (!target) {
    err = "no host JIT target";
    return false;
  }
  auto refFunc = [&](const ConstExpr& e, uint32_t& func) {  // func is UINT32_MAX for null
    CodeReader r{e.code.data(), e.code.size(), 0};
    Instr in;
    if (!nextInstr(mod, r, in) || !r.eof() || (in.op != 0xD2 && in.op != 0xD0))
      return false;
    func = in.op == 0xD2 ? in.a : UINT32_MAX;
    return true;
  };
  auto reach = [&](uint32_t func) {
    if (func < isRef.size())
      isRef[func] = 1;
  };
  uint32_t func = 0;
  for (const Export& ex : mod.exports)
    if (ex.kind == 0) {
      reach(ex.index);
    } else if (ex.kind == 1 && ex.index < fixedTable.size()) {
      fixedTable[ex.index] = 0;
      constTable[ex.index] = 0;
    }
  for (const TableDef& td : mod.tables)
    if (td.hasInit && refFunc(td.init, func))
      reach(func);
  for (const GlobalDef& gd : mod.globals)
    if (refFunc(gd.init, func))
      reach(func);
  for (const ElemSeg& seg : mod.elems) {
    std::vector<uint32_t> funcs = seg.funcIndices;
    bool known = true;
    if (seg.usesExprs)
      for (const ConstExpr& e : seg.elemExprs) {
        known &= refFunc(e, func);
        funcs.push_back(known ? func : UINT32_MAX);
      }
    for (uint32_t f : funcs)
      reach(f);
    if (seg.mode != 0 || seg.tableIdx >= constTable.size() || !constTable[seg.tableIdx])
      continue;
    CodeReader r{seg.offset.code.data(), seg.offset.code.size(), 0};
    Instr offset;
    std::vector<uint32_t>& has = constTableFuncs[seg.tableIdx];
    const bool isConst = nextInstr(mod, r, offset) && r.eof() && (offset.op == 0x41 || offset.op == 0x42);
    const uint64_t off = (uint64_t)offset.b << 32 | offset.a;
    if (!known || !isConst || off > has.size() || has.size() - off < funcs.size()) {
      constTable[seg.tableIdx] = 0;
      continue;
    }
    std::copy(funcs.begin(), funcs.end(), has.begin() + off);
  }
  auto changes = [&](uint32_t table, bool grows) {
    if (table >= constTable.size())
      return;
    constTable[table] = 0;
    if (grows)
      fixedTable[table] = 0;
  };
  for (const FuncBody& fb : mod.funcs) {
    CodeReader r{fb.code.data(), fb.code.size(), 0};
    for (Instr in; nextInstr(mod, r, in);)
      if ((in.op == 0x10 || in.op == 0x12) && in.a < callSites.size())
        callSites[in.a]++;
      else if (in.op == 0xD2)
        reach(in.a);
      else if (in.op == 0x26)  // table.set
        changes(in.a, false);
      else if (in.op == 0x1F || in.op == 0x06)  // no Switch in functions that catch
        std::fill(constTable.begin(), constTable.end(), (uint8_t)0);
      else if (in.op == 0xFC && (in.sub == 12 || in.sub == 14 || in.sub == 15 || in.sub == 17))  // init, copy, grow, fill
        changes(in.sub == 12 ? in.b : in.a, in.sub == 15);
  }
  std::vector<uint32_t> refs;
  for (uint32_t i = 0; i < isRef.size(); i++)
    if (isRef[i])
      refs.push_back(i);
  return makeStubs(refs, err);
}

static std::unique_ptr<JitImage> compileIR(IRModule& M, const Vec<JitSym>& syms, Target& T, int optLevel, bool isQuick,
                                           bool verifyIR, const std::atomic<bool>* stop, JitCodeCache& cache, Obj& obj,
                                           std::string& err) {
  CompileOptions opt;
  opt.stop = stop;
  opt.optLevel = optLevel;
  opt.tierFast = isQuick;
  opt.contract = false;   // Wasm forbids contracting separate mul+add into FMA
  opt.mathErrno = false;  // Wasm f32/f64.sqrt never sets errno (direct hardware sqrtss/sqrtsd)
  opt.verifyIr = verifyIR;
  auto img = std::make_unique<JitImage>();
  StrBuf why;
  auto run = [&] { return jitCompileIR(M, T, opt, *img, obj, &why, &syms, nullptr, &cache); };
  if (!vmWithStack(run)) {
    err = why.size() ? std::string(why.buf.p, why.size()) : "rivr JIT compile failed";
    return nullptr;
  }
  return img;
}

bool WasmCode::compile(IRModule& M, Vec<JitSym>& syms, int optLevel, Obj& obj, std::string& err) {
  auto img = compileIR(M, syms, *target, optLevel, false, verifyIR, nullptr, *cache, obj, err);
  if (!img)
    return false;
  images.push_back(std::move(img));
  return true;
}

bool WasmCode::Unit::compile(Target& T) {
  Obj obj;
  img = compileIR(*M, syms, T, isQuick ? 1 : 2, isQuick, verifyIR, stop.get(), *cache, obj, err);
  if (img)
    fn = img->func(obj, root);
  M.reset();
  return fn;
}

WasmCode::~WasmCode() {
  for (const auto& u : running)
    u->stop->store(true, std::memory_order_relaxed);
}

// Stubs for those functions that have neither code nor a stub
bool WasmCode::makeStubs(const std::vector<uint32_t>& funcs, std::string& err) {
  WasmCompiler c(*this);
  std::vector<std::pair<uint32_t, u32>> stubs, firsts;  // function or type, and its index in the unit
  for (uint32_t f : funcs) {
    if (out.stubFns[f])
      continue;
    const uint32_t type = out.funcTypeIds[f];
    if (!compileFns[type]) {
      firsts.push_back({type, c.M.funcs.n});
      c.compileFirstCall(type);
      compileFns[type] = (void*)c.M.funcs[firsts.back().second];  // for now: it is in this unit
    }
    stubs.push_back({f, c.M.funcs.n});
    c.compileStub(f);
  }
  if (stubs.empty())
    return true;
  Obj obj;
  if (!compile(c.M, c.syms, 1, obj, err)) {
    for (auto [type, at] : firsts)
      compileFns[type] = nullptr;
    return false;
  }
  for (auto [type, at] : firsts)
    compileFns[type] = images.back()->func(obj, at);
  for (auto [f, at] : stubs) {
    out.stubFns[f] = images.back()->func(obj, at);
    out.codeFns[f] = compileFns[out.funcTypeIds[f]];
  }
  return true;
}

// Whether the first code of a function comes from the quick compiler. The optimized one follows at a later call or round of
// a loop
bool WasmCode::startsQuick(uint32_t func) const {
  if (func < numImportedFuncs || tier == Tier::Optimized)
    return false;
  const BodyInfo bi = scanBody(mod, mod.funcs[func - numImportedFuncs], func);
  if (bi.tail)
    return false;
  if (!bi.loop)
    return true;
  const FuncBody& fb = mod.funcs[func - numImportedFuncs];
  const std::vector<ValType>& params = mod.types[fb.typeIdx].params;
  return std::find(params.begin(), params.end(), ValType::V128) == params.end() &&
         std::find(fb.locals.begin(), fb.locals.end(), ValType::V128) == fb.locals.end();
}

size_t WasmCode::copyLimit(uint32_t func) const {
  const size_t size = func < numImportedFuncs ? 0 : mod.funcs[func - numImportedFuncs].code.size();
  return 8 * WasmCompiler::kCopyBytes + 2 * size;
}

// Lowers the functions of the unit, and takes everything that the compiler needs out of `c`
std::shared_ptr<WasmCode::Unit> WasmCode::lower(WasmCompiler& c, u32 root, std::string& err) {
  for (size_t k = 0; k < c.bodies.size(); k++)
    if (!c.compileBody(c.bodies[k], err))
      return nullptr;
  if (!makeStubs(c.externs, err))
    return nullptr;
  auto u = std::make_shared<Unit>();
  for (uint32_t f : c.externs) {
    const Sym name = c.M.funcs[c.at.func[f]]->name;
    u->callees.emplace(name, Unit::Callee{f, out.stubFns[f]});
    c.syms.push(JitSym{S(name), out.stubFns[f]});
  }
  u->isQuick = c.isQuick;
  u->verifyIR = verifyIR;
  u->cache = cache;
  u->M = std::move(c.owned);
  u->syms = std::move(c.syms);
  u->root = root;
  return u;
}

std::shared_ptr<WasmCode::Unit> WasmCode::lowerFunc(uint32_t func, std::string& err) {
  WasmCompiler c(*this);
  c.copyLimit = copyLimit(func);
  c.hasProfile = out.hasCode[func];
  auto u = lower(c, c.funcOf(func, true), err);
  if (u)
    u->func = func;
  return u;
}

std::shared_ptr<WasmCode::Unit> WasmCode::lowerLoop(uint32_t func, uint32_t loop, std::string& err) {
  WasmCompiler c(*this);
  c.copyLimit = copyLimit(func);
  c.hasProfile = out.hasCode[func];
  const uint32_t def = func - numImportedFuncs;
  FuncType ft;
  ft.params.push_back(sizeof(void*) == 8 ? ValType::I64 : ValType::I32);  // the locals
  ft.results = mod.types[mod.funcs[def].typeIdx].results;
  IRFunc* f = c.addFunc("loop", func, ft, true);
  auto u = c.compileFunc(def, f, err, nullptr, loop) ? lower(c, f->index, err) : nullptr;
  if (u) {
    u->func = func;
    u->loop = loop;
  }
  return u;
}

// Takes the code of a unit, which stays from now on. Calls of functions that have other code than at the lowering change
void* WasmCode::place(Unit& u) {
  JitImage* img = u.img.get();
  images.push_back(std::move(u.img));
  auto addSite = [&](Sym name, uint32_t at, bool isBranch) {
    const auto it = u.callees.find(name);
    if (it == u.callees.end())
      return;
    const auto [func, fn] = it->second;
    if (out.stubFns[func] != fn)
      patch({img, at, isBranch}, out.stubFns[func]);
    if (!out.isOptimized[func])
      sites[func].push_back({img, at, isBranch});
  };
  for (uint32_t i = 0; i < img->extRel32.n; i++)
    addSite(img->extRel32[i].first, i, true);
  for (uint32_t i = 0; i < img->extGot.n; i++)
    addSite(img->extGot[i].first, i, false);
  return u.fn;
}

void WasmCode::setCode(uint32_t func, void* fn, bool isQuick) {
  out.stubFns[func] = out.codeFns[func] = fn;
  out.hasCode[func] = true;
  out.isOptimized[func] = !isQuick;
  out.hotFns[func] = isQuick ? compileFns[out.funcTypeIds[func]] : fn;
  out.callsLeft[func] = !isQuick ? 0 : tier == Tier::Quick ? INT32_MAX : kQuickRuns;
  for (const Site& at : sites[func])
    patch(at, fn);
  if (!isQuick)
    std::vector<Site>().swap(sites[func]);
}

// Hands a unit to the compiler threads, unless these have enough of this module. False: it can not be compiled
bool WasmCode::compileLater(uint32_t func, uint32_t loop, VmAsyncJit& helpers, std::string& err) {
  out.callsLeft[func] = kAskRuns;
  // The threads went before they came to it
  running.erase(std::remove_if(running.begin(), running.end(), [](const auto& u) { return u.use_count() == 1 && !u->isDone; }),
                running.end());
  for (const auto& u : running)
    if (u->func == func && u->loop == loop)
      return true;
  if (running.size() >= helpers.maxWorkers() || helpers.pending.load(std::memory_order_relaxed) >= helpers.maxPending() / 2)
    return true;
  auto u = loop == Unit::NO_LOOP ? lowerFunc(func, err) : lowerLoop(func, loop, err);
  if (!u)
    return false;
  auto job = std::make_unique<VmAsyncJob>();
  job->prio = loop == Unit::NO_LOOP ? 1 : 0;  // a loop waits for it
  job->stop = u->stop;
  job->run = [u, ready = hasReady](Target& T) {
    u->compile(T);
    u->isDone.store(true, std::memory_order_release);
    ready->store(true, std::memory_order_release);
  };
  running.push_back(u);
  if (!helpers.enqueue(std::move(job))) {
    u->compile(*target);
    u->isDone = true;
    *hasReady = true;
  }
  return true;
}

std::vector<uint32_t> WasmCode::takeReady() {
  hasReady->exchange(false, std::memory_order_acquire);
  std::vector<std::shared_ptr<Unit>> done;
  for (size_t i = 0; i < running.size();)
    if (running[i]->isDone.load(std::memory_order_acquire)) {
      done.push_back(std::move(running[i]));
      running.erase(running.begin() + i);
    } else {
      i++;
    }
  std::vector<uint32_t> funcs;
  for (const auto& u : done) {
    if (!u->fn) {
      if (!*u->stop)
        out.callsLeft[u->func] = INT32_MAX;  // goes on with what there is
      continue;
    }
    void* fn = place(*u);
    if (u->loop != Unit::NO_LOOP) {
      loopFns[(uint64_t)u->func << 32 | u->loop] = fn;
    } else {
      setCode(u->func, fn, false);
      funcs.push_back(u->func);
    }
  }
  return funcs;
}

// The first code of a function, or the optimized one in its place when it was called often
bool WasmCode::makeFunc(uint32_t func, VmAsyncJit* helpers, std::string& err) {
  if (out.hasCode[func] && helpers && helpers->enabled)
    return compileLater(func, Unit::NO_LOOP, *helpers, err);
  std::shared_ptr<Unit> u;
  if (!out.hasCode[func] && startsQuick(func)) {
    WasmCompiler c(*this);
    c.isQuick = true;
    u = lower(c, c.funcOf(func, true), err);
    if (!u && !c.hasStateAtLoop)
      return false;
    if (u && !makeStubs({func}, err))
      return false;
  }
  if (!u)
    u = lowerFunc(func, err);
  if (!u || !u->compile(*target)) {
    if (u)
      err = u->err;
    return false;
  }
  setCode(func, place(*u), u->isQuick);
  return true;
}

// Null with no error: compiler threads are still at it
void* WasmCode::makeLoopCode(uint32_t func, uint32_t loop, VmAsyncJit* helpers, std::string& err) {
  const uint64_t key = (uint64_t)func << 32 | loop;
  if (const auto it = loopFns.find(key); it != loopFns.end())
    return it->second;
  if (helpers && helpers->enabled) {
    compileLater(func, loop, *helpers, err);
    return nullptr;
  }
  auto u = lowerLoop(func, loop, err);
  if (!u || !u->compile(*target)) {
    if (u)
      err = u->err;
    return nullptr;
  }
  return loopFns[key] = place(*u);
}

EntryFn WasmCode::entry(uint32_t typeIdx, std::string& err) {
  if (!entries[typeIdx]) {
    WasmCompiler c(*this);
    char name[64];
    std::snprintf(name, sizeof name, "wasm_entry_%u", typeIdx);
    IRFunc* f = vmAddIRFunc(c.M, name, IT_VOID, {IT_W, IT_W, IT_W, IT_W}, true);
    c.compileEntry(typeIdx, f);
    Obj obj;
    if (compile(c.M, c.syms, 2, obj, err))
      entries[typeIdx] = (EntryFn)images.back()->func(obj, f->index);
  }
  return entries[typeIdx];
}

CompiledModule::CompiledModule() = default;
CompiledModule::~CompiledModule() = default;

bool CompiledModule::begin(const Module& mod, const CodeOptions& options, std::string& err) {
  _code = std::make_unique<WasmCode>(mod, *this, options);
  hasReady = _code->hasReady.get();
  hasCode.assign(funcTypeIds.size(), false);
  isOptimized.assign(funcTypeIds.size(), false);
  return _code->begin(err);
}

std::vector<uint32_t> CompiledModule::takeReady() { return _code->takeReady(); }

void* CompiledModule::code(uint32_t func, VmAsyncJit* helpers, std::string& err) {
  if (isWanted(func) && !_code->makeFunc(func, helpers, err)) {
    if (!hasCode[func])
      return nullptr;
    callsLeft[func] = INT32_MAX;  // goes on with what there is
  }
  return codeFns[func];
}

void* CompiledModule::loopCode(uint32_t func, uint32_t loop, VmAsyncJit* helpers, std::string& err) {
  void* fn = _code->makeLoopCode(func, loop, helpers, err);
  if (!fn && !err.empty())
    callsLeft[func] = INT32_MAX;  // goes on with what there is
  return fn;
}

void* CompiledModule::callable(uint32_t func) {
  std::string err;
  return stubFns[func] || _code->makeStubs({func}, err) ? stubFns[func] : nullptr;
}

EntryFn CompiledModule::entry(uint32_t typeIdx, std::string& err) { return _code->entry(typeIdx, err); }

bool CompiledModule::isNoTrap(uint32_t func) const {
  const Module& mod = _code->mod;
  const uint32_t imported = _code->numImportedFuncs;
  return func >= imported && scanBody(mod, mod.funcs[func - imported], func).noTrap;
}

}  // namespace rivr_wasm
