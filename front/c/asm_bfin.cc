// rivr - C/C++ front end (Blackfin assembler text, Analog Devices' Blackfin
// Processor Programming Reference): the integer and system instructions
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "asm_text.h"
#include "codegen/bfin/bfin.h"

namespace rivr_c {

namespace {

// an instruction as normalized text: small letters are registers (d R0-R7, p
// P0-P5, SP and FP, $ SP alone, s the system's, i m b l the data address
// generators', f a flag of ASTAT, r and q the ranges R7:n and P5:n), digits are
// constants by their range (CONSTS), @ a label
const struct {
  const char* text;
  u32 op;          // above 16 bits: two half words, the first one high
  const char* at;  // the bit of each operand's field, from a on above 9, . none
} insts[] = {
    {"NOP", 0x0000, ""},
    {"RTS", 0x0010, ""},
    {"RTI", 0x0011, ""},
    {"RTX", 0x0012, ""},
    {"RTN", 0x0013, ""},
    {"RTE", 0x0014, ""},
    {"IDLE", 0x0020, ""},
    {"CSYNC", 0x0023, ""},
    {"SSYNC", 0x0024, ""},
    {"EMUEXCPT", 0x0025, ""},
    {"CLId", 0x0030, "0"},
    {"STId", 0x0040, "0"},
    {"JUMP(p)", 0x0050, "0"},
    {"CALL(p)", 0x0060, "0"},
    {"CALL(PC+p)", 0x0070, "0"},
    {"JUMP(PC+p)", 0x0080, "0"},
    {"RAISE4", 0x0090, "0"},
    {"EXCPT4", 0x00A0, "0"},
    {"TESTSET(p)", 0x00B0, "0"},
    {"d=CC", 0x0200, "0"},
    {"CC=d", 0x0208, "0"},
    {"CC=!CC", 0x0218, ""},
    {"PREFETCH[p]", 0x0240, "0"},
    {"PREFETCH[p++]", 0x0260, "0"},
    {"FLUSHINV[p]", 0x0248, "0"},
    {"FLUSHINV[p++]", 0x0268, "0"},
    {"FLUSH[p]", 0x0250, "0"},
    {"FLUSH[p++]", 0x0270, "0"},
    {"IFLUSH[p]", 0x0258, "0"},
    {"IFLUSH[p++]", 0x0278, "0"},
    {"CC=f", 0x0300, "0"},
    {"CC|=f", 0x0320, "0"},
    {"CC&=f", 0x0340, "0"},
    {"CC^=f", 0x0360, "0"},
    {"f=CC", 0x0380, "0"},
    {"f|=CC", 0x03A0, "0"},
    {"f&=CC", 0x03C0, "0"},
    {"f^=CC", 0x03E0, "0"},
    {"[--$]=(q)", 0x04C0, ".0"},
    {"[--$]=(r)", 0x0540, ".3"},
    {"[--$]=(r,q)", 0x05C0, ".30"},
    {"(q)=[$++]", 0x0480, "0."},
    {"(r)=[$++]", 0x0500, "3."},
    {"(r,q)=[$++]", 0x0580, "30."},
    {"IFCCd=d", 0x0700, "30"},
    {"IFCCd=p", 0x0740, "30"},
    {"IFCCp=d", 0x0780, "30"},
    {"IFCCp=p", 0x07C0, "30"},
    {"IF!CCd=d", 0x0600, "30"},
    {"IF!CCd=p", 0x0640, "30"},
    {"IF!CCp=d", 0x0680, "30"},
    {"IF!CCp=p", 0x06C0, "30"},
    {"CC=d==d", 0x0800, "03"},
    {"CC=p==p", 0x0840, "03"},
    {"CC=d<d", 0x0880, "03"},
    {"CC=p<p", 0x08C0, "03"},
    {"CC=d<=d", 0x0900, "03"},
    {"CC=p<=p", 0x0940, "03"},
    {"CC=d<d(IU)", 0x0980, "03"},
    {"CC=p<p(IU)", 0x09C0, "03"},
    {"CC=d<=d(IU)", 0x0A00, "03"},
    {"CC=p<=p(IU)", 0x0A40, "03"},
    {"CC=d==3", 0x0C00, "03"},
    {"CC=p==3", 0x0C40, "03"},
    {"CC=d<3", 0x0C80, "03"},
    {"CC=p<3", 0x0CC0, "03"},
    {"CC=d<=3", 0x0D00, "03"},
    {"CC=p<=3", 0x0D40, "03"},
    {"CC=d<8(IU)", 0x0D80, "03"},
    {"CC=p<8(IU)", 0x0DC0, "03"},
    {"CC=d<=8(IU)", 0x0E00, "03"},
    {"CC=p<=8(IU)", 0x0E40, "03"},
    {"d>>>=d", 0x4000, "03"},
    {"d>>=d", 0x4040, "03"},
    {"d<<=d", 0x4080, "03"},
    {"d*=d", 0x40C0, "03"},
    {"DIVQ(d,d)", 0x4200, "03"},
    {"DIVS(d,d)", 0x4240, "03"},
    {"d=d.L(X)", 0x4280, "03"},
    {"d=d.L(Z)", 0x42C0, "03"},
    {"d=d.L", 0x42C0, "03"},
    {"d=d.B(X)", 0x4300, "03"},
    {"d=d.B(Z)", 0x4340, "03"},
    {"d=-d", 0x4380, "03"},
    {"d=~d", 0x43C0, "03"},
    {"p-=p", 0x4400, "03"},
    {"p=p<<2", 0x4440, "03."},
    {"p=p>>2", 0x44C0, "03."},
    {"p=p>>1", 0x4500, "03."},
    {"p+=p(BREV)", 0x4540, "03"},
    {"CC=!BITTST(d,5)", 0x4800, "03"},
    {"CC=BITTST(d,5)", 0x4900, "03"},
    {"BITSET(d,5)", 0x4A00, "03"},
    {"BITTGL(d,5)", 0x4B00, "03"},
    {"BITCLR(d,5)", 0x4C00, "03"},
    {"d>>>=5", 0x4D00, "03"},
    {"d>>=5", 0x4E00, "03"},
    {"d<<=5", 0x4F00, "03"},
    {"d=d+d", 0x5000, "603"},
    {"d=d-d", 0x5200, "603"},
    {"d=d&d", 0x5400, "603"},
    {"d=d|d", 0x5600, "603"},
    {"d=d^d", 0x5800, "603"},
    {"p=p+p", 0x5A00, "603"},
    {"p=p+(p<<1)", 0x5C00, "603."},
    {"p=p+(p<<2)", 0x5E00, "603."},
    {"d=7(X)", 0x6000, "03"},
    {"d=7", 0x6000, "03"},
    {"d+=7", 0x6400, "03"},
    {"p=7(X)", 0x6800, "03"},
    {"p=7", 0x6800, "03"},
    {"p+=7", 0x6C00, "03"},
    {"d=[i++m]", 0x9D80, "035"},
    {"[i++m]=d", 0x9F80, "350"},
    {"d=[p++p]", 0x8000, "603"},
    {"[p++p]=d", 0x8800, "036"},
    {"d.L=W[p++p]", 0x8200, "603"},
    {"W[p++p]=d.L", 0x8A00, "036"},
    {"d.H=W[p++p]", 0x8400, "603"},
    {"W[p++p]=d.H", 0x8C00, "036"},
    {"d=W[p++p]", 0x8600, "603"},
    {"d=W[p++p](Z)", 0x8600, "603"},
    {"d=W[p++p](X)", 0x8E00, "603"},
    {"i+=m", 0x9E60, "02"},
    {"i-=m", 0x9E70, "02"},
    {"i+=m(BREV)", 0x9EE0, "02"},
    {"d=6(X)", 0xE1200000, "g0"},
    {"d=6", 0xE1200000, "g0"},
    {"p=6(X)", 0xE1280000, "g0"},
    {"p=6", 0xE1280000, "g0"},
    {"d=9(Z)", 0xE1800000, "g0"},
    {"p=9(Z)", 0xE1880000, "g0"},
    {"d.L=0", 0xE1000000, "g0"},
    {"p.L=0", 0xE1080000, "g0"},
    {"d.H=0", 0xE1400000, "g0"},
    {"p.H=0", 0xE1480000, "g0"},
    {"UNLINK", 0xE8010000, ""},
    {"d.L=ONESd", 0xC606C000, "90"},
    {"d.L=SIGNBITSd", 0xC6050000, "90"},
    {"d=PACK(d.L,d.L)", 0xC6040000, "903"},
    {"d=PACK(d.L,d.H)", 0xC6044000, "903"},
    {"d=PACK(d.H,d.L)", 0xC6048000, "903"},
    {"d=PACK(d.H,d.H)", 0xC604C000, "903"},
    {"d=MAX(d,d)", 0xC4070000, "930"},
    {"d=MIN(d,d)", 0xC4074000, "930"},
    {"d=ABSd", 0xC4078000, "93"},
    {"d=d>>>n", 0xC6820000, "903"},
    {"d=d<<5", 0xC6828000, "903"},
    {"d=d>>n", 0xC6828000, "903"},
    {"JUMP@", 0x2000, ""},
    {"JUMP.S@", 0x2000, ""},
    {"JUMP.L@", 0xE2000000, ""},
    {"CALL@", 0xE3000000, ""},
    {"IF!CCJUMP@", 0x1000, ""},
    {"IF!CCJUMP@(BP)", 0x1400, ""},
    {"IFCCJUMP@", 0x1800, ""},
    {"IFCCJUMP@(BP)", 0x1C00, ""},
};

// the ranges of the constants by their letter; n: the negated count of a right shift
const struct {
  char k;
  i32 lo, hi;
  u32 mask;
} CONSTS[] = {{'0', -32768, 65535, 0xFFFF}, {'1', 1, 1, 0}, {'2', 2, 2, 0}, {'3', -4, 3, 7}, {'4', 0, 15, 15}, {'5', 0, 31, 31}, {'6', -32768, 32767, 0xFFFF}, {'7', -64, 63, 127}, {'8', 0, 7, 7}, {'9', 0, 65535, 0xFFFF}, {'n', 0, 31, 63}};

char upper(char c) { return c >= 'a' && c <= 'z' ? (char)(c - 32) : c; }
bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isWord(char c) { return isDigit(c) || c == '_' || (upper(c) >= 'A' && upper(c) <= 'Z'); }

struct Bfin {
  AsmText& t;
  Vec<char> text;
  Vec<i64> val;
  Vec<std::string_view> to;  // the labels

  explicit Bfin(AsmText& a) : t(a) {}

  // registers and constants stand in the text by the letter of their kind
  void put(char kind, i64 v) {
    text.push(kind);
    val.push(v);
  }
  void reg(u32 r) { r == bfin::SP ? put('$', r & 7) : put(bfin::isR(r) ? 'd' : 'p', r & 7); }
  char last() const { return text.n ? text[text.n - 1] : '='; }

  // after a value a sign or a parenthesis belongs to no constant
  bool afterValue() const {
    const char c = last();
    return (c >= 'a' && c <= 'z') || c == '$' || c == ')' || c == ']' || c == '#';
  }
  // the end of the operand reference at i: %N, %cN, %[name]
  size_t refEnd(std::string_view s, size_t i) const {
    i++;
    if (i + 1 < s.size() && upper(s[i]) >= 'A' && upper(s[i]) <= 'Z')
      i++;
    if (i < s.size() && s[i] == '[')
      return std::min(s.find(']', i), s.size() - 1) + 1;
    while (i < s.size() && isDigit(s[i]))
      i++;
    return i;
  }
  bool constantAt(std::string_view s, size_t i) {
    while (i < s.size() && std::string_view("+-~( \t").find(s[i]) != std::string_view::npos)
      i++;
    AsmRef r;
    return i < s.size() && (isDigit(s[i]) || (s[i] == '%' && t.ref(s.substr(i, refEnd(s, i) - i), r) && r.k == AsmRef::Imm));
  }
  // from i to a flag's parenthesis, a comma or the closing bracket
  size_t constantEnd(std::string_view s, size_t i) const {
    u32 open = 0;
    bool value = false;
    for (; i < s.size(); i++) {
      const char c = s[i];
      if (c == '%') {
        i = refEnd(s, i) - 1;
        value = true;
        continue;
      }
      if (!open && (c == ')' || c == ',' || c == ']' || (c == '(' && value)))
        break;
      open += c == '(';
      open -= c == ')';
      if (c != ' ' && c != '\t')
        value = isWord(c) || c == ')';
    }
    return i;
  }
  // a register's or a flag's name, or a range of registers up to R7 or P5; else the word as it is
  void word(std::string_view w, std::string_view rest) {
    Vec<char> up;
    for (char c : w)
      up.push(upper(c));
    const std::string_view u(up.p, up.n);
    if ((u == "R7" || u == "P5") && rest.size() > 1 && rest[0] == ':')
      return put(u == "R7" ? 'r' : 'q', 0);
    static constexpr const char* kinds[] = {"dR0 R1 R2 R3 R4 R5 R6 R7", "pP0 P1 P2 P3 P4 P5 . FP", "$SP", "iI0 I1 I2 I3", "mM0 M1 M2 M3", "bB0 B1 B2 B3", "lL0 L1 L2 L3",
                                            // the register groups 4, 6 and 7 of the reference's table C-4 from 4 << 3 | 6 on
                                            "sASTAT RETS . . . . . . . . LC0 LT0 LB0 LC1 LT1 LB1 CYCLES CYCLES2 USP SEQSTAT SYSCFG RETI RETX RETN RETE EMUDAT",
                                            "fAZ AN AC0_COPY V_COPY . . AQ . RND_MOD . . . AC0 AC1 . . AV0 AV0S AV1 AV1S . . . . V VS"};
    for (const char* k : kinds)
      if (const i32 n = nthName(k + 1, u); n >= 0)
        return put(k[0], *k == 's' ? n + 38 : *k == '$' ? 6
                                                        : n);
    for (char c : up)
      text.push(c);
  }
  void label(std::string_view s, size_t& i) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t'))
      i++;
    size_t e = i;
    while (e < s.size() && s[e] != ' ' && s[e] != '\t' && s[e] != ',' && s[e] != ')' && s[e] != '(')
      e++;
    to.push(s.substr(i, e - i));
    text.push('@');
    i = e;
  }
  std::string_view norm() const { return std::string_view(text.p, text.n); }

  void scan(std::string_view s) {
    for (size_t i = 0, e; i < s.size(); i = e) {
      const char c = s[i];
      e = i + 1;
      AsmRef r;
      if (c == ' ' || c == '\t')
        continue;
      if ((c == '-' || c == '+') && e < s.size() && s[e] == c) {
        text.push(c), text.push(c), e++;
        continue;
      }
      if (afterValue() ? isDigit(c) || c == '%' : norm() != "LSETUP" && constantAt(s, i)) {
        if (afterValue())
          t.bad("unsupported operands", s);
        e = constantEnd(s, i);
        const std::string_view v = AsmText::asmTrim(s.substr(i, e - i));
        put('#', t.constant(v));
        continue;
      }
      // a displacement: [P0 - 4] is [P0 + -4]
      if (c == '-' && text.n > 1 && text[text.n - 2] == '[' && constantAt(s, i)) {
        text.push('+');
        e = constantEnd(s, i);
        put('#', t.constant(AsmText::asmTrim(s.substr(i, e - i))));
        continue;
      }
      if (c == '%') {
        e = refEnd(s, i);
        if (!t.ref(s.substr(i, e - i), r))
          t.bad("invalid operand reference", s);
        if (r.k == AsmRef::Mem)
          text.push('[');
        reg(r.phys);
        if (r.k == AsmRef::Mem)
          text.push(']');
        if (r.mod == 'h' || r.mod == 'd')
          text.push('.'), text.push(r.mod == 'h' ? 'L' : 'H');
        continue;
      }
      if (!isWord(c)) {
        text.push(c);
        // the second and first label of LSETUP (1f, 2f)
        if ((c == '(' && norm() == "LSETUP(") || (c == ',' && norm() == "LSETUP(@,"))
          label(s, e);
        continue;
      }
      while (e < s.size() && isWord(s[e]))
        e++;
      const u32 from = text.n;
      word(s.substr(i, e - i), s.substr(e));
      if (text.back() == 'r' || text.back() == 'q') {
        const size_t d = e + 1;
        i64 v = 0;
        e = d + 1;
        if (!t.number(s.substr(d, 1), v) || v < 0 || v > (text.back() == 'r' ? 7 : 5))
          t.bad("invalid range of registers", s);
        val.back() = v;
        continue;
      }
      if (const std::string_view w = norm().substr(from); w == "JUMP" || w == "CALL") {
        if (e + 1 < s.size() && s[e] == '.' && (upper(s[e + 1]) == 'S' || upper(s[e + 1]) == 'L')) {
          text.push('.'), text.push(upper(s[e + 1]));
          e += 2;
        }
        size_t b = e;
        while (b < s.size() && (s[b] == ' ' || s[b] == '\t'))
          b++;
        if (b < s.size() && s[b] != '(')
          label(s, e);
      }
    }
  }

  // the text is the pattern p's: its operands' fields at the bits in at
  bool match(const char* p, const char* at, u32& fields) const {
    u32 v = 0;
    fields = 0;
    if (std::string_view(p).size() != text.n)
      return false;
    for (u32 k = 0; k < text.n; k++) {
      const char want = p[k], is = text[k];
      const bool value = is == '#' || is == '$' || (is >= 'a' && is <= 'z');
      u32 bits = value ? (u32)val[v] : 0;
      if (is == '#') {
        bool fits = false;
        for (const auto& c : CONSTS)
          if (c.k == want && val[v] >= c.lo && val[v] <= c.hi)
            fits = true, bits = (u32)(want == 'n' ? -val[v] : val[v]) & c.mask;
        if (!fits)
          return false;
      } else if (is != want && !(is == '$' && want == 'p'))
        return false;
      if (value) {
        const char b = at[v++];
        if (b != '.')
          fields |= bits << (b >= 'a' ? b - 'a' + 10 : b - '0');
      }
    }
    return true;
  }
  void out(u32 op) {
    if (op >> 16)
      t.emit(op >> 16, 2);
    t.emit(op & 0xFFFF, 2);
  }

  // registers as moves and the stack name them: the group << 3 | the number
  u32 any(char kind, i64 v) const {
    switch (kind) {
    case 'd': return (u32)v;
    case 'p':
    case '$': return 8 | (u32)v;
    case 'i': return 16 | (u32)v;
    case 'm': return 20 | (u32)v;
    case 'b': return 24 | (u32)v;
    case 'l': return 28 | (u32)v;
    case 's': return (u32)v;
    default: return ~0u;
    }
  }
  bool move() {
    if (text.n != 3 || text[1] != '=' || val.n != 2)
      return false;
    const u32 d = any(text[0], val[0]), s = any(text[2], val[1]), usp = 56, emudat = 63;
    if (d == ~0u || s == ~0u)
      return false;
    // a system register to or from a data register or a pointer, from USP; USP as a pointer; EMUDAT and any
    if (s != emudat && d != emudat &&
        ((s >= 32 && s != usp && d >= 16) || (d >= 32 && d != usp && s >= 16 && s != usp) || (d == usp && s >= 16 && s != usp) || (s == usp && d >= 16 && d < 32)))
      return false;
    out(0x3000 | (d >> 3) << 9 | (s >> 3) << 6 | (d & 7) << 3 | (s & 7));
    return true;
  }
  // I0 = 8 (X), M0.L = 4 and the like
  bool indexConstant() {
    const std::string_view x = norm().substr(text.n ? 1 : 0);
    const u32 r = val.n == 2 ? any(text[0], val[0]) : ~0u;
    const u32 half = x == ".L=#" ? 0 : x == ".H=#"             ? 0x40
                                   : x == "=#(Z)"              ? 0x80
                                   : x == "=#" || x == "=#(X)" ? 0x20
                                                               : ~0u;
    if (r < 16 || r > 31 || half == ~0u || val[1] < (half == 0x80 ? 0 : -0x8000) || val[1] > (half == 0x20 ? 0x7FFF : 0xFFFF))
      return false;
    t.emit(0xE100 | half | r, 2), t.emit((u32)val[1] & 0xFFFF, 2);
    return true;
  }
  bool stack() {
    const std::string_view x = norm();
    if (x.size() == 7 && x.substr(0, 6) == "[--$]=" && val.n == 2) {
      const u32 r = any(x[6], val[1]);
      return r != ~0u && (out(0x0140 | r), true);
    }
    if (x.size() == 7 && x.substr(1) == "=[$++]" && val.n == 2) {
      const u32 r = any(x[0], val[0]);
      return r != ~0u && r != 14 && r >= 16 && (out(0x0100 | r), true);
    }
    return false;
  }

  // R0 = W[P0 + 2] (Z), [P0++] = R0 and the like
  bool access() {
    std::string_view x = norm();
    const bool store = x.size() > 2 && x.substr(x.size() - 2, 1) == "=" && x.back() != ']';
    const char kind = store ? x.back() : x.empty() ? 0
                                                   : x[0];
    if ((kind != 'd' && kind != 'p' && kind != '$') || (!store && (x.size() < 2 || x[1] != '=')))
      return false;
    x = store ? x.substr(0, x.size() - 2) : x.substr(2);
    const u32 sz = x.substr(0, 2) == "W[" ? 1 : x.substr(0, 2) == "B[" ? 2
                                                                       : 0;
    x = x.substr(sz > 0);
    u32 z = kind != 'd';
    if (sz) {
      if (z)
        return false;
      if (!store) {
        const std::string_view fl = x.size() > 3 ? x.substr(x.size() - 3) : x;
        z = fl == "(X)";
        if (z || fl == "(Z)")
          x = x.substr(0, x.size() - 3);
      }
    }
    if (x.size() < 3 || x[0] != '[' || x.back() != ']' || val.n < 2)
      return false;
    x = x.substr(1, x.size() - 2);
    const u32 v = (u32)val[store ? val.n - 1 : 0], base = (u32)val[store ? 0 : 1], w = store;
    const u32 rest = x.substr(1) == "++" ? 0 : x.substr(1) == "--" ? 1
                                           : x.size() == 1         ? 2
                                                                   : 3;
    // [I0]: words of data registers
    if (x[0] == 'i' && !sz && !z && rest < 3)
      return out(0x9C00 | w << 9 | rest << 7 | base << 3 | v), true;
    if (x[0] != 'p' && x[0] != '$')
      return false;
    if (rest < 3 && !(kind != 'd' && !store && rest < 2 && v == base))
      return out(0x9000 | sz << 10 | w << 9 | rest << 7 | z << 6 | base << 3 | v), true;
    if (x.substr(1) != "+#" || val.n < 3)
      return false;
    const i64 off = val[store ? 1 : 2], n = off >> (2 - sz);
    if (off & ((4 >> sz) - 1) || n < -32768 || n > 32767)
      return false;
    if (n >= 0 && n < 16 && sz < 2)
      out(0xA000 | w << 12 | (!sz ? z * 3 : store || z ? 2 - w
                                                       : 1)
                                 << 10 |
          (u32)n << 6 | base << 3 | v);
    else if (!sz && base == 7 && n < 0 && n >= -32)
      out(0xB800 | w << 9 | ((u32)n & 31) << 4 | z << 3 | v);
    else
      out((0xE400 | w << 9 | z << 8 | sz << 6 | base << 3 | v) << 16 | ((u32)n & 0xFFFF));
    return true;
  }
  // LSETUP (1f, 2f) LC0 = P0 >> 1
  bool loop() {
    std::string_view x = norm();
    if (x.substr(0, 11) != "LSETUP(@,@)")
      return false;
    x = x.substr(11);
    const u32 mode = x == "s" ? 0 : x == "s=p"                 ? 1
                                : x == "s=p>>#" && val[2] == 1 ? 3
                                                               : 4;
    if (mode > 3 || (val[0] != 48 && val[0] != 51))
      return false;
    t.emit(0xE080 | mode << 5 | (val[0] == 51) << 4, 2);
    t.jump(to[0], BFIN_LOOP, 2);
    t.emit(mode ? (u32)val[1] << 12 : 0, 2);
    t.jump(to[1], BFIN_LOOPEND, 2);
    return true;
  }

  bool run() {
    scan(t.line);
    u32 fields;
    if (norm().substr(0, 8) == "TESTSET(" && val.n && val[0] > 5)
      return false;
    for (const auto& i : insts) {
      if (!match(i.text, i.at, fields))
        continue;
      out(i.op | fields);
      if (to.n)
        t.jump(to[0], i.op >> 16 ? BFIN_J24 : i.op == 0x2000 ? BFIN_J12
                                                             : BFIN_B10,
               i.op >> 16 ? 4 : 2);
      return true;
    }
    // Pd = Ps << 1 adds, and (Rd + Rs) << n is into Rd; with SP as with the other pointers
    if (norm().find("<<#") != std::string_view::npos)
      for (char& c : text)
        c = c == '$' ? 'p' : c;
    if (norm() == "p=p<<#" && val[2] == 1)
      return out(0x5A00 | (u32)val[0] << 6 | (u32)val[1] << 3 | (u32)val[1]), true;
    const bool ptr = norm() == "p=(p+p)<<#";
    if ((ptr || norm() == "d=(d+d)<<#") && val[0] == val[1] && (val[3] == 1 || val[3] == 2))
      return out(((ptr ? 0x4540 : 0x40C0) + ((u32)val[3] << 6)) | (u32)val[2] << 3 | (u32)val[0]), true;
    return move() || indexConstant() || stack() || access() || loop();
  }
};

}  // namespace

bool asmBfin(AsmText& t) {
  Bfin b(t);
  return b.run();
}

}  // namespace rivr_c
