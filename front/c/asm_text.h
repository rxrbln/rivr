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

// fields for the distance to a label, relative to where they stand
enum AsmField : u8 { X86_REL32,
                     A64_IMM26,
                     A64_IMM19,
                     A64_IMM14,
                     RV_J,
                     RV_B,
                     PPC_LI,
                     PPC_BD,
                     M68K_D16,
                     M68K_D8,
                     ASM_FIELDS };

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

  // a constant: numbers and immediate operands, + and -
  i64 constant(std::string_view s, u32 depth = 0) {
    if (depth > 64)
      bad("constant expression nested too deeply", s);
    AsmRef r;
    i64 v;
    if (number(s, v))
      return v;
    for (size_t i = s.size(); i-- > 1;)
      if (s[i] == '+' || s[i] == '-') {
        const i64 a = constant(asmTrim(s.substr(0, i)), depth + 1), b = constant(asmTrim(s.substr(i + 1)), depth + 1);
        return (i64)(s[i] == '+' ? (u64)a + (u64)b : (u64)a - (u64)b);
      }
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
bool asmPpc(AsmText& t);
bool asmM68k(AsmText& t);

}  // namespace rivr_c
