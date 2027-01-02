// rivr - Reader of the instructions in function bodies, for the compilers of WebAssembly
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include "wasm.h"
#include <cstring>
#include <vector>

namespace rivr_wasm {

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

// One instruction: its opcode, the one behind a prefix, and the first two immediate operands that are indices, or the
// value of i32.const
struct Instr {
  uint8_t op = 0;
  uint32_t sub = 0, a = 0, b = 0;
};

inline bool skipValType(const Module& mod, CodeReader& r) {
  ValType t = ValType::I32;
  return readValType(r, mod.rtts, t);
}
inline bool skipBlockType(const Module& mod, CodeReader& r) {
  if (r.eof())
    return false;
  int64_t v = 0;
  if (r.p[r.pos] == 0x40)
    return r.skip(1);
  return isValTypeByte(r.p[r.pos]) ? skipValType(mod, r) : r.readS33(v);
}

inline bool skipMemArg(const Module& mod, CodeReader& r) {
  uint32_t align = 0, mem = 0, off32 = 0;
  uint64_t off64 = 0;
  if (!r.readU32(align) || ((align & 0x40) && !r.readU32(mem)))
    return false;
  return mod.memIs64(mem) ? r.readU64(off64) : r.readU32(off32);
}

inline bool nextInstr(const Module& mod, CodeReader& r, Instr& in) {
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

inline BodyInfo scanBody(const Module& mod, const FuncBody& fb, uint32_t self) {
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

}  // namespace rivr_wasm
