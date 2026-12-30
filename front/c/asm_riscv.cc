// rivr - C/C++ front end (RISC-V assembler text, the RISC-V ISA manual volumes I and II)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "asm_text.h"
#include <string>

namespace rivr_c {

namespace {

enum Fmt : u8 {
  NONE,    // no operands
  RRR,     // rd, rs1, rs2
  RSR,     // rd, rs2, rs1: sgt
  RZR,     // rd, rs2: neg, snez
  RRZ,     // rd, rs1: sltz
  RR,      // rd, rs1, what else is in the opcode
  RRI,     // rd, rs1, signed immediate
  SHX,     // rd, rs1, shift of the register's width
  SHW,     // rd, rs1, shift of a word
  RRC,     // rd, rs1, round of a key: 0 to 10
  RRB,     // rd, rs1, rs2, number of a byte
  LOAD,    // rd, d(rs1)
  STORE,   // rs2, d(rs1)
  FLOAD,   // fd, d(rs1)
  FSTORE,  // fs2, d(rs1)
  UPPER,   // rd, the upper 20 bits
  BASE,    // (rs1): the cache's
  JUMP,    // d(rs1) or rs1: jr
  VMA,     // [rs1[, rs2]]
  CSRR,    // rd, csr, rs1 or a constant
  CSRI,    // rd, csr, constant
  CSRN,    // rd, csr
  CSRS,    // csr, rs1 or a constant
  CSRSI,   // csr, constant
  CSRG,    // rd, the CSR in the opcode
  CSRX,    // [rd,] rs1, the CSR in the opcode
};

constexpr u32 R(u32 op, u32 f3, u32 f7) { return f7 << 25 | f3 << 12 | op; }
constexpr u32 I(u32 op, u32 f3, u32 imm = 0) { return imm << 20 | f3 << 12 | op; }

enum : u8 { W64 = 1,
            W32 = 2 };  // only of processors of that width

const struct {
  const char* mn;
  u32 op;
  Fmt f;
  u8 fl = 0;
} insts[] = {
    {"nop", 0x13, NONE},
    {"ret", 0x8067, NONE},
    {"ecall", 0x73, NONE},
    {"ebreak", 0x00100073, NONE},
    {"unimp", 0xC0001073, NONE},
    {"fence.i", 0x100F, NONE},
    {"fence.tso", 0x8330000F, NONE},
    {"pause", 0x0100000F, NONE},
    {"wfi", 0x10500073, NONE},
    {"sret", 0x10200073, NONE},
    {"mret", 0x30200073, NONE},
    {"sfence.w.inval", 0x18000073, NONE},
    {"sfence.inval.ir", 0x18100073, NONE},
    {"sfence.vma", R(0x73, 0, 9), VMA},
    {"sinval.vma", R(0x73, 0, 11), VMA},
    {"hfence.vvma", R(0x73, 0, 17), VMA},
    {"hfence.gvma", R(0x73, 0, 49), VMA},
    {"add", R(0x33, 0, 0), RRR},
    {"sub", R(0x33, 0, 32), RRR},
    {"sll", R(0x33, 1, 0), RRR},
    {"slt", R(0x33, 2, 0), RRR},
    {"sltu", R(0x33, 3, 0), RRR},
    {"xor", R(0x33, 4, 0), RRR},
    {"srl", R(0x33, 5, 0), RRR},
    {"sra", R(0x33, 5, 32), RRR},
    {"or", R(0x33, 6, 0), RRR},
    {"and", R(0x33, 7, 0), RRR},
    {"addw", R(0x3B, 0, 0), RRR, W64},
    {"subw", R(0x3B, 0, 32), RRR, W64},
    {"sllw", R(0x3B, 1, 0), RRR, W64},
    {"srlw", R(0x3B, 5, 0), RRR, W64},
    {"sraw", R(0x3B, 5, 32), RRR, W64},
    {"sgt", R(0x33, 2, 0), RSR},
    {"sgtu", R(0x33, 3, 0), RSR},
    {"addi", I(0x13, 0), RRI},
    {"slti", I(0x13, 2), RRI},
    {"sltiu", I(0x13, 3), RRI},
    {"xori", I(0x13, 4), RRI},
    {"ori", I(0x13, 6), RRI},
    {"andi", I(0x13, 7), RRI},
    {"addiw", I(0x1B, 0), RRI, W64},
    {"slli", R(0x13, 1, 0), SHX},
    {"srli", R(0x13, 5, 0), SHX},
    {"srai", R(0x13, 5, 32), SHX},
    {"slliw", R(0x1B, 1, 0), SHW, W64},
    {"srliw", R(0x1B, 5, 0), SHW, W64},
    {"sraiw", R(0x1B, 5, 32), SHW, W64},
    {"mv", I(0x13, 0), RR},
    {"not", I(0x13, 4, 0xFFF), RR},
    {"seqz", I(0x13, 3, 1), RR},
    {"zext.b", I(0x13, 7, 255), RR},
    {"sext.w", I(0x1B, 0), RR, W64},
    {"neg", R(0x33, 0, 32), RZR},
    {"negw", R(0x3B, 0, 32), RZR, W64},
    {"snez", R(0x33, 3, 0), RZR},
    {"sgtz", R(0x33, 2, 0), RZR},
    {"sltz", R(0x33, 2, 0), RRZ},
    {"lui", 0x37, UPPER},
    {"auipc", 0x17, UPPER},
    {"lb", I(3, 0), LOAD},
    {"lh", I(3, 1), LOAD},
    {"lw", I(3, 2), LOAD},
    {"ld", I(3, 3), LOAD, W64},
    {"lbu", I(3, 4), LOAD},
    {"lhu", I(3, 5), LOAD},
    {"lwu", I(3, 6), LOAD, W64},
    {"sb", I(0x23, 0), STORE},
    {"sh", I(0x23, 1), STORE},
    {"sw", I(0x23, 2), STORE},
    {"sd", I(0x23, 3), STORE, W64},
    {"flh", I(7, 1), FLOAD},
    {"flw", I(7, 2), FLOAD},
    {"fld", I(7, 3), FLOAD},
    {"fsh", I(0x27, 1), FSTORE},
    {"fsw", I(0x27, 2), FSTORE},
    {"fsd", I(0x27, 3), FSTORE},
    // M
    {"mul", R(0x33, 0, 1), RRR},
    {"mulh", R(0x33, 1, 1), RRR},
    {"mulhsu", R(0x33, 2, 1), RRR},
    {"mulhu", R(0x33, 3, 1), RRR},
    {"div", R(0x33, 4, 1), RRR},
    {"divu", R(0x33, 5, 1), RRR},
    {"rem", R(0x33, 6, 1), RRR},
    {"remu", R(0x33, 7, 1), RRR},
    {"mulw", R(0x3B, 0, 1), RRR, W64},
    {"divw", R(0x3B, 4, 1), RRR, W64},
    {"divuw", R(0x3B, 5, 1), RRR, W64},
    {"remw", R(0x3B, 6, 1), RRR, W64},
    {"remuw", R(0x3B, 7, 1), RRR, W64},
    // Zicsr
    {"csrrw", I(0x73, 1), CSRR},
    {"csrrs", I(0x73, 2), CSRR},
    {"csrrc", I(0x73, 3), CSRR},
    {"csrrwi", I(0x73, 5), CSRI},
    {"csrrsi", I(0x73, 6), CSRI},
    {"csrrci", I(0x73, 7), CSRI},
    {"csrr", I(0x73, 2), CSRN},
    {"csrw", I(0x73, 1), CSRS},
    {"csrs", I(0x73, 2), CSRS},
    {"csrc", I(0x73, 3), CSRS},
    {"csrwi", I(0x73, 5), CSRSI},
    {"csrsi", I(0x73, 6), CSRSI},
    {"csrci", I(0x73, 7), CSRSI},
    {"frflags", I(0x73, 2, 1), CSRG},
    {"frrm", I(0x73, 2, 2), CSRG},
    {"frcsr", I(0x73, 2, 3), CSRG},
    {"fsflags", I(0x73, 1, 1), CSRX},
    {"fsrm", I(0x73, 1, 2), CSRX},
    {"fscsr", I(0x73, 1, 3), CSRX},
    {"rdcycle", I(0x73, 2, 0xC00), CSRG},
    {"rdtime", I(0x73, 2, 0xC01), CSRG},
    {"rdinstret", I(0x73, 2, 0xC02), CSRG},
    {"rdcycleh", I(0x73, 2, 0xC80), CSRG, W32},
    {"rdtimeh", I(0x73, 2, 0xC81), CSRG, W32},
    {"rdinstreth", I(0x73, 2, 0xC82), CSRG, W32},
    // Zicbom, Zicboz
    {"cbo.inval", I(0xF, 2, 0), BASE},
    {"cbo.clean", I(0xF, 2, 1), BASE},
    {"cbo.flush", I(0xF, 2, 2), BASE},
    {"cbo.zero", I(0xF, 2, 4), BASE},
    // Zicond
    {"czero.eqz", R(0x33, 5, 7), RRR},
    {"czero.nez", R(0x33, 7, 7), RRR},
    // Zba, Zbb, Zbs, Zbkb, Zbc
    {"sh1add", R(0x33, 2, 16), RRR},
    {"sh2add", R(0x33, 4, 16), RRR},
    {"sh3add", R(0x33, 6, 16), RRR},
    {"add.uw", R(0x3B, 0, 4), RRR, W64},
    {"zext.w", R(0x3B, 0, 4), RRZ, W64},
    {"sh1add.uw", R(0x3B, 2, 16), RRR, W64},
    {"sh2add.uw", R(0x3B, 4, 16), RRR, W64},
    {"sh3add.uw", R(0x3B, 6, 16), RRR, W64},
    {"slli.uw", R(0x1B, 1, 4), SHX, W64},
    {"andn", R(0x33, 7, 32), RRR},
    {"orn", R(0x33, 6, 32), RRR},
    {"xnor", R(0x33, 4, 32), RRR},
    {"min", R(0x33, 4, 5), RRR},
    {"minu", R(0x33, 5, 5), RRR},
    {"max", R(0x33, 6, 5), RRR},
    {"maxu", R(0x33, 7, 5), RRR},
    {"rol", R(0x33, 1, 48), RRR},
    {"ror", R(0x33, 5, 48), RRR},
    {"rolw", R(0x3B, 1, 48), RRR, W64},
    {"rorw", R(0x3B, 5, 48), RRR, W64},
    {"rori", R(0x13, 5, 48), SHX},
    {"roriw", R(0x1B, 5, 48), SHW, W64},
    {"clz", I(0x13, 1, 0x600), RR},
    {"ctz", I(0x13, 1, 0x601), RR},
    {"cpop", I(0x13, 1, 0x602), RR},
    {"sext.b", I(0x13, 1, 0x604), RR},
    {"sext.h", I(0x13, 1, 0x605), RR},
    {"clzw", I(0x1B, 1, 0x600), RR, W64},
    {"ctzw", I(0x1B, 1, 0x601), RR, W64},
    {"cpopw", I(0x1B, 1, 0x602), RR, W64},
    {"zext.h", R(0x3B, 4, 4), RRZ, W64},
    {"zext.h", R(0x33, 4, 4), RRZ, W32},
    {"orc.b", I(0x13, 5, 0x287), RR},
    {"rev8", I(0x13, 5, 0x6B8), RR, W64},
    {"rev8", I(0x13, 5, 0x698), RR, W32},
    {"brev8", I(0x13, 5, 0x687), RR},
    {"pack", R(0x33, 4, 4), RRR},
    {"packh", R(0x33, 7, 4), RRR},
    {"packw", R(0x3B, 4, 4), RRR, W64},
    {"bclr", R(0x33, 1, 36), RRR},
    {"bext", R(0x33, 5, 36), RRR},
    {"binv", R(0x33, 1, 52), RRR},
    {"bset", R(0x33, 1, 20), RRR},
    {"bclri", R(0x13, 1, 36), SHX},
    {"bexti", R(0x13, 5, 36), SHX},
    {"binvi", R(0x13, 1, 52), SHX},
    {"bseti", R(0x13, 1, 20), SHX},
    {"clmul", R(0x33, 1, 5), RRR},
    {"clmulr", R(0x33, 2, 5), RRR},
    {"clmulh", R(0x33, 3, 5), RRR},
    {"zip", I(0x13, 1, 0x08F), RR, W32},
    {"unzip", I(0x13, 5, 0x08F), RR, W32},
    {"xperm4", R(0x33, 2, 20), RRR},
    {"xperm8", R(0x33, 4, 20), RRR},
    // Zknd, Zkne, Zknh, Zksed, Zksh
    {"aes64es", R(0x33, 0, 25), RRR, W64},
    {"aes64esm", R(0x33, 0, 27), RRR, W64},
    {"aes64ds", R(0x33, 0, 29), RRR, W64},
    {"aes64dsm", R(0x33, 0, 31), RRR, W64},
    {"aes64ks2", R(0x33, 0, 63), RRR, W64},
    {"aes64ks1i", I(0x13, 1, 0x310), RRC, W64},
    {"aes64im", I(0x13, 1, 0x300), RR, W64},
    {"sha256sum0", I(0x13, 1, 0x100), RR},
    {"sha256sum1", I(0x13, 1, 0x101), RR},
    {"sha256sig0", I(0x13, 1, 0x102), RR},
    {"sha256sig1", I(0x13, 1, 0x103), RR},
    {"sha512sum0", I(0x13, 1, 0x104), RR, W64},
    {"sha512sum1", I(0x13, 1, 0x105), RR, W64},
    {"sha512sig0", I(0x13, 1, 0x106), RR, W64},
    {"sha512sig1", I(0x13, 1, 0x107), RR, W64},
    {"aes32esi", R(0x33, 0, 17), RRB, W32},
    {"aes32esmi", R(0x33, 0, 19), RRB, W32},
    {"aes32dsi", R(0x33, 0, 21), RRB, W32},
    {"aes32dsmi", R(0x33, 0, 23), RRB, W32},
    {"sha512sum0r", R(0x33, 0, 40), RRR, W32},
    {"sha512sum1r", R(0x33, 0, 41), RRR, W32},
    {"sha512sig0l", R(0x33, 0, 42), RRR, W32},
    {"sha512sig1l", R(0x33, 0, 43), RRR, W32},
    {"sha512sig0h", R(0x33, 0, 46), RRR, W32},
    {"sha512sig1h", R(0x33, 0, 47), RRR, W32},
    {"sm4ed", R(0x33, 0, 24), RRB},
    {"sm4ks", R(0x33, 0, 26), RRB},
    {"sm3p0", I(0x13, 1, 0x108), RR},
    {"sm3p1", I(0x13, 1, 0x109), RR},
};

const struct {
  const char* name;
  u16 n;
} csrs[] = {
    {"fflags", 1},
    {"frm", 2},
    {"fcsr", 3},
    {"cycle", 0xC00},
    {"time", 0xC01},
    {"instret", 0xC02},
    {"cycleh", 0xC80},
    {"timeh", 0xC81},
    {"instreth", 0xC82},
    {"vstart", 8},
    {"vcsr", 0xF},
    {"vl", 0xC20},
    {"vtype", 0xC21},
    {"vlenb", 0xC22},
    {"sstatus", 0x100},
    {"sie", 0x104},
    {"stvec", 0x105},
    {"scounteren", 0x106},
    {"senvcfg", 0x10A},
    {"sscratch", 0x140},
    {"sepc", 0x141},
    {"scause", 0x142},
    {"stval", 0x143},
    {"sip", 0x144},
    {"stimecmp", 0x14D},
    {"stimecmph", 0x15D},
    {"satp", 0x180},
    {"hstatus", 0x600},
    {"hedeleg", 0x602},
    {"hideleg", 0x603},
    {"hie", 0x604},
    {"htimedelta", 0x605},
    {"hcounteren", 0x606},
    {"hgeie", 0x607},
    {"henvcfg", 0x60A},
    {"htval", 0x643},
    {"hip", 0x644},
    {"hvip", 0x645},
    {"htinst", 0x64A},
    {"hgatp", 0x680},
    {"hgeip", 0xE12},
    {"vsstatus", 0x200},
    {"vsie", 0x204},
    {"vstvec", 0x205},
    {"vsscratch", 0x240},
    {"vsepc", 0x241},
    {"vscause", 0x242},
    {"vstval", 0x243},
    {"vsip", 0x244},
    {"vstimecmp", 0x24D},
    {"vsatp", 0x280},
    {"mstatus", 0x300},
    {"misa", 0x301},
    {"medeleg", 0x302},
    {"mideleg", 0x303},
    {"mie", 0x304},
    {"mtvec", 0x305},
    {"mcounteren", 0x306},
    {"menvcfg", 0x30A},
    {"mscratch", 0x340},
    {"mepc", 0x341},
    {"mcause", 0x342},
    {"mtval", 0x343},
    {"mip", 0x344},
    {"pmpcfg0", 0x3A0},
    {"pmpaddr0", 0x3B0},
    {"mcycle", 0xB00},
    {"minstret", 0xB02},
    {"mvendorid", 0xF11},
    {"marchid", 0xF12},
    {"mimpid", 0xF13},
    {"mhartid", 0xF14},
};

struct Rv {
  AsmText& t;
  const bool w64;
  explicit Rv(AsmText& x) : t(x), w64(x.T.wordBits() == 64) {}

  void want(u32 n) {
    if (t.args.n != n)
      t.bad("wrong number of operands", t.line);
  }
  // the number of a register of the class that starts at first, -1: s is none
  i32 regOf(std::string_view s, u32 first) {
    AsmRef r;
    if (t.ref(s, r)) {
      if (r.k == AsmRef::Imm && r.mod == 'z' && !r.imm && !first)
        return 0;
      if (r.k != AsmRef::Reg || r.phys < first || r.phys >= first + 32)
        return -1;
      return (i32)(r.phys - first);
    }
    i64 v;
    const char pfx = !first ? 'x' : first == t.T.regByName("ft0") ? 'f'
                                                                  : 0;
    if (pfx && s.size() > 1 && s[0] == pfx && s[1] >= (s.size() == 2 ? '0' : '1') && s[1] <= '9' && t.number(s.substr(1), v) && v >= 0 && v < 32)
      return (i32)v;
    const u32 p = s == "fp" ? 8 : t.T.regByName(s);
    return p >= first && p < first + 32 ? (i32)(p - first) : -1;
  }
  u32 reg(std::string_view s, u32 first = 0) {
    const i32 r = regOf(s, first);
    if (r < 0)
      t.bad("not a register of the operand's class", s);
    return (u32)r;
  }
  u32 freg(std::string_view s) { return reg(s, t.T.regByName("ft0")); }

  // d(rs1): the register, d in v
  u32 mem(std::string_view s, i64& v) {
    AsmRef r;
    v = 0;
    if (t.ref(s, r) && r.k == AsmRef::Mem)
      return r.phys;
    const size_t p = s.rfind('(');
    if (p == std::string_view::npos || s.back() != ')')
      t.bad("not a memory operand", s);
    const std::string_view d = AsmText::asmTrim(s.substr(0, p));
    if (d.size())
      v = t.constant(d, -2048, 2047);
    return reg(AsmText::asmTrim(s.substr(p + 1, s.size() - p - 2)));
  }
  u32 base(std::string_view s) {
    i64 v;
    const u32 r = mem(s, v);
    if (v)
      t.bad("a displacement", s);
    return r;
  }
  u32 csr(std::string_view s) {
    for (const auto& c : csrs)
      if (s == c.name)
        return c.n;
    return (u32)t.constant(s, 0, 4095);
  }
  void emit(u32 v) { t.emit(v, 4); }
  void imm12(u32 op, u32 rd, u32 rs, i64 v) { emit((u32)v << 20 | rs << 15 | rd << 7 | op); }
  void store(u32 op, u32 r, std::string_view to) {
    i64 v;
    const u32 b = mem(to, v);
    emit(op | r << 20 | b << 15 | ((u32)v >> 5 & 127) << 25 | ((u32)v & 31) << 7);
  }

  // a constant: its lower 12 bits are added to the rest, which is made shifted down
  void li(u32 rd, i64 v) {
    if (v == (i32)v) {
      const u32 hi = ((u32)v + 0x800) >> 12;
      const i64 lo = (i64)((u64)v << 52) >> 52;
      if (hi & 0xFFFFF)
        emit(hi << 12 | rd << 7 | 0x37);
      if (lo || !(hi & 0xFFFFF))
        imm12(hi & 0xFFFFF && w64 ? 0x1B : 0x13, rd, hi & 0xFFFFF ? rd : 0, lo);
      return;
    }
    const i64 lo = (i64)((u64)v << 52) >> 52;
    const u64 rest = (u64)v - (u64)lo;
    const u32 sh = (u32)__builtin_ctzll(rest);
    li(rd, (i64)rest >> sh);
    imm12(R(0x13, 1, 0), rd, rd, sh);
    if (lo)
      imm12(0x13, rd, rd, lo);
  }

  void operands(u32 op, Fmt f) {
    const Vec<std::string_view>& a = t.args;
    static const u8 counts[] = {0, 3, 3, 2, 2, 2, 3, 3, 3, 3, 4, 2, 2, 2, 2, 2, 1, 1};
    if (f < countof(counts))
      want(counts[f]);
    auto rd = [&] { return reg(a[0]) << 7; };
    auto constant = [&](u32 k, i64 lo, i64 hi) { return (u32)t.constant(a[k], lo, hi) << 20; };
    auto load = [&](u32 r) {
      i64 v;
      const u32 b = mem(a[1], v);
      imm12(op, r, b, v);
    };
    // a register, or a constant of five bits in its place
    auto source = [&](u32 k) {
      const i32 r = regOf(a[k], 0);
      return r >= 0 ? (u32)r << 15 : 4u << 12 | (u32)t.constant(a[k], 0, 31) << 15;
    };
    switch (f) {
    case NONE: return emit(op);
    case RRR: return emit(op | rd() | reg(a[1]) << 15 | reg(a[2]) << 20);
    case RSR: return emit(op | rd() | reg(a[2]) << 15 | reg(a[1]) << 20);
    case RZR: return emit(op | rd() | reg(a[1]) << 20);
    case RRZ:
    case RR: return emit(op | rd() | reg(a[1]) << 15);
    case RRI: return emit(op | rd() | reg(a[1]) << 15 | constant(2, -2048, 2047));
    case SHX: return emit(op | rd() | reg(a[1]) << 15 | constant(2, 0, w64 ? 63 : 31));
    case SHW: return emit(op | rd() | reg(a[1]) << 15 | constant(2, 0, 31));
    case RRC: return emit(op | rd() | reg(a[1]) << 15 | constant(2, 0, 10));
    case RRB: return emit(op | rd() | reg(a[1]) << 15 | reg(a[2]) << 20 | (u32)t.constant(a[3], 0, 3) << 30);
    case LOAD: return load(reg(a[0]));
    case STORE: return store(op, reg(a[0]), a[1]);
    case FLOAD: return load(freg(a[0]));
    case FSTORE: return store(op, freg(a[0]), a[1]);
    case UPPER: return emit(op | rd() | (u32)t.constant(a[1], 0, 0xFFFFF) << 12);
    case BASE: return emit(op | base(a[0]) << 15);
    case VMA:
      if (a.n > 2)
        want(2);
      return emit(op | (a.n ? reg(a[0]) << 15 : 0) | (a.n > 1 ? reg(a[1]) << 20 : 0));
    case CSRR: want(3); return emit(op | rd() | csr(a[1]) << 20 | source(2));
    case CSRI: want(3); return emit(op | rd() | csr(a[1]) << 20 | (u32)t.constant(a[2], 0, 31) << 15);
    case CSRN: want(2); return emit(op | rd() | csr(a[1]) << 20);
    case CSRS: want(2); return emit(op | csr(a[0]) << 20 | source(1));
    case CSRSI: want(2); return emit(op | csr(a[0]) << 20 | (u32)t.constant(a[1], 0, 31) << 15);
    case CSRG: want(1); return emit(op | rd());
    default:
      if (a.n != 1)
        want(2);
      return emit(op | (a.n > 1 ? rd() : 0) | source(a.n - 1));
    }
  }

  bool control(std::string_view mn) {
    const Vec<std::string_view>& a = t.args;
    // swap: the operands the other way round, one: against x0
    static const struct {
      const char* mn;
      u8 f3;
      bool swap = false, one = false;
    } branches[] = {{"beq", 0}, {"bne", 1}, {"blt", 4}, {"bge", 5}, {"bltu", 6}, {"bgeu", 7}, {"bgt", 4, true}, {"ble", 5, true}, {"bgtu", 6, true}, {"bleu", 7, true}, {"beqz", 0, false, true}, {"bnez", 1, false, true}, {"bltz", 4, false, true}, {"bgez", 5, false, true}, {"bgtz", 4, true, true}, {"blez", 5, true, true}};
    for (const auto& b : branches)
      if (mn == b.mn) {
        want(b.one ? 2 : 3);
        u32 r1 = reg(a[0]), r2 = b.one ? 0 : reg(a[1]);
        if (b.swap)
          std::swap(r1, r2);
        emit(r2 << 20 | r1 << 15 | (u32)b.f3 << 12 | 0x63);
        t.jump(a[a.n - 1], RV_B, 4);
        return true;
      }
    const bool link = mn == "jal" || mn == "jalr";
    if (mn == "j" || mn == "jal") {
      const bool rd = link && a.n == 2;
      want(1 + rd);
      emit((rd ? reg(a[0]) : link) << 7 | 0x6F);
      t.jump(a[rd], RV_J, 4);
      return true;
    }
    if (mn == "jr" || mn == "jalr") {
      if (!a.n || a.n > (link ? 3u : 2u))
        want(1);
      const bool rd = link && (a.n == 3 || (a.n == 2 && (a[1].find('(') != std::string_view::npos || regOf(a[1], 0) >= 0)));
      i64 v = a.n == 2u + rd ? t.constant(a[1 + rd], -2048, 2047) : 0;
      const u32 to = a[rd].find('(') == std::string_view::npos ? reg(a[rd]) : mem(a[rd], v);
      imm12(0x67, rd ? reg(a[0]) : link, to, v);
      return true;
    }
    if (mn == "fence") {
      // the sets: letters of i, o, r, w in that order
      auto set = [&](std::string_view s) {
        u32 v = 0;
        size_t at = 0;
        for (char ch : s) {
          const size_t i = std::string_view("iorw").find(ch, at);
          if (i == std::string_view::npos)
            t.bad("invalid fence set", s);
          v |= 8u >> i, at = i + 1;
        }
        if (!v)
          t.bad("invalid fence set", s);
        return v;
      };
      if (a.n)
        want(2);
      emit((a.n ? set(a[0]) << 24 | set(a[1]) << 20 : 0x0FF00000u) | 0x0F);
      return true;
    }
    if (mn == "li") {
      want(2);
      const i64 v = t.constant(a[1]);
      if (!w64 && (v < INT32_MIN || v > (i64)UINT32_MAX))
        t.bad("constant out of range", a[1]);
      li(reg(a[0]), w64 ? v : (i32)v);
      return true;
    }
    return false;
  }

  // A: lr, sc and amo..., with .w or .d and .aq, .rl or .aqrl
  bool atomic(std::string_view mn) {
    static const struct {
      const char* mn;
      u8 f5;
    } ops[] = {{"lr", 2}, {"sc", 3}, {"amoswap", 1}, {"amoadd", 0}, {"amoxor", 4}, {"amoand", 12}, {"amoor", 8}, {"amomin", 16}, {"amomax", 20}, {"amominu", 24}, {"amomaxu", 28}, {"amocas", 5}};
    const size_t p = mn.find('.');
    if (p == std::string_view::npos || mn.size() < p + 2 || (mn[p + 1] != 'w' && !(mn[p + 1] == 'd' && w64)))
      return false;
    const i32 order = mn.size() == p + 2 ? 0 : nthName(". .rl .aq .aqrl", mn.substr(p + 2));
    for (const auto& o : ops)
      if (mn.substr(0, p) == o.mn && order >= 0) {
        const bool lr = o.f5 == 2;
        want(lr ? 2 : 3);
        emit((u32)o.f5 << 27 | (u32)order << 25 | (lr ? 0 : reg(t.args[1]) << 20) | base(t.args[lr ? 1 : 2]) << 15 | (mn[p + 1] == 'w' ? 2u : 3u) << 12 | reg(t.args[0]) << 7 | 0x2F);
        return true;
      }
    return false;
  }

  // the rounding mode at k, dynamic if there is none
  u32 round(u32 k, u32 other = 7) {
    if (t.args.n == k)
      return other << 12;
    want(k + 1);
    const i32 m = nthName("rne rtz rdn rup rmm . . dyn", t.args[k]);
    if (m < 0)
      t.bad("invalid rounding mode", t.args[k]);
    return (u32)m << 12;
  }

  // F, D and Zfh: name.format
  bool floating(std::string_view mn) {
    const Vec<std::string_view>& a = t.args;
    static const struct {
      const char* mn;
      u8 f5, rm, n;  // rm 7: rounded; n: sources, 0: one, twice
    } ops[] = {{"fadd", 0, 7, 2}, {"fsub", 1, 7, 2}, {"fmul", 2, 7, 2}, {"fdiv", 3, 7, 2}, {"fsqrt", 11, 7, 1}, {"fsgnj", 4, 0, 2}, {"fsgnjn", 4, 1, 2}, {"fsgnjx", 4, 2, 2}, {"fmin", 5, 0, 2}, {"fmax", 5, 1, 2}, {"fmv", 4, 0, 0}, {"fneg", 4, 1, 0}, {"fabs", 4, 2, 0}};
    static const struct {
      const char* mn;
      u8 f3;
      bool swap;
    } compares[] = {{"feq", 2, false}, {"flt", 1, false}, {"fle", 0, false}, {"fgt", 1, true}, {"fge", 0, true}};
    const size_t p = mn.find('.');
    if (mn[0] != 'f' || p == std::string_view::npos)
      return false;
    const std::string_view name = mn.substr(0, p), rest = mn.substr(p + 1);
    const i32 fmt = nthName("s d h", rest);
    if (fmt >= 0) {
      const u32 to = (u32)fmt << 25 | 0x53;
      for (const auto& o : ops)
        if (name == o.mn) {
          const u32 k = 1 + std::max<u32>(o.n, 1);
          const u32 rm = o.rm == 7 ? round(k) : (want(k), (u32)o.rm << 12);
          const u32 s1 = freg(a[1]), s2 = o.n == 2 ? freg(a[2]) : o.n ? 0
                                                                      : s1;
          emit((u32)o.f5 << 27 | to | s2 << 20 | s1 << 15 | rm | freg(a[0]) << 7);
          return true;
        }
      for (const auto& c : compares)
        if (name == c.mn) {
          want(3);
          emit(20u << 27 | to | freg(a[c.swap ? 1 : 2]) << 20 | freg(a[c.swap ? 2 : 1]) << 15 | (u32)c.f3 << 12 | reg(a[0]) << 7);
          return true;
        }
      if (name == "fclass") {
        want(2);
        emit(28u << 27 | to | freg(a[1]) << 15 | 1 << 12 | reg(a[0]) << 7);
        return true;
      }
      if (const i32 m = nthName("fmadd fmsub fnmsub fnmadd", name); m >= 0) {
        const u32 rm = round(4);
        emit(freg(a[3]) << 27 | (u32)fmt << 25 | freg(a[2]) << 20 | freg(a[1]) << 15 | rm | freg(a[0]) << 7 | 0x43 | (u32)m << 2);
        return true;
      }
    }
    const size_t q = rest.find('.');
    if (q == std::string_view::npos)
      return false;
    const std::string_view dst = rest.substr(0, q), src = rest.substr(q + 1);
    if (name == "fmv") {
      // bits: w, once called s, d and h
      const bool in = src == "x";
      const i32 b = nthName("w d h s", in ? dst : src);
      if (b < 0 || (!in && dst != "x") || (b == 1 && !w64))
        return false;
      want(2);
      emit((in ? 30u : 28u) << 27 | (u32)(b % 3) << 25 | (in ? reg(a[1]) << 15 | freg(a[0]) << 7 : freg(a[1]) << 15 | reg(a[0]) << 7) | 0x53);
      return true;
    }
    if (name != "fcvt")
      return false;
    const i32 di = nthName("w wu l lu", dst), si = nthName("w wu l lu", src), df = nthName("s d h", dst), sf = nthName("s d h", src);
    if ((di | si) >= 0 || (di >= 2 && !w64) || (si >= 2 && !w64) || (di < 0 && df < 0) || (si < 0 && sf < 0) || (df >= 0 && df == sf))
      return false;
    // exact ones: of a narrower format or 32 bits into a double
    const u32 rm = round(2, (si >= 0 && si < 2 && df == 1) || (sf >= 0 && df >= 0 && (sf == 2 || df == 1)) ? 0 : 7);
    if (di >= 0)
      emit(24u << 27 | (u32)sf << 25 | (u32)di << 20 | freg(a[1]) << 15 | rm | reg(a[0]) << 7 | 0x53);
    else if (si >= 0)
      emit(26u << 27 | (u32)df << 25 | (u32)si << 20 | reg(a[1]) << 15 | rm | freg(a[0]) << 7 | 0x53);
    else
      emit(8u << 27 | (u32)df << 25 | (u32)sf << 20 | freg(a[1]) << 15 | rm | freg(a[0]) << 7 | 0x53);
    return true;
  }

  // V: the configuration and the transfers without a mask that save its state
  bool vector(std::string_view mn) {
    const Vec<std::string_view>& a = t.args;
    if (mn.size() < 5 || mn[0] != 'v')
      return false;
    const u32 first = t.T.regByName("v0");
    if (mn == "vsetvl") {
      want(3);
      emit(R(0x57, 7, 64) | reg(a[0]) << 7 | reg(a[1]) << 15 | reg(a[2]) << 20);
      return true;
    }
    if (const bool imm = mn == "vsetivli"; imm || mn == "vsetvli") {
      if (a.n < 3 || a.n > 6)
        want(6);
      const i32 sew = nthName("e8 e16 e32 e64", a[2]);
      u32 type = (u32)sew << 3;
      bool ok = sew >= 0;
      for (u32 k = 3; k < a.n; k++) {
        const i32 lmul = nthName("m1 m2 m4 m8 . mf8 mf4 mf2", a[k]), policy = nthName("ta ma tu mu", a[k]);
        ok &= (lmul >= 0) != (policy >= 0);
        type |= lmul >= 0 ? (u32)lmul : policy < 2 ? 64u << policy
                                                   : 0;
      }
      if (!ok)
        t.bad("invalid vector type", t.line);
      emit((imm ? 3u << 30 | (u32)t.constant(a[1], 0, 31) << 15 : reg(a[1]) << 15) | type << 20 | R(0x57, 7, 0) | reg(a[0]) << 7);
      return true;
    }
    // vle8.v, vse8.v, vl8re8.v, vl8r.v, vs8r.v
    const bool load = mn[1] == 'l';
    if ((!load && mn[1] != 's') || mn.substr(mn.size() - 2) != ".v")
      return false;
    std::string_view s = mn.substr(2, mn.size() - 4);
    u32 whole = 0;
    if (const i32 n = nthName("1 2 . 4 . . . 8", s.substr(0, 1)); n >= 0 && s.size() > 1 && s[1] == 'r') {
      whole = 1u << 23 | (u32)n << 29;
      s.remove_prefix(2);
    }
    const i32 width = whole && s.empty() ? 0 : s.size() > 1 && s[0] == 'e' && (load || !whole) ? nthName("8 . . . . 16 32 64", s.substr(1))
                                                                                               : -1;
    if (width < 0)
      return false;
    want(2);
    emit(whole | 1u << 25 | (u32)width << 12 | (load ? 7 : 0x27) | reg(a[0], first) << 7 | base(a[1]) << 15);
    return true;
  }

  // .insn: a value, with its size or not, or a format and its fields
  void insn() {
    const Vec<std::string_view>& a = t.args;
    if (!a.n || a.n > 7)
      want(1);
    const size_t p = a[0].find_first_of(" \t");
    if (p == std::string_view::npos) {
      if (a.n > 2)
        want(2);
      const u32 v = (u32)t.constant(a[a.n - 1], 0, UINT32_MAX), size = (v & 3) == 3 ? 4 : 2;
      if ((a.n == 2 && t.constant(a[0]) != size) || (size == 2 && v > 0xFFFF))
        t.bad("the instruction has another size", t.line);
      return t.emit(v, size);
    }
    const i32 f = nthName("r r4 i s b sb u j uj", a[0].substr(0, p));
    const std::string_view o = AsmText::asmTrim(a[0].substr(p));
    const i32 named = nthName("LOAD LOAD_FP CUSTOM_0 MISC_MEM OP_IMM AUIPC OP_IMM_32 . STORE STORE_FP CUSTOM_1 AMO OP LUI OP_32 . MADD MSUB NMSUB NMADD OP_FP OP_V CUSTOM_2 . BRANCH JALR . JAL SYSTEM . CUSTOM_3", o);
    u32 op = named >= 0 ? (u32)named << 2 | 3 : (u32)t.constant(o, 0, 127);
    auto any = [&](u32 k) {
      const i32 r = regOf(a[k], 0);
      return r >= 0 ? (u32)r : freg(a[k]);
    };
    static const u8 counts[] = {6, 7, 5, 4, 5, 5, 3, 3, 3};
    const bool r4 = f == 1 || (f == 0 && a.n == 7), based = f == 2 && a.n == 4;  // i: d(rs1) for rs1, d
    if (f < 0)
      t.bad("unknown instruction format", a[0]);
    want(counts[f] + (f == 0 && r4) - based);
    if (f < 6)
      op |= (u32)t.constant(a[1], 0, 7) << 12;
    switch (f) {
    case 0:
    case 1: return emit(op | (u32)t.constant(a[2], 0, r4 ? 3 : 127) << 25 | any(3) << 7 | any(4) << 15 | any(5) << 20 | (r4 ? any(6) << 27 : 0));
    case 2: {
      i64 v = based ? 0 : t.constant(a[4], -2048, 2047);
      const u32 rs = based ? mem(a[3], v) : any(3);
      return imm12(op, any(2), rs, v);
    }
    case 3: return store(op, any(2), a[3]);
    case 4:
    case 5: emit(op | any(2) << 15 | any(3) << 20); return t.jump(a[4], RV_B, 4);
    case 6: return emit(op | any(1) << 7 | (u32)t.constant(a[2], 0, 0xFFFFF) << 12);
    default: emit(op | any(1) << 7); t.jump(a[2], RV_J, 4);
    }
  }

  bool line() {
    std::string_view mn = t.mn;
    if (mn == ".insn")
      return insn(), true;
    if (mn == ".option")  // nothing is made shorter here
      return true;
    std::string imm;
    // add, sll, sltu ... with a constant: addi, slli, sltiu
    if (t.args.n == 3 && regOf(t.args[2], 0) < 0 && nthName("add and or xor sll srl sra ror bclr bset binv bext slt sltu addw sllw srlw sraw rorw", mn) >= 0) {
      const size_t k = mn.size() - (mn == "sltu" || mn.back() == 'w');
      imm = mn.substr(0, k);
      imm += 'i';
      imm += mn.substr(k);
      mn = imm;
    }
    for (const auto& i : insts)
      if (mn == i.mn && !(i.fl & (w64 ? W32 : W64)))
        return operands(i.op, i.f), true;
    return control(mn) || atomic(mn) || floating(mn) || vector(mn);
  }
};

}  // namespace

bool asmRiscv(AsmText& t) { return Rv(t).line(); }

bool riscvOp(std::string_view name, bool w64, u32& op, u32& sources, u32& last) {
  for (const auto& i : insts)
    if ((i.f == RRR || i.f == RR || i.f == RRZ || i.f == RRB || i.f == RRC) && !(i.fl & (w64 ? W32 : W64))) {
      const std::string_view m = i.mn;
      bool same = m.size() == name.size();
      for (size_t k = 0; same && k < m.size(); k++)
        same = name[k] == (m[k] == '.' ? '_' : m[k]);
      if (same) {
        op = i.op, sources = i.f == RRR || i.f == RRB ? 2 : 1, last = i.f == RRB ? 3 : i.f == RRC ? 10
                                                                                                  : 0;
        return true;
      }
    }
  return false;
}

}  // namespace rivr_c
