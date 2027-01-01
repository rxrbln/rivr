// rivr - C/C++ front end (what cAsmStmt offers the encoders of assembler text)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "parse_priv.h"

namespace rivr_c {

// an operand of the statement, as its template names it: %N, %[name], %cN
struct AsmRef {
  enum K : u8 { Reg,
                Imm,
                Mem } k = Reg;
  u32 phys = 0;  // Reg: the register, Mem: the one that holds the address
  i64 imm = 0;
  char mod = 0;  // the modifier letter
};

// an x86 operand: a register (hardware number, bytes; high byte %ah..%bh or a
// byte register that needs REX), an immediate, memory disp(base,index,scale),
// %st(reg)
struct X86Op {
  enum K : u8 { None,
                Reg,
                Mem,
                Imm,
                Vec,
                St } k = None;
  u32 reg = 0, width = 0, scale = 1, aw = 0;
  bool hi8 = false, rex8 = false;
  u8 seg = 0;  // Mem: the prefix of its segment
  i32 base = -1, index = -1;
  i64 imm = 0;  // Imm: the value, Mem: the displacement
};

// a vector instruction: its prefix, opcode and operands, vex: the further source, 16 for ymm
struct SseCode {
  u32 w = 4, opc = 0, nimm = 0;
  u8 legacy = 0;
  i32 vex = -1;
  X86Op reg, rm;
  i64 imm = 0;
};
enum SseMatch : u8 { SSE_UNKNOWN,
                     SSE_OPERANDS,  // none with these
                     SSE_FOUND };
SseMatch asmSse(std::string_view mn, const Vec<X86Op>& ops, bool x64, SseCode& c);
// an x87 instruction; stack: it reads or changes registers of the x87
SseMatch asmX87(std::string_view mn, const Vec<X86Op>& ops, SseCode& c, bool& stack);

// fields for the distance to a label, relative to where they stand
enum AsmField : u8 { X86_REL32,
                     A64_IMM26,
                     A64_IMM19,
                     A64_IMM14,
                     A64_ADR,
                     RV_J,
                     RV_B,
                     PPC_LI,
                     PPC_BD,
                     M68K_D16,
                     M68K_D8,
                     BFIN_J12,
                     BFIN_J24,
                     BFIN_B10,
                     BFIN_LOOP,
                     BFIN_LOOPEND,
                     ASM_FIELDS };

// the place of s in a list of names separated by spaces, -1 if it is not there
RIVR_NOINLINE inline i32 nthName(std::string_view names, std::string_view s) {
  i32 k = 0;
  for (size_t p = 0, e; p < names.size(); p = e + 1, k++) {
    e = std::min(names.find(' ', p), names.size());
    if (names.substr(p, e - p) == s && s != ".")
      return k;
  }
  return -1;
}

// one line of a template
struct AsmText {
  const Target& T;
  bool basic;     // without operands: registers are %name instead of %%name
  bool function;  // in a function, whose return address stays
  std::string_view line, mn;
  Vec<std::string_view> args;
  u32 ext;  // the target's extensions, for which .chip has others

  AsmText(const Target& t, bool b, bool f) : T(t), basic(b), function(f), ext(t.ext) {}
  virtual void emit(u32 v, u32 bytes) = 0;  // in the target's byte order
  virtual bool ref(std::string_view s, AsmRef& r) = 0;
  virtual bool number(std::string_view s, i64& v) = 0;
  // the field of the last bytes emitted reaches the label to
  virtual void jump(std::string_view to, AsmField f, u32 bytes) = 0;
  virtual void bad(const char* what, std::string_view s) = 0;

  // a constant: numbers, immediate operands and operators as GNU as binds
  // them: * / << >> before | & ^, those before + -
  i64 constant(std::string_view s, u32 depth = 0) {
    if (depth > 64)
      bad("constant expression nested too deeply", s);
    AsmRef r;
    i64 v;
    if (number(s, v))
      return v;
    for (std::string_view ops : {"+-", "|&^", "*/<>"}) {
      u32 open = 0;
      for (size_t i = s.size(); i-- > 1;) {
        open += s[i] == ')';
        open -= s[i] == '(';
        if (open || ops.find(s[i]) == ops.npos)
          continue;
        const char c = s[i];
        const bool shift = c == '<' || c == '>';
        const std::string_view left = asmTrim(s.substr(0, i - shift));
        // (an operator before it: a sign)
        if ((shift && s[i - 1] != c) || left.empty() || std::string_view("+-|&^*/<>~(").find(left.back()) != std::string_view::npos)
          continue;
        const u64 a = (u64)constant(left, depth + 1), b = (u64)constant(asmTrim(s.substr(i + 1)), depth + 1);
        if ((c == '/' && (!b || ((i64)a == INT64_MIN && b == ~0ull))) || (shift && b > 63))
          bad("not a constant", s);
        return (i64)(c == '+'   ? a + b
                     : c == '-' ? a - b
                     : c == '|' ? a | b
                     : c == '&' ? a & b
                     : c == '^' ? a ^ b
                     : c == '*' ? a * b
                     : c == '/' ? (u64)((i64)a / (i64)b)
                     : c == '<' ? a << b
                                : a >> b);
      }
    }
    if (s.size() > 1 && (s[0] == '-' || s[0] == '~')) {
      const u64 a = (u64)constant(asmTrim(s.substr(1)), depth + 1);
      return (i64)(s[0] == '-' ? 0 - a : ~a);
    }
    if (s.size() > 2 && s[0] == '(' && s.back() == ')')
      return constant(asmTrim(s.substr(1, s.size() - 2)), depth + 1);
    if (!ref(s, r) || r.k != AsmRef::Imm)
      bad("not a constant", s);
    return r.imm;
  }
  i64 constant(std::string_view s, i64 lo, i64 hi) {
    const i64 v = constant(s);
    if (v < lo || v > hi)
      bad("constant out of range", s);
    return v;
  }
  static std::string_view asmTrim(std::string_view s) {
    const size_t a = s.find_first_not_of(" \t\r\n");
    return a == std::string_view::npos ? std::string_view() : s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
  }
  // the name of a register without its %, empty if s is none
  std::string_view regName(std::string_view s) const {
    const size_t n = basic ? 1 : 2;
    return s.size() > n && s.substr(0, n) == std::string_view("%%", n) ? s.substr(n) : std::string_view();
  }

protected:
  ~AsmText() = default;
};

// encode the line; false: no instruction of that name
bool asmA64(AsmText& t);
bool asmBfin(AsmText& t);
bool asmPpc(AsmText& t);
bool asmM68k(AsmText& t);
bool asmRiscv(AsmText& t);
// the opcode of the RISC-V instruction rd, rs1[, rs2] of a name with _ for its dots
bool riscvOp(std::string_view name, bool w64, u32& op, u32& sources, u32& last);

}  // namespace rivr_c
