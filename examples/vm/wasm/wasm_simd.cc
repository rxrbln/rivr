// rivr - WebAssembly 128-bit SIMD 1.0 + Relaxed SIMD runtime helpers
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#include "wasm.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

namespace rivr_wasm {

namespace {

inline int8_t satI8(int32_t v) {
  if (v < -128)
    return -128;
  if (v > 127)
    return 127;
  return (int8_t)v;
}

inline uint8_t satU8(int32_t v) {
  if (v < 0)
    return 0;
  if (v > 255)
    return 255;
  return (uint8_t)v;
}

inline int16_t satI16(int32_t v) {
  if (v < -32768)
    return -32768;
  if (v > 32767)
    return 32767;
  return (int16_t)v;
}

inline uint16_t satU16(int32_t v) {
  if (v < 0)
    return 0;
  if (v > 65535)
    return 65535;
  return (uint16_t)v;
}

inline float wasmF32Min(float a, float b) {
  if (std::isnan(a))
    return a;
  if (std::isnan(b))
    return b;
  if (a == 0.0f && b == 0.0f)
    return (std::signbit(a) || std::signbit(b)) ? -0.0f : 0.0f;
  return a < b ? a : b;
}

inline float wasmF32Max(float a, float b) {
  if (std::isnan(a))
    return a;
  if (std::isnan(b))
    return b;
  if (a == 0.0f && b == 0.0f)
    return (!std::signbit(a) || !std::signbit(b)) ? 0.0f : -0.0f;
  return a > b ? a : b;
}

inline double wasmF64Min(double a, double b) {
  if (std::isnan(a))
    return a;
  if (std::isnan(b))
    return b;
  if (a == 0.0 && b == 0.0)
    return (std::signbit(a) || std::signbit(b)) ? -0.0 : 0.0;
  return a < b ? a : b;
}

inline double wasmF64Max(double a, double b) {
  if (std::isnan(a))
    return a;
  if (std::isnan(b))
    return b;
  if (a == 0.0 && b == 0.0)
    return (!std::signbit(a) || !std::signbit(b)) ? 0.0 : -0.0;
  return a > b ? a : b;
}

inline int32_t truncSatI32F32S(float v) {
  if (std::isnan(v))
    return 0;
  if (v >= 2147483648.0f)
    return INT32_MAX;
  if (v <= -2147483648.0f)
    return INT32_MIN;
  return (int32_t)v;
}

inline uint32_t truncSatI32F32U(float v) {
  if (std::isnan(v) || v <= 0.0f)
    return 0;
  if (v >= 4294967296.0f)
    return UINT32_MAX;
  return (uint32_t)v;
}

inline int32_t truncSatI32F64S(double v) {
  if (std::isnan(v))
    return 0;
  if (v >= 2147483647.0)
    return INT32_MAX;
  if (v <= -2147483648.0)
    return INT32_MIN;
  return (int32_t)v;
}

inline uint32_t truncSatI32F64U(double v) {
  if (std::isnan(v) || v <= 0.0)
    return 0;
  if (v >= 4294967295.0)
    return UINT32_MAX;
  return (uint32_t)v;
}

inline uint8_t* checkMemBounds(WasmCtx* ctx, uint32_t memIdx, uint64_t addr, uint32_t sz) {
  if (!ctx || memIdx >= ctx->numMems || !ctx->mems[memIdx].base || addr > ctx->mems[memIdx].size ||
      ctx->mems[memIdx].size - addr < sz)
    rivr_wasm_trap(ctx, TRAP_OOB_MEM);
  return ctx->mems[memIdx].base + (size_t)addr;
}

}  // namespace

extern "C" {

void rivr_wasm_simd_unop(uint32_t subop, V128* dst, const V128* a) {
  V128 r;
  switch (subop) {
  case 77:  // v128.not
    r.u64[0] = ~a->u64[0];
    r.u64[1] = ~a->u64[1];
    break;
  case 94:  // f32x4.demote_f64x2_zero
    r.f32[0] = (float)a->f64[0];
    r.f32[1] = (float)a->f64[1];
    r.u32[2] = 0;
    r.u32[3] = 0;
    break;
  case 95:  // f64x2.promote_low_f32x4
    r.f64[0] = (double)a->f32[0];
    r.f64[1] = (double)a->f32[1];
    break;
  case 96:  // i8x16.abs
    for (int i = 0; i < 16; i++)
      r.u8[i] = a->i8[i] < 0 ? (uint8_t)(0u - a->u8[i]) : a->u8[i];
    break;
  case 97:  // i8x16.neg
    for (int i = 0; i < 16; i++)
      r.u8[i] = (uint8_t)(0u - a->u8[i]);
    break;
  case 98:  // i8x16.popcnt
    for (int i = 0; i < 16; i++)
      r.u8[i] = (uint8_t)__builtin_popcount((unsigned)a->u8[i]);
    break;
  case 103:  // f32x4.ceil
    for (int i = 0; i < 4; i++)
      r.f32[i] = std::ceil(a->f32[i]);
    break;
  case 104:  // f32x4.floor
    for (int i = 0; i < 4; i++)
      r.f32[i] = std::floor(a->f32[i]);
    break;
  case 105:  // f32x4.trunc
    for (int i = 0; i < 4; i++)
      r.f32[i] = std::trunc(a->f32[i]);
    break;
  case 106:  // f32x4.nearest
    for (int i = 0; i < 4; i++)
      r.f32[i] = rivr_wasm_f32_nearest(a->f32[i]);
    break;
  case 116:  // f64x2.ceil
    for (int i = 0; i < 2; i++)
      r.f64[i] = std::ceil(a->f64[i]);
    break;
  case 117:  // f64x2.floor
    for (int i = 0; i < 2; i++)
      r.f64[i] = std::floor(a->f64[i]);
    break;
  case 122:  // f64x2.trunc
    for (int i = 0; i < 2; i++)
      r.f64[i] = std::trunc(a->f64[i]);
    break;
  case 124:  // i16x8.extadd_pairwise_i8x16_s
    for (int i = 0; i < 8; i++)
      r.i16[i] = (int16_t)((int32_t)a->i8[2 * i] + (int32_t)a->i8[2 * i + 1]);
    break;
  case 125:  // i16x8.extadd_pairwise_i8x16_u
    for (int i = 0; i < 8; i++)
      r.u16[i] = (uint16_t)((uint32_t)a->u8[2 * i] + (uint32_t)a->u8[2 * i + 1]);
    break;
  case 126:  // i32x4.extadd_pairwise_i16x8_s
    for (int i = 0; i < 4; i++)
      r.i32[i] = (int32_t)a->i16[2 * i] + (int32_t)a->i16[2 * i + 1];
    break;
  case 127:  // i32x4.extadd_pairwise_i16x8_u
    for (int i = 0; i < 4; i++)
      r.u32[i] = (uint32_t)a->u16[2 * i] + (uint32_t)a->u16[2 * i + 1];
    break;
  case 128:  // i16x8.abs
    for (int i = 0; i < 8; i++)
      r.u16[i] = a->i16[i] < 0 ? (uint16_t)(0u - a->u16[i]) : a->u16[i];
    break;
  case 129:  // i16x8.neg
    for (int i = 0; i < 8; i++)
      r.u16[i] = (uint16_t)(0u - a->u16[i]);
    break;
  case 135:  // i16x8.extend_low_i8x16_s
    for (int i = 0; i < 8; i++)
      r.i16[i] = (int16_t)a->i8[i];
    break;
  case 136:  // i16x8.extend_high_i8x16_s
    for (int i = 0; i < 8; i++)
      r.i16[i] = (int16_t)a->i8[8 + i];
    break;
  case 137:  // i16x8.extend_low_i8x16_u
    for (int i = 0; i < 8; i++)
      r.u16[i] = (uint16_t)a->u8[i];
    break;
  case 138:  // i16x8.extend_high_i8x16_u
    for (int i = 0; i < 8; i++)
      r.u16[i] = (uint16_t)a->u8[8 + i];
    break;
  case 148:  // f64x2.nearest
    for (int i = 0; i < 2; i++)
      r.f64[i] = rivr_wasm_f64_nearest(a->f64[i]);
    break;
  case 160:  // i32x4.abs
    for (int i = 0; i < 4; i++)
      r.u32[i] = a->i32[i] < 0 ? (0u - a->u32[i]) : a->u32[i];
    break;
  case 161:  // i32x4.neg
    for (int i = 0; i < 4; i++)
      r.u32[i] = 0u - a->u32[i];
    break;
  case 167:  // i32x4.extend_low_i16x8_s
    for (int i = 0; i < 4; i++)
      r.i32[i] = (int32_t)a->i16[i];
    break;
  case 168:  // i32x4.extend_high_i16x8_s
    for (int i = 0; i < 4; i++)
      r.i32[i] = (int32_t)a->i16[4 + i];
    break;
  case 169:  // i32x4.extend_low_i16x8_u
    for (int i = 0; i < 4; i++)
      r.u32[i] = (uint32_t)a->u16[i];
    break;
  case 170:  // i32x4.extend_high_i16x8_u
    for (int i = 0; i < 4; i++)
      r.u32[i] = (uint32_t)a->u16[4 + i];
    break;
  case 192:  // i64x2.abs
    for (int i = 0; i < 2; i++)
      r.u64[i] = a->i64[i] < 0 ? (0ull - a->u64[i]) : a->u64[i];
    break;
  case 193:  // i64x2.neg
    for (int i = 0; i < 2; i++)
      r.u64[i] = 0ull - a->u64[i];
    break;
  case 199:  // i64x2.extend_low_i32x4_s
    for (int i = 0; i < 2; i++)
      r.i64[i] = (int64_t)a->i32[i];
    break;
  case 200:  // i64x2.extend_high_i32x4_s
    for (int i = 0; i < 2; i++)
      r.i64[i] = (int64_t)a->i32[2 + i];
    break;
  case 201:  // i64x2.extend_low_i32x4_u
    for (int i = 0; i < 2; i++)
      r.u64[i] = (uint64_t)a->u32[i];
    break;
  case 202:  // i64x2.extend_high_i32x4_u
    for (int i = 0; i < 2; i++)
      r.u64[i] = (uint64_t)a->u32[2 + i];
    break;
  case 224:  // f32x4.abs
    for (int i = 0; i < 4; i++)
      r.u32[i] = a->u32[i] & 0x7FFFFFFFu;
    break;
  case 225:  // f32x4.neg
    for (int i = 0; i < 4; i++)
      r.u32[i] = a->u32[i] ^ 0x80000000u;
    break;
  case 227:  // f32x4.sqrt
    for (int i = 0; i < 4; i++)
      r.f32[i] = std::sqrt(a->f32[i]);
    break;
  case 236:  // f64x2.abs
    for (int i = 0; i < 2; i++)
      r.u64[i] = a->u64[i] & 0x7FFFFFFFFFFFFFFFull;
    break;
  case 237:  // f64x2.neg
    for (int i = 0; i < 2; i++)
      r.u64[i] = a->u64[i] ^ 0x8000000000000000ull;
    break;
  case 239:  // f64x2.sqrt
    for (int i = 0; i < 2; i++)
      r.f64[i] = std::sqrt(a->f64[i]);
    break;
  case 248:  // i32x4.trunc_sat_f32x4_s
  case 257:  // i32x4.relaxed_trunc_f32x4_s
    for (int i = 0; i < 4; i++)
      r.i32[i] = truncSatI32F32S(a->f32[i]);
    break;
  case 249:  // i32x4.trunc_sat_f32x4_u
  case 258:  // i32x4.relaxed_trunc_f32x4_u
    for (int i = 0; i < 4; i++)
      r.u32[i] = truncSatI32F32U(a->f32[i]);
    break;
  case 250:  // f32x4.convert_i32x4_s
    for (int i = 0; i < 4; i++)
      r.f32[i] = (float)a->i32[i];
    break;
  case 251:  // f32x4.convert_i32x4_u
    for (int i = 0; i < 4; i++)
      r.f32[i] = (float)a->u32[i];
    break;
  case 252:  // i32x4.trunc_sat_f64x2_s_zero
  case 259:  // i32x4.relaxed_trunc_f64x2_s_zero
    r.i32[0] = truncSatI32F64S(a->f64[0]);
    r.i32[1] = truncSatI32F64S(a->f64[1]);
    r.u32[2] = 0;
    r.u32[3] = 0;
    break;
  case 253:  // i32x4.trunc_sat_f64x2_u_zero
  case 260:  // i32x4.relaxed_trunc_f64x2_u_zero
    r.u32[0] = truncSatI32F64U(a->f64[0]);
    r.u32[1] = truncSatI32F64U(a->f64[1]);
    r.u32[2] = 0;
    r.u32[3] = 0;
    break;
  case 254:  // f64x2.convert_low_i32x4_s
    r.f64[0] = (double)a->i32[0];
    r.f64[1] = (double)a->i32[1];
    break;
  case 255:  // f64x2.convert_low_i32x4_u
    r.f64[0] = (double)a->u32[0];
    r.f64[1] = (double)a->u32[1];
    break;
  default: break;
  }
  *dst = r;
}

void rivr_wasm_simd_binop(uint32_t subop, V128* dst, const V128* a, const V128* b) {
  V128 r;
  switch (subop) {
  case 14:   // i8x16.swizzle
  case 256:  // i8x16.relaxed_swizzle
    for (int i = 0; i < 16; i++)
      r.u8[i] = b->u8[i] < 16 ? a->u8[b->u8[i]] : 0;
    break;

  // i8x16 comparisons (35..44)
  case 35:
    for (int i = 0; i < 16; i++)
      r.u8[i] = a->u8[i] == b->u8[i] ? 0xFFu : 0u;
    break;
  case 36:
    for (int i = 0; i < 16; i++)
      r.u8[i] = a->u8[i] != b->u8[i] ? 0xFFu : 0u;
    break;
  case 37:
    for (int i = 0; i < 16; i++)
      r.u8[i] = a->i8[i] < b->i8[i] ? 0xFFu : 0u;
    break;
  case 38:
    for (int i = 0; i < 16; i++)
      r.u8[i] = a->u8[i] < b->u8[i] ? 0xFFu : 0u;
    break;
  case 39:
    for (int i = 0; i < 16; i++)
      r.u8[i] = a->i8[i] > b->i8[i] ? 0xFFu : 0u;
    break;
  case 40:
    for (int i = 0; i < 16; i++)
      r.u8[i] = a->u8[i] > b->u8[i] ? 0xFFu : 0u;
    break;
  case 41:
    for (int i = 0; i < 16; i++)
      r.u8[i] = a->i8[i] <= b->i8[i] ? 0xFFu : 0u;
    break;
  case 42:
    for (int i = 0; i < 16; i++)
      r.u8[i] = a->u8[i] <= b->u8[i] ? 0xFFu : 0u;
    break;
  case 43:
    for (int i = 0; i < 16; i++)
      r.u8[i] = a->i8[i] >= b->i8[i] ? 0xFFu : 0u;
    break;
  case 44:
    for (int i = 0; i < 16; i++)
      r.u8[i] = a->u8[i] >= b->u8[i] ? 0xFFu : 0u;
    break;

  // i16x8 comparisons (45..54)
  case 45:
    for (int i = 0; i < 8; i++)
      r.u16[i] = a->u16[i] == b->u16[i] ? 0xFFFFu : 0u;
    break;
  case 46:
    for (int i = 0; i < 8; i++)
      r.u16[i] = a->u16[i] != b->u16[i] ? 0xFFFFu : 0u;
    break;
  case 47:
    for (int i = 0; i < 8; i++)
      r.u16[i] = a->i16[i] < b->i16[i] ? 0xFFFFu : 0u;
    break;
  case 48:
    for (int i = 0; i < 8; i++)
      r.u16[i] = a->u16[i] < b->u16[i] ? 0xFFFFu : 0u;
    break;
  case 49:
    for (int i = 0; i < 8; i++)
      r.u16[i] = a->i16[i] > b->i16[i] ? 0xFFFFu : 0u;
    break;
  case 50:
    for (int i = 0; i < 8; i++)
      r.u16[i] = a->u16[i] > b->u16[i] ? 0xFFFFu : 0u;
    break;
  case 51:
    for (int i = 0; i < 8; i++)
      r.u16[i] = a->i16[i] <= b->i16[i] ? 0xFFFFu : 0u;
    break;
  case 52:
    for (int i = 0; i < 8; i++)
      r.u16[i] = a->u16[i] <= b->u16[i] ? 0xFFFFu : 0u;
    break;
  case 53:
    for (int i = 0; i < 8; i++)
      r.u16[i] = a->i16[i] >= b->i16[i] ? 0xFFFFu : 0u;
    break;
  case 54:
    for (int i = 0; i < 8; i++)
      r.u16[i] = a->u16[i] >= b->u16[i] ? 0xFFFFu : 0u;
    break;

  // i32x4 comparisons (55..64)
  case 55:
    for (int i = 0; i < 4; i++)
      r.u32[i] = a->u32[i] == b->u32[i] ? 0xFFFFFFFFu : 0u;
    break;
  case 56:
    for (int i = 0; i < 4; i++)
      r.u32[i] = a->u32[i] != b->u32[i] ? 0xFFFFFFFFu : 0u;
    break;
  case 57:
    for (int i = 0; i < 4; i++)
      r.u32[i] = a->i32[i] < b->i32[i] ? 0xFFFFFFFFu : 0u;
    break;
  case 58:
    for (int i = 0; i < 4; i++)
      r.u32[i] = a->u32[i] < b->u32[i] ? 0xFFFFFFFFu : 0u;
    break;
  case 59:
    for (int i = 0; i < 4; i++)
      r.u32[i] = a->i32[i] > b->i32[i] ? 0xFFFFFFFFu : 0u;
    break;
  case 60:
    for (int i = 0; i < 4; i++)
      r.u32[i] = a->u32[i] > b->u32[i] ? 0xFFFFFFFFu : 0u;
    break;
  case 61:
    for (int i = 0; i < 4; i++)
      r.u32[i] = a->i32[i] <= b->i32[i] ? 0xFFFFFFFFu : 0u;
    break;
  case 62:
    for (int i = 0; i < 4; i++)
      r.u32[i] = a->u32[i] <= b->u32[i] ? 0xFFFFFFFFu : 0u;
    break;
  case 63:
    for (int i = 0; i < 4; i++)
      r.u32[i] = a->i32[i] >= b->i32[i] ? 0xFFFFFFFFu : 0u;
    break;
  case 64:
    for (int i = 0; i < 4; i++)
      r.u32[i] = a->u32[i] >= b->u32[i] ? 0xFFFFFFFFu : 0u;
    break;

  // f32x4 comparisons (65..70)
  case 65:
    for (int i = 0; i < 4; i++)
      r.u32[i] = a->f32[i] == b->f32[i] ? 0xFFFFFFFFu : 0u;
    break;
  case 66:
    for (int i = 0; i < 4; i++)
      r.u32[i] = a->f32[i] != b->f32[i] ? 0xFFFFFFFFu : 0u;
    break;
  case 67:
    for (int i = 0; i < 4; i++)
      r.u32[i] = a->f32[i] < b->f32[i] ? 0xFFFFFFFFu : 0u;
    break;
  case 68:
    for (int i = 0; i < 4; i++)
      r.u32[i] = a->f32[i] > b->f32[i] ? 0xFFFFFFFFu : 0u;
    break;
  case 69:
    for (int i = 0; i < 4; i++)
      r.u32[i] = a->f32[i] <= b->f32[i] ? 0xFFFFFFFFu : 0u;
    break;
  case 70:
    for (int i = 0; i < 4; i++)
      r.u32[i] = a->f32[i] >= b->f32[i] ? 0xFFFFFFFFu : 0u;
    break;

  // f64x2 comparisons (71..76)
  case 71:
    for (int i = 0; i < 2; i++)
      r.u64[i] = a->f64[i] == b->f64[i] ? 0xFFFFFFFFFFFFFFFFull : 0ull;
    break;
  case 72:
    for (int i = 0; i < 2; i++)
      r.u64[i] = a->f64[i] != b->f64[i] ? 0xFFFFFFFFFFFFFFFFull : 0ull;
    break;
  case 73:
    for (int i = 0; i < 2; i++)
      r.u64[i] = a->f64[i] < b->f64[i] ? 0xFFFFFFFFFFFFFFFFull : 0ull;
    break;
  case 74:
    for (int i = 0; i < 2; i++)
      r.u64[i] = a->f64[i] > b->f64[i] ? 0xFFFFFFFFFFFFFFFFull : 0ull;
    break;
  case 75:
    for (int i = 0; i < 2; i++)
      r.u64[i] = a->f64[i] <= b->f64[i] ? 0xFFFFFFFFFFFFFFFFull : 0ull;
    break;
  case 76:
    for (int i = 0; i < 2; i++)
      r.u64[i] = a->f64[i] >= b->f64[i] ? 0xFFFFFFFFFFFFFFFFull : 0ull;
    break;

  // Bitwise (78..81)
  case 78:  // v128.and
    r.u64[0] = a->u64[0] & b->u64[0];
    r.u64[1] = a->u64[1] & b->u64[1];
    break;
  case 79:  // v128.andnot
    r.u64[0] = a->u64[0] & ~b->u64[0];
    r.u64[1] = a->u64[1] & ~b->u64[1];
    break;
  case 80:  // v128.or
    r.u64[0] = a->u64[0] | b->u64[0];
    r.u64[1] = a->u64[1] | b->u64[1];
    break;
  case 81:  // v128.xor
    r.u64[0] = a->u64[0] ^ b->u64[0];
    r.u64[1] = a->u64[1] ^ b->u64[1];
    break;

  // i8x16 narrow, add, sub, min, max, avgr
  case 101:  // i8x16.narrow_i16x8_s
    for (int i = 0; i < 8; i++) {
      r.i8[i] = satI8(a->i16[i]);
      r.i8[8 + i] = satI8(b->i16[i]);
    }
    break;
  case 102:  // i8x16.narrow_i16x8_u
    for (int i = 0; i < 8; i++) {
      r.u8[i] = satU8(a->i16[i]);
      r.u8[8 + i] = satU8(b->i16[i]);
    }
    break;
  case 110:  // i8x16.add
    for (int i = 0; i < 16; i++)
      r.u8[i] = (uint8_t)(a->u8[i] + b->u8[i]);
    break;
  case 111:  // i8x16.add_sat_s
    for (int i = 0; i < 16; i++)
      r.i8[i] = satI8((int32_t)a->i8[i] + (int32_t)b->i8[i]);
    break;
  case 112:  // i8x16.add_sat_u
    for (int i = 0; i < 16; i++)
      r.u8[i] = satU8((int32_t)a->u8[i] + (int32_t)b->u8[i]);
    break;
  case 113:  // i8x16.sub
    for (int i = 0; i < 16; i++)
      r.u8[i] = (uint8_t)(a->u8[i] - b->u8[i]);
    break;
  case 114:  // i8x16.sub_sat_s
    for (int i = 0; i < 16; i++)
      r.i8[i] = satI8((int32_t)a->i8[i] - (int32_t)b->i8[i]);
    break;
  case 115:  // i8x16.sub_sat_u
    for (int i = 0; i < 16; i++)
      r.u8[i] = satU8((int32_t)a->u8[i] - (int32_t)b->u8[i]);
    break;
  case 118:  // i8x16.min_s
    for (int i = 0; i < 16; i++)
      r.i8[i] = std::min(a->i8[i], b->i8[i]);
    break;
  case 119:  // i8x16.min_u
    for (int i = 0; i < 16; i++)
      r.u8[i] = std::min(a->u8[i], b->u8[i]);
    break;
  case 120:  // i8x16.max_s
    for (int i = 0; i < 16; i++)
      r.i8[i] = std::max(a->i8[i], b->i8[i]);
    break;
  case 121:  // i8x16.max_u
    for (int i = 0; i < 16; i++)
      r.u8[i] = std::max(a->u8[i], b->u8[i]);
    break;
  case 123:  // i8x16.avgr_u
    for (int i = 0; i < 16; i++)
      r.u8[i] = (uint8_t)(((uint32_t)a->u8[i] + (uint32_t)b->u8[i] + 1u) >> 1);
    break;

  // i16x8 q15mulr, narrow, add, sub, mul, min, max, avgr, extmul
  case 130:  // i16x8.q15mulr_sat_s
  case 273:  // i16x8.relaxed_q15mulr_s
    for (int i = 0; i < 8; i++)
      r.i16[i] = satI16(((int32_t)a->i16[i] * (int32_t)b->i16[i] + 0x4000) >> 15);
    break;
  case 133:  // i16x8.narrow_i32x4_s
    for (int i = 0; i < 4; i++) {
      r.i16[i] = satI16(a->i32[i]);
      r.i16[4 + i] = satI16(b->i32[i]);
    }
    break;
  case 134:  // i16x8.narrow_i32x4_u
    for (int i = 0; i < 4; i++) {
      r.u16[i] = satU16(a->i32[i]);
      r.u16[4 + i] = satU16(b->i32[i]);
    }
    break;
  case 142:  // i16x8.add
    for (int i = 0; i < 8; i++)
      r.u16[i] = (uint16_t)(a->u16[i] + b->u16[i]);
    break;
  case 143:  // i16x8.add_sat_s
    for (int i = 0; i < 8; i++)
      r.i16[i] = satI16((int32_t)a->i16[i] + (int32_t)b->i16[i]);
    break;
  case 144:  // i16x8.add_sat_u
    for (int i = 0; i < 8; i++)
      r.u16[i] = satU16((int32_t)a->u16[i] + (int32_t)b->u16[i]);
    break;
  case 145:  // i16x8.sub
    for (int i = 0; i < 8; i++)
      r.u16[i] = (uint16_t)(a->u16[i] - b->u16[i]);
    break;
  case 146:  // i16x8.sub_sat_s
    for (int i = 0; i < 8; i++)
      r.i16[i] = satI16((int32_t)a->i16[i] - (int32_t)b->i16[i]);
    break;
  case 147:  // i16x8.sub_sat_u
    for (int i = 0; i < 8; i++)
      r.u16[i] = satU16((int32_t)a->u16[i] - (int32_t)b->u16[i]);
    break;
  case 149:  // i16x8.mul
    for (int i = 0; i < 8; i++)
      r.u16[i] = (uint16_t)(a->u16[i] * b->u16[i]);
    break;
  case 150:  // i16x8.min_s
    for (int i = 0; i < 8; i++)
      r.i16[i] = std::min(a->i16[i], b->i16[i]);
    break;
  case 151:  // i16x8.min_u
    for (int i = 0; i < 8; i++)
      r.u16[i] = std::min(a->u16[i], b->u16[i]);
    break;
  case 152:  // i16x8.max_s
    for (int i = 0; i < 8; i++)
      r.i16[i] = std::max(a->i16[i], b->i16[i]);
    break;
  case 153:  // i16x8.max_u
    for (int i = 0; i < 8; i++)
      r.u16[i] = std::max(a->u16[i], b->u16[i]);
    break;
  case 155:  // i16x8.avgr_u
    for (int i = 0; i < 8; i++)
      r.u16[i] = (uint16_t)(((uint32_t)a->u16[i] + (uint32_t)b->u16[i] + 1u) >> 1);
    break;
  case 156:  // i16x8.extmul_low_i8x16_s
    for (int i = 0; i < 8; i++)
      r.i16[i] = (int16_t)((int32_t)a->i8[i] * (int32_t)b->i8[i]);
    break;
  case 157:  // i16x8.extmul_high_i8x16_s
    for (int i = 0; i < 8; i++)
      r.i16[i] = (int16_t)((int32_t)a->i8[8 + i] * (int32_t)b->i8[8 + i]);
    break;
  case 158:  // i16x8.extmul_low_i8x16_u
    for (int i = 0; i < 8; i++)
      r.u16[i] = (uint16_t)((uint32_t)a->u8[i] * (uint32_t)b->u8[i]);
    break;
  case 159:  // i16x8.extmul_high_i8x16_u
    for (int i = 0; i < 8; i++)
      r.u16[i] = (uint16_t)((uint32_t)a->u8[8 + i] * (uint32_t)b->u8[8 + i]);
    break;

  // i32x4 add, sub, mul, min, max, dot, extmul
  case 174:  // i32x4.add
    for (int i = 0; i < 4; i++)
      r.u32[i] = a->u32[i] + b->u32[i];
    break;
  case 177:  // i32x4.sub
    for (int i = 0; i < 4; i++)
      r.u32[i] = a->u32[i] - b->u32[i];
    break;
  case 181:  // i32x4.mul
    for (int i = 0; i < 4; i++)
      r.u32[i] = a->u32[i] * b->u32[i];
    break;
  case 182:  // i32x4.min_s
    for (int i = 0; i < 4; i++)
      r.i32[i] = std::min(a->i32[i], b->i32[i]);
    break;
  case 183:  // i32x4.min_u
    for (int i = 0; i < 4; i++)
      r.u32[i] = std::min(a->u32[i], b->u32[i]);
    break;
  case 184:  // i32x4.max_s
    for (int i = 0; i < 4; i++)
      r.i32[i] = std::max(a->i32[i], b->i32[i]);
    break;
  case 185:  // i32x4.max_u
    for (int i = 0; i < 4; i++)
      r.u32[i] = std::max(a->u32[i], b->u32[i]);
    break;
  case 186:  // i32x4.dot_i16x8_s
    for (int i = 0; i < 4; i++) {
      uint32_t p0 = (uint32_t)((int32_t)a->i16[2 * i] * (int32_t)b->i16[2 * i]);
      uint32_t p1 = (uint32_t)((int32_t)a->i16[2 * i + 1] * (int32_t)b->i16[2 * i + 1]);
      r.u32[i] = p0 + p1;
    }
    break;
  case 188:  // i32x4.extmul_low_i16x8_s
    for (int i = 0; i < 4; i++)
      r.i32[i] = (int32_t)a->i16[i] * (int32_t)b->i16[i];
    break;
  case 189:  // i32x4.extmul_high_i16x8_s
    for (int i = 0; i < 4; i++)
      r.i32[i] = (int32_t)a->i16[4 + i] * (int32_t)b->i16[4 + i];
    break;
  case 190:  // i32x4.extmul_low_i16x8_u
    for (int i = 0; i < 4; i++)
      r.u32[i] = (uint32_t)a->u16[i] * (uint32_t)b->u16[i];
    break;
  case 191:  // i32x4.extmul_high_i16x8_u
    for (int i = 0; i < 4; i++)
      r.u32[i] = (uint32_t)a->u16[4 + i] * (uint32_t)b->u16[4 + i];
    break;

  // i64x2 add, sub, mul, comparisons, extmul
  case 206:  // i64x2.add
    for (int i = 0; i < 2; i++)
      r.u64[i] = a->u64[i] + b->u64[i];
    break;
  case 209:  // i64x2.sub
    for (int i = 0; i < 2; i++)
      r.u64[i] = a->u64[i] - b->u64[i];
    break;
  case 213:  // i64x2.mul
    for (int i = 0; i < 2; i++)
      r.u64[i] = a->u64[i] * b->u64[i];
    break;
  case 214:  // i64x2.eq
    for (int i = 0; i < 2; i++)
      r.u64[i] = a->u64[i] == b->u64[i] ? 0xFFFFFFFFFFFFFFFFull : 0ull;
    break;
  case 215:  // i64x2.ne
    for (int i = 0; i < 2; i++)
      r.u64[i] = a->u64[i] != b->u64[i] ? 0xFFFFFFFFFFFFFFFFull : 0ull;
    break;
  case 216:  // i64x2.lt_s
    for (int i = 0; i < 2; i++)
      r.u64[i] = a->i64[i] < b->i64[i] ? 0xFFFFFFFFFFFFFFFFull : 0ull;
    break;
  case 217:  // i64x2.gt_s
    for (int i = 0; i < 2; i++)
      r.u64[i] = a->i64[i] > b->i64[i] ? 0xFFFFFFFFFFFFFFFFull : 0ull;
    break;
  case 218:  // i64x2.le_s
    for (int i = 0; i < 2; i++)
      r.u64[i] = a->i64[i] <= b->i64[i] ? 0xFFFFFFFFFFFFFFFFull : 0ull;
    break;
  case 219:  // i64x2.ge_s
    for (int i = 0; i < 2; i++)
      r.u64[i] = a->i64[i] >= b->i64[i] ? 0xFFFFFFFFFFFFFFFFull : 0ull;
    break;
  case 220:  // i64x2.extmul_low_i32x4_s
    for (int i = 0; i < 2; i++)
      r.i64[i] = (int64_t)a->i32[i] * (int64_t)b->i32[i];
    break;
  case 221:  // i64x2.extmul_high_i32x4_s
    for (int i = 0; i < 2; i++)
      r.i64[i] = (int64_t)a->i32[2 + i] * (int64_t)b->i32[2 + i];
    break;
  case 222:  // i64x2.extmul_low_i32x4_u
    for (int i = 0; i < 2; i++)
      r.u64[i] = (uint64_t)a->u32[i] * (uint64_t)b->u32[i];
    break;
  case 223:  // i64x2.extmul_high_i32x4_u
    for (int i = 0; i < 2; i++)
      r.u64[i] = (uint64_t)a->u32[2 + i] * (uint64_t)b->u32[2 + i];
    break;

  // f32x4 arithmetic (228..235)
  case 228:  // f32x4.add
    for (int i = 0; i < 4; i++)
      r.f32[i] = a->f32[i] + b->f32[i];
    break;
  case 229:  // f32x4.sub
    for (int i = 0; i < 4; i++)
      r.f32[i] = a->f32[i] - b->f32[i];
    break;
  case 230:  // f32x4.mul
    for (int i = 0; i < 4; i++)
      r.f32[i] = a->f32[i] * b->f32[i];
    break;
  case 231:  // f32x4.div
    for (int i = 0; i < 4; i++)
      r.f32[i] = a->f32[i] / b->f32[i];
    break;
  case 232:  // f32x4.min
    for (int i = 0; i < 4; i++)
      r.f32[i] = wasmF32Min(a->f32[i], b->f32[i]);
    break;
  case 233:  // f32x4.max
    for (int i = 0; i < 4; i++)
      r.f32[i] = wasmF32Max(a->f32[i], b->f32[i]);
    break;
  case 234:  // f32x4.pmin
    for (int i = 0; i < 4; i++)
      r.f32[i] = b->f32[i] < a->f32[i] ? b->f32[i] : a->f32[i];
    break;
  case 235:  // f32x4.pmax
    for (int i = 0; i < 4; i++)
      r.f32[i] = a->f32[i] < b->f32[i] ? b->f32[i] : a->f32[i];
    break;

  // f64x2 arithmetic (240..247)
  case 240:  // f64x2.add
    for (int i = 0; i < 2; i++)
      r.f64[i] = a->f64[i] + b->f64[i];
    break;
  case 241:  // f64x2.sub
    for (int i = 0; i < 2; i++)
      r.f64[i] = a->f64[i] - b->f64[i];
    break;
  case 242:  // f64x2.mul
    for (int i = 0; i < 2; i++)
      r.f64[i] = a->f64[i] * b->f64[i];
    break;
  case 243:  // f64x2.div
    for (int i = 0; i < 2; i++)
      r.f64[i] = a->f64[i] / b->f64[i];
    break;
  case 244:  // f64x2.min
    for (int i = 0; i < 2; i++)
      r.f64[i] = wasmF64Min(a->f64[i], b->f64[i]);
    break;
  case 245:  // f64x2.max
    for (int i = 0; i < 2; i++)
      r.f64[i] = wasmF64Max(a->f64[i], b->f64[i]);
    break;
  case 246:  // f64x2.pmin
    for (int i = 0; i < 2; i++)
      r.f64[i] = b->f64[i] < a->f64[i] ? b->f64[i] : a->f64[i];
    break;
  case 247:  // f64x2.pmax
    for (int i = 0; i < 2; i++)
      r.f64[i] = a->f64[i] < b->f64[i] ? b->f64[i] : a->f64[i];
    break;

  // Relaxed SIMD binary ops (269..272, 274)
  case 269:  // f32x4.relaxed_min
    for (int i = 0; i < 4; i++)
      r.f32[i] = a->f32[i] < b->f32[i] ? a->f32[i] : b->f32[i];
    break;
  case 270:  // f32x4.relaxed_max
    for (int i = 0; i < 4; i++)
      r.f32[i] = a->f32[i] > b->f32[i] ? a->f32[i] : b->f32[i];
    break;
  case 271:  // f64x2.relaxed_min
    for (int i = 0; i < 2; i++)
      r.f64[i] = a->f64[i] < b->f64[i] ? a->f64[i] : b->f64[i];
    break;
  case 272:  // f64x2.relaxed_max
    for (int i = 0; i < 2; i++)
      r.f64[i] = a->f64[i] > b->f64[i] ? a->f64[i] : b->f64[i];
    break;
  case 274:  // i16x8.relaxed_dot_i8x16_i7x16_s
    for (int i = 0; i < 8; i++)
      r.i16[i] = (int16_t)((int32_t)a->i8[2 * i] * (int32_t)b->i8[2 * i] +
                           (int32_t)a->i8[2 * i + 1] * (int32_t)b->i8[2 * i + 1]);
    break;

  default: break;
  }
  *dst = r;
}

void rivr_wasm_simd_ternop(uint32_t subop, V128* dst, const V128* a, const V128* b, const V128* c) {
  V128 r;
  switch (subop) {
  case 82:  // v128.bitselect
    r.u64[0] = (a->u64[0] & c->u64[0]) | (b->u64[0] & ~c->u64[0]);
    r.u64[1] = (a->u64[1] & c->u64[1]) | (b->u64[1] & ~c->u64[1]);
    break;
  case 261:  // f32x4.relaxed_madd
    for (int i = 0; i < 4; i++)
      r.f32[i] = std::fmaf(a->f32[i], b->f32[i], c->f32[i]);
    break;
  case 262:  // f32x4.relaxed_nmadd
    for (int i = 0; i < 4; i++)
      r.f32[i] = std::fmaf(-a->f32[i], b->f32[i], c->f32[i]);
    break;
  case 263:  // f64x2.relaxed_madd
    for (int i = 0; i < 2; i++)
      r.f64[i] = std::fma(a->f64[i], b->f64[i], c->f64[i]);
    break;
  case 264:  // f64x2.relaxed_nmadd
    for (int i = 0; i < 2; i++)
      r.f64[i] = std::fma(-a->f64[i], b->f64[i], c->f64[i]);
    break;
  case 265:  // i8x16.relaxed_laneselect
    for (int i = 0; i < 16; i++)
      r.u8[i] = (c->i8[i] < 0) ? a->u8[i] : b->u8[i];
    break;
  case 266:  // i16x8.relaxed_laneselect
    for (int i = 0; i < 8; i++)
      r.u16[i] = (c->i16[i] < 0) ? a->u16[i] : b->u16[i];
    break;
  case 267:  // i32x4.relaxed_laneselect
    for (int i = 0; i < 4; i++)
      r.u32[i] = (c->i32[i] < 0) ? a->u32[i] : b->u32[i];
    break;
  case 268:  // i64x2.relaxed_laneselect
    for (int i = 0; i < 2; i++)
      r.u64[i] = (c->i64[i] < 0) ? a->u64[i] : b->u64[i];
    break;
  case 275:  // i32x4.relaxed_dot_i8x16_i7x16_add_s
    for (int i = 0; i < 4; i++) {
      int32_t sum = (int32_t)a->i8[4 * i] * (int32_t)b->i8[4 * i] +
                    (int32_t)a->i8[4 * i + 1] * (int32_t)b->i8[4 * i + 1] +
                    (int32_t)a->i8[4 * i + 2] * (int32_t)b->i8[4 * i + 2] +
                    (int32_t)a->i8[4 * i + 3] * (int32_t)b->i8[4 * i + 3];
      r.u32[i] = c->u32[i] + (uint32_t)sum;
    }
    break;
  default: break;
  }
  *dst = r;
}

void rivr_wasm_simd_shift(uint32_t subop, V128* dst, const V128* a, uint32_t s) {
  V128 r;
  switch (subop) {
  case 107: {  // i8x16.shl
    uint32_t sh = s & 7u;
    for (int i = 0; i < 16; i++)
      r.u8[i] = (uint8_t)(a->u8[i] << sh);
    break;
  }
  case 108: {  // i8x16.shr_s
    uint32_t sh = s & 7u;
    for (int i = 0; i < 16; i++)
      r.i8[i] = (int8_t)(a->i8[i] >> sh);
    break;
  }
  case 109: {  // i8x16.shr_u
    uint32_t sh = s & 7u;
    for (int i = 0; i < 16; i++)
      r.u8[i] = (uint8_t)(a->u8[i] >> sh);
    break;
  }
  case 139: {  // i16x8.shl
    uint32_t sh = s & 15u;
    for (int i = 0; i < 8; i++)
      r.u16[i] = (uint16_t)(a->u16[i] << sh);
    break;
  }
  case 140: {  // i16x8.shr_s
    uint32_t sh = s & 15u;
    for (int i = 0; i < 8; i++)
      r.i16[i] = (int16_t)(a->i16[i] >> sh);
    break;
  }
  case 141: {  // i16x8.shr_u
    uint32_t sh = s & 15u;
    for (int i = 0; i < 8; i++)
      r.u16[i] = (uint16_t)(a->u16[i] >> sh);
    break;
  }
  case 171: {  // i32x4.shl
    uint32_t sh = s & 31u;
    for (int i = 0; i < 4; i++)
      r.u32[i] = a->u32[i] << sh;
    break;
  }
  case 172: {  // i32x4.shr_s
    uint32_t sh = s & 31u;
    for (int i = 0; i < 4; i++)
      r.i32[i] = a->i32[i] >> sh;
    break;
  }
  case 173: {  // i32x4.shr_u
    uint32_t sh = s & 31u;
    for (int i = 0; i < 4; i++)
      r.u32[i] = a->u32[i] >> sh;
    break;
  }
  case 203: {  // i64x2.shl
    uint32_t sh = s & 63u;
    for (int i = 0; i < 2; i++)
      r.u64[i] = a->u64[i] << sh;
    break;
  }
  case 204: {  // i64x2.shr_s
    uint32_t sh = s & 63u;
    for (int i = 0; i < 2; i++)
      r.i64[i] = a->i64[i] >> sh;
    break;
  }
  case 205: {  // i64x2.shr_u
    uint32_t sh = s & 63u;
    for (int i = 0; i < 2; i++)
      r.u64[i] = a->u64[i] >> sh;
    break;
  }
  default: break;
  }
  *dst = r;
}

void rivr_wasm_simd_shuffle(V128* dst, const V128* a, const V128* b, uint64_t lanesLo, uint64_t lanesHi) {
  V128 r;
  for (int i = 0; i < 16; i++) {
    uint8_t idx = (i < 8) ? (uint8_t)(lanesLo >> (8 * i)) : (uint8_t)(lanesHi >> (8 * (i - 8)));
    if (idx < 16)
      r.u8[i] = a->u8[idx];
    else if (idx < 32)
      r.u8[i] = b->u8[idx - 16];
    else
      r.u8[i] = 0;
  }
  *dst = r;
}

uint64_t rivr_wasm_simd_to_scalar(uint32_t subop, const V128* a) {
  switch (subop) {
  case 83:  // v128.any_true
    return (a->u64[0] | a->u64[1]) != 0 ? 1u : 0u;
  case 99:  // i8x16.all_true
    for (int i = 0; i < 16; i++)
      if (a->u8[i] == 0)
        return 0u;
    return 1u;
  case 100: {  // i8x16.bitmask
    uint32_t m = 0;
    for (int i = 0; i < 16; i++)
      m |= (uint32_t)(a->u8[i] >> 7) << i;
    return m;
  }
  case 131:  // i16x8.all_true
    for (int i = 0; i < 8; i++)
      if (a->u16[i] == 0)
        return 0u;
    return 1u;
  case 132: {  // i16x8.bitmask
    uint32_t m = 0;
    for (int i = 0; i < 8; i++)
      m |= (uint32_t)(a->u16[i] >> 15) << i;
    return m;
  }
  case 163:  // i32x4.all_true
    for (int i = 0; i < 4; i++)
      if (a->u32[i] == 0)
        return 0u;
    return 1u;
  case 164: {  // i32x4.bitmask
    uint32_t m = 0;
    for (int i = 0; i < 4; i++)
      m |= (a->u32[i] >> 31) << i;
    return m;
  }
  case 195:  // i64x2.all_true
    return (a->u64[0] != 0 && a->u64[1] != 0) ? 1u : 0u;
  case 196:  // i64x2.bitmask
    return (uint32_t)((a->u64[0] >> 63) | ((a->u64[1] >> 63) << 1));
  default: return 0u;
  }
}

void rivr_wasm_simd_load_ext(WasmCtx* ctx, uint32_t memIdx, uint32_t subop, uint64_t addr, V128* dst) {
  V128 r;
  switch (subop) {
  case 0: {  // v128.load
    uint8_t* ptr = checkMemBounds(ctx, memIdx, addr, 16);
    std::memcpy(r.u8, ptr, 16);
    break;
  }
  case 1: {  // v128.load8x8_s
    uint8_t* ptr = checkMemBounds(ctx, memIdx, addr, 8);
    int8_t tmp[8];
    std::memcpy(tmp, ptr, 8);
    for (int i = 0; i < 8; i++)
      r.i16[i] = (int16_t)tmp[i];
    break;
  }
  case 2: {  // v128.load8x8_u
    uint8_t* ptr = checkMemBounds(ctx, memIdx, addr, 8);
    uint8_t tmp[8];
    std::memcpy(tmp, ptr, 8);
    for (int i = 0; i < 8; i++)
      r.u16[i] = (uint16_t)tmp[i];
    break;
  }
  case 3: {  // v128.load16x4_s
    uint8_t* ptr = checkMemBounds(ctx, memIdx, addr, 8);
    int16_t tmp[4];
    std::memcpy(tmp, ptr, 8);
    for (int i = 0; i < 4; i++)
      r.i32[i] = (int32_t)tmp[i];
    break;
  }
  case 4: {  // v128.load16x4_u
    uint8_t* ptr = checkMemBounds(ctx, memIdx, addr, 8);
    uint16_t tmp[4];
    std::memcpy(tmp, ptr, 8);
    for (int i = 0; i < 4; i++)
      r.u32[i] = (uint32_t)tmp[i];
    break;
  }
  case 5: {  // v128.load32x2_s
    uint8_t* ptr = checkMemBounds(ctx, memIdx, addr, 8);
    int32_t tmp[2];
    std::memcpy(tmp, ptr, 8);
    for (int i = 0; i < 2; i++)
      r.i64[i] = (int64_t)tmp[i];
    break;
  }
  case 6: {  // v128.load32x2_u
    uint8_t* ptr = checkMemBounds(ctx, memIdx, addr, 8);
    uint32_t tmp[2];
    std::memcpy(tmp, ptr, 8);
    for (int i = 0; i < 2; i++)
      r.u64[i] = (uint64_t)tmp[i];
    break;
  }
  case 7: {  // v128.load8_splat
    uint8_t* ptr = checkMemBounds(ctx, memIdx, addr, 1);
    std::memset(r.u8, *ptr, 16);
    break;
  }
  case 8: {  // v128.load16_splat
    uint8_t* ptr = checkMemBounds(ctx, memIdx, addr, 2);
    uint16_t v = 0;
    std::memcpy(&v, ptr, 2);
    for (int i = 0; i < 8; i++)
      r.u16[i] = v;
    break;
  }
  case 9: {  // v128.load32_splat
    uint8_t* ptr = checkMemBounds(ctx, memIdx, addr, 4);
    uint32_t v = 0;
    std::memcpy(&v, ptr, 4);
    for (int i = 0; i < 4; i++)
      r.u32[i] = v;
    break;
  }
  case 10: {  // v128.load64_splat
    uint8_t* ptr = checkMemBounds(ctx, memIdx, addr, 8);
    uint64_t v = 0;
    std::memcpy(&v, ptr, 8);
    r.u64[0] = v;
    r.u64[1] = v;
    break;
  }
  case 92: {  // v128.load32_zero
    uint8_t* ptr = checkMemBounds(ctx, memIdx, addr, 4);
    std::memcpy(&r.u32[0], ptr, 4);
    break;
  }
  case 93: {  // v128.load64_zero
    uint8_t* ptr = checkMemBounds(ctx, memIdx, addr, 8);
    std::memcpy(&r.u64[0], ptr, 8);
    break;
  }
  default: rivr_wasm_trap(ctx, TRAP_UNREACHABLE); break;
  }
  *dst = r;
}

void rivr_wasm_simd_load_lane(WasmCtx* ctx, uint32_t memIdx, uint32_t subop, uint64_t addr, const V128* src,
                              uint32_t lane, V128* dst) {
  V128 r = *src;
  switch (subop) {
  case 84: {  // v128.load8_lane
    uint8_t* ptr = checkMemBounds(ctx, memIdx, addr, 1);
    if (lane < 16)
      r.u8[lane] = *ptr;
    break;
  }
  case 85: {  // v128.load16_lane
    uint8_t* ptr = checkMemBounds(ctx, memIdx, addr, 2);
    if (lane < 8)
      std::memcpy(&r.u16[lane], ptr, 2);
    break;
  }
  case 86: {  // v128.load32_lane
    uint8_t* ptr = checkMemBounds(ctx, memIdx, addr, 4);
    if (lane < 4)
      std::memcpy(&r.u32[lane], ptr, 4);
    break;
  }
  case 87: {  // v128.load64_lane
    uint8_t* ptr = checkMemBounds(ctx, memIdx, addr, 8);
    if (lane < 2)
      std::memcpy(&r.u64[lane], ptr, 8);
    break;
  }
  default: rivr_wasm_trap(ctx, TRAP_UNREACHABLE); break;
  }
  *dst = r;
}

void rivr_wasm_simd_store_lane(WasmCtx* ctx, uint32_t memIdx, uint32_t subop, uint64_t addr, const V128* src,
                               uint32_t lane) {
  switch (subop) {
  case 88: {  // v128.store8_lane
    uint8_t* ptr = checkMemBounds(ctx, memIdx, addr, 1);
    if (lane < 16)
      *ptr = src->u8[lane];
    break;
  }
  case 89: {  // v128.store16_lane
    uint8_t* ptr = checkMemBounds(ctx, memIdx, addr, 2);
    if (lane < 8)
      std::memcpy(ptr, &src->u16[lane], 2);
    break;
  }
  case 90: {  // v128.store32_lane
    uint8_t* ptr = checkMemBounds(ctx, memIdx, addr, 4);
    if (lane < 4)
      std::memcpy(ptr, &src->u32[lane], 4);
    break;
  }
  case 91: {  // v128.store64_lane
    uint8_t* ptr = checkMemBounds(ctx, memIdx, addr, 8);
    if (lane < 2)
      std::memcpy(ptr, &src->u64[lane], 8);
    break;
  }
  default: rivr_wasm_trap(ctx, TRAP_UNREACHABLE); break;
  }
}

}  // extern "C"

}  // namespace rivr_wasm
