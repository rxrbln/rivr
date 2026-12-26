// rivr - C/C++ front end (680x0 assembler text, M68000 Family Programmer's
// Reference Manual), in MIT and Motorola syntax
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "asm_text.h"
#include "codegen/m68k/m68k.h"

namespace rivr_c {

namespace {

// an effective address: mode and register as encoded, its extension words
struct Ea {
  u32 mode = 0, reg = 0;
  u16 ext[4] = {};
  u32 n = 0;
  i64 imm = 0;  // #imm: the extension follows the instruction's size
  u32 bits() const { return mode << 3 | reg; }
  bool isD() const { return !mode; }
  bool isA() const { return mode == 1; }
  bool isImm() const { return mode == 7 && reg == 4; }
  bool mem() const { return mode > 1 && !isImm(); }
};

enum Kind : u8 {
  PLAIN,   // no operands
  ARITH,   // ea to Dn, Dn or # to ea, ea to An: add, sub, and, or, eor, cmp
  QUICK,   // #1..8 to ea
  XARITH,  // Dy, Dx or -(Ay), -(Ax)
  MOVE,
  MOVEQ,
  MOVEM,
  MOVEC,
  LEA,
  EA1,   // one operand: jmp, jsr, pea, tas
  EA1S,  // one operand of a size: clr, neg, not, tst
  DREG,  // a data register: swap, ext
  EXG,
  LINK,
  UNLK,
  STOP,  // a word
  TRAP,  // #0..15
  SHIFT,
  BIT,
  MUL,
  DIV,
  DIVL,    // .l with a 32-bit dividend and a remainder
  FIELD,   // ea{offset:width}
  FIELDR,  // the same to a register
  FIELDI,  // from a register: bfins
  CAS,
  FOP,  // floating point: source, fp register
  FTST,
  FMOVE,
  FMOVECR,
  MOVE16,
  CACHE,  // the caches, but for all of them (An)
  MMU,    // (An)
  LPSTOP,
  FMOVEM,
  FSTATE,  // fsave, frestore
  MOVES,
};

const struct {
  const char* mn;
  u16 op;
  Kind k;
  u8 sizes = 0;  // of these a suffix names: bits 0-2 of b, w, l; 3 all of floating point
  u32 ext = 0;   // the CPU that has it first
} insts[] = {
    {"nop", 0x4E71, PLAIN},
    {"rts", 0x4E75, PLAIN},
    {"rte", 0x4E73, PLAIN},
    {"rtr", 0x4E77, PLAIN},
    {"trapv", 0x4E76, PLAIN},
    {"reset", 0x4E70, PLAIN},
    {"illegal", 0x4AFC, PLAIN},
    {"stop", 0x4E72, STOP},
    {"trap", 0x4E40, TRAP},
    {"add", 0xD000, ARITH, 7},
    {"adda", 0xD000, ARITH, 6},
    {"addi", 0xD000, ARITH, 7},
    {"sub", 0x9000, ARITH, 7},
    {"suba", 0x9000, ARITH, 6},
    {"subi", 0x9000, ARITH, 7},
    {"and", 0xC000, ARITH, 7},
    {"andi", 0xC000, ARITH, 7},
    {"or", 0x8000, ARITH, 7},
    {"ori", 0x8000, ARITH, 7},
    {"eor", 0xB100, ARITH, 7},
    {"eori", 0xB100, ARITH, 7},
    {"cmp", 0xB000, ARITH, 7},
    {"cmpa", 0xB000, ARITH, 6},
    {"cmpi", 0xB000, ARITH, 7},
    {"addq", 0x5000, QUICK, 7},
    {"subq", 0x5100, QUICK, 7},
    {"addx", 0xD100, XARITH, 7},
    {"subx", 0x9100, XARITH, 7},
    {"move", 0, MOVE, 7},
    {"movea", 0, MOVE, 6},
    {"moveq", 0x7000, MOVEQ, 4},
    {"movem", 0x4880, MOVEM, 6},
    {"movec", 0x4E7A, MOVEC, 4},
    {"lea", 0x41C0, LEA, 4},
    {"pea", 0x4840, EA1, 4},
    {"jmp", 0x4EC0, EA1},
    {"jsr", 0x4E80, EA1},
    {"tas", 0x4AC0, EA1, 1},
    {"negx", 0x4000, EA1S, 7},
    {"clr", 0x4200, EA1S, 7},
    {"neg", 0x4400, EA1S, 7},
    {"not", 0x4600, EA1S, 7},
    {"tst", 0x4A00, EA1S, 7},
    {"swap", 0x4840, DREG, 2},
    {"ext", 0x4880, DREG, 6},
    {"extb", 0x49C0, DREG, 4},
    {"exg", 0xC100, EXG, 4},
    {"link", 0x4E50, LINK, 6},
    {"unlk", 0x4E58, UNLK},
    {"asr", 0xE000, SHIFT, 7},
    {"asl", 0xE100, SHIFT, 7},
    {"lsr", 0xE008, SHIFT, 7},
    {"lsl", 0xE108, SHIFT, 7},
    {"roxr", 0xE010, SHIFT, 7},
    {"roxl", 0xE110, SHIFT, 7},
    {"ror", 0xE018, SHIFT, 7},
    {"rol", 0xE118, SHIFT, 7},
    {"btst", 0x0000, BIT, 5},
    {"bchg", 0x0040, BIT, 5},
    {"bclr", 0x0080, BIT, 5},
    {"bset", 0x00C0, BIT, 5},
    {"mulu", 0xC0C0, MUL, 6},
    {"muls", 0xC1C0, MUL, 6},
    {"divu", 0x80C0, DIV, 6},
    {"divs", 0x81C0, DIV, 6},
    {"divul", 0x0000, DIVL, 4},
    {"divsl", 0x0800, DIVL, 4},
    {"bftst", 0xE8C0, FIELD},
    {"bfchg", 0xEAC0, FIELD},
    {"bfclr", 0xECC0, FIELD},
    {"bfset", 0xEEC0, FIELD},
    {"bfextu", 0xE9C0, FIELDR},
    {"bfexts", 0xEBC0, FIELDR},
    {"bfffo", 0xEDC0, FIELDR},
    {"bfins", 0xEFC0, FIELDI},
    {"cas", 0x08C0, CAS, 7},
    {"fmove", 0x00, FMOVE, 8},
    {"fmovecr", 0x5C00, FMOVECR, 8},
    {"fmovem", 0, FMOVEM, 8},
    {"fsave", 0xF300, FSTATE},
    {"frestore", 0xF340, FSTATE},
    {"moves", 0x0E00, MOVES, 7, m68k::EXT_020},
    {"fint", 0x01, FOP, 8},
    {"fsinh", 0x02, FOP, 8},
    {"fintrz", 0x03, FOP, 8},
    {"fsqrt", 0x04, FOP, 8},
    {"flognp1", 0x06, FOP, 8},
    {"fetoxm1", 0x08, FOP, 8},
    {"ftanh", 0x09, FOP, 8},
    {"fatan", 0x0A, FOP, 8},
    {"fasin", 0x0C, FOP, 8},
    {"fatanh", 0x0D, FOP, 8},
    {"fsin", 0x0E, FOP, 8},
    {"ftan", 0x0F, FOP, 8},
    {"fetox", 0x10, FOP, 8},
    {"ftwotox", 0x11, FOP, 8},
    {"ftentox", 0x12, FOP, 8},
    {"flogn", 0x14, FOP, 8},
    {"flog10", 0x15, FOP, 8},
    {"flog2", 0x16, FOP, 8},
    {"fabs", 0x18, FOP, 8},
    {"fcosh", 0x19, FOP, 8},
    {"fneg", 0x1A, FOP, 8},
    {"facos", 0x1C, FOP, 8},
    {"fcos", 0x1D, FOP, 8},
    {"fgetexp", 0x1E, FOP, 8},
    {"fgetman", 0x1F, FOP, 8},
    {"fdiv", 0x20, FOP, 8},
    {"fmod", 0x21, FOP, 8},
    {"fadd", 0x22, FOP, 8},
    {"fmul", 0x23, FOP, 8},
    {"fsgldiv", 0x24, FOP, 8},
    {"frem", 0x25, FOP, 8},
    {"fscale", 0x26, FOP, 8},
    {"fsglmul", 0x27, FOP, 8},
    {"fsub", 0x28, FOP, 8},
    {"fcmp", 0x38, FOP, 8},
    {"ftst", 0x3A, FTST, 8},
    {"fsmove", 0x40, FOP, 8, m68k::EXT_040},
    {"fssqrt", 0x41, FOP, 8, m68k::EXT_040},
    {"fdmove", 0x44, FOP, 8, m68k::EXT_040},
    {"fdsqrt", 0x45, FOP, 8, m68k::EXT_040},
    {"fsabs", 0x58, FOP, 8, m68k::EXT_040},
    {"fsneg", 0x5A, FOP, 8, m68k::EXT_040},
    {"fdabs", 0x5C, FOP, 8, m68k::EXT_040},
    {"fdneg", 0x5E, FOP, 8, m68k::EXT_040},
    {"fsdiv", 0x60, FOP, 8, m68k::EXT_040},
    {"fsadd", 0x62, FOP, 8, m68k::EXT_040},
    {"fsmul", 0x63, FOP, 8, m68k::EXT_040},
    {"fddiv", 0x64, FOP, 8, m68k::EXT_040},
    {"fdadd", 0x66, FOP, 8, m68k::EXT_040},
    {"fdmul", 0x67, FOP, 8, m68k::EXT_040},
    {"fssub", 0x68, FOP, 8, m68k::EXT_040},
    {"fdsub", 0x6C, FOP, 8, m68k::EXT_040},
    {"move16", 0xF600, MOVE16, 0, m68k::EXT_040},
    {"cinvl", 0xF408, CACHE, 0, m68k::EXT_040},
    {"cinvp", 0xF410, CACHE, 0, m68k::EXT_040},
    {"cinva", 0xF418, CACHE, 0, m68k::EXT_040},
    {"cpushl", 0xF428, CACHE, 0, m68k::EXT_040},
    {"cpushp", 0xF430, CACHE, 0, m68k::EXT_040},
    {"cpusha", 0xF438, CACHE, 0, m68k::EXT_040},
    {"pflushn", 0xF500, MMU, 0, m68k::EXT_040},
    {"pflush", 0xF508, MMU, 0, m68k::EXT_040},
    {"pflushan", 0xF510, PLAIN, 0, m68k::EXT_040},
    {"pflusha", 0xF518, PLAIN, 0, m68k::EXT_040},
    {"ptestw", 0xF548, MMU, 0, m68k::EXT_040},
    {"ptestr", 0xF568, MMU, 0, m68k::EXT_040},
    {"plpaw", 0xF588, MMU, 0, m68k::EXT_060},
    {"plpar", 0xF5C8, MMU, 0, m68k::EXT_060},
    {"lpstop", 0xF800, LPSTOP, 0, m68k::EXT_060},
};

struct M68k {
  AsmText& t;
  char sz = 0;         // the suffix: b, w, l, and s, d, x, p of floating point
  bool sized = false;  // it was given
  bool toA = false;    // adda, suba, cmpa, movea

  // a register's number, d0-d7 0-7, a0-a7 8-15, fp0-fp7 16-23; ~0: none
  u32 reg(std::string_view s) {
    AsmRef r;
    if (std::string_view n = t.regName(s); n.size()) {
      if (n == "fp")
        return 14;
      const u32 f = n.size() == 2 && n[0] == 'd' ? 0 : n.size() == 2 && n[0] == 'a'          ? 8
                                                   : n.size() == 3 && n.substr(0, 2) == "fp" ? 16
                                                                                             : ~0u;
      if (n == "sp")
        return 15;
      return f != ~0u && n.back() >= '0' && n.back() <= '7' ? f + (u32)(n.back() - '0') : ~0u;
    }
    return t.ref(s, r) && r.k == AsmRef::Reg ? r.phys : ~0u;
  }
  u32 dreg(std::string_view s) { return file(s, 0); }
  u32 areg(std::string_view s) { return file(s, 8); }
  u32 freg(std::string_view s) { return file(s, 16); }
  u32 file(std::string_view s, u32 first) {
    const u32 r = reg(s);
    if (r < first || r >= first + 8)
      t.bad("not a register of the instruction's kind", s);
    return r - first;
  }
  bool named(std::string_view s, const char* n) { return t.regName(s) == n; }
  // #n, or an immediate operand, which stands for the # as well
  bool imm(std::string_view s, i64& v) {
    AsmRef r;
    if (s.size() && s[0] == '#')
      v = t.constant(AsmText::asmTrim(s.substr(1)));
    else if (t.ref(s, r) && r.k == AsmRef::Imm && r.mod != 'c')
      v = r.imm;
    else
      return false;
    return true;
  }
  u32 imm(std::string_view s, i64 lo, i64 hi) {
    i64 v = 0;
    if (!imm(s, v))
      t.bad("not a constant", s);
    if (v < lo || v > hi)
      t.bad("constant out of range", s);
    return (u32)v;
  }

  // the parts of (d,An,Xn.l*4) and An@(d,Xn:l:4) in any order: base, index, displacement
  Ea address(std::string_view outer, std::string_view in, u32 base) {
    Ea e;
    i64 d = outer.size() ? t.constant(outer) : 0;
    u32 index = ~0u, scale = 0;
    bool wide = true;  // without a size, as the GNU assembler
    while (in.size()) {
      const size_t c = std::min(in.find(','), in.size());
      std::string_view p = AsmText::asmTrim(in.substr(0, c));
      in.remove_prefix(std::min(c + 1, in.size()));
      size_t q = p.find_first_of(".:*");
      if (const u32 r = reg(p); r < 16 && r >= 8 && base == ~0u) {
        base = r;
        continue;
      } else if (r < 16)
        q = p.size();
      else if (q == std::string_view::npos || reg(p.substr(0, q)) >= 16) {
        d += t.constant(p);
        continue;
      }
      if (index != ~0u)
        t.bad("invalid address", t.line);
      index = reg(p.substr(0, q));
      for (std::string_view s = p.substr(q); s.size(); s.remove_prefix(2)) {
        if (s.size() < 2 || (s[0] != '.' && s[0] != ':' && s[0] != '*'))
          t.bad("invalid index", p);
        if (s[1] == 'w' || s[1] == 'l')
          wide = s[1] == 'l';
        else if (s[1] == '1' || s[1] == '2' || s[1] == '4' || s[1] == '8')
          scale = s[1] == '1' ? 0 : s[1] == '2' ? 1
                                : s[1] == '4'   ? 2
                                                : 3;
        else
          t.bad("invalid index", p);
      }
    }
    if (scale)
      need020();
    if (base == ~0u || base < 8 || base > 15 || (index == ~0u ? d != (i16)d : d != (i8)d))
      t.bad("invalid address", t.line);
    e.reg = base - 8;
    e.mode = index != ~0u ? 6 : d ? 5
                                  : 2;
    if (e.mode > 2)
      e.ext[e.n++] = e.mode == 5 ? (u16)d : (u16)(index << 12 | (u32)wide << 11 | scale << 9 | ((u32)d & 0xFF));
    return e;
  }
  Ea ea(std::string_view s) {
    Ea e;
    AsmRef r;
    if (const u32 g = reg(s); g < 16)
      return e.mode = g >> 3, e.reg = g & 7, e;
    if (imm(s, e.imm))
      return e.mode = 7, e.reg = 4, e;
    if (t.ref(s, r) && r.k == AsmRef::Mem)
      return e.mode = 2, e.reg = r.phys - 8, e;
    const size_t at = s.find('@'), n = s.size();
    if (at != std::string_view::npos) {  // MIT
      const u32 b = areg(s.substr(0, at)) + 8;
      std::string_view x = s.substr(at + 1);
      if (x.empty() || x == "+" || x == "-")
        return e.mode = x.empty() ? 2 : x == "+" ? 3
                                                 : 4,
               e.reg = b - 8, e;
      if (x[0] != '(' || x.back() != ')')
        t.bad("unsupported operand", s);
      return address({}, x.substr(1, x.size() - 2), b);
    }
    const size_t p = s.find('(');
    if (p == std::string_view::npos) {
      const i64 v = t.constant(s);  // absolute
      e.mode = 7, e.reg = 1, e.n = 2;
      e.ext[0] = (u16)(v >> 16), e.ext[1] = (u16)v;
      return e;
    }
    if (p <= 1 && n > 3 && (s.back() == '+' || (p == 1 && s[0] == '-' && s.back() == ')')) && s[n - (p ? 1 : 2)] == ')' && reg(s.substr(p + 1, n - p - (p ? 2 : 3))) < 16) {
      e.mode = p ? 4 : 3;
      e.reg = areg(s.substr(p + 1, n - p - (p ? 2 : 3)));
      return e;
    }
    if (s.back() != ')')
      t.bad("unsupported operand", s);
    return address(AsmText::asmTrim(s.substr(0, p)), s.substr(p + 1, n - p - 2), ~0u);
  }

  void word(u32 w) { t.emit(w & 0xFFFF, 2); }
  u32 bytes() const { return sz == 'b' ? 1 : sz == 'l' ? 4
                                                       : 2; }
  u32 size() const { return sz == 'b' ? 0 : sz == 'l' ? 2
                                                      : 1; }
  // the An of (An)
  u32 indirect(std::string_view s) {
    const Ea e = ea(s);
    refuse(e.mode != 2);
    return e.reg;
  }
  // the extension words of e, an immediate of n bytes
  void ext(const Ea& e, u32 n) {
    if (e.isImm()) {
      const i64 lim = 1ll << (8 * n);
      if (e.imm < -lim / 2 || e.imm >= lim)
        t.bad("constant out of range", t.line);
      n == 4 ? t.emit((u32)e.imm, 4) : word(n == 1 ? (u32)e.imm & 0xFF : (u32)e.imm);
    }
    for (u32 k = 0; k < e.n; k++)
      word(e.ext[k]);
  }
  void want(u32 n) {
    if (t.args.n != n)
      t.bad("wrong number of operands", t.line);
  }
  void refuse(bool c) {
    if (c)
      t.bad("unsupported operands", t.line);
  }
  void need(u32 ext) {
    if (ext & ~t.ext)
      t.bad(ext & m68k::EXT_060 ? "an instruction or operand of the 68060" : ext & m68k::EXT_040 ? "an instruction or operand of the 68040"
                                                                                                 : "an instruction or operand of the 68020",
            t.line);
  }
  void need020() { need(m68k::EXT_020); }
  void not060() {
    if (t.ext & m68k::EXT_060)
      t.bad("an instruction or operand the 68060 lacks", t.line);
  }
  // "%d1:%d0"
  bool pair(std::string_view s, u32& hi, u32& lo) {
    const size_t c = s.find(':');
    if (c == std::string_view::npos)
      return lo = hi = dreg(s), false;
    hi = dreg(AsmText::asmTrim(s.substr(0, c)));
    lo = dreg(AsmText::asmTrim(s.substr(c + 1)));
    return true;
  }
  static u32 reversed(u32 m, u32 n) {
    u32 r = 0;
    for (u32 b = 0; b < n; b++)
      r |= (m >> b & 1) << (n - 1 - b);
    return r;
  }
  // a register list d0-d3/a2 or fp0-fp3, bit k register k from first on
  u32 list(std::string_view s, u32 first = 0, u32 count = 16) {
    i64 v;
    if (imm(s, v))
      return (u32)v & ((1u << count) - 1);
    u32 m = 0;
    while (s.size()) {
      const size_t c = std::min(s.find('/'), s.size());
      std::string_view p = s.substr(0, c);
      s.remove_prefix(std::min(c + 1, s.size()));
      const size_t h = p.find('-');
      const u32 a = reg(p.substr(0, h)) - first, b = h == std::string_view::npos ? a : reg(p.substr(h + 1)) - first;
      if (a > b || b >= count)
        t.bad("invalid register list", t.line);
      m |= (2u << b) - (1u << a);
    }
    if (!m)
      t.bad("invalid register list", t.line);
    return m;
  }
  // splits ea{o:w}; the offset and width field of the extension word
  u32 field(std::string_view& s) {
    const size_t b = s.find('{'), c = s.find(':', b == std::string_view::npos ? 0 : b);
    if (b == std::string_view::npos || c == std::string_view::npos || s.back() != '}')
      t.bad("a bit field without {offset:width}", t.line);
    auto part = [&](std::string_view p, i64 lo, i64 hi) {
      p = AsmText::asmTrim(p);
      const u32 r = reg(p);
      if (r < 8)
        return 32 | r;
      i64 v;
      if (!imm(p, v))
        v = t.constant(p);
      if (v < lo || v > hi)
        t.bad("constant out of range", p);
      return (u32)v & 31;
    };
    const u32 o = part(s.substr(b + 1, c - b - 1), 0, 31), w = part(s.substr(c + 1, s.size() - c - 2), 0, 32);
    s = AsmText::asmTrim(s.substr(0, b));
    return o << 6 | w;
  }

  static u32 condition(std::string_view n) {
    static const char* const conds[][2] = {{"t"}, {"f"}, {"hi"}, {"ls"}, {"cc", "hs"}, {"cs", "lo"}, {"ne"}, {"eq"}, {"vc"}, {"vs"}, {"pl"}, {"mi"}, {"ge"}, {"lt"}, {"gt"}, {"le"}};
    for (u32 c = 0; c < countof(conds); c++)
      for (const char* s : conds[c])
        if (s && n == s)
          return c;
    return ~0u;
  }
  // bra, bsr, bcc, the assembler's jra and jcc, dbcc, scc
  bool conditional(std::string_view mn) {
    u32 c;
    std::string_view s = mn;
    bool small = false;
    if (const size_t d = s.find('.'); d != std::string_view::npos) {
      small = s.substr(d) == ".s" || s.substr(d) == ".b";
      if (!small && s.substr(d) != ".w")
        return false;
      s = s.substr(0, d);
    }
    if (s.substr(0, 2) == "db" && t.args.n == 2 && ((c = condition(s.substr(2))) != ~0u || s == "dbra")) {
      word(0x50C8 | (s == "dbra" ? 1 : c) << 8 | dreg(t.args[0]));
      word(0);
      t.jump(t.args[1], M68K_D16, 2);
      return true;
    }
    if (s.size() > 1 && s[0] == 's' && t.args.n == 1 && (c = condition(s.substr(1))) != ~0u) {
      const Ea e = ea(t.args[0]);
      refuse(e.isA() || e.isImm());
      word(0x50C0 | c << 8 | e.bits());
      ext(e, 1);
      return true;
    }
    if (s.size() < 3 || (s[0] != 'b' && s[0] != 'j') || t.args.n != 1)
      return false;
    const bool bsr = s == "bsr" || s == "jbsr";
    if (s == "bra" || s == "jra")
      c = 0;
    else if (bsr)
      c = 1;
    else if ((c = condition(s.substr(1))) == ~0u || c < 2)
      return false;
    word(0x6000 | c << 8);
    if (small)
      t.jump(t.args[0], M68K_D8, 1);
    else {
      word(0);
      t.jump(t.args[0], M68K_D16, 2);
    }
    return true;
  }

  void arith(u32 op) {
    want(2);
    const bool eor = op == 0xB100, cmp = op == 0xB000;
    const u32 w = op >> 12;
    // the immediate forms: or, and, sub, add, eor, cmp
    const u32 immOp = eor ? 0x0A00 : cmp   ? 0x0C00
                                 : w == 8  ? 0x0000
                                 : w == 12 ? 0x0200
                                 : w == 9  ? 0x0400
                                           : 0x0600;
    const bool logic = eor || w == 8 || w == 12;
    if (const bool ccr = named(t.args[1], "ccr"); ccr || named(t.args[1], "sr")) {
      const Ea s = ea(t.args[0]);
      refuse(!logic || !s.isImm());
      word(immOp | (ccr ? 0x3C : 0x7C));
      return ext(s, ccr ? 1 : 2);
    }
    const Ea s = ea(t.args[0]), d = ea(t.args[1]);
    refuse(d.isImm() || (toA && !d.isA()) || (sz == 'b' && (s.isA() || d.isA())));
    if (d.isA()) {
      refuse(logic);
      word(op | d.reg << 9 | (sz == 'l' ? 0x1C0 : 0xC0) | s.bits());
      return ext(s, bytes());
    }
    if (s.isImm()) {
      word(immOp | size() << 6 | d.bits());
      ext(s, bytes());
      return ext(d, 0);
    }
    if (!eor && d.isD()) {
      refuse(logic && s.isA());
      word(op | d.reg << 9 | size() << 6 | s.bits());
      return ext(s, bytes());
    }
    refuse(!s.isD() || cmp);
    word((op | 0x100) | s.reg << 9 | size() << 6 | d.bits());
    ext(d, 0);
  }

  void move() {
    want(2);
    const std::string_view a = t.args[0], b = t.args[1];
    static const struct {
      const char* n;
      u16 from, to;
    } special[] = {{"sr", 0x40C0, 0x46C0}, {"ccr", 0x42C0, 0x44C0}};
    for (const auto& s : special) {
      const bool from = named(a, s.n);
      if (!from && !named(b, s.n))
        continue;
      const Ea e = ea(from ? b : a);
      refuse(e.isA() || (from && e.isImm()) || sz != 'w');
      word((from ? s.from : s.to) | e.bits());
      return ext(e, 2);
    }
    if (named(a, "usp"))
      return word(0x4E68 | areg(b));
    if (named(b, "usp"))
      return word(0x4E60 | areg(a));
    const Ea s = ea(a), d = ea(b);
    refuse(d.isImm() || (toA && !d.isA()) || (sz == 'b' && (s.isA() || d.isA())));
    word((sz == 'b' ? 0x1000 : sz == 'l' ? 0x2000
                                         : 0x3000) |
         d.reg << 9 | d.mode << 6 | s.bits());
    ext(s, bytes());
    ext(d, 0);
  }

  u32 control(std::string_view s) {
    static const struct {
      const char* n;
      u16 v;
    } regs[] = {{"sfc", 0}, {"dfc", 1}, {"cacr", 2}, {"tc", 3}, {"itt0", 4}, {"itt1", 5}, {"dtt0", 6}, {"dtt1", 7}, {"buscr", 8}, {"usp", 0x800}, {"vbr", 0x801}, {"caar", 0x802}, {"msp", 0x803}, {"isp", 0x804}, {"mmusr", 0x805}, {"urp", 0x806}, {"srp", 0x807}, {"pcr", 0x808}};
    for (const auto& r : regs)
      if (named(s, r.n)) {
        if (r.v == 8 || r.v == 0x808)
          need(m68k::EXT_060);
        else if ((r.v >= 3 && r.v < 8) || (r.v >= 0x805 && r.v < 0x808))
          need(m68k::EXT_040);
        if (r.v == 0x805)
          not060();
        return r.v;
      }
    return ~0u;
  }

  // the format of floating-point memory and the size of its immediate
  u32 format() {
    switch (sz) {
    case 'l': return 0;
    case 's': return 1;
    case 'x': return 2;
    case 'p': return 3;
    case 'w': return 4;
    case 'd': return 5;
    default: return 6;
    }
  }
  void fpOp(u32 op, std::string_view src, u32 dst) {
    const u32 r = reg(src);
    if (r >= 16 && r < 24) {
      refuse(sz != 'x');  // a register holds the extended format
      word(0xF200);
      return word((r - 16) << 10 | dst << 7 | op);
    }
    const Ea e = ea(src);
    refuse(e.isA() || (e.isD() && (sz == 'd' || sz == 'x' || sz == 'p')) || (e.isImm() && sz != 'l' && sz != 'w' && sz != 'b'));
    word(0xF200 | e.bits());
    word(0x4000 | format() << 10 | dst << 7 | op);
    ext(e, bytes());
  }
  void fmove() {
    want(2);
    const std::string_view a = t.args[0], b = t.args[1];
    static const struct {
      const char* n;
      u16 v;
    } ctl[] = {{"fpcr", 0x9000}, {"fpsr", 0x8800}, {"fpiar", 0x8400}};
    for (const auto& c : ctl) {
      const bool from = named(a, c.n);
      if (!from && !named(b, c.n))
        continue;
      const Ea e = ea(from ? b : a);
      refuse((from && e.isImm()) || (e.isA() && c.v != 0x8400) || (sized && sz != 'l'));
      word(0xF200 | e.bits());
      word(c.v | (from ? 0x2000 : 0));
      return ext(e, 4);
    }
    if (const u32 r = reg(b); r >= 16 && r < 24)
      return fpOp(0, a, r - 16);
    const Ea e = ea(b);
    refuse(e.isA() || e.isImm() || (e.isD() && (sz == 'd' || sz == 'x' || sz == 'p')) || sz == 'p');
    const u32 s = freg(a);
    word(0xF200 | e.bits());
    word(0x6000 | format() << 10 | s << 7);
    ext(e, 0);
  }

  // the control registers of a list, 0: it names none
  u32 controls(std::string_view s) {
    u32 m = 0;
    while (s.size()) {
      const size_t c = std::min(s.find('/'), s.size());
      const std::string_view p = s.substr(0, c);
      s.remove_prefix(std::min(c + 1, s.size()));
      const u32 b = named(p, "fpcr") ? 0x1000 : named(p, "fpsr") ? 0x800
                                            : named(p, "fpiar")  ? 0x400
                                                                 : 0;
      if (!b)
        return 0;
      m |= b;
    }
    return m;
  }
  void fmovem() {
    want(2);
    const std::string_view a = t.args[0], b = t.args[1];
    const u32 from = controls(a), c = from ? from : controls(b);
    i64 v;
    if (c) {
      const Ea e = ea(from ? b : a);
      const bool one = !(c & (c - 1));
      refuse(e.isImm() || (e.isD() && !one) || (e.isA() && c != 0x400) || (sized && sz != 'l'));
      word(0xF200 | e.bits());
      word(0x8000 | (from ? 0x2000 : 0) | c);
      return ext(e, 4);
    }
    refuse(sz != 'x');
    const std::string_view r0 = a.substr(0, a.find_first_of("/-"));
    const u32 r = r0.size() ? reg(r0) : ~0u;
    const bool store = imm(a, v) || r < 8 || (r >= 16 && r < 24);
    const std::string_view l = store ? a : b;
    const Ea e = ea(store ? b : a);
    refuse(!e.mem() || e.mode == (store ? 3u : 4u));
    const u32 d = reg(l);  // the list in a data register
    u32 m = d < 8 ? d << 4 : list(l, 16, 8);
    if (d >= 8 && !imm(l, v) && e.mode != 4)  // fp0 first, but for the predecrement
      m = reversed(m, 8);
    word(0xF200 | e.bits());
    word(0xC000 | (store ? 0x2000 : 0) | (e.mode == 4 ? 0 : 0x1000) | (d < 8 ? 0x800 : 0) | m);
    ext(e, 0);
  }

  void encode(u32 op, Kind k) {
    const Vec<std::string_view>& a = t.args;
    static const u8 counts[] = {0, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1, 2, 2, 1, 1, 1};
    if (k < countof(counts))
      want(counts[k]);
    switch (k) {
    case PLAIN: return word(op);
    case ARITH: return arith(op);
    case QUICK: {
      const Ea d = ea(a[1]);
      refuse(d.isImm() || (sz == 'b' && d.isA()));
      word(op | (imm(a[0], 1, 8) & 7) << 9 | size() << 6 | d.bits());
      return ext(d, 0);
    }
    case XARITH: {
      const Ea s = ea(a[0]), d = ea(a[1]);
      refuse(s.mode != d.mode || (!s.isD() && s.mode != 4));
      return word(op | d.reg << 9 | size() << 6 | (s.mode == 4 ? 8 : 0) | s.reg);
    }
    case MOVE: return move();
    case MOVEQ: return word(op | dreg(a[1]) << 9 | (imm(a[0], -128, 127) & 0xFF));
    case MOVEM: {
      i64 v;
      const std::string_view r0 = a[0].substr(0, a[0].find_first_of("/-"));
      const bool store = imm(a[0], v) || (r0.size() && reg(r0) < 16);
      const Ea e = ea(a[store]);
      refuse(!e.mem() || e.mode == (store ? 3u : 4u));
      u32 m = list(a[!store]);
      if (e.mode == 4 && a[0][0] != '#' && !imm(a[0], v))  // the predecrement's mask is reversed
        m = reversed(m, 16);
      word(op | (store ? 0 : 0x400) | (sz == 'l' ? 0x40 : 0) | e.bits());
      word(m);
      return ext(e, 0);
    }
    case MOVEC: {
      const u32 c = control(a[0]), to = control(a[1]), r = reg(a[c == ~0u ? 0 : 1]);
      refuse((c == ~0u) == (to == ~0u) || r > 15);
      word(op | (c == ~0u));
      return word(r << 12 | (c == ~0u ? to : c));
    }
    case LEA: {
      const Ea e = ea(a[0]);
      refuse(!e.mem() || e.mode == 3 || e.mode == 4);
      word(op | areg(a[1]) << 9 | e.bits());
      return ext(e, 0);
    }
    case EA1:
    case EA1S: {
      const Ea e = ea(a[0]);
      if (e.isA())
        need020();
      refuse(e.isImm() || (e.isA() && (op != 0x4A00 || sz == 'b')) || (k == EA1 && op != 0x4AC0 && (!e.mem() || e.mode == 3 || e.mode == 4)));
      word(op | (k == EA1S ? size() << 6 : 0) | e.bits());
      return ext(e, 0);
    }
    case DREG:
      if (op == 0x49C0)
        need020();
      return word(op | (op == 0x4880 && sz == 'l' ? 0x40 : 0) | dreg(a[0]));
    case EXG: {
      u32 x = reg(a[0]), y = reg(a[1]);
      refuse(x > 15 || y > 15);
      if (x >= 8 && y < 8)
        std::swap(x, y);
      return word(op | (x & 7) << 9 | (y < 8 ? 0x40 : x >= 8 ? 0x48
                                                             : 0x88) |
                  (y & 7));
    }
    case LINK:
      if (sz == 'l') {
        need020();
        word(0x4808 | areg(a[0]));
        return t.emit(imm(a[1], INT32_MIN, INT32_MAX), 4);
      }
      word(op | areg(a[0]));
      return word(imm(a[1], -32768, 32767));
    case UNLK: return word(op | areg(a[0]));
    case STOP: word(op); return word(imm(a[0], 0, 0xFFFF));
    case TRAP: return word(op | imm(a[0], 0, 15));
    case SHIFT: {
      if (a.n == 1 && reg(a[0]) >= 16) {  // memory, by one
        const Ea e = ea(a[0]);
        refuse(!e.mem() || size() != 1);
        word((op & 0x100) | (op & 0x18) << 6 | 0xE0C0 | e.bits());
        return ext(e, 0);
      }
      if (a.n != 1)
        want(2);
      i64 v = 1;
      const bool r = a.n == 2 && !imm(a[0], v);
      return word(op | size() << 6 | dreg(a[a.n - 1]) | (r ? dreg(a[0]) << 9 | 0x20 : a.n == 1 ? 1 << 9
                                                                                               : (imm(a[0], 1, 8) & 7) << 9));
    }
    case BIT: {
      want(2);
      const Ea s = ea(a[0]), d = ea(a[1]);
      refuse(d.isA() || d.isImm() || !(s.isD() || s.isImm()));
      if (s.isD())
        word(op | 0x100 | s.reg << 9 | d.bits());
      else {
        word(op | 0x800 | d.bits());
        word(imm(a[0], 0, d.isD() ? 31 : 7));
      }
      return ext(d, 0);
    }
    case MUL:
    case DIV:
    case DIVL: {
      want(2);
      const Ea s = ea(a[0]);
      u32 hi, lo;
      const bool two = pair(a[1], hi, lo);
      refuse(s.isA() || (sz != 'l' && (two || k == DIVL)));
      if (sz != 'l') {
        word(op | lo << 9 | s.bits());
        return ext(s, 2);
      }
      need020();
      word((k == MUL ? 0x4C00 : 0x4C40) | s.bits());
      word(lo << 12 | (k == DIVL ? op : op & 0x100 ? 0x800
                                                   : 0) |
           (two && k != DIVL ? 0x400 : 0) | (k == MUL && !two ? 0 : hi));
      return ext(s, 4);
    }
    case FIELD:
    case FIELDR:
    case FIELDI: {
      need020();
      want(k == FIELD ? 1 : 2);
      std::string_view m = a[k == FIELDI];
      const u32 f = field(m), r = k == FIELD ? 0 : dreg(a[k == FIELDR]);
      const Ea e = ea(m);
      refuse(e.isA() || e.isImm() || e.mode == 3 || e.mode == 4);
      word(op | e.bits());
      word(r << 12 | f);
      return ext(e, 0);
    }
    case CAS: {
      need020();
      want(3);
      const Ea e = ea(a[2]);
      refuse(!e.mem());
      word(op | (size() + 1) << 9 | e.bits());
      word(dreg(a[1]) << 6 | dreg(a[0]));
      return ext(e, 0);
    }
    case FOP: {
      const u32 d = freg(a.n ? a[a.n - 1] : t.line);
      // one operand: its function in its place; fsmove and fdmove take two
      if (a.n != 1 || (op & 0x3F) >= 0x20 || op == 0x40 || op == 0x44)
        want(2);
      return fpOp(op, a[0], d);
    }
    case FTST: want(1); return fpOp(op, a[0], 0);
    case FMOVE: return fmove();
    case FMOVEM: return fmovem();
    case FSTATE: {
      want(1);
      const Ea e = ea(a[0]);
      refuse(!e.mem() || e.mode == (op == 0xF300 ? 3u : 4u));
      word(op | e.bits());
      return ext(e, 0);
    }
    case MOVES: {
      want(2);
      const u32 r0 = reg(a[0]), r = r0 < 16 ? r0 : reg(a[1]);
      const Ea e = ea(a[r0 < 16]);
      refuse(r > 15 || !e.mem());
      word(op | size() << 6 | e.bits());
      word(r << 12 | (r0 < 16 ? 0x800 : 0));
      return ext(e, 0);
    }
    case MOVE16: {
      want(2);
      const Ea s = ea(a[0]), d = ea(a[1]);
      if (s.mode == 3 && d.mode == 3) {
        word(op | 0x20 | s.reg);
        return word(0x8000 | d.reg << 12);
      }
      const bool to = s.bits() == 0x39;  // from an absolute address
      const Ea &m = to ? d : s, &abs = to ? s : d;
      refuse(abs.bits() != 0x39 || (m.mode != 2 && m.mode != 3));
      word(op | (m.mode == 2 ? 0x10 : 0) | (to ? 8 : 0) | m.reg);
      return ext(abs, 0);
    }
    case CACHE: {
      const bool all = (op & 0x18) == 0x18;
      want(all ? 1 : 2);
      const u32 c = named(a[0], "dc") ? 1 : named(a[0], "ic") ? 2
                                        : named(a[0], "bc")   ? 3
                                                              : 0;
      refuse(!c);
      return word(op | c << 6 | (all ? 0 : indirect(a[1])));
    }
    case MMU:
      want(1);
      if (op == 0xF548 || op == 0xF568)  // ptest
        not060();
      return word(op | indirect(a[0]));
    case LPSTOP:
      want(1);
      word(op);
      word(0x01C0);
      return word(imm(a[0], 0, 0xFFFF));
    case FMOVECR:
      want(2);
      word(0xF200);
      return word(op | freg(a[1]) << 7 | imm(a[0], 0, 127));
    }
  }
};

}  // namespace

bool asmM68k(AsmText& t) {
  // .chip 68060: instructions of another CPU, up to .chip 68k
  if (t.mn == ".chip" && t.args.n == 1) {
    static const struct {
      const char* n;
      u32 ext;
    } chips[] = {{"68000", 0}, {"68010", 0}, {"68020", m68k::EXT_020}, {"68030", m68k::EXT_020}, {"68040", m68k::EXT_020 | m68k::EXT_040}, {"68060", m68k::EXT_020 | m68k::EXT_040 | m68k::EXT_060}, {"68k", t.T.ext}};
    for (const auto& c : chips)
      if (t.args[0] == c.n)
        return t.ext = c.ext, true;
    return false;
  }
  // "%.": the dot of GCC's templates, "mulu%.l"
  char name[16];
  u32 n = 0;
  for (size_t i = 0; i < t.mn.size() && n < sizeof name; i++)
    if (t.mn[i] != '%' || t.mn.substr(i, 2) != "%.")
      name[n++] = t.mn[i];
  std::string_view mn(name, n);
  M68k m{t};
  // the exact name, then one with a size: .l, or l after it
  for (const bool sized : {false, true})
    for (const auto& i : insts) {
      std::string_view s = i.mn;
      const bool fp = i.sizes == 8;
      m.sized = sized;
      m.toA = i.sizes == 6 && (i.k == ARITH || i.k == MOVE);
      m.sz = fp ? 'x' : i.k == MOVEQ || i.k == LEA || i.k == BIT ? 'l'
                                                                 : 'w';
      if (sized) {
        if (mn.size() <= s.size() || mn.size() > s.size() + 2 || mn.substr(0, s.size()) != s || (mn.size() == s.size() + 2 && mn[s.size()] != '.'))
          continue;
        m.sz = mn.back();
        const size_t b = std::string_view("bwl").find(m.sz);
        if (fp ? std::string_view("bwlsdxp").find(m.sz) == std::string_view::npos : b == std::string_view::npos || !(i.sizes >> b & 1))
          continue;
      } else if (mn != s || i.k == DIVL)
        continue;
      m.need(i.ext);
      m.encode(i.op, i.k);
      return true;
    }
  return m.conditional(mn);
}

}  // namespace rivr_c
