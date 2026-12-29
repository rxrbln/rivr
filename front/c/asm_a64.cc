// rivr - C/C++ front end (AArch64 assembler text: the A64 base, floating-point,
// Advanced SIMD and cryptographic instructions; Arm ARM DDI 0487, C6 and C7)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "asm_text.h"
#include "codegen/arm/arm.h"
#include <string>

namespace rivr_c {

namespace {

// sizes are the log2 of an element's bytes: b, h, s (w), d (x), q
struct Opd {
  enum K : u8 { Gp,
                Fp,     // b0, h0, s0, d0, q0
                Vec,    // v0.4s
                Elem,   // v0.s[1]
                List,   // {v0.4s, v1.4s}, with an index too
                Mem,    // [x0, ...]
                Imm,    // #1
                FImm,   // #1.0
                Word,   // a name: a condition, a system register, a label
                Shift,  // lsl #1, sxtw #2
                None } k = None;
  u8 reg = 0, size = 0, n = 0;  // List: n registers
  bool q = false, sp = false;   // Vec, List: 128 bits; Gp: 31 is the stack pointer
  i64 v = 0;                    // the constant, the index (-1: none), the amount
  double f = 0;
  std::string_view s;
  // Mem: reg is the base; the index register or v
  i32 index = -1;
  u8 isize = 3, ext = 3;
  bool pre = false, scaled = false;
};

// the kinds of shifts and extensions by their numbers in the instructions
const char* const shifts = "lsl lsr asr ror";
const char* const extends = "uxtb uxth uxtw uxtx sxtb sxth sxtw sxtx";
const char* const conditions = "eq ne hs lo mi pl vs vc hi ls ge lt gt le al nv";

// Integer and scalar floating-point instructions with registers in fixed fields. Each operand: what
// it is (nothing: a general register, sf its size; w, x: of 32 or 64 bits; f: a scalar whose size is
// in 23:22; H S D Q: of that size), then its field: d (0) n (5) m (16) a (10), y both n and m; c and C a
// condition and its opposite, 5 a constant at 16, v one at 0, 6 one at 10 with N, F the fraction bits, 0 zero
struct Row {
  const char* names;  // step apart
  u32 enc, step;
  const char* ops;
};
const Row rows[] = {
    {"adc", 0x1A000000, 0, "dnm"},
    {"adcs", 0x3A000000, 0, "dnm"},
    {"sbc", 0x5A000000, 0, "dnm"},
    {"sbcs", 0x7A000000, 0, "dnm"},
    {"ngc ngcs", 0x5A0003E0, 0x20000000, "dm"},
    {"madd msub", 0x1B000000, 0x8000, "dnma"},
    {"mul mneg", 0x1B007C00, 0x8000, "dnm"},
    {"smaddl smsubl", 0x9B200000, 0x8000, "xdwnwmxa"},
    {"umaddl umsubl", 0x9BA00000, 0x8000, "xdwnwmxa"},
    {"smull smnegl", 0x9B207C00, 0x8000, "xdwnwm"},
    {"umull umnegl", 0x9BA07C00, 0x8000, "xdwnwm"},
    {"smulh . umulh", 0x9B407C00, 0x400000, "xdxnxm"},
    {"udiv sdiv", 0x1AC00800, 0x400, "dnm"},
    {"lslv lsrv asrv rorv", 0x1AC02000, 0x400, "dnm"},
    {"lsl lsr asr ror", 0x1AC02000, 0x400, "dnm"},
    {"crc32b crc32h crc32w . crc32cb crc32ch crc32cw", 0x1AC04000, 0x400, "wdwnwm"},
    {"crc32x . . . crc32cx", 0x9AC04C00, 0x400, "wdwnxm"},
    {"rbit rev16 . . clz cls", 0x5AC00000, 0x400, "dn"},
    {"rev", 0x5AC00800, 0, "wdwn"},
    {"rev32 rev", 0xDAC00800, 0x400, "xdxn"},
    {"rev64", 0xDAC00C00, 0, "xdxn"},
    {"extr", 0x13800000, 0, "dnm6"},
    {"ror", 0x13800000, 0, "dy6"},
    {"csel csinc", 0x1A800000, 0x400, "dnmc"},
    {"csinv csneg", 0x5A800000, 0x400, "dnmc"},
    {"cset", 0x1A9F07E0, 0, "dC"},
    {"csetm", 0x5A9F03E0, 0, "dC"},
    {"cinc", 0x1A800400, 0, "dyC"},
    {"cinv cneg", 0x5A800000, 0x400, "dyC"},
    {"ccmn ccmp", 0x3A400000, 0x40000000, "nmvc"},
    {"ccmn ccmp", 0x3A400800, 0x40000000, "n5vc"},
    {"br blr ret", 0xD61F0000, 0x200000, "xn"},
    {"fmul fdiv fadd fsub fmax fmin fmaxnm fminnm fnmul", 0x1E200800, 0x1000, "fdfnfm"},
    {"fmov fabs fneg fsqrt", 0x1E204000, 0x8000, "fdfn"},
    {"frintn frintp frintm frintz frinta . frintx frinti", 0x1E244000, 0x8000, "fdfn"},
    {"fcvt . . . . fcvt", 0x1E22C000, 0x8000, "DdSn"},
    {"fcvt", 0x1E624000, 0, "SdDn"},
    {"fcvt", 0x1E23C000, 0, "HdSn"},
    {"fcvt", 0x1E63C000, 0, "HdDn"},
    {"fcvt", 0x1EE24000, 0, "SdHn"},
    {"fcvt", 0x1EE2C000, 0, "DdHn"},
    {"fmadd fmsub", 0x1F000000, 0x8000, "fdfnfmfa"},
    {"fnmadd fnmsub", 0x1F200000, 0x8000, "fdfnfmfa"},
    {"fcmp fcmpe", 0x1E202000, 0x10, "fnfm"},
    {"fcmp fcmpe", 0x1E202008, 0x10, "fn0"},
    {"fccmp fccmpe", 0x1E200400, 0x10, "fnfmvc"},
    {"fcsel", 0x1E200C00, 0, "fdfnfmc"},
    {"fcvtns fcvtnu . . fcvtas fcvtau . . fcvtps fcvtpu . . . . . . fcvtms fcvtmu . . . . . . fcvtzs fcvtzu", 0x1E200000, 0x10000, "dfn"},
    {"scvtf ucvtf", 0x1E220000, 0x10000, "fdn"},
    {"fcvtzs fcvtzu", 0x1E180000, 0x10000, "dfnF"},
    {"scvtf ucvtf", 0x1E020000, 0x10000, "fdnF"},
    {"fjcvtzs", 0x1E7E0000, 0, "wdDn"},
    {"fmov", 0x1E260000, 0, "wdSn"},
    {"fmov", 0x1E270000, 0, "Sdwn"},
    {"fmov", 0x9E660000, 0, "xdDn"},
    {"fmov", 0x9E670000, 0, "Ddxn"},
    {"fmov", 0x1EE60000, 0, "dHn"},
    {"fmov", 0x1EE70000, 0, "Hdn"},
};

// Advanced SIMD instructions: what the operands are beside the first, all of its size unless told
enum Shape : u8 {
  SAME3,    // d, n, m
  SAME2,    // d, n
  ZERO,     // d, n, #0
  LONG3,    // d of twice the elements' size, n, m; "2": the upper halves
  LONG2,    // d, n
  LONGN,    // d, n: shll by the size
  WIDE,     // d, n of twice m's size
  NARROW3,  // d of half the size of n and m
  NARROW2,  // d, n
  PAIRL,    // d with half as many elements of twice the size
  ACROSS,   // a scalar of the elements' size
  ACROSSL,  // of twice the size
  ACROSSP,  // of a pair: v.2d, v.2s
  RIGHT,    // d, n, #shift
  LEFT,
  RIGHTN,  // to elements of half the size
  LEFTL,   // to elements of twice the size
  DOT,     // d of words, n and m of bytes
  BYTES,   // d, n, m of bytes
  BYTE2,   // d, n of bytes
  QQV,     // q, q, v
  QSV,     // q, s, v
};
// allowed sizes, of vectors and of scalars (d: only as v.2d); FLT: the size is one bit at 22
enum : u16 { B = 1,
             H = 2,
             S = 4,
             D = 8,
             ZB = 16,
             ZH = 32,
             ZS = 64,
             ZD = 128,
             FLT = 256,
             NOSIZE = 512,  // not encoded
             BY = 1024,     // also by an element, its opcode is in by
             FULL = 2048,   // only 128 bits
             BHS = B | H | S,
             ALL = BHS | D,
             ZALL = ZB | ZH | ZS | ZD,
             F = FLT | S | D,
             FZ = F | ZS | ZD };
struct VRow {
  const char* names;
  u32 enc, step;
  Shape shape;
  u16 fl;
  u32 by = 0;
};
const VRow vrows[] = {
    {"shadd . srhadd . shsub . . . . . . . smax smin sabd saba", 0x0E200400, 0x800, SAME3, BHS},
    {"uhadd . urhadd . uhsub . . . . . . . umax umin uabd uaba", 0x2E200400, 0x800, SAME3, BHS},
    {"sqadd . . . sqsub . . . sqshl . sqrshl", 0x0E200C00, 0x800, SAME3, ALL | ZALL},
    {"uqadd . . . uqsub . . . uqshl . uqrshl", 0x2E200C00, 0x800, SAME3, ALL | ZALL},
    {"cmgt cmge sshl . srshl . . . . . add cmtst", 0x0E203400, 0x800, SAME3, ALL | ZD},
    {"cmhi cmhs ushl . urshl . . . . . sub cmeq", 0x2E203400, 0x800, SAME3, ALL | ZD},
    {"mul", 0x0E209C00, 0, SAME3, BHS | BY, 0x0F008000},
    {"mla", 0x0E209400, 0, SAME3, BHS | BY, 0x2F000000},
    {"mls", 0x2E209400, 0, SAME3, BHS | BY, 0x2F004000},
    {"smaxp sminp", 0x0E20A400, 0x800, SAME3, BHS},
    {"umaxp uminp", 0x2E20A400, 0x800, SAME3, BHS},
    {"pmul", 0x2E209C00, 0, SAME3, B},
    {"addp", 0x0E20BC00, 0, SAME3, ALL},
    {"sqdmulh", 0x0E20B400, 0, SAME3, H | S | ZH | ZS | BY, 0x0F00C000},
    {"sqrdmulh", 0x2E20B400, 0, SAME3, H | S | ZH | ZS | BY, 0x0F00D000},
    {"sqrdmlah sqrdmlsh", 0x2E008400, 0x800, SAME3, H | S | ZH | ZS},
    {"fmla", 0x0E20CC00, 0, SAME3, F | BY, 0x0F801000},
    {"fmls", 0x0EA0CC00, 0, SAME3, F | BY, 0x0F805000},
    {"fmul", 0x2E20DC00, 0, SAME3, F | BY, 0x0F809000},
    {"fmulx", 0x0E20DC00, 0, SAME3, FZ | BY, 0x2F809000},
    {"fmaxnm . fadd . . . fmax", 0x0E20C400, 0x800, SAME3, F},
    {"fcmeq . . frecps", 0x0E20E400, 0x800, SAME3, FZ},
    {"fminnm . fsub . . . fmin", 0x0EA0C400, 0x800, SAME3, F},
    {"frsqrts", 0x0EA0FC00, 0, SAME3, FZ},
    {"fmaxnmp . faddp . . . fmaxp fdiv", 0x2E20C400, 0x800, SAME3, F},
    {"fcmge facge", 0x2E20E400, 0x800, SAME3, FZ},
    {"fminnmp . . . . . fminp", 0x2EA0C400, 0x800, SAME3, F},
    {"fabd . fcmgt facgt", 0x2EA0D400, 0x800, SAME3, FZ},
    {"and bic orr orn", 0x0E201C00, 0x400000, BYTES, 0},
    {"eor bsl bit bif", 0x2E201C00, 0x400000, BYTES, 0},
    {"uzp1 trn1 zip1 . uzp2 trn2 zip2", 0x0E001800, 0x1000, SAME3, ALL},

    {"rev64 . . suqadd cls", 0x0E200800, 0x1000, SAME2, BHS},
    {"rev32", 0x2E200800, 0, SAME2, B | H},
    {"clz", 0x2E204800, 0, SAME2, BHS},
    {"suqadd . . . sqabs", 0x0E203800, 0x1000, SAME2, ALL | ZALL},
    {"usqadd . . . sqneg", 0x2E203800, 0x1000, SAME2, ALL | ZALL},
    {"abs", 0x0E20B800, 0, SAME2, ALL | ZD},
    {"neg", 0x2E20B800, 0, SAME2, ALL | ZD},
    {"rev16 . . . cnt", 0x0E201800, 0x1000, BYTE2, 0},
    {"mvn", 0x2E205800, 0, BYTE2, 0},
    {"not", 0x2E205800, 0, BYTE2, 0},
    {"rbit", 0x2E605800, 0, BYTE2, 0},
    {"cmgt cmeq cmlt", 0x0E208800, 0x1000, ZERO, ALL | ZD},
    {"cmge cmle", 0x2E208800, 0x1000, ZERO, ALL | ZD},
    {"fcmgt fcmeq fcmlt", 0x0EA0C800, 0x1000, ZERO, FZ},
    {"fcmge fcmle", 0x2EA0C800, 0x1000, ZERO, FZ},
    {"saddlp . . . sadalp", 0x0E202800, 0x1000, PAIRL, BHS},
    {"uaddlp . . . uadalp", 0x2E202800, 0x1000, PAIRL, BHS},
    {"xtn . sqxtn", 0x0E212800, 0x1000, NARROW2, BHS},
    {"sqxtn", 0x0E214800, 0, NARROW2, ZB | ZH | ZS},
    {"sqxtun . uqxtn", 0x2E212800, 0x1000, NARROW2, BHS | ZB | ZH | ZS},
    {"shll", 0x2E213800, 0, LONGN, BHS},
    {"frintn frintm", 0x0E218800, 0x1000, SAME2, F},
    {"fcvtns fcvtms fcvtas scvtf", 0x0E21A800, 0x1000, SAME2, FZ},
    {"fabs", 0x0EA0F800, 0, SAME2, F},
    {"frintp frintz", 0x0EA18800, 0x1000, SAME2, F},
    {"fcvtps fcvtzs . frecpe", 0x0EA1A800, 0x1000, SAME2, FZ},
    {"urecpe", 0x0EA1C800, 0, SAME2, FLT | S},
    {"frecpx", 0x0EA1F800, 0, SAME2, FLT | ZS | ZD},
    {"frinta frintx", 0x2E218800, 0x1000, SAME2, F},
    {"fcvtnu fcvtmu fcvtau ucvtf", 0x2E21A800, 0x1000, SAME2, FZ},
    {"fneg", 0x2EA0F800, 0, SAME2, F},
    {"frinti", 0x2EA19800, 0, SAME2, F},
    {"fcvtpu fcvtzu . frsqrte", 0x2EA1A800, 0x1000, SAME2, FZ},
    {"ursqrte", 0x2EA1C800, 0, SAME2, FLT | S},
    {"fsqrt", 0x2EA1F800, 0, SAME2, F},
    {"fcvtn", 0x0E216800, 0, NARROW2, FLT | H | S},
    {"fcvtl", 0x0E217800, 0, LONG2, FLT | H | S},
    {"fcvtxn", 0x2E216800, 0, NARROW2, FLT | S | ZS},

    {"saddlv", 0x0E303800, 0, ACROSSL, BHS},
    {"uaddlv", 0x2E303800, 0, ACROSSL, BHS},
    {"smaxv", 0x0E30A800, 0, ACROSS, BHS},
    {"sminv", 0x0E31A800, 0, ACROSS, BHS},
    {"addv", 0x0E31B800, 0, ACROSS, BHS},
    {"umaxv", 0x2E30A800, 0, ACROSS, BHS},
    {"uminv", 0x2E31A800, 0, ACROSS, BHS},
    {"fmaxnmv . . fmaxv", 0x2E30C800, 0x1000, ACROSS, FLT | S},
    {"fminnmv . . fminv", 0x2EB0C800, 0x1000, ACROSS, FLT | S},
    {"addp", 0x5E31B800, 0, ACROSSP, D},
    {"fmaxnmp faddp . fmaxp", 0x7E30C800, 0x1000, ACROSSP, F},
    {"fminnmp . . fminp", 0x7EB0C800, 0x1000, ACROSSP, F},

    {"saddl . ssubl . . sabal . sabdl", 0x0E200000, 0x1000, LONG3, BHS},
    {"uaddl . usubl . . uabal . uabdl", 0x2E200000, 0x1000, LONG3, BHS},
    {"smlal", 0x0E208000, 0, LONG3, BHS | BY, 0x0F002000},
    {"smlsl", 0x0E20A000, 0, LONG3, BHS | BY, 0x0F006000},
    {"smull", 0x0E20C000, 0, LONG3, BHS | BY, 0x0F00A000},
    {"umlal", 0x2E208000, 0, LONG3, BHS | BY, 0x2F002000},
    {"umlsl", 0x2E20A000, 0, LONG3, BHS | BY, 0x2F006000},
    {"umull", 0x2E20C000, 0, LONG3, BHS | BY, 0x2F00A000},
    {"sqdmlal", 0x0E209000, 0, LONG3, H | S | ZH | ZS | BY, 0x0F003000},
    {"sqdmlsl", 0x0E20B000, 0, LONG3, H | S | ZH | ZS | BY, 0x0F007000},
    {"sqdmull", 0x0E20D000, 0, LONG3, H | S | ZH | ZS | BY, 0x0F00B000},
    {"pmull", 0x0E20E000, 0, LONG3, B | D},
    {"saddw . ssubw", 0x0E201000, 0x1000, WIDE, BHS},
    {"uaddw . usubw", 0x2E201000, 0x1000, WIDE, BHS},
    {"addhn . subhn", 0x0E204000, 0x1000, NARROW3, BHS},
    {"raddhn . rsubhn", 0x2E204000, 0x1000, NARROW3, BHS},

    {"sshr . ssra . srshr . srsra", 0x0F000400, 0x800, RIGHT, ALL | ZD},
    {"ushr . usra . urshr . ursra . sri", 0x2F000400, 0x800, RIGHT, ALL | ZD},
    {"shl", 0x0F005400, 0, LEFT, ALL | ZD},
    {"sli", 0x2F005400, 0, LEFT, ALL | ZD},
    {"sqshl", 0x0F007400, 0, LEFT, ALL | ZALL},
    {"sqshlu . uqshl", 0x2F006400, 0x800, LEFT, ALL | ZALL},
    {"shrn rshrn", 0x0F008400, 0x800, RIGHTN, BHS},
    {"sqshrn sqrshrn", 0x0F009400, 0x800, RIGHTN, BHS | ZB | ZH | ZS},
    {"sqshrun sqrshrun uqshrn uqrshrn", 0x2F008400, 0x800, RIGHTN, BHS | ZB | ZH | ZS},
    {"sshll", 0x0F00A400, 0, LEFTL, BHS},
    {"ushll", 0x2F00A400, 0, LEFTL, BHS},
    {"scvtf . . fcvtzs", 0x0F00E400, 0x800, RIGHT, S | D | ZS | ZD},
    {"ucvtf . . fcvtzu", 0x2F00E400, 0x800, RIGHT, S | D | ZS | ZD},

    {"sdot", 0x0E809400, 0, DOT, BY, 0x0F80E000},
    {"udot", 0x2E809400, 0, DOT, BY, 0x2F80E000},
    {"usdot", 0x0E809C00, 0, DOT, BY, 0x0F80F000},
    {"smmla . usmmla", 0x0E80A400, 0x400, DOT, FULL},
    {"ummla", 0x2E80A400, 0, DOT, FULL},
    {"aese aesd aesmc aesimc", 0x0E284800, 0x1000, BYTE2, FULL},
    {"sha1su1 sha256su0", 0x1E281800, 0x1000, SAME2, S | NOSIZE | FULL},
    {"sha512su0", 0x8EC08000, 0, SAME2, D | NOSIZE},
    {"sm4e", 0x8EC08400, 0, SAME2, S | NOSIZE | FULL},
    {"sha1su0 . . sha256su1", 0x1E003000, 0x1000, SAME3, S | NOSIZE | FULL},
    {"sha512su1 rax1", 0x8E608800, 0x400, SAME3, D | NOSIZE},
    {"sha1c sha1p sha1m", 0x1E000000, 0x1000, QSV, S},
    {"sha256h sha256h2", 0x1E004000, 0x1000, QQV, S},
    {"sha512h sha512h2", 0x8E608000, 0x400, QQV, D},
};

// loads and stores of one register: its size (the operand's if 4), then opc of bits 23:22
struct MRow {
  const char* names;  // step the register's size
  u8 size, opc;
  bool x = false;  // sign-extended to 64 bits, with opc + 1 to 32
};
const MRow mrows[] = {{"str", 4, 0}, {"ldr", 4, 1}, {"strb", 0, 0}, {"ldrb", 0, 1}, {"strh", 1, 0}, {"ldrh", 1, 1}, {"ldrsb", 0, 2, true}, {"ldrsh", 1, 2, true}, {"ldrsw", 2, 2, true}};

const struct {
  const char* names;
  u32 enc, step;
} plain[] = {{"nop yield wfe wfi sev sevl", 0xD503201F, 0x20}, {"paciasp . autiasp", 0xD503233F, 0x40}, {"pacibsp . autibsp", 0xD503237F, 0x40}, {"csdb", 0xD503229F, 0}, {"esb", 0xD503221F, 0}, {"eret", 0xD69F03E0, 0}, {"ret", 0xD65F03C0, 0}};
const struct {
  const char* names;
  u32 enc, step;
  u32 max;
} constants[] = {{"svc hvc smc", 0xD4000001, 1, 0xFFFF}, {"brk", 0xD4200000, 0, 0xFFFF}, {"hlt", 0xD4400000, 0, 0xFFFF}, {"hint", 0xD503201F, 0, 127}};

// op1, CRn, CRm, op2 of the cache and address instructions of sys
const struct {
  const char* mn;
  const char* name;
  u32 f;
} sysOps[] = {{"ic", "ialluis", 0x7100}, {"ic", "iallu", 0x7500}, {"ic", "ivau", 0x37520}, {"dc", "ivac", 0x7620}, {"dc", "isw", 0x7640}, {"dc", "csw", 0x7A40}, {"dc", "cisw", 0x7E40}, {"dc", "zva", 0x37420}, {"dc", "cvac", 0x37A20}, {"dc", "cvau", 0x37B20}, {"dc", "cvap", 0x37C20}, {"dc", "civac", 0x37E20}};

// system registers: op0, op1, CRn, CRm, op2; others by their numbers, s3_3_c4_c2_0
const struct {
  const char* name;
  u8 op0, op1, crn, crm, op2;
} sysRegs[] = {{"nzcv", 3, 3, 4, 2, 0}, {"daif", 3, 3, 4, 2, 1}, {"fpcr", 3, 3, 4, 4, 0}, {"fpsr", 3, 3, 4, 4, 1}, {"tpidr_el0", 3, 3, 13, 0, 2}, {"tpidrro_el0", 3, 3, 13, 0, 3}, {"cntfrq_el0", 3, 3, 14, 0, 0}, {"cntpct_el0", 3, 3, 14, 0, 1}, {"cntvct_el0", 3, 3, 14, 0, 2}, {"ctr_el0", 3, 3, 0, 0, 1}, {"dczid_el0", 3, 3, 0, 0, 7}, {"pmccntr_el0", 3, 3, 9, 13, 0}, {"midr_el1", 3, 0, 0, 0, 0}, {"mpidr_el1", 3, 0, 0, 0, 5}, {"id_aa64pfr0_el1", 3, 0, 0, 4, 0}, {"id_aa64isar0_el1", 3, 0, 0, 6, 0}, {"id_aa64isar1_el1", 3, 0, 0, 6, 1}, {"id_aa64mmfr0_el1", 3, 0, 0, 7, 0}, {"sctlr_el1", 3, 0, 1, 0, 0}, {"cpacr_el1", 3, 0, 1, 0, 2}, {"ttbr0_el1", 3, 0, 2, 0, 0}, {"ttbr1_el1", 3, 0, 2, 0, 1}, {"tcr_el1", 3, 0, 2, 0, 2}, {"spsr_el1", 3, 0, 4, 0, 0}, {"elr_el1", 3, 0, 4, 0, 1}, {"sp_el0", 3, 0, 4, 1, 0}, {"currentel", 3, 0, 4, 2, 2}, {"esr_el1", 3, 0, 5, 2, 0}, {"far_el1", 3, 0, 6, 0, 0}, {"par_el1", 3, 0, 7, 4, 0}, {"mair_el1", 3, 0, 10, 2, 0}, {"vbar_el1", 3, 0, 12, 0, 0}, {"tpidr_el1", 3, 0, 13, 0, 4}};

struct A64 {
  AsmText& t;
  Opd a[5];
  u32 n = 0;
  bool known = false;

  explicit A64(AsmText& x) : t(x) {}

  static i32 sizeLetter(char c) {
    const size_t k = std::string_view("bhsdq").find(c);
    return k == std::string_view::npos ? -1 : (i32)k;
  }
  // the decimal number s begins with, taken from it
  static bool decimal(std::string_view& s, u32& v) {
    size_t k = 0;
    for (v = 0; k < s.size() && s[k] >= '0' && s[k] <= '9' && v < 1000; k++)
      v = v * 10 + (u32)(s[k] - '0');
    s.remove_prefix(k);
    return k > 0;
  }
  RIVR_NOINLINE i64 constant(std::string_view s) { return t.constant(s.size() && s[0] == '#' ? t.asmTrim(s.substr(1)) : s); }

  // .4s and .s[1] after a vector register
  void arrangement(std::string_view s, Opd& o) {
    const std::string_view all = s;
    o.k = Opd::Vec;
    o.v = -1;
    u32 count = 0;
    s.remove_prefix(!s.empty() && s[0] == '.');
    const bool counted = decimal(s, count);
    const i32 z = s.empty() ? -1 : sizeLetter(s[0]);
    if (z < 0)
      t.bad("invalid arrangement of a vector", t.line);
    o.size = (u8)z;
    s.remove_prefix(1);
    const u32 bytes = count << z;
    if (!s.empty()) {
      if (s[0] != '[' || s.back() != ']' || (counted && bytes != 4))
        t.bad("invalid element of a vector", all);
      o.k = Opd::Elem;
      o.size = counted ? 2 : o.size;  // .4b[1]: four bytes
      o.v = constant(t.asmTrim(s.substr(1, s.size() - 2)));
      if (o.v < 0 || o.v >= 16 >> o.size)
        t.bad("invalid element of a vector", all);
    } else if (counted) {
      if (bytes != 8 && bytes != 16)
        t.bad("invalid arrangement of a vector", all);
      o.q = bytes == 16;
    } else {
      o.k = Opd::Elem;  // of a list with an index
    }
  }

  // a register of the names of the architecture
  bool named(std::string_view s, Opd& o) {
    static const struct {
      const char* name;
      u8 reg, size;
      bool sp;
    } others[] = {{"sp", 31, 3, true}, {"wsp", 31, 2, true}, {"xzr", 31, 3, false}, {"wzr", 31, 2, false}, {"lr", 30, 3, false}, {"fp", 29, 3, false}, {"ip0", 16, 3, false}, {"ip1", 17, 3, false}};
    for (const auto& r : others)
      if (s == r.name)
        return o.k = Opd::Gp, o.reg = r.reg, o.size = r.size, o.sp = r.sp, true;
    if (s.size() < 2 || (s[1] == '0' && s.size() > 2 && s[2] >= '0' && s[2] <= '9'))
      return false;
    const char c = s[0];
    std::string_view rest = s.substr(1);
    u32 v;
    if (!decimal(rest, v) || v > 31)
      return false;
    o.reg = (u8)v;
    if (c == 'v' && !rest.empty() && rest[0] == '.')
      return arrangement(rest, o), true;
    if (!rest.empty())
      return false;
    if (c == 'x' || c == 'w')
      return o.k = Opd::Gp, o.size = c == 'x' ? 3 : 2, v < 31;
    if (sizeLetter(c) < 0)
      return false;
    return o.k = Opd::Fp, o.size = (u8)sizeLetter(c), true;
  }

  // %0, %w0, %[name].4s; false: a constant or none
  bool operand(std::string_view s, Opd& o) {
    if (t.basic || s.size() < 2 || s[0] != '%')
      return false;
    if (s[1] == 'l')
      return o.k = Opd::Word, o.s = s, true;  // a label of asm goto
    size_t e = 1 + (s[1] != '[' && !(s[1] >= '0' && s[1] <= '9'));
    e = e < s.size() && s[e] == '[' ? s.find(']', e) : s.find_first_not_of("0123456789", e) - 1;
    e = e >= s.size() ? s.size() : e + 1;
    AsmRef r;
    if (!t.ref(s.substr(0, e), r))
      return false;
    const std::string_view rest = s.substr(e);
    if (r.k == AsmRef::Imm) {
      if ((r.mod != 'w' && r.mod != 'x') || r.imm || !rest.empty())
        return false;
      return o.k = Opd::Gp, o.reg = 31, o.size = r.mod == 'w' ? 2 : 3, true;
    }
    o.reg = (u8)(r.phys == arm::XZR ? 31 : r.phys & 31);
    if (r.k == AsmRef::Mem) {
      if (!rest.empty())
        t.bad("unsupported operand", s);
      return o.k = Opd::Mem, true;
    }
    if (r.phys >= arm::V0) {
      if (!rest.empty())
        return arrangement(rest, o), true;
      if (sizeLetter(r.mod) < 0)
        t.bad("a vector register without its arrangement", s);
      return o.k = Opd::Fp, o.size = (u8)sizeLetter(r.mod), true;
    }
    if (!rest.empty() || (r.mod && r.mod != 'w' && r.mod != 'x'))
      t.bad("unsupported operand", s);
    return o.k = Opd::Gp, o.size = r.mod == 'w' ? 2 : 3, o.sp = r.phys == arm::SP, true;
  }
  bool anyReg(std::string_view s, Opd& o) { return operand(s, o) || named(s, o); }

  // lsl #1, uxtw
  bool shift(std::string_view s, Opd& o) {
    const size_t e = std::min(s.find_first_of(" \t#"), s.size());
    const i32 sh = nthName(shifts, s.substr(0, e)), ext = nthName(extends, s.substr(0, e));
    if (sh < 0 && ext < 0 && s.substr(0, e) != "msl")
      return false;
    o.k = Opd::Shift;
    o.reg = (u8)(sh >= 0 ? sh : ext >= 0 ? 8 + ext
                                         : 4);
    s = t.asmTrim(s.substr(e));
    o.n = !s.empty();
    o.v = s.empty() ? 0 : constant(s);
    return true;
  }

  void memory(std::string_view s, Opd& o) {
    const std::string_view all = s;
    o.k = Opd::Mem;
    if (s.back() == '!')
      o.pre = true, s = t.asmTrim(s.substr(0, s.size() - 1));
    if (s.back() != ']')
      t.bad("invalid address", all);
    std::string_view part[3];
    u32 k = 0;
    for (s = s.substr(1, s.size() - 2);; k++) {
      const size_t c = s.find(',');
      if (k == 3)
        t.bad("invalid address", all);
      part[k] = t.asmTrim(s.substr(0, c));
      if (c == std::string_view::npos)
        break;
      s.remove_prefix(c + 1);
    }
    Opd b, x, m;
    if (!anyReg(part[0], b) || b.k != Opd::Gp || b.size != 3 || (b.reg == 31 && !b.sp))
      t.bad("invalid address register", all);
    o.reg = b.reg;
    if (!k)
      return;
    if (anyReg(part[1], x)) {
      if (x.k != Opd::Gp || x.sp || o.pre || (k == 2 && !shift(part[2], m)))
        t.bad("invalid address", all);
      o.index = x.reg, o.isize = x.size;
      // lsl is uxtx
      o.ext = m.k == Opd::None || !m.reg ? 3 : m.reg - 8;
      if ((m.k != Opd::None && m.reg && m.reg < 8) || (o.ext & 3) != (x.size == 3 ? 3 : 2))
        t.bad("invalid address", all);
      o.scaled = m.n;
      o.v = m.v;
    } else {
      if (k != 1)
        t.bad("invalid address", all);
      o.v = constant(part[1]);
    }
  }

  void list(std::string_view s, Opd& o) {
    const size_t e = s.find('}');
    if (e == std::string_view::npos)
      t.bad("invalid register list", s);
    std::string_view in = s.substr(1, e - 1), after = t.asmTrim(s.substr(e + 1));
    Opd last;
    auto add = [&](std::string_view p) {
      Opd r;
      if (!anyReg(t.asmTrim(p), r) || (r.k != Opd::Vec && r.k != Opd::Elem) || r.v >= 0)
        t.bad("invalid register list", s);
      return r;
    };
    for (;;) {
      const size_t c = in.find(','), d = std::min(in.find('-'), c);
      Opd r = add(in.substr(0, std::min(d, c)));
      if (!o.n)
        o = r, o.n = 0;
      else if (r.k != last.k || r.size != last.size || r.q != last.q || r.reg != ((last.reg + 1) & 31))
        t.bad("registers of a list that do not follow each other", s);
      o.n++;
      last = r;
      if (d != c && d != std::string_view::npos) {
        last = add(in.substr(d + 1, c == std::string_view::npos ? c : c - d - 1));
        o.n = (u8)(o.n + ((last.reg - r.reg) & 31));
      }
      if (c == std::string_view::npos)
        break;
      in.remove_prefix(c + 1);
    }
    const bool elem = last.k == Opd::Elem;
    o.k = Opd::List;
    if (o.n > 4 || elem != !after.empty())
      t.bad("invalid register list", s);
    if (elem) {
      if (after[0] != '[' || after.back() != ']')
        t.bad("invalid register list", s);
      o.v = constant(t.asmTrim(after.substr(1, after.size() - 2)));
      if (o.v < 0 || o.v >= 16 >> o.size)
        t.bad("invalid element of a vector", s);
    }
  }

  void parse(std::string_view s, Opd& o) {
    o.s = s;
    if (s.empty())
      t.bad("missing operand", t.line);
    if (anyReg(s, o) || shift(s, o))
      return;
    if (s[0] == '[')
      return memory(s, o);
    if (s[0] == '{')
      return list(s, o);
    const bool mark = s[0] == '#';
    if (!mark && s[0] != '%' && s[0] != '-' && !(s[0] >= '0' && s[0] <= '9')) {
      o.k = Opd::Word;
      return;
    }
    s.remove_prefix(mark);
    if (s.find('.') != std::string_view::npos && s[0] != '%') {
      const std::string text(s);
      char* e;
      o.f = strtod(text.c_str(), &e);
      if (*e)
        t.bad("invalid number", s);
      o.k = Opd::FImm;
      return;
    }
    if (!mark && (s.back() == 'f' || s.back() == 'b') && s.find_first_not_of("0123456789") == s.size() - 1) {
      o.k = Opd::Word;  // 1f
      return;
    }
    o.k = Opd::Imm;
    o.v = t.constant(t.asmTrim(s));
  }

  RIVR_NOINLINE bool out(u32 v) { return t.emit(v, 4), true; }
  bool gp(u32 i) const { return i < n && a[i].k == Opd::Gp; }
  RIVR_NOINLINE bool imm(u32 i) const { return i < n && a[i].k == Opd::Imm; }
  // a general register that is not the stack pointer, of size s if s
  RIVR_NOINLINE bool reg(u32 i, u32 s = 0) const { return gp(i) && !a[i].sp && (!s || a[i].size == s); }
  bool isShift(u32 i, u32 lo, u32 hi) const { return i < n && a[i].k == Opd::Shift && a[i].reg >= lo && a[i].reg <= hi; }

  // rd, rn and what is added or subtracted: a constant, a shifted or an extended register
  bool addSub(bool sub, bool flags, Opd d, Opd s, u32 i) {
    const u32 w = d.size, sf = (w == 3) << 31;
    if (d.k != Opd::Gp || s.k != Opd::Gp || s.size != w || i >= n)
      return false;
    if (imm(i)) {
      u64 v = (u64)a[i].v;
      u32 sh = 0;
      if (a[i].v < 0)
        v = 0 - v, sub = !sub;
      if (i + 1 < n) {
        if (!isShift(i + 1, 0, 0) || (a[i + 1].v && a[i + 1].v != 12))
          return false;
        sh = a[i + 1].v == 12;
        i++;
      } else if (v > 4095 && !(v & 4095)) {
        v >>= 12, sh = 1;
      }
      if (i + 1 != n || v > 4095 || (s.reg == 31 && !s.sp) || (d.reg == 31 && d.sp == flags))
        return false;
      return out(0x11000000u | sf | (u32)sub << 30 | (u32)flags << 29 | sh << 22 | (u32)v << 10 | (u32)s.reg << 5 | d.reg);
    }
    if (!reg(i) || i + 2 < n || (i + 1 < n && a[i + 1].k != Opd::Shift))
      return false;
    const Opd &m = a[i], sh = i + 1 < n ? a[i + 1] : Opd();
    const u32 op = sf | (u32)sub << 30 | (u32)flags << 29 | (u32)m.reg << 16 | (u32)s.reg << 5 | d.reg;
    if (s.sp || d.sp || sh.reg >= 8) {
      const u32 ext = sh.reg >= 8 ? sh.reg - 8 : w;  // lsl: uxtw, uxtx
      if (sh.reg && sh.reg < 8)
        return false;
      if (sh.v < 0 || sh.v > 4 || (flags && d.sp) || (d.reg == 31 && d.sp == flags) || (s.reg == 31 && !s.sp) || m.size != ((ext & 3) == 3 ? 3 : 2) || m.size > w)
        return false;
      return out(0x0B200000u | op | ext << 13 | (u32)sh.v << 10);
    }
    if (m.size != w || sh.reg > 2 || sh.v < 0 || sh.v >= 8 << w)
      return false;
    return out(0x0B000000u | op | (u32)sh.reg << 22 | (u32)sh.v << 10);
  }

  // opc: and, orr, eor, ands; inv: the last operand inverted
  bool logical(u32 opc, bool inv, Opd d, Opd s, u32 i) {
    const u32 w = d.size, sf = (w == 3) << 31;
    if (d.k != Opd::Gp || s.k != Opd::Gp || s.sp || s.size != w || i >= n)
      return false;
    if (imm(i)) {
      const u64 v = (u64)a[i].v;
      const i32 e = w == 3 || (i64)v == (i32)v || v == (u32)v ? arm::logImm(inv ? ~v : v, w == 2) : -1;
      if (i + 1 != n || e < 0 || (d.reg == 31 && d.sp == (opc == 3)))
        return false;
      return out(0x12000000u | sf | opc << 29 | (u32)e << 10 | (u32)s.reg << 5 | d.reg);
    }
    if (!reg(i, w) || d.sp || i + 2 < n || (i + 1 < n && !isShift(i + 1, 0, 3)))
      return false;
    const u32 kind = i + 1 < n ? a[i + 1].reg : 0;
    const i64 by = i + 1 < n ? a[i + 1].v : 0;
    if (by < 0 || by >= 8 << w)
      return false;
    return out(0x0A000000u | sf | opc << 29 | kind << 22 | (u32)inv << 21 | (u32)a[i].reg << 16 | (u32)by << 10 | (u32)s.reg << 5 | d.reg);
  }

  // sbfm, bfm, ubfm by op
  bool bitfield(u32 op, const Opd& d, u32 s, i64 immr, i64 imms) {
    const u32 w = d.size;
    if (d.k != Opd::Gp || d.sp || immr < 0 || imms < 0 || immr >= 8 << w || imms >= 8 << w)
      return false;
    return out(0x13000000u | op << 29 | (w == 3 ? 0x80400000u : 0) | (u32)immr << 16 | (u32)imms << 10 | s << 5 | d.reg);
  }

  bool move() {
    if (n != 2 || !gp(0) || !(gp(1) || imm(1)))
      return false;
    const u32 w = a[0].size;
    static const Opd zr = [] { Opd z; z.k = Opd::Gp, z.reg = 31; return z; }();
    Opd z = zr;
    z.size = (u8)w;
    if (gp(1)) {
      if (!a[0].sp && !a[1].sp)
        return logical(1, false, a[0], z, 1);
      if (a[1].size != w || (a[0].reg == 31 && !a[0].sp) || (a[1].reg == 31 && !a[1].sp))
        return false;
      return out(0x11000000u | (w == 3) << 31 | (u32)a[1].reg << 5 | a[0].reg);
    }
    const u64 mask = w == 3 ? ~0ull : 0xFFFFFFFFull, v = (u64)a[1].v & mask;
    if (w == 2 && a[1].v != (i32)a[1].v && a[1].v != (i64)(u32)a[1].v)
      return false;
    if (!a[0].sp)
      for (const bool inv : {false, true})
        for (u32 k = 0; k < 2u * (w - 1); k++)
          if (const u64 x = inv ? ~v & mask : v; !(x & ~(0xFFFFull << 16 * k)))
            return out((inv ? 0x12800000u : 0x52800000u) | (w == 3) << 31 | k << 21 | (u32)(x >> 16 * k) << 5 | a[0].reg);
    return logical(1, false, a[0], z, 1);
  }

  bool integer(std::string_view mn) {
    Opd z;
    z.k = Opd::Gp, z.reg = 31, z.size = a[0].size;
    if (i32 k = nthName("add adds sub subs cmn cmp neg negs", mn); k >= 0 && (gp(0) || k < 4)) {
      known = true;
      if (!gp(0))
        return false;
      return k < 4 ? addSub(k >> 1, k & 1, a[0], a[1], 2) : k < 6 ? addSub(k & 1, true, z, a[0], 1)
                                                                  : reg(1) && addSub(true, k & 1, a[0], z, 1);
    }
    if (i32 k = nthName("and orr eor ands bic orn eon bics", mn); k >= 0 && gp(0))
      return known = true, logical(k & 3, k >> 2, a[0], a[1], 2);
    if (mn == "tst")
      return known = true, logical(3, false, z, a[0], 1);
    if (mn == "mvn" && gp(0))
      return known = true, reg(1) && logical(1, true, a[0], z, 1);
    if (mn == "mov" && gp(0) && n > 1 && a[1].k != Opd::Elem)
      return known = true, move();
    if (i32 k = nthName("movn . movz movk", mn); k >= 0) {
      known = true;
      const i64 by = n > 2 ? a[2].v : 0;
      if (!reg(0) || !imm(1) || a[1].v < 0 || a[1].v > 0xFFFF || n > 3 || (n == 3 && !isShift(2, 0, 0)) || by & 15 || by < 0 || by >= 8 << a[0].size)
        return false;
      return out(0x12800000u | (a[0].size == 3) << 31 | (u32)k << 29 | (u32)by << 17 | (u32)a[1].v << 5 | a[0].reg);
    }

    const i64 bits = 8 << a[0].size;
    if (i32 k = nthName("lsl lsr asr", mn); k >= 0 && n == 3 && imm(2)) {
      known = true;
      const i64 s = a[2].v;
      if (!reg(1, a[0].size) || s < 0 || s >= bits)
        return false;
      return k ? bitfield(k == 1 ? 2 : 0, a[0], a[1].reg, s, bits - 1) : bitfield(2, a[0], a[1].reg, (bits - s) % bits, bits - 1 - s);
    }
    if (i32 k = nthName("sbfm bfm ubfm sbfx bfxil ubfx sbfiz bfi ubfiz", mn); k >= 0) {
      known = true;
      if (n != 4 || !reg(1, a[0].size) || !imm(2) || !imm(3))
        return false;
      const i64 lsb = a[2].v, width = a[3].v;
      if (k < 3)
        return bitfield((u32)k, a[0], a[1].reg, lsb, width);
      if (lsb < 0 || width < 1 || lsb + width > bits)
        return false;
      return k < 6 ? bitfield((u32)k - 3, a[0], a[1].reg, lsb, lsb + width - 1) : bitfield((u32)k - 6, a[0], a[1].reg, (bits - lsb) % bits, width - 1);
    }
    if (mn == "bfc") {
      known = true;
      if (n != 3 || !imm(1) || !imm(2) || a[1].v < 0 || a[2].v < 1 || a[1].v + a[2].v > bits)
        return false;
      return bitfield(1, a[0], 31, (bits - a[1].v) % bits, a[2].v - 1);
    }
    if (i32 k = nthName("sxtb sxth sxtw . uxtb uxth", mn); k >= 0) {
      known = true;
      if (n != 2 || !reg(1, 2) || (k == 2 && a[0].size != 3) || (k > 2 && a[0].size != 2))
        return false;
      return bitfield(k < 4 ? 0 : 2, a[0], a[1].reg, 0, (8 << (k & 3)) - 1);
    }
    return false;
  }

  // the rows of registers in fixed fields
  bool fixed(const Row& r, u32 enc) {
    u32 i = 0, sf = 0, ftype = 0, w = 0;  // w: the size of the general registers
    bool fp = false;
    for (const char* p = r.ops; *p; p++, i++) {
      if (i >= n)
        return false;
      const Opd& o = a[i];
      char kind = 0;
      if (std::string_view("wxfHSDQ").find(*p) != std::string_view::npos)
        kind = *p++;
      if (*p == 'c' || *p == 'C') {
        const std::string_view c = o.s == "cs" ? "hs" : o.s == "cc" ? "lo"
                                                                    : o.s;
        const i32 k = o.k == Opd::Word ? nthName(conditions, c) : -1;
        if (k < 0 || (*p == 'C' && k >= 14))
          return false;
        enc |= (u32)(k ^ (*p == 'C')) << 12;
        continue;
      }
      if (*p == '0') {
        if (!(o.k == Opd::Imm && !o.v) && !(o.k == Opd::FImm && o.f == 0))
          return false;
        continue;
      }
      if (std::string_view("5v6F").find(*p) != std::string_view::npos) {
        const i64 max = *p == '5' ? 31 : *p == 'v'         ? 15
                                     : *p == '6' && w == 2 ? 31
                                     : *p == '6'           ? 63
                                                           : 8 << w;
        if (o.k != Opd::Imm || o.v < (*p == 'F') || o.v > max)
          return false;
        enc |= *p == '5' ? (u32)o.v << 16 : *p == 'v' ? (u32)o.v
                                        : *p == '6'   ? (u32)o.v << 10 | (w == 3) << 22
                                                      : (u32)(64 - o.v) << 10;
        continue;
      }
      if (!kind || kind == 'w' || kind == 'x') {
        if (!reg(i) || (kind && o.size != (kind == 'w' ? 2 : 3)) || (!kind && w && o.size != w))
          return false;
        if (!kind)
          w = o.size, sf = w == 3;
      } else {
        const u32 want = kind == 'f' ? ftype : (u32)std::string_view("HSDQ").find(kind) + 1;
        if (o.k != Opd::Fp || (want ? o.size != want : o.size < 1 || o.size > 3))
          return false;
        if (kind == 'f')
          ftype = o.size, fp = true;
      }
      const u32 v = o.reg;
      enc |= *p == 'd' ? v : *p == 'n' ? v << 5
                         : *p == 'm'   ? v << 16
                         : *p == 'a'   ? v << 10
                                       : v << 16 | v << 5;
    }
    if (i != n)
      return false;
    if (fp)
      enc |= (ftype == 1 ? 3u : ftype - 2) << 22;
    return out(enc | sf << 31);
  }

  // the fields of an element as the last operand: H, L and M hold the index
  bool byElement(const Opd& m, u32 size, u32& f) {
    if (m.k != Opd::Elem || m.size != size || size < 1 || size > 3 || (size == 1 && m.reg > 15))
      return false;
    const u32 x = (u32)m.v;
    f = (u32)m.reg << 16 | (size == 1 ? (x >> 2) << 11 | (x >> 1 & 1) << 21 | (x & 1) << 20 : size == 2 ? (x >> 1) << 11 | (x & 1) << 21
                                                                                                        : x << 11);
    return true;
  }

  bool vector(const VRow& r, u32 enc, bool two) {
    const Opd &d = a[0], &s = a[1], &m = a[2];
    const bool scalar = d.k == Opd::Fp, flt = r.fl & FLT;
    auto is = [&](u32 i, i32 size, bool q) {
      return i < n && a[i].size == size && (scalar ? a[i].k == Opd::Fp : a[i].k == Opd::Vec && a[i].q == q);
    };
    auto allowed = [&](u32 size) { return size < 4 && r.fl >> (size + 4 * scalar) & 1; };
    // the size of the elements that size and Q tell, and the operands beside
    u32 size = d.size, f = (u32)d.reg | (u32)s.reg << 5, want = 2;
    bool q = d.q, by = false;
    if (n < 2 || (!scalar && d.k != Opd::Vec) || (two && (scalar || r.shape < LONG3 || r.shape > NARROW2) && r.shape != RIGHTN && r.shape != LEFTL))
      return false;
    switch (r.shape) {
    case SAME3:
      want = 3;
      if (!is(1, (i32)size, q))
        return false;
      by = n == 3 && r.fl & BY && m.k == Opd::Elem;
      if (!by && !is(2, (i32)size, q))
        return false;
      break;
    case ZERO:
      want = 3;
      if (!is(1, (i32)size, q) || !((imm(2) && !m.v) || (n > 2 && m.k == Opd::FImm && m.f == 0)))
        return false;
      break;
    case SAME2:
      if (!is(1, (i32)size, q))
        return false;
      break;
    case LONG3:
    case LONG2:
    case LONGN:
      want = r.shape == LONG2 ? 2 : 3;
      size = s.size, q = two;
      if (!is(1, (i32)size, q) || d.size != size + 1 || (!scalar && !d.q))
        return false;
      by = r.shape == LONG3 && n == 3 && r.fl & BY && m.k == Opd::Elem;
      if (r.shape == LONG3 ? !by && !is(2, (i32)size, q) : r.shape == LONGN && (!imm(2) || m.v != 8 << size))
        return false;
      break;
    case WIDE:
      want = 3;
      size = m.size, q = two;
      if (!is(1, d.size, true) || !d.q || d.size != size + 1 || !is(2, (i32)size, q))
        return false;
      break;
    case NARROW3:
      want = 3;
      if (q != two || !is(1, (i32)size + 1, true) || !is(2, (i32)size + 1, true))
        return false;
      break;
    case NARROW2:
      if ((!scalar && q != two) || !is(1, (i32)size + 1, true))
        return false;
      break;
    case PAIRL:
      size = s.size;
      if (!is(1, (i32)d.size - 1, q))
        return false;
      break;
    case ACROSS:
    case ACROSSL:
    case ACROSSP:
      size = s.size, q = s.q;
      if (!scalar || s.k != Opd::Vec || d.size != size + (r.shape == ACROSSL) || !(r.fl >> size & 1) ||
          (r.shape == ACROSSP ? (size == 3) != q : (size == 2 && !q)))
        return false;
      if (n != 2)
        return false;
      return out(enc | f | (r.shape == ACROSSP ? 0 : (u32)q << 30) | (flt ? size - 2 : size) << 22);
    case RIGHT:
    case LEFT:
    case RIGHTN:
    case LEFTL: {
      const bool narrow = r.shape == RIGHTN, wide = r.shape == LEFTL;
      size = wide ? s.size : d.size;
      q = wide ? two : d.q;
      if (n != 3 || !imm(2) || !allowed(size) || (narrow && !scalar && q != two) || !is(1, (i32)size + narrow, narrow || q) ||
          (wide && (d.size != size + 1 || !d.q)) || (size == 3 && !scalar && !q))
        return false;
      const i64 w = 8 << size, v = m.v;
      const bool left = wide || r.shape == LEFT;
      if (left ? v < 0 || v >= w : v < 1 || v > w)
        return false;
      return out(enc | f | (u32)(left ? w + v : 2 * w - v) << 16 | (scalar ? 0x50000000u : (u32)q << 30));
    }
    case DOT:
      if (n != 3 || scalar || size != 2 || (r.fl & FULL && !q) || !is(1, 0, q))
        return false;
      by = r.fl & BY && m.k == Opd::Elem;
      if (by) {
        u32 x;
        return byElement(m, 2, x) && out(r.by | f | x | (u32)q << 30);
      }
      return is(2, 0, q) && out(enc | f | (u32)m.reg << 16 | (u32)q << 30);
    case BYTES:
    case BYTE2:
      want = r.shape == BYTES ? 3 : 2;
      if (n != want || scalar || size || !is(1, 0, q) || (want == 3 && !is(2, 0, q)) || (r.fl & FULL && !q))
        return false;
      return out(enc | f | (want == 3 ? (u32)m.reg << 16 : 0) | (u32)q << 30);
    case QQV:
    case QSV:
      if (n != 3 || !scalar || d.size != 4 || s.k != Opd::Fp || s.size != (r.shape == QQV ? 4 : 2) || m.k != Opd::Vec || !m.q || !(r.fl >> m.size & 1))
        return false;
      return out(enc | f | (u32)m.reg << 16 | 0x40000000u);
    }
    if (n != want || !allowed(size))
      return false;
    const bool cond = r.shape == LONG3 && size == 3;  // pmull of doublewords
    if (size == 3 && !scalar && !q && !cond)
      return false;
    if (r.fl & FULL && !q)
      return false;
    // the floating-point conversions tell the wide size
    const u32 z = r.fl & NOSIZE ? 0 : flt ? size - (r.shape == NARROW2 || r.shape == LONG2 ? 1 : 2)
                                          : size;
    if (by) {
      u32 x;
      if (!byElement(m, size, x))
        return false;
      return out(r.by | f | x | (flt ? size - 2 : size) << 22 | (scalar ? 0x50000000u : (u32)q << 30));
    }
    if (want == 3 && r.shape != ZERO && r.shape != LONGN)
      f |= (u32)m.reg << 16;
    return out(enc | f | z << 22 | (scalar ? 0x50000000u : (u32)q << 30));
  }

  // movi, mvni, fmov, orr and bic of a constant
  bool vectorConstant(std::string_view mn) {
    const i32 op = nthName("movi mvni orr bic", mn);
    const Opd& d = a[0];
    if (mn == "fmov" && n == 2 && (a[1].k == Opd::FImm || imm(1))) {
      known = true;
      const u32 size = d.size;
      const double v = a[1].k == Opd::FImm ? a[1].f : (double)a[1].v;
      const u32 e = arm::fpImm8((u64)bitcastF64(v), IT_F64);
      if (!e || size < (d.k == Opd::Fp ? 1u : 2u) || size > 3)
        return false;
      const u32 i = e & 0xFF;
      if (d.k == Opd::Fp)
        return out(0x1E201000u | (size == 1 ? 3u : size - 2) << 22 | i << 13 | d.reg);
      return d.k == Opd::Vec && (size == 2 || d.q) && out(0x0F00F400u | (u32)d.q << 30 | (size - 2) << 29 | (i >> 5) << 16 | (i & 31) << 5 | d.reg);
    }
    if (op < 0 || !imm(1) || (d.k != Opd::Vec && d.k != Opd::Fp))
      return false;
    known = true;
    u32 cmode, inv = op & 1;
    u64 v = (u64)a[1].v;
    const i64 by = n > 2 ? a[2].v : 0;
    if (n > 3 || (n == 3 && !isShift(2, 0, 0) && !isShift(2, 4, 4)))
      return false;
    if (d.size == 3) {
      // each byte all ones or zeros
      u32 m = 0;
      for (u32 k = 0; k < 8; k++)
        if (const u32 b = (u32)(v >> 8 * k) & 0xFF; b == 0xFF)
          m |= 1u << k;
        else if (b)
          return false;
      if (op || n != 2 || (d.k == Opd::Vec && !d.q))
        return false;
      v = m, cmode = 14, inv = 1;
    } else if (d.k != Opd::Vec || by < 0) {
      return false;
    } else if (!d.size) {
      if (op || by)
        return false;
      cmode = 14;
      v &= a[1].v < 0 && a[1].v >= -128 ? 0xFF : ~0ull;
    } else if (n == 3 && a[2].reg == 4) {
      if (op > 1 || d.size != 2 || (by != 8 && by != 16))
        return false;
      cmode = by == 8 ? 12 : 13;
    } else {
      if (by & 7 || by >= 8 << d.size)
        return false;
      cmode = (d.size == 1 ? 8 : 0) | (u32)by >> 2 | (op > 1);
    }
    if (v > 0xFF)
      return false;
    return out(0x0F000400u | (u32)((d.k == Opd::Vec && d.q)) << 30 | inv << 29 | (u32)(v >> 5) << 16 | cmode << 12 | (u32)(v & 31) << 5 | d.reg);
  }
  static u64 bitcastF64(double v) {
    u64 u;
    memcpy(&u, &v, sizeof u);
    return u;
  }

  // copies between vectors, elements and registers, tables, and what has four registers
  bool vectorMisc(std::string_view mn) {
    const Opd &d = a[0], &s = a[1], &m = a[2];
    auto five = [](const Opd& e) { return (u32)(e.v * 2 + 1) << e.size; };
    const bool mov = mn == "mov", ins = mov || mn == "ins";
    const bool vec = n > 0 && d.k == Opd::Vec, bytes = vec && !d.size;
    if (n == 2 && ins && d.k == Opd::Elem) {
      known = true;
      if (s.k == Opd::Elem && s.size == d.size)
        return out(0x6E000400u | five(d) << 16 | (u32)(s.v << s.size) << 11 | (u32)s.reg << 5 | d.reg);
      return reg(1, d.size == 3 ? 3 : 2) && out(0x4E001C00u | five(d) << 16 | (u32)s.reg << 5 | d.reg);
    }
    if (n == 2 && s.k == Opd::Elem && (mov || mn == "dup") && d.k == Opd::Fp)
      return known = true, d.size == s.size && out(0x5E000400u | five(s) << 16 | (u32)s.reg << 5 | d.reg);
    if (n == 2 && mov && bytes)
      return known = true, s.k == Opd::Vec && !s.size && s.q == d.q && out(0x0EA01C00u | (u32)d.q << 30 | (u32)s.reg << 16 | (u32)s.reg << 5 | d.reg);
    if (mn == "dup" && vec) {
      known = true;
      if (n != 2 || (d.size == 3 && !d.q))
        return false;
      if (s.k == Opd::Elem)
        return s.size == d.size && out(0x0E000400u | (u32)d.q << 30 | five(s) << 16 | (u32)s.reg << 5 | d.reg);
      return reg(1, d.size == 3 ? 3 : 2) && out(0x0E000C00u | (u32)d.q << 30 | 1u << (16 + d.size) | (u32)s.reg << 5 | d.reg);
    }
    if (mn == "umov" || mn == "smov" || (mov && gp(0) && n == 2 && s.k == Opd::Elem)) {
      known = true;
      const bool sign = mn[0] == 's', x = d.size == 3;
      if (n != 2 || !reg(0) || s.k != Opd::Elem || (sign ? s.size > (x ? 2 : 1) : (s.size == 3) != x) || (mov && s.size < 2))
        return false;
      return out((sign ? 0x0E002C00u : 0x0E003C00u) | (u32)x << 30 | five(s) << 16 | (u32)s.reg << 5 | d.reg);
    }
    // the upper half and a general register
    if (mn == "fmov" && n == 2 && (d.k == Opd::Elem || s.k == Opd::Elem)) {
      known = true;
      const Opd &e = d.k == Opd::Elem ? d : s, &g = d.k == Opd::Elem ? s : d;
      if (e.size != 3 || e.v != 1 || g.k != Opd::Gp || g.sp || g.size != 3)
        return false;
      return out((d.k == Opd::Elem ? 0x9EAF0000u : 0x9EAE0000u) | (u32)s.reg << 5 | d.reg);
    }
    if (mn == "ext" && vec) {
      known = true;
      if (n != 4 || !bytes || s.k != Opd::Vec || m.k != Opd::Vec || s.size || m.size || s.q != d.q || m.q != d.q || !imm(3) || a[3].v < 0 || a[3].v >= (d.q ? 16 : 8))
        return false;
      return out(0x2E000000u | (u32)d.q << 30 | (u32)m.reg << 16 | (u32)a[3].v << 11 | (u32)s.reg << 5 | d.reg);
    }
    if (mn == "tbl" || mn == "tbx") {
      known = true;
      if (n != 3 || !bytes || s.k != Opd::List || s.v >= 0 || s.size || !s.q || m.k != Opd::Vec || m.size || m.q != d.q)
        return false;
      return out(0x0E000000u | (u32)d.q << 30 | (u32)m.reg << 16 | (u32)(s.n - 1) << 13 | (u32)(mn == "tbx") << 12 | (u32)s.reg << 5 | d.reg);
    }
    if (i32 k = nthName("sxtl uxtl sxtl2 uxtl2", mn); k >= 0) {
      known = true;
      if (n != 2 || !vec || !d.q || !d.size || s.k != Opd::Vec || s.size != d.size - 1 || s.q != (k > 1))
        return false;
      return out(0x0F00A400u | (u32)(k >> 1) << 30 | (u32)(k & 1) << 29 | 8u << (16 + s.size) | (u32)s.reg << 5 | d.reg);
    }
    if (mn == "sha1h")
      return known = true, n == 2 && d.k == Opd::Fp && s.k == Opd::Fp && d.size == 2 && s.size == 2 && out(0x5E280800u | (u32)s.reg << 5 | d.reg);
    if (i32 k = nthName("eor3 bcax xar", mn); k >= 0) {
      known = true;
      const u32 z = k == 2 ? 3 : 0;
      for (u32 i = 0; i < (k == 2 ? 3u : 4u); i++)
        if (i >= n || a[i].k != Opd::Vec || a[i].size != z || !a[i].q)
          return false;
      if (n != 4 || (k == 2 && (!imm(3) || a[3].v < 0 || a[3].v > 63)))
        return false;
      return out((k == 2 ? 0xCE800000u : k ? 0xCE200000u
                                           : 0xCE000000u) |
                 (u32)m.reg << 16 | (u32)(k == 2 ? a[3].v : a[3].reg) << 10 | (u32)s.reg << 5 | d.reg);
    }
    return false;
  }

  // [base] with nothing more
  bool plainMem(u32 i) const { return i < n && a[i].k == Opd::Mem && a[i].index < 0 && !a[i].v && !a[i].pre; }
  // the size of a register of loads and stores, whether it is a vector's, a pair's opc
  bool transfer(u32 i, u32& size, bool& v) const {
    if (i >= n)
      return false;
    v = a[i].k == Opd::Fp;
    size = a[i].size;
    return v || reg(i);
  }

  bool single(std::string_view mn) {
    bool unscaled = false, v = false;
    char name[8];
    if (mn.size() > 4 && mn.size() < sizeof name && (mn.substr(0, 4) == "ldur" || mn.substr(0, 4) == "stur")) {
      snprintf(name, sizeof name, "%.2sr%.*s", mn.data(), (int)mn.size() - 4, mn.data() + 4);
      mn = name, unscaled = true;
    } else if (mn == "ldur" || mn == "stur") {
      mn = mn[0] == 'l' ? "ldr" : "str", unscaled = true;
    }
    u32 size = 0, opc = 0, rt = a[0].reg;
    if (mn == "prfm" || mn == "prfum") {
      known = true;
      unscaled = mn == "prfum";
      size = 3, opc = 2;
      if (imm(0) && a[0].v >= 0 && a[0].v < 32) {
        rt = (u32)a[0].v;
      } else {
        // pldl1keep: what for, the level, the policy
        const std::string_view s = a[0].s;
        const i32 what = s.size() > 5 ? nthName("pld pli pst", s.substr(0, 3)) : -1, policy = s.size() > 5 ? nthName("keep strm", s.substr(5)) : -1;
        if (what < 0 || policy < 0 || s[3] != 'l' || s[4] < '1' || s[4] > '3')
          return false;
        rt = (u32)what << 3 | (u32)(s[4] - '1') << 1 | (u32)policy;
      }
    } else {
      const MRow* r = nullptr;
      for (const MRow& e : mrows)
        if (mn == e.names)
          r = &e;
      if (!r)
        return false;
      known = true;
      u32 s;
      if (!transfer(0, s, v) || (r->size < 4 && (v || (!r->x && s != 2) || (mn == "ldrsw" && s != 3))))
        return false;
      opc = r->opc + (r->x && s == 2);
      size = r->size < 4 ? r->size : s;
      if (v && size == 4)
        size = 0, opc |= 2;
    }
    const u32 scale = v && opc & 2 ? 4 : size, base = 0x38000000u | size << 30 | (u32)v << 26 | opc << 22 | rt;
    if (n == 2 && a[1].k == Opd::Word && !unscaled) {
      // from a label
      if (!(mn == "ldr" && scale > 1) && mn != "ldrsw" && mn != "prfm")
        return false;
      const u32 lit = mn == "ldrsw" ? 2 : mn == "prfm" ? 3
                                                       : scale - 2;
      out(0x18000000u | lit << 30 | (u32)v << 26 | rt);
      t.jump(a[1].s, A64_IMM19, 4);
      return true;
    }
    if (n < 2 || a[1].k != Opd::Mem || n > 3)
      return false;
    const Opd& m = a[1];
    const u32 rn = (u32)m.reg << 5;
    if (n == 3 || m.pre) {
      const i64 off = n == 3 ? a[2].v : m.v;
      if (unscaled || mn == "prfm" || (n == 3 && (!imm(2) || m.pre || m.v || m.index >= 0)) || off < -256 || off > 255)
        return false;
      return out(base | rn | ((u32)off & 0x1FF) << 12 | (n == 3 ? 0x400u : 0xC00u));
    }
    if (m.index >= 0) {
      if (unscaled || (m.scaled && m.v && m.v != scale))
        return false;
      // lsl #0 of bytes is told from none
      const bool s = m.scaled && (m.v || !scale);
      return out(base | 0x200800u | (u32)m.index << 16 | (u32)m.ext << 13 | (u32)s << 12 | rn);
    }
    if (!unscaled && m.v >= 0 && !(m.v & ((1 << scale) - 1)) && m.v >> scale < 4096)
      return out((base | 0x1000000u) + ((u32)(m.v >> scale) << 10) + rn);
    return m.v >= -256 && m.v <= 255 && out(base | rn | ((u32)m.v & 0x1FF) << 12);
  }

  bool pair(std::string_view mn) {
    const i32 k = nthName("stp ldp stnp ldnp ldpsw", mn);
    if (k < 0)
      return false;
    known = true;
    u32 size, s2;
    bool v, v2;
    if (n < 3 || n > 4 || !transfer(0, size, v) || !transfer(1, s2, v2) || size != s2 || v != v2 || size < 2 || a[2].k != Opd::Mem || a[2].index >= 0 || (k == 4 && (v || size != 3)))
      return false;
    const Opd& m = a[2];
    const bool post = n == 4, load = k & 1 || k == 4;
    const u32 scale = k == 4 ? 2 : size, opc = k == 4 ? 1 : v ? size - 2
                                                              : (size - 2) * 2;
    const i64 off = post ? a[3].v : m.v;
    if ((post && (!imm(3) || m.pre || m.v)) || ((post || m.pre) && (k == 2 || k == 3)) || off & ((1 << scale) - 1) || off >> scale < -64 || off >> scale > 63)
      return false;
    const u32 mode = k == 2 || k == 3 ? 0 : post ? 1
                                        : m.pre  ? 3
                                                 : 2;
    return out(0x28000000u | opc << 30 | (u32)v << 26 | mode << 23 | (u32)load << 22 | ((u32)(off >> scale) & 127) << 15 | (u32)a[1].reg << 10 | (u32)m.reg << 5 | a[0].reg);
  }

  // exclusive, ordered and atomic accesses
  bool atomic(std::string_view mn) {
    static const struct {
      const char* name;
      u32 enc;
      u8 kind;  // registers before the address, 8: the first a status, 4: pairs
    } ops[] = {{"ldxr", 0x085F7C00, 1}, {"ldaxr", 0x085FFC00, 1}, {"stxr", 0x08007C00, 8 | 2}, {"stlxr", 0x0800FC00, 8 | 2}, {"ldar", 0x08DFFC00, 1}, {"stlr", 0x089FFC00, 1}, {"ldapr", 0x38BFC000, 1}, {"ldxp", 0x087F0000, 4 | 2}, {"ldaxp", 0x087F8000, 4 | 2}, {"stxp", 0x08200000, 8 | 4 | 3}, {"stlxp", 0x08208000, 8 | 4 | 3}};
    const char last = mn.back();
    const bool narrow = last == 'b' || last == 'h';
    for (const auto& o : ops) {
      const std::string_view name = o.name;
      const bool cut = narrow && !(o.kind & 4) && mn.substr(0, mn.size() - 1) == name;
      if (mn != name && !cut)
        continue;
      known = true;
      const u32 first = o.kind >> 3, count = o.kind & 3;
      if (n != count + 1 || !plainMem(count) || (first && !reg(0, 2)))
        return false;
      const u32 w = a[first].size;
      for (u32 i = first; i < count; i++)
        if (!reg(i, cut ? 2 : w))
          return false;
      const u32 size = cut ? last == 'h' : w;
      return out(o.enc | size << 30 | (first ? (u32)a[0].reg << 16 : 0) | (o.kind & 4 ? (u32)a[first + 1].reg << 10 : 0) | (u32)a[count].reg << 5 | a[first].reg);
    }

    // ldadd, a (acquire), l (release), b and h
    static const char* const stems = "add clr eor set smax smin umax umin";
    std::string_view s = mn;
    const bool swap = s.substr(0, 3) == "swp", cas = s.substr(0, 3) == "cas", st = s.substr(0, 2) == "st";
    i32 op = -1;
    if (swap || cas) {
      s.remove_prefix(3);
    } else if (s.substr(0, 2) == "ld" || st) {
      s.remove_prefix(2);
      for (u32 len : {4, 3})
        if (op < 0 && s.size() >= len && (op = nthName(stems, s.substr(0, len))) >= 0)
          s.remove_prefix(len);
      if (op < 0)
        return false;
    } else {
      return false;
    }
    const bool two = cas && !s.empty() && s[0] == 'p';
    s.remove_prefix(two);
    const bool acq = !s.empty() && s[0] == 'a';
    s.remove_prefix(acq);
    const bool rel = !s.empty() && s[0] == 'l';
    s.remove_prefix(rel);
    if (s.size() > 1 || (s.size() && s[0] != 'b' && s[0] != 'h') || (st && acq) || (two && s.size()))
      return false;
    known = true;
    const u32 regs = two ? 4 : st ? 1
                                  : 2;
    if (n != regs + 1 || !plainMem(regs))
      return false;
    const u32 w = a[0].size;
    for (u32 i = 0; i < regs; i++)
      if (!reg(i, s.size() ? 2 : w) || (two && (i & 1 ? a[i].reg != a[i - 1].reg + 1 : a[i].reg & 1)))
        return false;
    const u32 size = s.size() ? s[0] == 'h' : w, rs = (u32)a[0].reg << 16, rn = (u32)a[regs].reg << 5;
    if (cas)
      return out(0x08207C00u | (two ? 0 : 0x800000u) | (two ? size - 2 : size) << 30 | (u32)acq << 22 | (u32)rel << 15 | rs | rn | a[two ? 2 : 1].reg);
    return out(0x38200000u | size << 30 | (u32)acq << 23 | (u32)rel << 22 | rs | (swap ? 0x8000u : (u32)op << 12) | rn | (st ? 31u : a[1].reg));
  }

  // ld1 to st4 of whole registers, of an element, to all elements
  bool structures(std::string_view mn) {
    if (mn.size() < 3 || mn[2] < '1' || mn[2] > '4' || (mn.substr(0, 2) != "ld" && mn.substr(0, 2) != "st"))
      return false;
    const bool load = mn[0] == 'l', all = mn.size() == 4 && mn[3] == 'r' && load;
    if (mn.size() != 3 && !all)
      return false;
    known = true;
    const u32 count = (u32)(mn[2] - '0');
    const Opd &l = a[0], &m = a[1];
    if (n < 2 || n > 3 || l.k != Opd::List || !plainMem(1))
      return false;
    const bool elem = l.v >= 0;
    if (all ? elem || l.n != count : elem || count > 1 ? l.n != count
                                                       : false)
      return false;
    if (!elem && !all && count > 1 && l.size == 3 && !l.q)
      return false;
    u32 f = (u32)load << 22 | (u32)m.reg << 5 | l.reg;
    if (n == 3) {
      const u32 bytes = elem || all ? count << l.size : (u32)l.n << (l.q ? 4 : 3);
      if (!(imm(2) ? a[2].v == bytes : reg(2, 3) && a[2].reg != 31))
        return false;
      f |= 0x800000u | (imm(2) ? 31u : a[2].reg) << 16;
    }
    if (all)
      return out(0x0D00C000u | f | (u32)l.q << 30 | (u32) !(count & 1) << 21 | (u32)(count > 2) << 13 | (u32)l.size << 10);
    if (!elem) {
      static const u8 opcodes[] = {7, 10, 6, 2, 8, 4, 0};
      return out(0x0C000000u | f | (u32)l.q << 30 | (u32)opcodes[count == 1 ? l.n - 1 : count + 2] << 12 | (u32)l.size << 10);
    }
    // the index in Q, S and size
    const u32 z = l.size, x = (u32)l.v << z;
    return out(0x0D000000u | f | (x >> 3) << 30 | (x >> 2 & 1) << 12 | (x & 3) << 10 | (z == 3 ? 0x400u : 0) | std::min(z, 2u) << 14 | (u32) !(count & 1) << 21 | (u32)(count > 2) << 13);
  }

  bool system(std::string_view mn) {
    for (const auto& p : plain)
      if (const i32 k = nthName(p.names, mn); k >= 0 && !n)
        return out(p.enc + (u32)k * p.step);
    for (const auto& c : constants)
      if (const i32 k = nthName(c.names, mn); k >= 0)
        return known = true, n == 1 && imm(0) && a[0].v >= 0 && a[0].v <= c.max && out(c.enc + (u32)k * c.step + ((u32)a[0].v << 5));
    if (mn == "bti") {
      const i32 k = n ? nthName(". c j jc", a[0].s) : 0;
      return known = true, n < 2 && k >= 0 && out(0xD503241Fu | (u32)k << 6);
    }
    // a barrier's option: a name or #0..#15 (isb and clrex: only sy or a number)
    if (const i32 k = nthName(". . clrex . dsb dmb isb", mn); k > 0) {
      known = true;
      const bool names = mn[0] == 'd';
      i32 v = n ? -1 : 15;
      if (n == 1 && imm(0) && a[0].v >= 0 && a[0].v < 16)
        v = (i32)a[0].v;
      else if (n == 1 && (names || a[0].s == "sy"))
        v = nthName(". oshld oshst osh . nshld nshst nsh . ishld ishst ish . ld st sy", a[0].s);
      return v >= 0 && n == (names || n) && out(0xD503301Fu | (u32)k << 5 | (u32)v << 8);
    }
    if (mn == "ic" || mn == "dc") {
      known = true;
      for (const auto& o : sysOps)
        if (n && mn == o.mn && a[0].s == o.name) {
          const bool none = o.f >> 16 == 0 && o.f < 0x7600;
          return none ? n == 1 && out(0xD508001Fu | o.f) : n == 2 && reg(1, 3) && out(0xD5080000u | o.f | a[1].reg);
        }
      return false;
    }
    if (mn != "mrs" && mn != "msr")
      return false;
    known = true;
    const bool read = mn[1] == 'r';
    if (n != 2)
      return false;
    if (!read && imm(1)) {
      const i32 k = nthName("spsel daifset daifclr", a[0].s);
      static const u32 encs[] = {0xD50040BF, 0xD50340DF, 0xD50340FF};
      return k >= 0 && a[1].v >= 0 && a[1].v < 16 && out(encs[k] | (u32)a[1].v << 8);
    }
    const std::string_view name = a[read].s;
    u32 f = 0;
    for (const auto& r : sysRegs)
      if (name == r.name)
        f = (u32)r.op0 << 19 | (u32)r.op1 << 16 | (u32)r.crn << 12 | (u32)r.crm << 8 | (u32)r.op2 << 5;
    if (!f && name.size() > 1 && (name[0] | 32) == 's') {
      static const u8 at[] = {19, 16, 12, 8, 5}, max[] = {3, 7, 15, 15, 7};
      std::string_view s = name.substr(1);
      for (u32 i = 0; i < countof(at); i++) {
        u32 v;
        if (i && (s.empty() || s[0] != '_'))
          return false;
        s.remove_prefix(i > 0);
        if (i == 2 || i == 3) {
          if (s.empty() || (s[0] | 32) != 'c')
            return false;
          s.remove_prefix(1);
        }
        if (!decimal(s, v) || v > max[i] || (!i && v < 2))
          return false;
        f |= v << at[i];
      }
      if (!s.empty())
        return false;
    }
    return f && reg(!read, 3) && out(0xD5000000u | (u32)read << 21 | f | a[!read].reg);
  }

  bool branch(std::string_view mn) {
    auto to = [&](u32 i, AsmField f) { return t.jump(a[i].s, f, 4), true; };
    if (n == 1 && a[0].k == Opd::Word && mn[0] == 'b' && mn != "bti") {
      std::string_view c = mn.substr(mn.substr(0, 2) == "b." ? 2 : 1);
      c = c == "cs" ? "hs" : c == "cc" ? "lo"
                                       : c;
      const i32 k = c.empty() ? -1 : nthName(conditions, c);
      if (mn != "b" && k < 0)
        return false;
      out(mn == "b" ? 0x14000000u : 0x54000000u | (u32)k);
      return to(0, mn == "b" ? A64_IMM26 : A64_IMM19);
    }
    if (const i32 k = nthName("cbz cbnz", mn); k >= 0) {
      known = true;
      if (n != 2 || !reg(0) || a[1].k != Opd::Word)
        return false;
      out(0x34000000u | (a[0].size == 3) << 31 | (u32)k << 24 | a[0].reg);
      return to(1, A64_IMM19);
    }
    if (const i32 k = nthName("tbz tbnz", mn); k >= 0) {
      known = true;
      if (n != 3 || !reg(0) || !imm(1) || a[1].v < 0 || a[1].v >= 8 << a[0].size || a[2].k != Opd::Word)
        return false;
      out(0x36000000u | (u32)k << 24 | (u32)(a[1].v >> 5) << 31 | (u32)(a[1].v & 31) << 19 | a[0].reg);
      return to(2, A64_IMM14);
    }
    if (mn == "adr") {
      known = true;
      if (n != 2 || !reg(0, 3) || a[1].k != Opd::Word)
        return false;
      out(0x10000000u | a[0].reg);
      return to(1, A64_ADR);
    }
    return false;
  }

  bool line() {
    std::string_view mn = t.mn;
    if (t.args.n > countof(a))
      return false;
    for (std::string_view s : t.args)
      parse(s, a[n++]);
    if (system(mn) || branch(mn) || integer(mn) || vectorConstant(mn) || vectorMisc(mn) || single(mn) || pair(mn) || atomic(mn) || structures(mn))
      return true;
    const bool simd = n && (a[0].k == Opd::Vec || (a[0].k == Opd::Fp && n > 1 && a[1].k != Opd::Gp));
    for (const Row& r : rows)
      if (const i32 k = nthName(r.names, mn); k >= 0) {
        known = true;
        if (fixed(r, r.enc + (u32)k * r.step))
          return true;
      }
    const bool two = mn.size() > 1 && mn.back() == '2';
    for (const VRow& r : vrows)
      for (u32 cut = 0; cut <= (u32)two; cut++)
        if (const i32 k = nthName(r.names, mn.substr(0, mn.size() - cut)); k >= 0) {
          known = true;
          if (simd && vector(r, r.enc + (u32)k * r.step, cut))
            return true;
        }
    if (known)
      t.bad("unsupported operands", t.line);
    return false;
  }
};

}  // namespace

bool asmA64(AsmText& t) { return A64(t).line(); }

}  // namespace rivr_c
