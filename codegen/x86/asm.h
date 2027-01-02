// rivr - Assembler of x86-64 for the compilers that write machine code in one pass
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <algorithm>
#include <cpuid.h>
#include <cstdint>
#include <cstring>
#include <vector>

namespace rivr_x86 {

enum Reg : uint8_t { RAX,
                     RCX,
                     RDX,
                     RBX,
                     RSP,
                     RBP,
                     RSI,
                     RDI,
                     R8,
                     R9,
                     R10,
                     R11,
                     R12,
                     R13,
                     R14,
                     R15,
                     XMM0,
                     XMM8 = XMM0 + 8,
                     XMM14 = XMM0 + 14,
                     XMM15,
                     NO_REG = 0xFF };
constexpr uint32_t bit(uint32_t r) { return 1u << r; }
constexpr bool isXmm(uint32_t r) { return r >= XMM0; }

// Condition codes of the instruction set, and equality of floats, where NaN sets the parity flag as well
enum Cond : uint8_t { CC_O,
                      CC_NO,
                      CC_B,
                      CC_AE,
                      CC_E,
                      CC_NE,
                      CC_BE,
                      CC_A,
                      CC_S,
                      CC_NS,
                      CC_P,
                      CC_NP,
                      CC_L,
                      CC_GE,
                      CC_LE,
                      CC_G,
                      CC_FEQ,
                      CC_FNE };
constexpr Cond inverse(Cond c) { return (Cond)(c ^ 1); }
constexpr Cond swapped(Cond c) {  // for exchanged operands
  switch (c) {
  case CC_B: return CC_A;
  case CC_A: return CC_B;
  case CC_AE: return CC_BE;
  case CC_BE: return CC_AE;
  case CC_L: return CC_G;
  case CC_G: return CC_L;
  case CC_GE: return CC_LE;
  case CC_LE: return CC_GE;
  default: return c;
  }
}

enum Alu : uint8_t { ADD = 0,
                     OR = 1,
                     AND = 4,
                     SUB = 5,
                     XOR = 6,
                     CMP = 7 };
enum Shift : uint8_t { ROL = 0,
                       ROR = 1,
                       SHL = 4,
                       SHR = 5,
                       SAR = 7 };

struct Mem {
  uint8_t base = RBP, index = NO_REG, scale = 0;
  int32_t disp = 0;
};

struct Label {
  int32_t pos = -1, last = -1;  // the last jump to it: each has the place of the one before until the label is known
  bool isUsed() const { return last >= 0; }
};

constexpr bool isInt8(int64_t v) { return v == (int8_t)v; }
constexpr bool isInt32(int64_t v) { return v == (int32_t)v; }

struct Features {
  bool sse41 = false, sse42 = false, popcnt = false, lzcnt = false, bmi1 = false, bmi2 = false;
  Features() {
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (__get_cpuid(1, &a, &b, &c, &d)) {
      sse41 = c >> 19 & 1;
      sse42 = c >> 20 & 1;
      popcnt = c >> 23 & 1;
    }
    if (__get_cpuid_count(7, 0, &a, &b, &c, &d)) {
      bmi1 = b >> 3 & 1;
      bmi2 = b >> 8 & 1;
    }
    if (__get_cpuid(0x80000001u, &a, &b, &c, &d))
      lzcnt = c >> 5 & 1;
  }
};
inline const Features& features() {
  static const Features f;
  return f;
}

class Asm {
public:
  std::vector<uint8_t>& out;
  size_t n = 0;

  explicit Asm(std::vector<uint8_t>& o) : out(o) { out.resize(std::max<size_t>(out.capacity(), 256)); }

  void need(size_t bytes) {
    if (out.size() - n < bytes)
      out.resize(std::max(out.size() * 2, n + bytes));
  }
  void byte(uint32_t v) { out[n++] = (uint8_t)v; }
  void word(uint32_t v) { std::memcpy(&out[n], &v, 4), n += 4; }
  void quad(uint64_t v) { std::memcpy(&out[n], &v, 8), n += 8; }
  void setWord(size_t at, uint32_t v) { std::memcpy(&out[at], &v, 4); }

  // Opcodes of up to three bytes: 0x0FA2, 0x0F38F7. w: 64 bits; isByte: registers 4 to 7 are spl to dil only with a prefix
  void op(int w, uint32_t prefix, uint32_t opc, uint32_t reg, uint32_t rm, bool isByte = false) {
    need(32);
    start(w, prefix, opc, reg, 0, rm, isByte);
    byte(0xC0 | (reg & 7) << 3 | (rm & 7));
  }
  void op(int w, uint32_t prefix, uint32_t opc, uint32_t reg, const Mem& m, bool isByte = false) {
    need(32);
    start(w, prefix, opc, reg, m.index == NO_REG ? 0u : m.index, m.base, isByte);
    address(reg, m);
  }
  void alu(int w, Alu a, uint32_t d, uint32_t s) { op(w, 0, a * 8u + 3, d, s); }
  void alu(int w, Alu a, uint32_t d, const Mem& m) { op(w, 0, a * 8u + 3, d, m); }
  template <class RM>
  void aluImm(int w, Alu a, const RM& d, int32_t v) {
    op(w, 0, isInt8(v) ? 0x83 : 0x81, a, d);
    isInt8(v) ? byte((uint32_t)v) : word((uint32_t)v);
  }
  void mov(int w, uint32_t d, uint32_t s) { op(w, 0, 0x8B, d, s); }
  void load(int w, uint32_t d, const Mem& m) { op(w, 0, 0x8B, d, m); }
  void store(int w, const Mem& m, uint32_t s) { op(w, 0, 0x89, s, m); }
  void storeImm(int w, const Mem& m, int32_t v) {
    op(w, 0, 0xC7, 0, m);
    word((uint32_t)v);
  }
  void lea(int w, uint32_t d, const Mem& m) { op(w, 0, 0x8D, d, m); }
  void imm(uint32_t d, uint64_t v) {  // leaves the flags as they are
    need(32);
    if (v <= UINT32_MAX) {
      if (d >= 8)
        byte(0x41);
      byte(0xB8 | (d & 7));
      word((uint32_t)v);
    } else if (isInt32((int64_t)v)) {
      op(1, 0, 0xC7, 0, d);
      word((uint32_t)v);
    } else {
      byte(0x48 | d >> 3);
      byte(0xB8 | (d & 7));
      quad(v);
    }
  }
  void test(int w, uint32_t a, uint32_t b) { op(w, 0, 0x85, a, b); }
  void shiftImm(int w, Shift s, uint32_t d, uint32_t v) {
    op(w, 0, 0xC1, s, d);
    byte(v);
  }
  void push(uint32_t r) {
    need(32);
    if (r >= 8)
      byte(0x41);
    byte(0x50 | (r & 7));
  }
  // Scalar floats; `r` are numbers of Reg
  void fmov(uint32_t d, uint32_t s) { op(0, 0, 0x0F28, d - XMM0, s - XMM0); }
  void fload(bool is64, uint32_t d, const Mem& m) { op(0, is64 ? 0xF2 : 0xF3, 0x0F10, d - XMM0, m); }
  void fstore(bool is64, const Mem& m, uint32_t s) { op(0, is64 ? 0xF2 : 0xF3, 0x0F11, s - XMM0, m); }
  template <class RM>
  void fop(bool is64, uint32_t opc, uint32_t d, const RM& s) { op(0, is64 ? 0xF2 : 0xF3, opc, d - XMM0, s); }
  void toXmm(int w, uint32_t d, uint32_t s) { op(w, 0x66, 0x0F6E, d - XMM0, s); }
  void fromXmm(int w, uint32_t d, uint32_t s) { op(w, 0x66, 0x0F7E, s - XMM0, d); }
  // shlx, shrx, sarx: d = s shifted by `by`
  void shiftx(int w, uint32_t prefix, uint32_t d, uint32_t s, uint32_t by) {
    need(32);
    const uint32_t pp = prefix == 0x66 ? 1 : prefix == 0xF3 ? 2 : 3;
    byte(0xC4);
    byte((d < 8) << 7 | 1 << 6 | (s < 8) << 5 | 2);
    byte((uint32_t)w << 7 | (~by & 15) << 3 | pp);
    byte(0xF7);
    byte(0xC0 | (d & 7) << 3 | (s & 7));
  }

  void jump(Label& l) { branch(0xEB, 0xE9, l); }
  void jump(Cond c, Label& l) {
    if (c == CC_FNE) {
      jump(CC_NE, l);
      jump(CC_P, l);
    } else if (c == CC_FEQ) {
      Label no;
      jump(CC_P, no);
      jump(CC_E, l);
      bind(no);
    } else {
      branch(0x70u | c, 0x0F80u | c, l);
    }
  }
  void bind(Label& l) {
    l.pos = (int32_t)n;
    for (int32_t at = l.last; at >= 0;) {
      int32_t next;
      std::memcpy(&next, &out[(size_t)at], 4);
      setWord((size_t)at, (uint32_t)(l.pos - at - 4));
      at = next;
    }
  }

private:
  void start(int w, uint32_t prefix, uint32_t opc, uint32_t reg, uint32_t index, uint32_t rm, bool isByte) {
    if (prefix)
      byte(prefix);
    const uint32_t rex = 0x40u | (uint32_t)w << 3 | (reg >> 3 & 1) << 2 | (index >> 3 & 1) << 1 | (rm >> 3 & 1);
    if (rex != 0x40 || isByte)
      byte(rex);
    if (opc > 0xFFFF)
      byte(opc >> 16);
    if (opc > 0xFF)
      byte(opc >> 8);
    byte(opc);
  }
  void address(uint32_t reg, const Mem& m) {
    const uint32_t mod = m.disp == 0 && (m.base & 7) != RBP ? 0 : isInt8(m.disp) ? 1 : 2;
    const uint32_t r = (reg & 7) << 3;
    if (m.index != NO_REG || (m.base & 7) == RSP) {
      byte(mod << 6 | r | 4);
      byte((uint32_t)m.scale << 6 | (m.index == NO_REG ? 4u : m.index & 7u) << 3 | (m.base & 7));
    } else {
      byte(mod << 6 | r | (m.base & 7));
    }
    if (mod == 1)
      byte((uint32_t)m.disp);
    else if (mod == 2)
      word((uint32_t)m.disp);
  }
  void branch(uint32_t shortOp, uint32_t longOp, Label& l) {
    need(32);
    if (l.pos >= 0 && isInt8(l.pos - (int64_t)n - 2)) {
      byte(shortOp);
      byte((uint32_t)(l.pos - (int32_t)n - 1));
      return;
    }
    if (longOp > 0xFF)
      byte(longOp >> 8);
    byte(longOp);
    if (l.pos >= 0) {
      word((uint32_t)(l.pos - (int32_t)n - 4));
    } else {
      const int32_t at = (int32_t)n;
      word((uint32_t)l.last);
      l.last = at;
    }
  }
};

}  // namespace rivr_x86
