// rivr - C/C++ front end (PowerPC assembler text, Power ISA books I to III)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "asm_text.h"

namespace rivr_c {

namespace {

enum Fmt : u8 {
  NONE,    // no operands
  TAB,     // rt, ra, rb
  TA,      // rt, ra
  TBA,     // rt, rb, ra: sub
  ASB,     // ra, rs, rb
  AS,      // ra, rs
  ASS,     // ra, rs, with rs twice: mr, not
  TASI,    // rt, ra, signed immediate
  TAMI,    // the same with the negated immediate: subi
  ASUI,    // ra, rs, unsigned immediate
  TSI,     // rt, signed immediate: li, lis
  MEM,     // rt, d(ra)
  MEMDS,   // rt, d(ra), d a multiple of 4
  MEMX,    // rt, ra, rb
  AB,      // ra, rb: the cache's
  CMP,     // [cr,] ra, rb
  CMPSI,   // [cr,] ra, signed immediate
  CMPUI,   // [cr,] ra, unsigned immediate
  T1,      // rt
  MFSPR,   // rt, number
  MTSPR,   // number, rs
  MTCRF,   // mask, rs
  RLW,     // ra, rs, sh, mb, me
  RLWR,    // ra, rs, rb, mb, me
  RLD,     // ra, rs, sh, mb
  SHW,     // ra, rs, sh
  SHD,     // ra, rs, sh of 6 bits
  FTAB,    // ft, fa, fb
  FTAC,    // ft, fa, fc
  FTACB,   // ft, fa, fc, fb
  FTB,     // ft, fb
  FT,      // ft
  FCMP,    // cr, fa, fb
  FMEM,    // ft, d(ra)
  FMEMX,   // ft, ra, rb
  MTFSF,   // mask, fb
  CRBIT,   // a bit of the FPSCR
  TRAPI,   // to, ra, signed immediate
  TRAPR,   // to, ra, rb
  CR3,     // three bits of the condition register
  CR2,     // two, the second twice
  CR1,     // one, three times
  MCRF,    // cr, cr
  MFOCRF,  // rt, mask of one field
  MTOCRF,  // mask of one field, rs
  ISEL,    // rt, ra, rb, bit
  MFSR,    // rt, segment register
  MTSR,    // segment register, rs
  TB,      // rt, rb
  B1,      // rb
  // shorthands of the rotates
  SLWI,
  SRWI,
  CLRLWI,
  ROTLWI,
  SLDI,
  SRDI,
  CLRLDI,
  ROTLDI,
};

enum : u8 { RC = 1,     // has a record form
            W64 = 2,    // of 64-bit processors
            LRW = 4 };  // writes the return address or returns

constexpr u32 X(u32 xo) { return 31u << 26 | xo << 1; }
constexpr u32 XL(u32 xo) { return 19u << 26 | xo << 1; }
constexpr u32 F63(u32 xo) { return 63u << 26 | xo << 1; }
constexpr u32 F59(u32 xo) { return 59u << 26 | xo << 1; }
constexpr u32 SPR(u32 n) { return (n & 31) << 16 | (n >> 5) << 11; }

const struct {
  const char* mn;
  u32 op;
  Fmt f;
  u8 fl = 0;
} insts[] = {
    {"nop", 0x60000000, NONE},
    {"sync", X(598), NONE},
    {"hwsync", X(598), NONE},
    {"lwsync", X(598) | 1 << 21, NONE},
    {"ptesync", X(598) | 2 << 21, NONE, W64},
    {"eieio", X(854), NONE},
    {"isync", 0x4C00012C, NONE},
    {"sc", 0x44000002, NONE},
    {"trap", X(4) | 31 << 21, NONE},
    {"blr", 0x4E800020, NONE, LRW},
    {"bctr", 0x4E800420, NONE},
    {"rfi", 0x4C000064, NONE},
    {"rfid", 0x4C000024, NONE, W64},
    {"tlbsync", X(566), NONE},
    {"add", X(266), TAB, RC},
    {"addc", X(10), TAB, RC},
    {"adde", X(138), TAB, RC},
    {"addze", X(202), TA, RC},
    {"addme", X(234), TA, RC},
    {"subf", X(40), TAB, RC},
    {"subfc", X(8), TAB, RC},
    {"subfe", X(136), TAB, RC},
    {"subfze", X(200), TA, RC},
    {"subfme", X(232), TA, RC},
    {"sub", X(40), TBA, RC},
    {"subc", X(8), TBA, RC},
    {"neg", X(104), TA, RC},
    {"mullw", X(235), TAB, RC},
    {"mulhw", X(75), TAB, RC},
    {"mulhwu", X(11), TAB, RC},
    {"mulld", X(233), TAB, RC | W64},
    {"mulhd", X(73), TAB, RC | W64},
    {"mulhdu", X(9), TAB, RC | W64},
    {"divw", X(491), TAB, RC},
    {"divwu", X(459), TAB, RC},
    {"divd", X(489), TAB, RC | W64},
    {"divdu", X(457), TAB, RC | W64},
    {"and", X(28), ASB, RC},
    {"andc", X(60), ASB, RC},
    {"or", X(444), ASB, RC},
    {"orc", X(412), ASB, RC},
    {"xor", X(316), ASB, RC},
    {"nand", X(476), ASB, RC},
    {"nor", X(124), ASB, RC},
    {"eqv", X(284), ASB, RC},
    {"cmpb", X(508), ASB},
    {"slw", X(24), ASB, RC},
    {"srw", X(536), ASB, RC},
    {"sraw", X(792), ASB, RC},
    {"sld", X(27), ASB, RC | W64},
    {"srd", X(539), ASB, RC | W64},
    {"srad", X(794), ASB, RC | W64},
    {"mr", X(444), ASS, RC},
    {"not", X(124), ASS, RC},
    {"extsb", X(954), AS, RC},
    {"extsh", X(922), AS, RC},
    {"extsw", X(986), AS, RC | W64},
    {"cntlzw", X(26), AS, RC},
    {"cntlzd", X(58), AS, RC | W64},
    {"popcntb", X(122), AS},
    {"popcntw", X(378), AS},
    {"popcntd", X(506), AS, W64},
    {"addi", 14u << 26, TASI},
    {"addis", 15u << 26, TASI},
    {"addic", 12u << 26, TASI},
    {"addic.", 13u << 26, TASI},
    {"subi", 14u << 26, TAMI},
    {"subfic", 8u << 26, TASI},
    {"mulli", 7u << 26, TASI},
    {"li", 14u << 26, TSI},
    {"lis", 15u << 26, TSI},
    {"ori", 24u << 26, ASUI},
    {"oris", 25u << 26, ASUI},
    {"xori", 26u << 26, ASUI},
    {"xoris", 27u << 26, ASUI},
    {"andi.", 28u << 26, ASUI},
    {"andis.", 29u << 26, ASUI},
    {"lwz", 32u << 26, MEM},
    {"lwzu", 33u << 26, MEM},
    {"lbz", 34u << 26, MEM},
    {"lbzu", 35u << 26, MEM},
    {"stw", 36u << 26, MEM},
    {"stwu", 37u << 26, MEM},
    {"stb", 38u << 26, MEM},
    {"stbu", 39u << 26, MEM},
    {"lhz", 40u << 26, MEM},
    {"lhzu", 41u << 26, MEM},
    {"lha", 42u << 26, MEM},
    {"lhau", 43u << 26, MEM},
    {"sth", 44u << 26, MEM},
    {"sthu", 45u << 26, MEM},
    {"lmw", 46u << 26, MEM},
    {"stmw", 47u << 26, MEM},
    {"lfs", 48u << 26, FMEM},
    {"lfsu", 49u << 26, FMEM},
    {"lfd", 50u << 26, FMEM},
    {"lfdu", 51u << 26, FMEM},
    {"stfs", 52u << 26, FMEM},
    {"stfsu", 53u << 26, FMEM},
    {"stfd", 54u << 26, FMEM},
    {"stfdu", 55u << 26, FMEM},
    {"ld", 58u << 26, MEMDS, W64},
    {"ldu", 58u << 26 | 1, MEMDS, W64},
    {"lwa", 58u << 26 | 2, MEMDS, W64},
    {"std", 62u << 26, MEMDS, W64},
    {"stdu", 62u << 26 | 1, MEMDS, W64},
    {"lwzx", X(23), MEMX},
    {"lwzux", X(55), MEMX},
    {"lbzx", X(87), MEMX},
    {"lhzx", X(279), MEMX},
    {"lhax", X(343), MEMX},
    {"lwax", X(341), MEMX, W64},
    {"ldx", X(21), MEMX, W64},
    {"stwx", X(151), MEMX},
    {"stwux", X(183), MEMX},
    {"stbx", X(215), MEMX},
    {"sthx", X(407), MEMX},
    {"stdx", X(149), MEMX, W64},
    {"lwbrx", X(534), MEMX},
    {"lhbrx", X(790), MEMX},
    {"ldbrx", X(532), MEMX, W64},
    {"stwbrx", X(662), MEMX},
    {"sthbrx", X(918), MEMX},
    {"stdbrx", X(660), MEMX, W64},
    {"lwarx", X(20), MEMX},
    {"lbarx", X(52), MEMX},
    {"lharx", X(116), MEMX},
    {"ldarx", X(84), MEMX, W64},
    {"stwcx.", X(150) | 1, MEMX},
    {"stbcx.", X(694) | 1, MEMX},
    {"sthcx.", X(726) | 1, MEMX},
    {"stdcx.", X(214) | 1, MEMX, W64},
    {"lfsx", X(535), FMEMX},
    {"lfdx", X(599), FMEMX},
    {"lfiwax", X(855), FMEMX},
    {"stfsx", X(663), FMEMX},
    {"stfdx", X(727), FMEMX},
    {"stfiwx", X(983), FMEMX},
    {"dcbf", X(86), AB},
    {"dcbst", X(54), AB},
    {"dcbt", X(278), AB},
    {"dcbtst", X(246), AB},
    {"dcbz", X(1014), AB},
    {"dcbi", X(470), AB},
    {"dcba", X(758), AB},
    {"icbi", X(982), AB},
    {"crand", XL(257), CR3},
    {"crnand", XL(225), CR3},
    {"cror", XL(449), CR3},
    {"crxor", XL(193), CR3},
    {"crnor", XL(33), CR3},
    {"creqv", XL(289), CR3},
    {"crandc", XL(129), CR3},
    {"crorc", XL(417), CR3},
    {"crmove", XL(449), CR2},
    {"crnot", XL(33), CR2},
    {"crset", XL(289), CR1},
    {"crclr", XL(193), CR1},
    {"mcrf", XL(0), MCRF},
    {"mfocrf", X(19) | 1 << 20, MFOCRF},
    {"mtocrf", X(144) | 1 << 20, MTOCRF},
    {"isel", X(15), ISEL},
    {"isellt", X(15), TAB},
    {"iselgt", X(15) | 1 << 6, TAB},
    {"iseleq", X(15) | 2 << 6, TAB},
    {"tw", X(4), TRAPR},
    {"td", X(68), TRAPR, W64},
    {"mfpvr", X(339) | SPR(287), T1},
    {"dcbzl", X(1014) | 1 << 21, AB},
    {"mfsr", X(595), MFSR},
    {"mtsr", X(210), MTSR},
    {"mfsrin", X(659), TB},
    {"mtsrin", X(242), TB},
    {"tlbie", X(306), B1},
    {"tlbiel", X(274), B1, W64},
    {"tlbia", X(370), NONE},
    {"slbie", X(434), B1, W64},
    {"slbia", X(498), NONE, W64},
    {"slbmte", X(402), TB, W64},
    {"slbmfee", X(915), TB, W64},
    {"slbmfev", X(851), TB, W64},
    {"cmpw", X(0), CMP},
    {"cmplw", X(32), CMP},
    {"cmpd", X(0) | 1 << 21, CMP, W64},
    {"cmpld", X(32) | 1 << 21, CMP, W64},
    {"cmpwi", 11u << 26, CMPSI},
    {"cmplwi", 10u << 26, CMPUI},
    {"cmpdi", 11u << 26 | 1 << 21, CMPSI, W64},
    {"cmpldi", 10u << 26 | 1 << 21, CMPUI, W64},
    {"mfcr", X(19), T1},
    {"mtcr", X(144) | 0xFF000, T1},
    {"mtcrf", X(144), MTCRF},
    {"mfmsr", X(83), T1},
    {"mtmsr", X(146), T1},
    {"mtmsrd", X(178), T1, W64},
    {"mftb", X(371) | SPR(268), T1},
    {"mftbl", X(371) | SPR(268), T1},
    {"mftbu", X(371) | SPR(269), T1},
    {"mfxer", X(339) | SPR(1), T1},
    {"mflr", X(339) | SPR(8), T1},
    {"mfctr", X(339) | SPR(9), T1},
    {"mtxer", X(467) | SPR(1), T1},
    {"mtlr", X(467) | SPR(8), T1, LRW},
    {"mtctr", X(467) | SPR(9), T1},
    {"mfspr", X(339), MFSPR},
    {"mtspr", X(467), MTSPR},
    {"rlwinm", 21u << 26, RLW, RC},
    {"rlwimi", 20u << 26, RLW, RC},
    {"rlwnm", 23u << 26, RLWR, RC},
    {"rldicl", 30u << 26, RLD, RC | W64},
    {"rldicr", 30u << 26 | 1 << 2, RLD, RC | W64},
    {"rldic", 30u << 26 | 2 << 2, RLD, RC | W64},
    {"rldimi", 30u << 26 | 3 << 2, RLD, RC | W64},
    {"srawi", X(824), SHW, RC},
    {"sradi", X(826), SHD, RC | W64},
    {"slwi", 21u << 26, SLWI, RC},
    {"srwi", 21u << 26, SRWI, RC},
    {"clrlwi", 21u << 26, CLRLWI, RC},
    {"rotlwi", 21u << 26, ROTLWI, RC},
    {"sldi", 30u << 26 | 1 << 2, SLDI, RC | W64},
    {"srdi", 30u << 26, SRDI, RC | W64},
    {"clrldi", 30u << 26, CLRLDI, RC | W64},
    {"rotldi", 30u << 26, ROTLDI, RC | W64},
    {"twi", 3u << 26, TRAPI},
    {"tdi", 2u << 26, TRAPI, W64},
    {"fadd", F63(21), FTAB, RC},
    {"fadds", F59(21), FTAB, RC},
    {"fsub", F63(20), FTAB, RC},
    {"fsubs", F59(20), FTAB, RC},
    {"fdiv", F63(18), FTAB, RC},
    {"fdivs", F59(18), FTAB, RC},
    {"fmul", F63(25), FTAC, RC},
    {"fmuls", F59(25), FTAC, RC},
    {"fmadd", F63(29), FTACB, RC},
    {"fmadds", F59(29), FTACB, RC},
    {"fmsub", F63(28), FTACB, RC},
    {"fmsubs", F59(28), FTACB, RC},
    {"fnmadd", F63(31), FTACB, RC},
    {"fnmadds", F59(31), FTACB, RC},
    {"fnmsub", F63(30), FTACB, RC},
    {"fnmsubs", F59(30), FTACB, RC},
    {"fsel", F63(23), FTACB, RC},
    {"fsqrt", F63(22), FTB, RC},
    {"fsqrts", F59(22), FTB, RC},
    {"fres", F59(24), FTB, RC},
    {"frsqrte", F63(26), FTB, RC},
    {"fmr", F63(72), FTB, RC},
    {"fneg", F63(40), FTB, RC},
    {"fabs", F63(264), FTB, RC},
    {"fnabs", F63(136), FTB, RC},
    {"frsp", F63(12), FTB, RC},
    {"fctiw", F63(14), FTB, RC},
    {"fctiwz", F63(15), FTB, RC},
    {"fctid", F63(814), FTB, RC | W64},
    {"fctidz", F63(815), FTB, RC | W64},
    {"fcfid", F63(846), FTB, RC | W64},
    {"fcmpu", F63(0), FCMP},
    {"fcmpo", F63(32), FCMP},
    {"mffs", F63(583), FT, RC},
    {"mtfsf", F63(711), MTFSF, RC},
    {"mtfsb0", F63(70), CRBIT, RC},
    {"mtfsb1", F63(38), CRBIT, RC},
};

struct Ppc {
  AsmText& t;

  // a register of 32: r3, 3 or %%r3, f1, or an operand of its file (32: float)
  u32 reg(std::string_view s, u32 file = 0) {
    AsmRef r;
    if (std::string_view n = t.regName(s); n.size())
      s = n;
    else if (t.ref(s, r)) {
      if (r.k != AsmRef::Reg || r.phys < file || r.phys >= file + 32)
        t.bad("not a register of the instruction's kind", s);
      return r.phys - file;
    }
    if (s == "sp" && !file)
      return 1;
    if (s.size() && s[0] == (file ? 'f' : 'r'))
      s.remove_prefix(1);
    i64 v;
    if (!t.number(s, v) || v < 0 || v > 31)
      t.bad("invalid register", s);
    return (u32)v;
  }
  u32 cr(std::string_view s) {
    if (std::string_view n = t.regName(s); n.size())
      s = n;
    if (s.substr(0, 2) == "cr")
      s.remove_prefix(2);
    return (u32)t.constant(s, 0, 7);
  }
  // a bit of the condition register: 0 to 31, eq, 4*cr1+eq
  u32 crBit(std::string_view s) {
    static const char* const names[] = {"lt", "gt", "eq", "so", "un"};
    const size_t p = s.find('+');
    if (p != std::string_view::npos && s.find("cr") != std::string_view::npos) {
      std::string_view f = AsmText::asmTrim(s.substr(0, p));
      if (f.substr(0, 2) == "4*")
        f = AsmText::asmTrim(f.substr(2));
      else if (f.size() > 2 && f.substr(f.size() - 2) == "*4")
        f = AsmText::asmTrim(f.substr(0, f.size() - 2));
      else
        t.bad("invalid condition register bit", s);
      const u32 b = crBit(AsmText::asmTrim(s.substr(p + 1)));
      if (b > 3)
        t.bad("invalid condition register bit", s);
      return cr(f) * 4 + b;
    }
    for (u32 k = 0; k < countof(names); k++)
      if (s == names[k])
        return std::min(k, 3u);
    return (u32)t.constant(s, 0, 31);
  }
  // the mask of one field
  u32 crMask(std::string_view s) {
    const u32 m = (u32)t.constant(s, 1, 128);
    if (m & (m - 1))
      t.bad("a mask of more than one field", s);
    return m << 12;
  }
  // ra and the displacement of d(ra), or a memory operand
  u32 mem(std::string_view s, i64 step) {
    AsmRef r;
    if (t.ref(s, r) && r.k == AsmRef::Mem && !r.mod)
      return r.phys << 16;
    const size_t p = s.rfind('(');
    if (p == std::string_view::npos || s.back() != ')')
      t.bad("invalid memory operand", s);
    std::string_view d = AsmText::asmTrim(s.substr(0, p));
    const i64 v = d.size() ? t.constant(d, -32768, 32767) : 0;
    if (v % step)
      t.bad("misaligned displacement", s);
    return reg(AsmText::asmTrim(s.substr(p + 1, s.size() - p - 2))) << 16 | ((u32)v & 0xFFFF);
  }
  // ra and rb from the arguments at k: two, or one memory operand (%y0)
  u32 indexed(u32 k) {
    AsmRef r;
    if (t.args.n == k + 1 && t.ref(t.args[k], r) && r.k == AsmRef::Mem && r.mod == 'y')
      return r.phys << 11;
    want(k + 2);
    return reg(t.args[k]) << 16 | reg(t.args[k + 1]) << 11;
  }
  // The invalid forms: an update of r0 or of the register loaded, a multiple
  // load of its own base
  u32 valid(u32 w) {
    const u32 op = w >> 26, xo = w >> 1 & 1023, rt = w >> 21 & 31, ra = w >> 16 & 31;
    const bool x = op == 31, ds = op == 58 || op == 62;
    const bool update = x ? (xo & 61) == 53 : ds ? (w & 3) == 1
                                                 : op & 1 && op != 47;
    const bool load = x ? !(xo & (128 | 512)) : ds ? op == 58
                                                   : op < 48 && !(op & 4);
    if ((update && (!ra || (load && ra == rt))) || (op == 46 && ra >= rt))
      t.bad("an invalid form of the instruction", t.line);
    return w;
  }
  void want(u32 n) {
    if (t.args.n != n)
      t.bad("wrong number of operands", t.line);
  }

  u32 operands(u32 op, Fmt f) {
    const Vec<std::string_view>& a = t.args;
    auto R = [&](u32 k) { return reg(a[k]); };
    auto F = [&](u32 k) { return reg(a[k], t.T.regByName("f0")); };
    auto C = [&](u32 k, i64 lo, i64 hi) { return (u32)t.constant(a[k], lo, hi); };
    auto rlw = [&](u32 sh, u32 mb, u32 me) { return R(1) << 21 | R(0) << 16 | sh << 11 | mb << 6 | me << 1; };
    auto rld = [&](u32 sh, u32 m) { return R(1) << 21 | R(0) << 16 | (sh & 31) << 11 | (m & 31) << 6 | (m >> 5) << 5 | (sh >> 5) << 1; };
    static const u8 counts[] = {0, 3, 2, 3, 3, 2, 2, 3, 3, 3, 2, 2, 2};
    if (f < countof(counts))
      want(counts[f]);
    switch (f) {
    case NONE: return op;
    case TAB: return op | R(0) << 21 | R(1) << 16 | R(2) << 11;
    case TA: return op | R(0) << 21 | R(1) << 16;
    case TBA: return op | R(0) << 21 | R(2) << 16 | R(1) << 11;
    case ASB: return op | R(1) << 21 | R(0) << 16 | R(2) << 11;
    case AS: return op | R(1) << 21 | R(0) << 16;
    case ASS: return op | R(1) << 21 | R(0) << 16 | R(1) << 11;
    case TASI: return op | R(0) << 21 | R(1) << 16 | (C(2, -32768, op >> 26 == 15 ? 65535 : 32767) & 0xFFFF);
    case TAMI: return op | R(0) << 21 | R(1) << 16 | ((0 - C(2, -32767, 32768)) & 0xFFFF);
    case ASUI: return op | R(1) << 21 | R(0) << 16 | C(2, 0, 65535);
    case TSI: return op | R(0) << 21 | (C(1, -32768, op >> 26 == 15 ? 65535 : 32767) & 0xFFFF);
    case MEM: return valid(op | R(0) << 21 | mem(a[1], 1));
    case MEMDS: return valid(op | R(0) << 21 | mem(a[1], 4));
    case FMEM: want(2); return valid(op | F(0) << 21 | mem(a[1], 1));
    case MEMX:
      if (!a.n)
        want(3);
      return valid(op | R(0) << 21 | indexed(1));
    case FMEMX:
      if (!a.n)
        want(3);
      return valid(op | F(0) << 21 | indexed(1));
    case AB: return op | indexed(0);
    case CMP:
    case CMPSI:
    case CMPUI: {
      const u32 k = a.n == 3;
      want(2 + k);
      op |= (k ? cr(a[0]) << 23 : 0) | R(k) << 16;
      return op | (f == CMP ? R(k + 1) << 11 : f == CMPSI ? C(k + 1, -32768, 32767) & 0xFFFF
                                                          : C(k + 1, 0, 65535));
    }
    case T1: want(1); return op | R(0) << 21;
    case MFSPR: want(2); return op | R(0) << 21 | SPR(C(1, 0, 1023));
    case MTSPR: {
      want(2);
      const u32 n = C(0, 0, 1023);
      if (n == 8 && t.function)
        t.bad("a write of the return address", t.line);
      return op | R(1) << 21 | SPR(n);
    }
    case MTCRF: want(2); return op | C(0, 0, 255) << 12 | R(1) << 21;
    case RLW: want(5); return op | rlw(C(2, 0, 31), C(3, 0, 31), C(4, 0, 31));
    case RLWR: want(5); return op | rlw(R(2), C(3, 0, 31), C(4, 0, 31));
    case RLD: want(4); return op | rld(C(2, 0, 63), C(3, 0, 63));
    case SHW: want(3); return op | rlw(C(2, 0, 31), 0, 0);
    case SHD: {
      want(3);
      const u32 sh = C(2, 0, 63);
      return op | R(1) << 21 | R(0) << 16 | (sh & 31) << 11 | (sh >> 5) << 1;
    }
    case FTAB: want(3); return op | F(0) << 21 | F(1) << 16 | F(2) << 11;
    case FTAC: want(3); return op | F(0) << 21 | F(1) << 16 | F(2) << 6;
    case FTACB: want(4); return op | F(0) << 21 | F(1) << 16 | F(2) << 6 | F(3) << 11;
    case FTB: want(2); return op | F(0) << 21 | F(1) << 11;
    case FT: want(1); return op | F(0) << 21;
    case FCMP: want(3); return op | cr(a[0]) << 23 | F(1) << 16 | F(2) << 11;
    case MTFSF: want(2); return op | C(0, 0, 255) << 17 | F(1) << 11;
    case CRBIT: want(1); return op | C(0, 0, 31) << 21;
    case TRAPR: want(3); return op | C(0, 0, 31) << 21 | R(1) << 16 | R(2) << 11;
    case CR3: want(3); return op | crBit(a[0]) << 21 | crBit(a[1]) << 16 | crBit(a[2]) << 11;
    case CR2: want(2); return op | crBit(a[0]) << 21 | crBit(a[1]) * (1 << 16 | 1 << 11);
    case CR1: want(1); return op | crBit(a[0]) * (1 << 21 | 1 << 16 | 1 << 11);
    case MCRF: want(2); return op | cr(a[0]) << 23 | cr(a[1]) << 18;
    case MFOCRF: want(2); return op | R(0) << 21 | crMask(a[1]);
    case MTOCRF: want(2); return op | crMask(a[0]) | R(1) << 21;
    case ISEL: want(4); return op | R(0) << 21 | R(1) << 16 | R(2) << 11 | crBit(a[3]) << 6;
    case MFSR: want(2); return op | R(0) << 21 | C(1, 0, 15) << 16;
    case MTSR: want(2); return op | C(0, 0, 15) << 16 | R(1) << 21;
    case TB: want(2); return op | R(0) << 21 | R(1) << 11;
    case B1: want(1); return op | R(0) << 11;
    case TRAPI: want(3); return op | C(0, 0, 31) << 21 | R(1) << 16 | (C(2, -32768, 32767) & 0xFFFF);
    default: break;
    }
    want(3);
    const u32 n = C(2, 0, f >= SLDI ? 63 : 31);
    switch (f) {
    case SLWI: return op | rlw(n, 0, 31 - n);
    case SRWI: return op | rlw(-n & 31, n, 31);
    case CLRLWI: return op | rlw(0, n, 31);
    case ROTLWI: return op | rlw(n, 0, 31);
    case SLDI: return op | rld(n, 63 - n);
    case SRDI: return op | rld(-n & 63, n);
    case CLRLDI: return op | rld(0, n);
    default: return op | rld(n, 0);
    }
  }

  // b, bdnz and the conditional branches; their hints (+, -) do not matter
  bool branch(std::string_view mn) {
    static const struct {
      const char* cond;
      u8 bo, bit;
    } conds[] = {{"lt", 12, 0}, {"gt", 12, 1}, {"eq", 12, 2}, {"so", 12, 3}, {"un", 12, 3}, {"ge", 4, 0}, {"nl", 4, 0}, {"le", 4, 1}, {"ng", 4, 1}, {"ne", 4, 2}, {"ns", 4, 3}, {"nu", 4, 3}, {"dnz", 16, 0}, {"dz", 18, 0}};
    if (mn.back() == '+' || mn.back() == '-')
      mn.remove_suffix(1);
    if (mn.empty())
      return false;
    if (mn == "b" && t.args.n == 1) {
      t.emit(18u << 26, 4);
      t.jump(t.args[0], PPC_LI, 4);
      return true;
    }
    if (mn == "bc") {
      want(3);
      t.emit(16u << 26 | (u32)t.constant(t.args[0], 0, 31) << 21 | crBit(t.args[1]) << 16, 4);
      t.jump(t.args[2], PPC_BD, 4);
      return true;
    }
    for (const auto& c : conds)
      if (mn[0] == 'b' && mn.substr(1) == c.cond) {
        const u32 k = c.bo < 16 && t.args.n == 2;
        want(1 + k);
        t.emit(16u << 26 | (u32)c.bo << 21 | ((k ? cr(t.args[0]) * 4 : 0) + c.bit) << 16, 4);
        t.jump(t.args[k], PPC_BD, 4);
        return true;
      }
    return false;
  }
};

}  // namespace

bool asmPpc(AsmText& t) {
  // %U0 and %X0: the update and indexed forms, which no operand here has;
  // %I2: an i where the operand is a constant
  char name[16];
  u32 n = 0;
  for (size_t i = 0; i < t.mn.size() && n < sizeof name; i++) {
    if (t.mn[i] == '%' && i + 2 < t.mn.size()) {
      size_t end = i + 2;
      if (t.mn[end] == '[') {
        size_t rb = t.mn.find(']', end + 1);
        end = rb == std::string_view::npos ? end : rb + 1;
      } else {
        while (end < t.mn.size() && t.mn[end] >= '0' && t.mn[end] <= '9')
          end++;
      }
      AsmRef r;
      if (end > i + 2 && t.ref(t.mn.substr(i, end - i), r)) {
        if (r.mod == 'I' && r.k == AsmRef::Imm)
          name[n++] = 'i';
        else if (r.mod != 'I' && r.mod != 'U' && r.mod != 'X')
          t.bad("unsupported operand modifier", t.mn);
        i = end - 1;
        continue;
      }
    }
    name[n++] = t.mn[i];
  }
  std::string_view mn(name, n);
  if (mn.empty())
    return false;
  Ppc p{t};
  if (p.branch(mn))
    return true;
  for (const auto& i : insts) {
    std::string_view m = i.mn;
    const bool rc = i.fl & RC && mn.size() == m.size() + 1 && mn.back() == '.' && mn.substr(0, m.size()) == m;
    if (mn != m && !rc)
      continue;
    if (i.fl & W64 && t.T.wordBits() != 64)
      t.bad("an instruction of 64-bit processors", t.line);
    if (i.fl & LRW && t.function)
      t.bad("a return or a write of the return address", t.line);
    t.emit(p.operands(i.op, i.f) | rc, 4);
    return true;
  }
  return false;
}

}  // namespace rivr_c
